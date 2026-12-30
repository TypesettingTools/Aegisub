// Copyright (c) 2005, Rodrigo Braz Monteiro
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

/// @file main.cpp
/// @brief Main entry point, as well as crash handling
/// @ingroup main
///

#include "main.h"

#include "command/command.h"
#include "include/aegisub/hotkey.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "auto4_base.h"
#include "auto4_lua_factory.h"
#include "cli.h"
#include "compat.h"
#include "crash_writer.h"
#include "dialogs.h"
#include "export_fixstyle.h"
#include "export_framerate.h"
#include "format.h"
#include "frame_main.h"
#include "include/aegisub/context.h"
#include "libresrc/libresrc.h"
#include "options.h"
#include "project.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "subtitles_provider_libass.h"
#include "utils.h"
#include "value_event.h"
#include "version.h"
#include "xdg_desktop_portal_utils.h"

#include <libaegisub/dispatch.h>
#include <libaegisub/format_path.h>
#include <libaegisub/fs.h>
#include <libaegisub/io.h>
#include <libaegisub/log.h>
#include <libaegisub/path.h>
#include <libaegisub/split.h>
#include <libaegisub/util.h>

#include <boost/algorithm/string/predicate.hpp>
#include <boost/interprocess/streams/bufferstream.hpp>
#include <CLI/CLI.hpp>
#include <filesystem>
#include <iostream>
#include <optional>
#include <wx/clipbrd.h>
#include <wx/msgdlg.h>
#include <wx/stackwalk.h>
#include <wx/utils.h>

#ifdef _WIN32
#include <libaegisub/charset_conv_win.h>

#include <cstdio>
#include <cstdlib>
#include <wx/msw/wrapwin.h>
#include <shellapi.h>
#endif

namespace config {
	agi::Options *opt = nullptr;
	agi::MRUManager *mru = nullptr;
	agi::Path *path = nullptr;
	Automation4::AutoloadScriptManager *global_scripts;

	// These default to the GUI behavior so that platforms which use wx's
	// entry point (and thus never run our main()) work unchanged; CLI mode
	// overrides them before initialization
	bool hasGui = true;
	bool hasInitializedWx = true;
	bool loadGlobalAutomation = true;
	std::map<std::string, std::vector<std::string>> choice_indices;
	std::list<std::pair<int, std::string>> dialog_responses;
	std::list<std::vector<agi::fs::path>> file_responses;
}

// main() and WinMain() are defined below, so that they can handle CLI mode
wxIMPLEMENT_APP_NO_MAIN(AegisubApp);

[[maybe_unused]] static const char *LastStartupState = nullptr;

/// Get an absolute path from an environment variable, if it's set and non-empty
/// @param directory Whether the path should be a directory, so that it's
///                  ignored if it's a file (which agi::Path would treat as
///                  meaning its parent directory)
static std::optional<agi::fs::path> PathFromEnv(const char *name, bool directory) {
	auto value = agi::util::GetEnv(name);
	if (!value || value->empty())
		return std::nullopt;
	auto absolute = agi::fs::Absolute(agi::fs::path(*value));
	if (directory && agi::fs::FileExists(absolute)) {
		LOG_W("main") << name << " is set to " << absolute << ", which is a file rather than a directory; ignoring it";
		return std::nullopt;
	}
	return absolute;
}

#ifdef WITH_STARTUPLOG
#define StartupLog(a) MessageBox(0, L ## a, L"Aegisub startup log", 0)
#else
#define StartupLog(a) LastStartupState = a
#endif

void AegisubApp::OnAssertFailure(const wxChar *file, int line, const wxChar *func, const wxChar *cond, const wxChar *msg) {
	LOG_A("wx/assert") << wxString(file) << ":" << line << ":" << wxString(func) << "() " << wxString(cond) << ": " << wxString(msg);
	wxApp::OnAssertFailure(file, line, func, cond, msg);
}

