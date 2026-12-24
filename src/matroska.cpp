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

/// @file matroska.cpp
/// @brief Subtitle demuxer for Matroska files
///
/// Elements are read with libebml and libmatroska, but one at a time rather
/// than a cluster at a time, so that only the headers of audio and video blocks
/// are read.

#include "matroska.h"

#include <libaegisub/file_mapping.h>

#include <ebml/EbmlFloat.h>
#include <ebml/EbmlHead.h>
#include <ebml/EbmlStream.h>
#include <ebml/EbmlString.h>
#include <ebml/EbmlUInteger.h>
#include <ebml/EbmlUnicodeString.h>
#include <ebml/IOCallback.h>
#include <matroska/KaxBlock.h>
#include <matroska/KaxCluster.h>
#include <matroska/KaxClusterData.h>
#include <matroska/KaxSeekHead.h>
#include <matroska/KaxSegment.h>
#include <matroska/KaxSemantic.h>
#include <matroska/KaxTracks.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <unordered_map>

namespace agi::matroska {
using namespace libebml;
using namespace libmatroska;

namespace {
constexpr uint64_t track_type_video = 0x1;
constexpr uint64_t track_type_audio = 0x2;
constexpr uint64_t track_type_subtitle = 0x11;

/// Maximum size of each metadata element read
constexpr size_t max_metadata_size = 16 * 1024 * 1024;
/// Maximum size of a subtitle packet, both as stored and after decompression
constexpr size_t max_packet_size = 16 * 1024 * 1024;

/// Read-only libebml stream over part of a file. Errors are thrown straight
/// through libebml, which only ever catches exceptions to clean up and rethrow.
class ReaderCallback final : public IOCallback {
	agi::read_file_mapping& file;
	uint64_t position;
	uint64_t end;

public:
	ReaderCallback(agi::read_file_mapping& file, uint64_t position, uint64_t end)
	: file(file), position(position), end(std::min(end, file.size())) { }

	uint32 read(void *buffer, size_t size) override {
		if (position >= end)
			return 0;
		size = std::min<uint64_t>({size, end - position, std::numeric_limits<uint32>::max()});
		memcpy(buffer, file.read(position, size).data(), size);
		position += size;
		return static_cast<uint32>(size);
	}

	void setFilePointer(int64 offset, seek_mode mode) override {
		int64_t base = 0;
		if (mode == seek_current)
			base = static_cast<int64_t>(position);
		else if (mode == seek_end)
			base = static_cast<int64_t>(std::min<uint64_t>(end, INT64_MAX));
		if ((offset > 0 && base > INT64_MAX - offset) || base + offset < 0)
			throw InvalidDataError("Invalid seek in Matroska input");
		position = static_cast<uint64_t>(base + offset);
	}

	size_t write(void const *, size_t) override {
		throw Error("Matroska input is read-only");
	}

