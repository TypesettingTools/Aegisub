#include <gtest/gtest.h>

#include "matroska.h"
#include "util.h"

#include <string>

using namespace agi::matroska;

namespace {
/// Describe the tracks and packets in one of the files written by generate.py.
/// Times are in milliseconds.
std::string read(char const *name) {
	std::string out;
	auto time = [](Timestamp time) { return std::to_string(time.nanoseconds / 1000000); };

	Demuxer demuxer(util::test_data_dir() / "matroska" / name);
	if (auto start = demuxer.StartTime())
		out += "start " + time(*start) + "\n";
	for (auto const& track : demuxer.SubtitleTracks()) {
		out += "track " + std::to_string(track.id) + " " + track.codec_id;
		if (!track.codec_private.empty())
			out += " " + std::string(track.codec_private.begin(), track.codec_private.end());
		out += "\n";

		demuxer.SelectTrack(track.id);
		for (;;) {
			try {
				auto packet = demuxer.ReadPacket();
				if (!packet) break;
				out += time(packet->start) + "-" + (packet->end ? time(*packet->end) : "") + " "
					+ std::string(packet->data.begin(), packet->data.end()) + "\n";
			}
			catch (InvalidDataError const&) {
				out += "damaged\n";
			}
		}
	}
	return out;
}
}

// libebml still points to the nested track after the parent has taken it, which
// led to a double free
TEST(Matroska, nested_track) {
	EXPECT_EQ("track 1 S_TEXT/UTF8\n0- one\n", read("nested-track.mkv"));
}

// libmatroska 1.7.1 never finishes reading a block with 256 laced frames
TEST(Matroska, laced_block_is_skipped) {
	EXPECT_EQ("track 0 S_TEXT/UTF8\ndamaged\n1- one\n", read("laced.mkv"));
}

TEST(Matroska, reading_continues_after_damage) {
	EXPECT_EQ("track 0 S_TEXT/UTF8\n0- one\n10- two\ndamaged\n20- three\n", read("live-damaged.mkv"));
}

TEST(Matroska, truncated_cluster) {
	EXPECT_EQ("track 0 S_TEXT/UTF8\n0- one\n10- two\ndamaged\n", read("truncated.mkv"));
}

// libebml can lose the contents of a CRC-prefixed element which follows a Void
TEST(Matroska, void_before_crc) {
	EXPECT_EQ("track 0 S_TEXT/UTF8\n0- one\n2- two\n", read("void-crc.mkv"));
}

TEST(Matroska, info_after_clusters) {
	EXPECT_EQ("track 0 S_TEXT/UTF8\n0- one\n2- two\n", read("late-info.mkv"));
}

TEST(Matroska, start_time_and_track_scale) {
	EXPECT_EQ("start 10000\ntrack 1 S_TEXT/UTF8\n11000-13000 sub\n", read("timing.mkv"));
}

TEST(Matroska, repeated_tracks_with_compressed_codec_private) {
	EXPECT_EQ("track 0 S_TEXT/UTF8 private\n0- one\n", read("repeated-tracks.mkv"));
}