AegisubApp::AegisubApp() {
	// http://trac.wxwidgets.org/ticket/14302
	wxSetEnv("UBUNTU_MENUPROXY", "0");

	// Fallback to X11 if wxGTK implementation is build without Wayland EGL support
	// Fix https://github.com/TypesettingTools/Aegisub/issues/233
	#if defined(__WXGTK__) && !wxUSE_GLCANVAS_EGL && !wxHAS_EGL
		std::string xdg_session_type = agi::util::GetEnv("XDG_SESSION_TYPE").value_or("");
		std::string wayland_display  = agi::util::GetEnv("WAYLAND_DISPLAY").value_or("");
		std::string gdk_backend  = agi::util::GetEnv("GDK_BACKEND").value_or("");	// Do not override GDK_BACKEND if it's already manually set

		if ((xdg_session_type == "wayland" || wayland_display.find("wayland") != std::string::npos) && gdk_backend != "x11") {
			printf("Warning: Running on Wayland, but wxWidgets is not compiled with EGL support.");
			if (gdk_backend.empty()) {
				printf(" Falling back to X11.");
				wxSetEnv("GDK_BACKEND", "x11");
			} else {
				printf(" Set GDK_BACKEND=x11 to run Aegisub under X11.");
			}
			printf("\n");
		}
	#endif

}

namespace {
wxDEFINE_EVENT(EVT_CALL_THUNK, ValueEvent<agi::dispatch::Thunk>);
}

/// Message displayed when an exception has occurred.
static wxString exception_message = "Oops, Aegisub has crashed!\n\nAn attempt has been made to save a copy of your file to:\n\n%s\n\nAegisub will now close.";

namespace {
/// Startup settings which can be given on the command line in CLI mode
struct InitOptions {
	/// The least severe agi::log::Severity to write to stderr in CLI mode
	int log_level = agi::log::Warning;
	/// Overrides AEGISUB_USER_DIR
	std::optional<agi::fs::path> user_dir;
	/// Overrides AEGISUB_CONFIG
	std::optional<agi::fs::path> config_file;
	/// Use the default settings instead of reading a config file
	bool no_config = false;
};
}