	uint64 getFilePointer() override { return position; }
	void close() override { }
};

template<class T>
T *child(EbmlMaster& master) {
	return static_cast<T *>(master.FindFirstElt(EBML_INFO(T), false));
}

template<class T>
uint64_t uint_value(EbmlMaster& master, uint64_t fallback = 0) {
	if (auto value = child<T>(master))
		return static_cast<uint64_t>(*value);
	return fallback;
}

template<class T>
std::string string_value(EbmlMaster& master, std::string fallback = "") {
	if (auto value = child<T>(master))
		return value->GetValue();
	return fallback;
}

template<class T>
std::string unicode_value(EbmlMaster& master) {
	if (auto value = child<T>(master))
		return value->GetValue().GetUTF8();
	return "";
}

int64_t checked_add_signed(int64_t lhs, int64_t rhs, char const *message) {
	if ((rhs > 0 && lhs > INT64_MAX - rhs) || (rhs < 0 && lhs < INT64_MIN - rhs))
		throw InvalidDataError(message);
	return lhs + rhs;
}

uint64_t checked_scale(uint64_t value, double scale, char const *message) {
	if (scale == 1.0)
		return value;
	double scaled = static_cast<double>(value) * scale;
	if (!(scaled >= 0) || scaled >= 18446744073709551616.0)
		throw InvalidDataError(message);
	return static_cast<uint64_t>(scaled);
}

uint64_t checked_multiply(uint64_t lhs, uint64_t rhs, char const *message) {
	if (lhs && rhs > UINT64_MAX / lhs)
		throw InvalidDataError(message);
	return lhs * rhs;
}

/// Get a block's timestamp in nanoseconds, which is
/// (cluster timestamp + block timestamp * TrackTimestampScale) * TimestampScale
/// as per RFC 9559 section 11.2. The result may be slightly negative.
int64_t block_timestamp(uint64_t cluster_time, int16_t relative, uint64_t timestamp_scale, double track_scale) {
	constexpr char const *out_of_range = "Matroska timestamp is out of range";
	if (track_scale != 1.0) {
		double nanoseconds = (static_cast<double>(cluster_time) + relative * track_scale) * static_cast<double>(timestamp_scale);
		if (!(nanoseconds > -9.2e18 && nanoseconds < 9.2e18))
			throw InvalidDataError(out_of_range);
		return static_cast<int64_t>(nanoseconds);
	}

	if (cluster_time > static_cast<uint64_t>(INT64_MAX))
		throw InvalidDataError(out_of_range);
	int64_t ticks = checked_add_signed(static_cast<int64_t>(cluster_time), relative, out_of_range);
	uint64_t magnitude = checked_multiply(ticks < 0 ? static_cast<uint64_t>(-ticks) : static_cast<uint64_t>(ticks), timestamp_scale, out_of_range);
	if (magnitude > static_cast<uint64_t>(INT64_MAX))
		throw InvalidDataError(out_of_range);
	return ticks < 0 ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
}

SubtitleCodec codec_from_id(std::string const& id) {
	if (id == "S_TEXT/ASS")
		return SubtitleCodec::ass;
	if (id == "S_TEXT/SSA")
		return SubtitleCodec::ssa;
	if (id == "S_TEXT/UTF8")
		return SubtitleCodec::srt;
	return SubtitleCodec::unsupported;
}

enum class Compression { none, zlib, header_strip, unsupported };

/// Get the compression applied to a track's frames. zlib_codec_private is set
/// if the track's CodecPrivate is zlib-compressed.
Compression parse_encodings(KaxContentEncodings& encodings, std::vector<uint8_t>& stripped_header, bool& zlib_codec_private) {
	KaxContentEncoding *encoding = nullptr;
	for (auto element : encodings.GetElementList()) {
		if (auto current = dynamic_cast<KaxContentEncoding *>(element)) {
			// Chained encodings aren't used by anything that writes subtitles
			if (encoding) return Compression::unsupported;
			encoding = current;
		}
	}
	if (!encoding)
		return Compression::none;
	// Type 1 is encryption
	if (uint_value<KaxContentEncodingType>(*encoding) != 0)
		return Compression::unsupported;

	auto compression = child<KaxContentCompression>(*encoding);
	if (!compression)
		return Compression::none;

	// Bit 1 is the frame contents and bit 2 is CodecPrivate
	auto scope = uint_value<KaxContentEncodingScope>(*encoding, 1);
	auto algorithm = uint_value<KaxContentCompAlgo>(*compression);
	if (scope & 2) {
		if (algorithm != 0)
			return Compression::unsupported;
		zlib_codec_private = true;
	}
	if (!(scope & 1))
		return Compression::none;

	switch (algorithm) {
		case 0:
			return Compression::zlib;
		case 3:
			if (auto settings = child<KaxContentCompSettings>(*compression))
				stripped_header.assign(settings->GetBuffer(), settings->GetBuffer() + settings->GetSize());
			return Compression::header_strip;
		default:
			return Compression::unsupported;
	}
}

std::vector<uint8_t> inflate_packet(std::vector<uint8_t> const& input, size_t limit) {
	if (input.size() > std::numeric_limits<uInt>::max())
		throw Error("Compressed Matroska subtitle packet is too large");

	z_stream stream{};
	if (inflateInit(&stream) != Z_OK)
		throw InvalidDataError("Failed to initialize zlib");
	struct InflateEnd {
		z_stream *stream;
		~InflateEnd() { inflateEnd(stream); }
	} inflate_end{&stream};

	stream.next_in = const_cast<Bytef *>(input.data());
	stream.avail_in = static_cast<uInt>(input.size());

	std::vector<uint8_t> output;
	uint8_t buffer[4096];
	int result;
	do {
		stream.next_out = buffer;
		stream.avail_out = sizeof buffer;
		result = inflate(&stream, Z_NO_FLUSH);
		if (result != Z_OK && result != Z_STREAM_END)
			throw InvalidDataError("Invalid zlib-compressed Matroska subtitle packet");
		size_t produced = sizeof buffer - stream.avail_out;
		if (produced > limit - output.size())
			throw Error("Decompressed Matroska subtitle packet exceeds size limit");
		output.insert(output.end(), buffer, buffer + produced);
	} while (result != Z_STREAM_END);
	return output;
}

/// Demuxing state for every track in the file, not just subtitle tracks
struct TrackState {
	uint64_t type = 0;
	uint64_t default_duration = 0;
	/// Deprecated multiplier for block-relative timestamps and block durations
	double timestamp_scale = 1.0;
	Compression compression = Compression::none;
	std::vector<uint8_t> stripped_header;
};

struct Block {
	/// Index of the block's track among all tracks
	size_t track = 0;
	uint64_t cluster_time = 0;
	/// Timestamp relative to the cluster's
	int16_t relative_time = 0;
	std::optional<uint64_t> duration;
	/// Only set if the block's data was requested
	std::vector<uint8_t> data;
};

/// Position while reading through the segment
struct Cursor {
	/// Position of the next element to read
	uint64_t position = 0;
	/// Position of the last cluster entered
	uint64_t cluster = 0;
	/// End of the current cluster, or 0 if not in one
	uint64_t cluster_end = 0;
	uint64_t cluster_time = 0;
};

uint64_t data_start(EbmlElement const& element) {
	return element.GetElementPosition() + element.HeadSize();
}
} // namespace

class Demuxer::Impl {
	agi::read_file_mapping file;
	CancelCheck cancelled;

