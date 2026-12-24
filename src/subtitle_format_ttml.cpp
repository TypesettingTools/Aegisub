// Copyright (c) 2026, Aegisub contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
// SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "subtitle_format_ttml.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "lyrics_import.h"
#include "options.h"

#include <libaegisub/ass/time.h>
#include <libaegisub/io.h>

#include <wx/wfstream.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

TTMLSubtitleFormat::TTMLSubtitleFormat()
: SubtitleFormat("TTML Timed Text")
{
}

std::vector<std::string> TTMLSubtitleFormat::GetReadWildcards() const {
	return {"ttml", "dfxp", "xml"};
}

bool TTMLSubtitleFormat::CanReadFile(agi::fs::path const& filename, const char *) const {
	if (agi::fs::HasExtension(filename, "ttml") || agi::fs::HasExtension(filename, "dfxp"))
		return true;
	if (!agi::fs::HasExtension(filename, "xml"))
		return false;

	try {
		auto stream = agi::io::Open(filename);
		std::string buf(4096, '\0');
		stream->read(buf.data(), static_cast<std::streamsize>(buf.size()));
		buf.resize(static_cast<size_t>(stream->gcount()));
		return lyrics::LooksLikeTTML(buf);
	}
	catch (...) {
		return false;
	}
}

void TTMLSubtitleFormat::ReadFile(AssFile *target, agi::fs::path const& filename, agi::vfr::Framerate const&, const char *) const {
	try {
		wxFileInputStream input(filename.wstring());
		if (!input.IsOk())
			throw SubtitleFormatParseError("Failed opening TTML XML file.");
		auto rows = lyrics::ParseTTML(input);
		target->LoadDefault(false, OPT_GET("Subtitle Format/TTML/Default Style Catalog")->GetString());
		for (auto& row : rows) {
			auto diag = std::make_unique<AssDialogue>();
			diag->Start = agi::Time(static_cast<int>(row.start_ms));
			diag->End = agi::Time(static_cast<int>(row.end_ms));
			diag->Text = std::move(row.text);
			diag->Actor = std::move(row.actor);
			target->Events.push_back(*diag.release());
		}
	}
	catch (std::invalid_argument const& error) {
		throw SubtitleFormatParseError(error.what());
	}
}