/// @brief Non-GUI-specific initialization, shared between the GUI startup
/// path and CLI mode. @a app is null when running without a wxApp.
bool AegisubInitialize(AegisubApp *app, std::function<void(std::string, std::string)> showError, InitOptions const& options = {}) {
	config::path = new agi::Path;

	agi::log::log = new agi::log::LogSink;
	// CLI mode doesn't write log files, so the log goes to stderr instead
	if (!config::hasGui)
		agi::log::log->Subscribe(std::make_unique<cli::LogEmitter>(options.log_level));
#ifdef _DEBUG
	else
		agi::log::log->Subscribe(std::make_unique<agi::log::EmitSTDOUT>());
#endif

	// Let the environment relocate Aegisub's files, e.g. to run an uninstalled
	// build against the source tree or to start with a clean profile:
	// AEGISUB_DATA_DIR replaces ?data (the bundled files), AEGISUB_USER_DIR
	// is used for all per-user files instead of the platform's default
	// locations (or the install dir in portable mode), and AEGISUB_CONFIG is
	// the config file to use instead of the one in the user dir. The last two
	// can also be given on the command line in CLI mode.
	if (auto data_dir = PathFromEnv("AEGISUB_DATA_DIR", true))
		config::path->SetToken("?data", *data_dir);
	auto user_dir = options.user_dir ? options.user_dir : PathFromEnv("AEGISUB_USER_DIR", true);
	if (user_dir)
		config::path->SetUserDir(*user_dir);
	auto config_file = options.config_file ? options.config_file : PathFromEnv("AEGISUB_CONFIG", false);

	// Set config file
	StartupLog("Load local configuration");
#ifdef __WXMSW__
	// Try loading configuration from the install dir if one exists there,
	// unless the user dir has explicitly been put somewhere else
	if (!user_dir) {
		try {
			auto conf_local(config::path->Decode("?data/config.json"));
			std::unique_ptr<std::istream> localConfig(agi::io::Open(conf_local));
			config::opt = new agi::Options(config_file.value_or(conf_local), GET_DEFAULT_CONFIG(default_config),
			                               config::hasGui ? agi::Options::NONE : agi::Options::FLUSH_SKIP);

			// Local config, so place all user files in the install dir
			config::path->SetUserDir(config::path->Decode("?data"));
		} catch (agi::fs::FileSystemError const&) {
			// File doesn't exist or we can't read it
			// Might be worth displaying an error in the second case
		}
	}
#endif
	crash_writer::Initialize(config::path->Decode("?state"));

	if (config::hasGui) {
		StartupLog("Create log writer");
		auto path_log = config::path->Decode("?state/log/");
		agi::log::log->Subscribe(std::make_unique<agi::log::JsonEmitter>(path_log));
		CleanCache(path_log, "*.json", 10, 100);
	}

	LOG_D("path/init") << "Filled platform paths:";
	for (auto const token : { "?data", "?user", "?state", "?cache", "?dictionary" }) {
		LOG_D("path/init") << agi::format("  %s = %s", token, config::path->Decode(token).string());
	}

	StartupLog("Load user configuration");
	try {
		if (!config::opt)
			// CLI mode reads the user's config but never writes it back
			config::opt = new agi::Options(config_file.value_or(config::path->Decode("?user/config.json")), GET_DEFAULT_CONFIG(default_config),
			                               config::hasGui ? agi::Options::NONE : agi::Options::FLUSH_SKIP);
	} catch (agi::Exception& e) {
		LOG_E("config/init") << "Caught exception: " << e.GetMessage();
	}

	if (!options.no_config) {
		try {
			config::opt->ConfigUser();
		}
		catch (agi::Exception const& err) {
			showError(from_wx(fmt_tl("Configuration file is invalid. Error reported:\n%s", err.GetMessage())), from_wx(_("Error")));
		}
	}

#ifdef _WIN32
	StartupLog("Load installer configuration");
	if (!options.no_config && OPT_GET("App/First Start")->GetBool()) {
		try {
			auto installer_config = agi::io::Open(config::path->Decode("?data/installer_config.json"));
			config::opt->ConfigNext(*installer_config.get());
		} catch (agi::fs::FileSystemError const&) {
			// Not an error obviously as the user may not have used the installer
		}
	}
#endif

	// Init commands.
	cmd::init_builtin_commands();

	// Init hotkeys
	hotkey::init();

	StartupLog("Load MRU");
	config::mru = new agi::MRUManager(config::hasGui ? config::path->Decode("?state/mru.json") : "", GET_DEFAULT_CONFIG(default_mru), config::opt);

	agi::util::SetThreadName("AegiMain");

	StartupLog("Inside OnInit");
	try {
		// Initialize randomizer
		StartupLog("Initialize random generator");
		srand(time(nullptr));

		// locale for loading options
		StartupLog("Set initial locale");
		setlocale(LC_NUMERIC, "C");
		setlocale(LC_CTYPE, "C");

		// Crash handling
#if (!defined(_DEBUG) || defined(WITH_EXCEPTIONS)) && (wxUSE_ON_FATAL_EXCEPTION+0)
		StartupLog("Install exception handler");
		wxHandleFatalExceptions(true);
#endif

		StartupLog("Store options back");
		OPT_SET("Version/Last Version")->SetInt(GetSVNRevision());

		StartupLog("Initialize final locale");

		if (app) {
			auto lang = OPT_GET("App/Language")->GetString();
			if (lang.empty() || (lang != "en_US" && !app->locale.HasLanguage(lang))) {
				lang = app->locale.PickLanguage();
				OPT_SET("App/Language")->SetString(lang);
			}
			app->locale.Init(lang);
		}

#ifdef __APPLE__
		// When run from an app bundle, LC_CTYPE defaults to "C", which breaks on
		// anything involving unicode and in some cases number formatting.
		// The right thing to do here would be to query CoreFoundation for the user's
		// locale and add .UTF-8 to that, but :effort:
		setlocale(LC_CTYPE, "en_US.UTF-8");
#endif

		exception_message = _("Oops, Aegisub has crashed!\n\nAn attempt has been made to save a copy of your file to:\n\n%s\n\nAegisub will now close.");

		// The portal is only used by GUI dialogs, and xdp_portal_new()
		// aborts the process if there's no D-Bus session to connect to
		if (config::hasGui)
			agi::xdp_utils::Initialize();

		// Load plugins
		Automation4::ScriptFactory::Register(std::make_unique<Automation4::LuaScriptFactory>());
		// Nothing renders subtitles in CLI mode, so don't spend time scanning
		// the fonts. On Windows, exiting while the scan is still running also
		// hangs, as the thread pool waits for it at exit.
		if (config::hasGui)
			libass::CacheFonts();

		// Load Automation scripts
		if (config::loadGlobalAutomation) {
			StartupLog("Load global Automation scripts");
			config::global_scripts = new Automation4::AutoloadScriptManager(OPT_GET("Path/Automation/Autoload")->GetString());

			// Load export filters
			StartupLog("Register export filters");
			AssExportFilterChain::Register(std::make_unique<AssFixStylesFilter>());
			AssExportFilterChain::Register(std::make_unique<AssTransformFramerateFilter>());
		}
	}
	catch (agi::Exception const& e) {
		showError(e.GetMessage(), from_wx(_("Fatal error while initializing")));
		return false;
	}
	catch (std::exception const& e) {
		showError(e.what(), from_wx(_("Fatal error while initializing")));
		return false;
	}
#ifndef _DEBUG
	catch (...) {
		showError(from_wx(_("Unhandled exception")), from_wx(_("Fatal error while initializing")));
		return false;
	}
#endif
	return true;
}