	uint64_t timestamp_scale = 1000000;
	std::optional<Timestamp> duration;
	std::optional<Timestamp> start_time;
	bool start_time_computed = false;

	/// Data of the segment, clamped to the end of the input
	uint64_t segment_start = 0;
	uint64_t segment_end = 0;
	uint64_t first_cluster = UINT64_MAX;
	/// Top-level elements already parsed, by position
	std::set<uint64_t> parsed_elements;
	/// Positions of the metadata elements listed by SeekHeads
	std::vector<uint64_t> seek_targets;
	bool seen_info = false;
	bool seen_tracks = false;
	std::vector<TrackState> all_tracks;
	std::unordered_map<uint64_t, size_t> track_by_number;
	std::vector<SubtitleTrack> tracks;

	/// Index into all_tracks of the selected track
	std::optional<size_t> selected;
	Cursor packet_cursor;

	/// Parent of every block, as libmatroska needs one to read a block's header.
	/// It starts at zero with a scale of one so that the timestamps libmatroska
	/// calculates are the ones stored in the blocks.
	KaxCluster block_parent;

	void CheckCancelled() const {
		if (cancelled && cancelled())
			throw agi::UserCancelException("Matroska read cancelled");
	}

	// Reading elements

	/// Read the header of the element at position, or return null if there
	/// isn't a valid one. upper is positive if it belongs to a parent of context.
	std::unique_ptr<EbmlElement> ReadHeader(EbmlSemanticContext const& context, uint64_t position, int& upper) {
		// If there isn't a valid element here then libebml searches for one a
		// byte at a time, so don't let it read past the longest possible header
		ReaderCallback io(file, position, position + 12);
		upper = 0;
		std::unique_ptr<EbmlElement> element(EbmlElement::FindNextElement(io, context, upper, UINT64_MAX, true));
		if (element && element->GetElementPosition() != position)
			element.reset();
		return element;
	}

	ReaderCallback Contents(EbmlElement const& element) {
		return {file, data_start(element), element.GetEndPosition()};
	}

	/// Read the value of an element which isn't a master, returning its size
	uint64_t ReadValue(EbmlElement& element, size_t limit) {
		if (element.GetSize() > limit)
			throw Error("Matroska element exceeds size limit");
		auto io = Contents(element);
		try {
			return element.ReadData(io);
		}
		// Our own errors are agi::Exceptions, so this is only from libebml
		catch (std::exception const& e) {
			throw InvalidDataError(e.what());
		}
	}

