// Copyright (c) 2020, Myaamori <myaamori1993@gmail.com>
// Copyright (c) 2023, arch1t3cht <arch1t3cht@gmail.com>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

/// @file cli.h
/// @brief Parser and helper functions for Aegisub's CLI interface

#pragma once

#include <libaegisub/fs.h>
#include <libaegisub/log.h>

#include <list>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <functional>

/// Parse a list of line numbers and ranges of them, such as "0,2-5"
/// @param count The number of lines there are, numbered from 0
/// @throws agi::InvalidInputException if anything in the list isn't an existing line
std::set<int> parse_range(const std::string& s, int count);

std::list<std::pair<int, std::string>> parse_dialog_responses(const std::vector<std::string>& s);

std::list<std::vector<agi::fs::path>> parse_file_responses(const std::vector<std::string>& s);

namespace cli {
	/// Install an agi::dispatch main-thread executor which queues up thunks
	/// to be run by RunWithMainLoop. Must be called from the main thread
	/// before anything uses agi::dispatch.
	void InitDispatch();

	/// Run work on a background thread while executing queued main-thread
	/// thunks on the calling thread until the work completes, mirroring how
	/// the GUI runs automation scripts on a worker thread while the main
	/// thread pumps events. Without this, anything which does
	/// agi::dispatch::Main().Sync() from the work function (e.g. text
	/// extents) would deadlock in CLI mode.
	///
	/// Exceptions thrown by the work function are rethrown on this thread.
	void RunWithMainLoop(std::function<void()> work);

	/// Send wxWidgets' log messages to Aegisub's log, so that they're shown
	/// the same way and filtered by --loglevel like everything else
	void InitWxLog();

	/// Log emitter which writes messages up to a given severity to stderr,
	/// since CLI mode doesn't write log files
	class LogEmitter final : public agi::log::Emitter {
		int max_severity;

	public:
		/// @param max_severity The least severe agi::log::Severity to show
		explicit LogEmitter(int max_severity) : max_severity(max_severity) { }
		void log(agi::log::SinkMessage const& sm) override;
	};
}