namespace {
std::unique_ptr<Automation4::Script> find_script(const std::string& file)
{
	auto absolute = agi::fs::path(file);
	auto relative = agi::fs::path(std::filesystem::current_path()) / file;

	agi::fs::path script;

	if (agi::fs::FileExists(absolute)) {
		script = absolute;
	} else if (agi::fs::FileExists(relative)) {
		script = relative;
	} else {
		auto autodirs = OPT_GET("Path/Automation/Autoload")->GetString();

		for (auto tok : agi::Split(autodirs, '|')) {
			auto dirname = config::path->Decode(std::string(tok));
			if (!agi::fs::DirectoryExists(dirname)) continue;

			auto scriptname = dirname / file;
			if (agi::fs::FileExists(scriptname)) {
				script = scriptname;
			}
		}
	}

	if (script.empty()) {
		throw agi::InvalidInputException("Could not find script file: " + file);
	}

	// The details of why a script couldn't be loaded have already been logged
	auto loaded = Automation4::ScriptFactory::CreateFromFile(script, true, false);
	if (!loaded || !loaded->GetLoadedState())
		throw agi::InvalidInputException("Could not load automation script " + script.string());
	return loaded;
}

/// Turn a path given on the command line into an absolute path
agi::fs::path ArgPath(std::string const& arg) {
	return agi::fs::Absolute(agi::fs::path(arg)).lexically_normal();
}

/// Update a file's list of local automation scripts for the file being moved.
/// The GUI does this when loading the scripts, which CLI mode doesn't.
/// @param scripts List separated by |, with the paths of scripts relative to the file starting with ~
std::string MoveLocalScripts(std::string const& scripts, agi::Path const& path, agi::fs::path const& from, agi::fs::path const& to) {
	std::string result;
	for (auto tok : agi::Split(scripts, '|')) {
		std::string script(agi::Trim(tok));
		if (script.starts_with('~')) {
			auto absolute = (from / agi::fs::path(script.substr(1))).lexically_normal();
			auto relative = path.MakeRelative(absolute, to);
			script = (relative.is_absolute() ? "/" : "~") + relative.generic_string();
		}
		if (!result.empty())
			result += '|';
		result += script;
	}
	return result;
}

/// Whether Aegisub was started under a name that implies --cli, i.e. through
/// an aegisub-cli link, for tools which can't pass extra arguments
bool StartedAsCli(std::string const& program) {
	return boost::iequals(agi::fs::path(program).stem().string(), "aegisub-cli");
}

#ifdef _WIN32
/// aegisub.exe is a GUI program, so Windows doesn't give it a console. If the
/// caller redirected stdout or stderr, e.g. to capture the output, the handles
/// are inherited anyway; otherwise, write to the console of the program which
/// started us, if there is one. That's aegisub-cli.exe when run through it.
void AttachParentConsole() {
	auto missing = [](DWORD which) {
		HANDLE handle = GetStdHandle(which);
		return handle == nullptr || handle == INVALID_HANDLE_VALUE;
	};
	bool need_stdout = missing(STD_OUTPUT_HANDLE);
	bool need_stderr = missing(STD_ERROR_HANDLE);
	if ((!need_stdout && !need_stderr) || !AttachConsole(ATTACH_PARENT_PROCESS))
		return;

	FILE *unused;
	if (need_stdout)
		freopen_s(&unused, "CONOUT$", "w", stdout);
	if (need_stderr)
		freopen_s(&unused, "CONOUT$", "w", stderr);

	// Everything is written as UTF-8. The code page belongs to the console,
	// so put it back for the programs that use it after us.
	static UINT original_code_page = GetConsoleOutputCP();
	SetConsoleOutputCP(CP_UTF8);
	std::atexit([] { SetConsoleOutputCP(original_code_page); });
}
#else
void AttachParentConsole() { }
#endif

/// Run Aegisub, either in CLI mode or by starting the GUI with run_gui
/// @param args The command line arguments as UTF-8, including the program name
int AegisubMain(std::vector<std::string> const& args, std::function<int()> const& run_gui) {
	CLI::App app("Aegisub - Advanced Subtitle Editor");

	bool started_as_cli = !args.empty() && StartedAsCli(args[0]);
	bool cli = false;
	std::string in_file, out_file, macro;
	std::string video, timecodes, keyframes;
	std::string selected_range;
	int active_index = -1;
	std::vector<std::string> automation_scripts, dialog_json, file_names;
	int log_level = agi::log::Warning;
	std::string config_file, user_dir;
	bool no_config = false;

	// The positionals can also be passed as named options
	auto in_file_opt = app.add_option("in-file,--in-file", in_file, "input file");
	auto out_file_opt = app.add_option("out-file,--out-file", out_file, "output file");
	auto macro_opt = app.add_option("macro,--macro", macro, "macro to run");

	app.add_flag("--cli", cli, "run in CLI mode, without a GUI window. Enables the other options. Implied when run as aegisub-cli");
	app.add_option("--video", video, "video to load");
	app.add_option("--timecodes", timecodes, "timecodes to load");
	app.add_option("--keyframes", keyframes, "keyframes to load");
	// allow_extra_args(false) makes the repeatable options consume exactly
	// one value per occurrence rather than greedily eating the positionals
	app.add_option("--automation", automation_scripts, "an automation script to run")->allow_extra_args(false);
	app.add_option("--active-line", active_index, "the active line, counting from 0. Defaults to the first selected line");
	app.add_option("--selected-lines", selected_range, "the selected lines, counting from 0, such as 0,2-5. Defaults to every line");
	app.add_option("--dialog", dialog_json, "response to a dialog, in JSON")->allow_extra_args(false);
	app.add_option("--file", file_names, "filename to supply to an open/save call")->allow_extra_args(false);
	app.add_option("--loglevel", log_level, "how much to log to stderr: 0 = errors, 1 = asserts, 2 = warnings, 3 = info, 4 = debug")
		->check(CLI::Range(0, 4))->capture_default_str();
	auto config_opt = app.add_option("--config", config_file, "read settings from this file instead of the user's config.json")->type_name("FILE");
	auto no_config_opt = app.add_flag("--no-config", no_config, "use the default settings instead of the user's config.json");
	config_opt->excludes(no_config_opt);
	auto user_dir_opt = app.add_option("--user-dir", user_dir, "use this folder instead of the user's Aegisub folder, for settings, automation scripts, caches and so on")->type_name("DIR");

	// Extra arguments are collected rather than rejected so that GUI
	// launches keep working with toolkit arguments (wx parses the original
	// argv itself); CLI mode rejects them below
	app.allow_extras();

	std::vector<const char *> argv;
	for (auto const& arg : args)
		argv.push_back(arg.c_str());

	try {
		app.parse(static_cast<int>(argv.size()), argv.data());
	}
	catch (CLI::Success const& e) {
		// --help and friends print and exit successfully
		AttachParentConsole();
		return app.exit(e);
	}
	catch (CLI::ParseError const& e) {
		// The GUI doesn't use any of these options, so don't let them keep it from starting
		if (!started_as_cli && std::find(args.begin(), args.end(), "--cli") == args.end()) {
			agi::util::InitLocale();
			return run_gui();
		}
		AttachParentConsole();
		app.exit(e); // prints the error and a --help hint to stderr
		return 1;
	}

	cli = cli || started_as_cli;
	config::hasGui = !cli;

	if (!cli) {
		agi::util::InitLocale();
		return run_gui();
	}

	AttachParentConsole();

	auto extras = app.remaining();
	if (!extras.empty()) {
		std::cerr << "Error: unrecognised option '" << extras.front() << "'" << std::endl;
		return 1;
	}

	if (!in_file_opt->count() || !out_file_opt->count() || !macro_opt->count()) {
		std::cerr << "Too few arguments." << std::endl;
		std::cerr << app.help() << std::endl;
		return 1;
	}

	InitOptions options;
	options.log_level = log_level;
	options.no_config = no_config;
	if (config_opt->count()) {
		options.config_file = ArgPath(config_file);
		if (!agi::fs::FileExists(*options.config_file)) {
			std::cerr << "Error: config file " << *options.config_file << " doesn't exist" << std::endl;
			return 1;
		}
	}
	if (user_dir_opt->count()) {
		options.user_dir = ArgPath(user_dir);
		if (agi::fs::FileExists(*options.user_dir)) {
			std::cerr << "Error: user folder " << *options.user_dir << " is a file" << std::endl;
			return 1;
		}
	}

	agi::util::InitLocale();

	config::hasInitializedWx = false;
	config::loadGlobalAutomation = false;

	// Scripts run on a worker thread while this thread pumps main-thread
	// thunks, mirroring the GUI threading model (see cli::RunWithMainLoop)
	cli::InitDispatch();

	// The GUI cleans up in AegisubApp::OnExit(), which CLI mode doesn't have.
	// On Windows the crash writer has a thread which has to be stopped before
	// exiting, or its destructor terminates the process.
	struct CleanupOnExit {
		~CleanupOnExit() { crash_writer::Cleanup(); }
	} cleanup_on_exit;

	if (!AegisubInitialize(nullptr, [&](std::string msg, std::string title) { std::cerr << title << ": " << msg << "\n"; }, options)) {
		return 1;
	}
	cli::InitWxLog();

	// Messages are logged asynchronously, so make sure that they're all out
	// before reporting how the run went
	auto fail = [](std::string const& message) {
		agi::log::log->Flush();
		std::cerr << "Error: " << message << std::endl;
		return 1;
	};

	try {
		agi::Context context;

		LOG_D("main") << "Loading subtitles...";
		auto in_path = ArgPath(in_file);
		if (!context.project->LoadSubtitles(in_path, "", false))
			return fail("Failed to load " + in_file);

		if (!video.empty()) {
			LOG_D("main") << "Loading video...";
			// Dummy video "filenames" aren't paths, so leave them alone
			if (!context.project->LoadVideo(video.starts_with("?dummy") ? agi::fs::path(video) : ArgPath(video)))
				return fail("Failed to load video " + video);
		}

		if (!timecodes.empty()) {
			LOG_D("main") << "Loading timecodes...";
			if (!context.project->LoadTimecodes(ArgPath(timecodes)))
				return fail("Failed to load timecodes " + timecodes);
		}

		if (!keyframes.empty()) {
			LOG_D("main") << "Loading keyframes...";
			if (!context.project->LoadKeyframes(ArgPath(keyframes)))
				return fail("Failed to load keyframes " + keyframes);
		}

		int line_count = context.ass->Events.size();
		if (active_index < -1 || active_index >= line_count)
			return fail(agi::format("Active line %d doesn't exist: the lines are numbered from 0 to %d", active_index, line_count - 1));

		// Everything is selected by default
		auto selected_indices = parse_range(selected_range, line_count);
		AssDialogue* active_line = nullptr;
		Selection selected_lines;

		int i = 0;
		for (auto& line : context.ass->Events) {
			if (selected_indices.empty() || selected_indices.count(i)) {
				selected_lines.insert(&line);
				// Default to the first selected line
				if (active_index == -1 && active_line == nullptr)
					active_line = &line;
			}
			if (i == active_index)
				active_line = &line;
			i++;
		}

		context.selectionController->SetSelectionAndActive(
			std::move(selected_lines), active_line);

		if (!dialog_json.empty())
			config::dialog_responses = parse_dialog_responses(dialog_json);

		if (!file_names.empty())
			config::file_responses = parse_file_responses(file_names);

		// cache cwd in case automation changes it
		auto cwd = std::filesystem::current_path();

		std::vector<std::unique_ptr<Automation4::Script>> scripts;
		for (auto& s : automation_scripts) {
			LOG_D("main") << "Loading " << s;
			scripts.emplace_back(find_script(s));
		}

		cmd::Command *cmd = nullptr;

		// Allow calling automation scripts by their display name
		for (auto const& script : scripts) {
			for (auto const& c: script->GetMacros()) {
				if (c->StrMenu(&context) == to_wx(macro)) {
					cmd = c;
				}
			}
		}

		// If we don't find one, try the command name instead
		if (!cmd) {
			try {
				cmd = cmd::get(macro);
			} catch (cmd::CommandNotFound const&) {
				return fail("Command not found: " + macro);
			}
		}

		// Built-in commands have to be marked as working without the GUI
		if (!(cmd->Type() & cmd::COMMAND_CLI))
			return fail(agi::format("%s can't be run in CLI mode", cmd->name()));

		if (!cmd->Validate(&context))
			return fail(agi::format("%s can't be run on this file and selection", cmd->name()));

		LOG_D("main") << "Calling " << cmd->name();
		(*cmd)(&context);

		// restore cwd for saving
		std::filesystem::current_path(cwd);
		auto out_path = ArgPath(out_file);
		auto& local_scripts = context.ass->Properties.automation_scripts;
		local_scripts = MoveLocalScripts(local_scripts, *context.path, in_path.parent_path(), out_path.parent_path());
		context.subsController->Save(out_path);

		if (config::hasInitializedWx) {
			wxUninitialize();
		}
		agi::log::log->Flush();
		return 0;
	}
	catch (agi::Exception const& e) {
		return fail(e.GetMessage());
	}
	catch (std::exception const& e) {
		return fail(e.what());
	}
}
}