	/// Read everything in a master element
	void ReadMaster(EbmlMaster& element) {
		if (element.GetSize() > max_metadata_size)
			throw Error("Matroska metadata exceeds size limit");
		auto io = Contents(element);
		EbmlStream stream(io);
		int upper = 0;
		EbmlElement *found = nullptr;
		element.Read(stream, EBML_CONTEXT(&element), upper, found, true);
		// An element which doesn't belong in the master ends it early. Otherwise
		// found may still be set, but to something which the master now owns.
		if (upper > 0)
			delete found;
	}

	/// Call fn with each child of an element, without having read their data
	template<class Fn>
	void ForEachChild(EbmlElement& parent, Fn&& fn) {
		uint64_t end = parent.GetEndPosition();
		for (uint64_t position = data_start(parent); position < end;) {
			CheckCancelled();
			int upper;
			auto child = ReadHeader(EBML_CONTEXT(&parent), position, upper);
			if (!child || upper > 0 || !child->IsFiniteSize() || child->GetEndPosition() > end)
				throw InvalidDataError("Invalid Matroska element");
			position = child->GetEndPosition();
			fn(*child);
		}
	}

	/// Find the next cluster at or after position by searching for its ID,
	/// returning the end of the segment if there isn't one
	uint64_t FindCluster(uint64_t position) {
		constexpr std::array<char, 4> id = {'\x1F', '\x43', '\xB6', '\x75'};
		while (segment_end - position >= id.size() && position < segment_end) {
			CheckCancelled();
			auto data = file.read(position, std::min<uint64_t>(64 * 1024, segment_end - position));
			auto found = std::search(data.begin(), data.end(), id.begin(), id.end());
			if (found != data.end())
				return position + (found - data.begin());
			// The ID may be split between this read and the next one
			position += data.size() - (id.size() - 1);
		}
		return segment_end;
	}

	/// Read the header of the next element in the segment or the current
	/// cluster, entering any clusters found. Returns null at the end of the
	/// segment. Damaged data is skipped up to the next cluster before throwing
	/// an InvalidDataError, so callers can continue from there.
	std::unique_ptr<EbmlElement> NextElement(Cursor& cursor) {
		while (cursor.position < segment_end) {
			CheckCancelled();
			bool in_cluster = cursor.position < cursor.cluster_end;
			int upper;
			auto element = ReadHeader(in_cluster ? EBML_CLASS_CONTEXT(KaxCluster) : EBML_CLASS_CONTEXT(KaxSegment), cursor.position, upper);
			// Clusters written by live muxers have unknown sizes, and end where
			// the next element of the segment starts
			if (element && in_cluster && upper > 0) {
				cursor.cluster_end = 0;
				continue;
			}

			if (element && upper <= 0) {
				if (dynamic_cast<KaxCluster *>(element.get())) {
					// The last cluster of a partially downloaded file is usually
					// cut off, but the complete blocks in it can still be read
					cursor.cluster = cursor.position;
					cursor.cluster_end = element->IsFiniteSize() ? std::min(element->GetEndPosition(), segment_end) : segment_end;
					cursor.cluster_time = 0;
					cursor.position = data_start(*element);
					return element;
				}

				// Damaged data can look like an unknown element
				bool unexpected = element->IsDummy() && !in_cluster && cursor.position > first_cluster;
				if (!unexpected && element->IsFiniteSize() && element->GetEndPosition() <= (in_cluster ? cursor.cluster_end : segment_end)) {
					cursor.position = element->GetEndPosition();
					return element;
				}
			}

			// Opening the file fails if there's damage before the first cluster,
			// so don't search the rest of it, as that can block the UI
			cursor.cluster_end = 0;
			cursor.position = first_cluster == UINT64_MAX ? segment_end : FindCluster(cursor.position + 1);
			throw InvalidDataError("Skipped damaged data in Matroska file");
		}
		return nullptr;
	}

	// Metadata

	void ParseInfo(KaxInfo& info) {
		auto scale = uint_value<KaxTimecodeScale>(info, 1000000);
		if (!scale)
			throw InvalidDataError("Invalid Matroska timestamp scale");
		timestamp_scale = scale;
		if (auto value = child<KaxDuration>(info)) {
			double nanoseconds = static_cast<double>(*value) * timestamp_scale;
			if (nanoseconds > 0 && nanoseconds < static_cast<double>(INT64_MAX))
				duration = Timestamp{static_cast<int64_t>(nanoseconds)};
		}
	}

