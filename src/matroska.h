// Copyright (c) 2026, Aegisub contributors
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

/// @file matroska.h
/// @brief Subtitle demuxer for Matroska files

#pragma once

#include <libaegisub/exception.h>
#include <libaegisub/fs.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace agi::matroska {

DEFINE_EXCEPTION(Error, agi::Exception);
DEFINE_EXCEPTION(InvalidDataError, Error);

struct Timestamp {
	int64_t nanoseconds = 0;
};

enum class SubtitleCodec { ass, ssa, srt, unsupported };

struct SubtitleTrack {
	/// Index of the track among all tracks in the file, including non-subtitle tracks
	size_t id = 0;
	/// unsupported if either the codec or the track's content encoding is unsupported
	SubtitleCodec codec = SubtitleCodec::unsupported;
	std::string codec_id;
	std::string name;
	std::string language;
	std::vector<uint8_t> codec_private;
};

struct SubtitlePacket {
	/// Timestamps as stored in the file, without subtracting StartTime()
	Timestamp start;
	std::optional<Timestamp> end;
	std::vector<uint8_t> data;
};

/// Polled while reading; returning true aborts with agi::UserCancelException
using CancelCheck = std::function<bool()>;

class Demuxer final {
	class Impl;
	std::unique_ptr<Impl> impl;

public:
	explicit Demuxer(agi::fs::path const& filename, CancelCheck cancelled = {});
	~Demuxer();

	std::vector<SubtitleTrack> const& SubtitleTracks() const;
	/// Duration from the file's header, or nullopt if it doesn't have one
	std::optional<Timestamp> Duration() const;
	/// Earliest audio or video timestamp, which players treat as the start of
	/// the file, or nullopt if the file has no audio or video. The first call
	/// reads up to the first cluster with audio or video and can be cancelled.
	std::optional<Timestamp> StartTime();

	/// Select one of SubtitleTracks() by its id, to be read from its beginning.
	/// This must be called before ReadPacket().
	void SelectTrack(size_t track);
	/// Return the next decoded packet of the selected track, or nullopt at the
	/// end of the file. Damaged data is skipped after throwing an
	/// InvalidDataError, so that callers know that packets may be missing and
	/// can call this again to continue.
	std::optional<SubtitlePacket> ReadPacket();
};

} // namespace agi::matroska