#ifdef __WXMSW__
extern "C" int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, wxCmdLineArgType lpCmdLine, int nCmdShow) {
	wxDISABLE_DEBUG_SUPPORT();

	// WinMain's command line isn't Unicode, so get the real one
	int argc = 0;
	wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::vector<std::string> args;
	for (int i = 0; i < argc; ++i)
		args.push_back(agi::charset::ConvertW(wargv[i]));
	LocalFree(wargv);

	return AegisubMain(args, [&] { return wxEntry(hInstance, hPrevInstance, lpCmdLine, nCmdShow); });
}
#else
int main(int argc, char *argv[]) {
	wxDISABLE_DEBUG_SUPPORT();

	return AegisubMain(std::vector<std::string>(argv, argv + argc), [&] { return wxEntry(argc, argv); });
}
#endif


/// @brief wx's initialization function. Called from main() to initialize the GUI-specific stuff and then call Initialize()
/// @return bool
bool AegisubApp::OnInit() {
	// App name (yeah, this is a little weird to get rid of an odd warning)
#if defined(__WXMSW__) || defined(__WXMAC__)
	SetAppName("Aegisub");
#else
	SetAppName("aegisub");
#endif

	// The logger isn't created on demand on background threads, so force it to
	// be created now
	(void)wxLog::GetActiveTarget();

	// Pointless `this` capture required due to http://gcc.gnu.org/bugzilla/show_bug.cgi?id=51494
	agi::dispatch::Init([this](agi::dispatch::Thunk f) {
		auto evt = new ValueEvent<agi::dispatch::Thunk>(EVT_CALL_THUNK, -1, std::move(f));
		wxTheApp->QueueEvent(evt);
	});

	wxTheApp->Bind(EVT_CALL_THUNK, [this](ValueEvent<agi::dispatch::Thunk>& evt) {
		try {
			evt.Get()();
		}
		catch (...) {
			OnExceptionInMainLoop();
		}
	});

	if (!::AegisubInitialize(this, [](std::string msg, std::string title) { wxMessageBox(to_wx(msg), to_wx(title)); })) {
		return false;
	}

	try {
		StartupLog("Install PNG handler");
		wxImage::AddHandler(new wxPNGHandler);

		// Open main frame
		StartupLog("Create main window");
		NewProjectContext();

		// Version checker
		StartupLog("Possibly perform automatic updates check");
		if (OPT_GET("App/First Start")->GetBool()) {
			OPT_SET("App/First Start")->SetBool(false);
#ifdef WITH_UPDATE_CHECKER
			int result = wxMessageBox(_("Do you want Aegisub to check for updates whenever it starts? You can still do it manually via the Help menu."),_("Check for updates?"), wxYES_NO | wxCENTER);
			OPT_SET("App/Auto/Check For Updates")->SetBool(result == wxYES);
			try {
				config::opt->Flush();
			}
			catch (agi::fs::FileSystemError const& e) {
				wxMessageBox(to_wx(e.GetMessage()), _("Error saving config file"), wxOK | wxICON_ERROR | wxCENTER);
			}
#endif
		}

#ifdef WITH_UPDATE_CHECKER
		PerformVersionCheck(false);
#endif

		// Get parameter subs
		StartupLog("Parse command line");
		auto const& args = argv.GetArguments();
		if (args.size() > 1)
			OpenFiles(wxArrayStringsAdapter(args.size() - 1, &args[1]));
	}
	catch (agi::Exception const& e) {
		wxMessageBox(to_wx(e.GetMessage()), _("Fatal error while initializing"));
		return false;
	}
	catch (std::exception const& e) {
		wxMessageBox(to_wx(e.what()), _("Fatal error while initializing"));
		return false;
	}
#ifndef _DEBUG
	catch (...) {
		wxMessageBox(_("Unhandled exception"), _("Fatal error while initializing"));
		return false;
	}
#endif

	StartupLog("Clean old autosave files");
	CleanCache(config::path->Decode(OPT_GET("Path/Auto/Save")->GetString()), "*.AUTOSAVE.ass", 100, 1000);

	StartupLog("Initialization complete");
	return true;
}