	void ParseTrack(KaxTrackEntry& entry) {
		TrackState state;
		state.type = uint_value<KaxTrackType>(entry);
		state.default_duration = uint_value<KaxTrackDefaultDuration>(entry);
		if (auto scale = child<KaxTrackTimecodeScale>(entry)) {
			double value = static_cast<double>(*scale);
			if (value > 0 && std::isfinite(value))
				state.timestamp_scale = value;
		}
		bool zlib_codec_private = false;
		if (auto encodings = child<KaxContentEncodings>(entry))
			state.compression = parse_encodings(*encodings, state.stripped_header, zlib_codec_private);

		// Tracks may be repeated so that a reader joining a live stream can see
		// them, so skip any which were already seen
		if (!track_by_number.emplace(uint_value<KaxTrackNumber>(entry), all_tracks.size()).second)
			return;

		if (state.type == track_type_subtitle) {
			SubtitleTrack track;
			track.id = all_tracks.size();
			track.codec_id = string_value<KaxCodecID>(entry);
			track.codec = state.compression == Compression::unsupported ? SubtitleCodec::unsupported : codec_from_id(track.codec_id);
			track.name = unicode_value<KaxTrackName>(entry);
			track.language = string_value<KaxTrackLanguage>(entry, "eng");
			if (auto codec_private = child<KaxCodecPrivate>(entry))
				track.codec_private.assign(codec_private->GetBuffer(), codec_private->GetBuffer() + codec_private->GetSize());
			if (zlib_codec_private && !track.codec_private.empty()) {
				try {
					track.codec_private = inflate_packet(track.codec_private, max_metadata_size);
				}
				catch (Error const&) {
					track.codec = SubtitleCodec::unsupported;
				}
			}
			tracks.push_back(std::move(track));
		}
		all_tracks.push_back(std::move(state));
	}

	void ParseSeekHead(KaxSeekHead& seek_head) {
		ReadMaster(seek_head);
		for (auto child : seek_head.GetElementList()) {
			auto seek = dynamic_cast<KaxSeek *>(child);
			if (!seek || !(seek->IsEbmlId(EBML_ID(KaxInfo)) || seek->IsEbmlId(EBML_ID(KaxTracks)) ||
				seek->IsEbmlId(EBML_ID(KaxSeekHead))))
				continue;
			auto offset = static_cast<uint64_t>(seek->Location());
			if (offset < segment_end - segment_start)
				seek_targets.push_back(segment_start + offset);
		}
	}

	void ParseMetadata(EbmlElement& element) {
		if (!parsed_elements.insert(element.GetElementPosition()).second)
			return;

		if (auto info = dynamic_cast<KaxInfo *>(&element)) {
			ReadMaster(*info);
			ParseInfo(*info);
			seen_info = true;
		}
		else if (auto track_list = dynamic_cast<KaxTracks *>(&element)) {
			ReadMaster(*track_list);
			for (auto child : track_list->GetElementList()) {
				if (auto entry = dynamic_cast<KaxTrackEntry *>(child))
					ParseTrack(*entry);
			}
			seen_tracks = true;
		}
		else if (auto seek_head = dynamic_cast<KaxSeekHead *>(&element))
			ParseSeekHead(*seek_head);
	}