int AegisubApp::OnExit() {
	for (auto frame : frames)
		delete frame;
	frames.clear();

	if (wxTheClipboard->Open()) {
		wxTheClipboard->Flush();
		wxTheClipboard->Close();
	}

	delete config::opt;
	delete config::mru;
	hotkey::clear();
	cmd::clear();

	delete config::global_scripts;

	AssExportFilterChain::Clear();

	agi::xdp_utils::Cleanup();

	// Keep this last!
	delete agi::log::log;
	crash_writer::Cleanup();

	return wxApp::OnExit();
}

agi::Context& AegisubApp::NewProjectContext() {
	auto frame = new FrameMain;
	frame->Bind(wxEVT_DESTROY, [=, this](wxWindowDestroyEvent& evt) {
		if (evt.GetWindow() != frame) {
			evt.Skip();
			return;
		}

		frames.erase(remove(begin(frames), end(frames), frame), end(frames));
		if (frames.empty()) {
			ExitMainLoop();
		}
	});
	frames.push_back(frame);
	return *frame->context;
}

void AegisubApp::CloseAll() {
	for (auto frame : frames) {
		if (!frame->Close())
			break;
	}
}

void AegisubApp::UnhandledException([[maybe_unused]] bool stackWalk) {
#if (!defined(_DEBUG) || defined(WITH_EXCEPTIONS)) && (wxUSE_ON_FATAL_EXCEPTION+0)
	bool any = false;
	agi::fs::path path;
	for (auto& frame : frames) {
		auto c = frame->context.get();
		if (!c || !c->ass || !c->subsController) continue;

		path = config::path->Decode("?state/recovered");
		agi::fs::CreateDirectory(path);

		auto filename = c->subsController->Filename().stem();
		filename.replace_extension(agi::format("%s.ass", agi::util::strftime("%Y-%m-%d-%H-%M-%S")));
		path /= filename;
		c->subsController->Save(path);

		any = true;
	}

	if (stackWalk)
		crash_writer::Write();

	if (any) {
		// Inform user of crash.
		wxMessageBox(agi::wxformat(exception_message, path), _("Program error"), wxOK | wxICON_ERROR | wxCENTER, nullptr);
	}
	else if (LastStartupState) {
		wxMessageBox(fmt_tl("Aegisub has crashed while starting up!\n\nThe last startup step attempted was: %s.", LastStartupState), _("Program error"), wxOK | wxICON_ERROR | wxCENTER);
	}
#endif
}