	void ParseSegment() {
		ReaderCallback io(file, 0, UINT64_MAX);
		EbmlStream stream(io);

		// FindNextID returns whatever element comes next, as an EbmlDummy if
		// it isn't the requested one
		std::unique_ptr<EbmlElement> head(stream.FindNextID(EBML_INFO(EbmlHead), UINT64_MAX));
		if (!dynamic_cast<EbmlHead *>(head.get()) || !head->IsFiniteSize())
			throw InvalidDataError("EBML header not found");
		head->SkipData(stream, EBML_CONTEXT(head.get()));

		std::unique_ptr<EbmlElement> segment;
		for (;;) {
			segment.reset(stream.FindNextID(EBML_INFO(KaxSegment), UINT64_MAX));
			if (!segment)
				throw InvalidDataError("Matroska segment not found");
			if (dynamic_cast<KaxSegment *>(segment.get()))
				break;
			// Skip anything else at the top level, such as Void
			segment->SkipData(stream, EBML_CONTEXT(segment.get()));
		}

		segment_start = data_start(*segment);
		segment_end = file.size();
		if (segment->IsFiniteSize())
			segment_end = std::min(segment_end, segment->GetEndPosition());

		// Metadata is normally before the first cluster
		Cursor cursor{segment_start};
		while (auto element = NextElement(cursor)) {
			if (dynamic_cast<KaxCluster *>(element.get())) {
				first_cluster = element->GetElementPosition();
				break;
			}
			ParseMetadata(*element);
		}

		// Anything after the clusters should be listed in a SeekHead. Nested
		// SeekHeads append to seek_targets as it is iterated.
		for (size_t i = 0; i < seek_targets.size(); ++i) {
			CheckCancelled();
			int upper;
			auto element = ReadHeader(EBML_CLASS_CONTEXT(KaxSegment), seek_targets[i], upper);
			if (!element || upper > 0 || !element->IsFiniteSize() || element->GetEndPosition() > segment_end)
				continue;
			try {
				ParseMetadata(*element);
			}
			catch (InvalidDataError const&) { }
		}

		// Otherwise the only way to find them is to walk the entire file
		cursor = {first_cluster};
		while (!seen_info || !seen_tracks) {
			try {
				auto element = NextElement(cursor);
				if (!element)
					break;
				if (!dynamic_cast<KaxCluster *>(element.get()))
					ParseMetadata(*element);
				else if (element->IsFiniteSize())
					cursor.position = cursor.cluster_end;
			}
			catch (InvalidDataError const&) { }
		}
	}

	// Blocks

	/// Read a block's header, and also its data if it's from data_track.
	/// Returns nullopt if the block isn't from a known track.
	std::optional<Block> ReadBlock(KaxInternalBlock& element, Cursor const& cursor, std::optional<size_t> data_track) {
		element.SetParent(block_parent);
		auto io = Contents(element);
		element.ReadInternalHead(io);
		auto track = track_by_number.find(element.TrackNum());
		if (track == track_by_number.end())
			return std::nullopt;

		Block block;
		block.track = track->second;
		block.cluster_time = cursor.cluster_time;
		block.relative_time = static_cast<int16_t>(element.GlobalTimecode());
		if (block.track == data_track) {
			// The header ends with the flags. Lacing (storing several frames in
			// a block) shouldn't be used for subtitles as per RFC 9559 section
			// 10.3.5, and libmatroska can hang when reading invalid lacing.
			uint8_t flags = 0;
			io.setFilePointer(-1, seek_current);
			io.read(&flags, 1);
			if (flags & 6)
				throw InvalidDataError("Matroska subtitle block uses lacing");
			if (!ReadValue(element, max_packet_size))
				throw InvalidDataError("Invalid Matroska block");
			auto& frame = element.GetBuffer(0);
			block.data.assign(frame.Buffer(), frame.Buffer() + frame.Size());
		}
		return block;
	}

	/// Read the next block of any known track, only reading its data if it's
	/// from data_track. Returns nullopt at the end of the segment. If this throws
	/// an InvalidDataError then the next call continues after the damaged data.
	std::optional<Block> NextBlock(Cursor& cursor, std::optional<size_t> data_track = {}) {
		while (auto element = NextElement(cursor)) {
			std::optional<Block> block;
			if (auto cluster_time = dynamic_cast<KaxClusterTimecode *>(element.get())) {
				ReadValue(*cluster_time, max_metadata_size);
				cursor.cluster_time = static_cast<uint64_t>(*cluster_time);
			}
			else if (auto simple_block = dynamic_cast<KaxSimpleBlock *>(element.get()))
				block = ReadBlock(*simple_block, cursor, data_track);
			else if (dynamic_cast<KaxBlockGroup *>(element.get())) {
				std::optional<uint64_t> block_duration;
				ForEachChild(*element, [&](EbmlElement& child) {
					if (auto group_block = dynamic_cast<KaxBlock *>(&child))
						block = ReadBlock(*group_block, cursor, data_track);
					else if (auto value = dynamic_cast<KaxBlockDuration *>(&child)) {
						ReadValue(*value, max_metadata_size);
						block_duration = static_cast<uint64_t>(*value);
					}
				});
				if (block)
					block->duration = block_duration;
			}
			if (block)
				return block;
		}
		return std::nullopt;
	}

	int64_t BlockStart(Block const& block) const {
		return block_timestamp(block.cluster_time, block.relative_time, timestamp_scale, all_tracks[block.track].timestamp_scale);
	}