void AegisubApp::OnUnhandledException() {
	UnhandledException(false);
}

void AegisubApp::OnFatalException() {
	UnhandledException(true);
}

#define SHOW_EXCEPTION(str) \
	wxMessageBox(fmt_tl("An unexpected error has occurred. Please save your work and restart Aegisub.\n\nError Message: %s", str), \
				_("Exception in event handler"), wxOK | wxICON_ERROR | wxCENTER | wxSTAY_ON_TOP)
bool AegisubApp::OnExceptionInMainLoop() {
	try {
		throw;
	}
	catch (const agi::Exception &e) {
		SHOW_EXCEPTION(to_wx(e.GetMessage()));
	}
	catch (const std::exception &e) {
		SHOW_EXCEPTION(to_wx(e.what()));
	}
	catch (...) {
		SHOW_EXCEPTION("Unknown error");
	}
	return true;
}

#undef SHOW_EXCEPTION

int AegisubApp::OnRun() {
	std::string error;

	try {
		return MainLoop();
	}
	catch (const std::exception &e) { error = std::string("std::exception: ") + e.what(); }
	catch (const agi::Exception &e) { error = "agi::exception: " + e.GetMessage(); }
	catch (...) { error = "Program terminated in error."; }

	// Report errors
	if (!error.empty()) {
		crash_writer::Write(error);
		OnUnhandledException();
	}

	ExitMainLoop();
	return 1;
}

void AegisubApp::MacOpenFiles(wxArrayString const& filenames) {
	OpenFiles(filenames);
}

void AegisubApp::OpenFiles(wxArrayStringsAdapter filenames) {
	std::vector<agi::fs::path> files;
	for (size_t i = 0; i < filenames.GetCount(); ++i)
		files.push_back(from_wx(filenames[i]));
	if (!files.empty())
		frames[0]->context->project->LoadList(files);
}