	/// Find the earliest audio or video timestamp, which is what FFmpeg (and
	/// so LAV) reports as the start time and what mpv uses for Matroska in
	/// practice. Like FFmpeg, subtitle tracks don't count. CodecDelay is
	/// ignored, as FFmpeg only applies it to packets and not to the start time.
	void ComputeStartTime() {
		auto is_audio_or_video = [](TrackState const& track) {
			return track.type == track_type_video || track.type == track_type_audio;
		};
		if (std::none_of(all_tracks.begin(), all_tracks.end(), is_audio_or_video))
			return;

		// Blocks aren't necessarily in order, so check all of the first cluster
		// which has any audio or video
		Cursor cursor{first_cluster};
		uint64_t cluster = 0;
		for (;;) {
			try {
				auto block = NextBlock(cursor);
				if (!block || (start_time && cursor.cluster != cluster))
					return;
				if (!is_audio_or_video(all_tracks[block->track]))
					continue;
				int64_t start = BlockStart(*block);
				if (!start_time || start < start_time->nanoseconds)
					start_time = Timestamp{start};
				cluster = cursor.cluster;
			}
			catch (InvalidDataError const&) { }
		}
	}

	std::vector<uint8_t> Decode(TrackState const& track, std::vector<uint8_t> data) const {
		switch (track.compression) {
			case Compression::none:
				return data;
			case Compression::header_strip:
				if (track.stripped_header.size() > max_packet_size || data.size() > max_packet_size - track.stripped_header.size())
					throw Error("Decompressed Matroska subtitle packet exceeds size limit");
				data.insert(data.begin(), track.stripped_header.begin(), track.stripped_header.end());
				return data;
			case Compression::zlib:
				return inflate_packet(data, max_packet_size);
			case Compression::unsupported:
				break;
		}
		throw Error("Unsupported Matroska content encoding");
	}

public:
	Impl(agi::fs::path const& filename, CancelCheck cancel)
	: file(filename)
	, cancelled(std::move(cancel))
	{
		block_parent.InitTimecode(0, 1);
		try {
			ParseSegment();
		}
		catch (std::exception const& e) {
			// Our own errors are agi::Exceptions, so this is libebml rejecting
			// the file or a failure to map it
			throw InvalidDataError(e.what());
		}
	}

	std::vector<SubtitleTrack> const& Tracks() const { return tracks; }
	std::optional<Timestamp> Duration() const { return duration; }

	std::optional<Timestamp> StartTime() {
		if (!start_time_computed) {
			ComputeStartTime();
			start_time_computed = true;
		}
		return start_time;
	}

	void Select(size_t id) {
		selected = id;
		packet_cursor = {first_cluster};
	}

	std::optional<SubtitlePacket> NextPacket() {
		std::optional<Block> block;
		do {
			block = NextBlock(packet_cursor, selected);
			if (!block)
				return std::nullopt;
		} while (block->track != *selected);

		constexpr char const *out_of_range = "Matroska timestamp is out of range";
		auto const& track = all_tracks[*selected];
		int64_t start = BlockStart(*block);
		uint64_t block_duration = track.default_duration;
		if (block->duration)
			block_duration = checked_scale(checked_multiply(*block->duration, timestamp_scale, out_of_range), track.timestamp_scale, out_of_range);
		if (block_duration > static_cast<uint64_t>(INT64_MAX))
			throw InvalidDataError(out_of_range);
		std::optional<Timestamp> end;
		if (block->duration || block_duration)
			end = Timestamp{checked_add_signed(start, static_cast<int64_t>(block_duration), out_of_range)};

		return SubtitlePacket{Timestamp{start}, end, Decode(track, std::move(block->data))};
	}
};

Demuxer::Demuxer(agi::fs::path const& filename, CancelCheck cancelled)
: impl(std::make_unique<Impl>(filename, std::move(cancelled)))
{
}

Demuxer::~Demuxer() = default;

std::vector<SubtitleTrack> const& Demuxer::SubtitleTracks() const {
	return impl->Tracks();
}

std::optional<Timestamp> Demuxer::Duration() const {
	return impl->Duration();
}

std::optional<Timestamp> Demuxer::StartTime() {
	return impl->StartTime();
}

void Demuxer::SelectTrack(size_t track) {
	impl->Select(track);
}

std::optional<SubtitlePacket> Demuxer::ReadPacket() {
	return impl->NextPacket();
}

} // namespace agi::matroska
