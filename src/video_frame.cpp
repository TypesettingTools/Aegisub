// Copyright (c) 2013, Thomas Goyne <plorkyeran@aegisub.org>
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

#include "video_frame.h"

#include "shared_memory.h"

#include <boost/gil.hpp>
#include <cstring>
#include <wx/image.h>

namespace {
	// We actually have bgr_, not bgra, so we need a custom converter which ignores the alpha channel
	struct color_converter {
		template <typename P1, typename P2>
		void operator()(P1 const& src, P2& dst) const {
			using namespace boost::gil;
			dst = rgb8_pixel_t(
				get_color(src, red_t()),
				get_color(src, green_t()),
				get_color(src, blue_t()));
		}
	};
}

void FrameBuffer::Allocate(size_t new_size) {
	if (new_size <= size()) return;

	// Free the old memory first, as frames can be large
	if (use_shared) {
		shared.reset();
		shared = std::make_shared<SharedMemory>(new_size);
	}
	else {
		heap = std::vector<unsigned char>();
		heap.resize(new_size);
	}
}

void FrameBuffer::Assign(const unsigned char *src, size_t size) {
	Allocate(size);
	if (size)
		memcpy(data(), src, size);
}

unsigned char *FrameBuffer::data() {
	return shared ? shared->Data() : heap.data();
}

const unsigned char *FrameBuffer::data() const {
	return shared ? shared->Data() : heap.data();
}

size_t FrameBuffer::size() const {
	return shared ? shared->Size() : heap.size();
}

void VideoFrame::CopyFrom(VideoFrame const& other) {
	data.Assign(other.data.data(), size_t(other.pitch) * other.height);
	width = other.width;
	height = other.height;
	pitch = other.pitch;
	flipped = other.flipped;
}

wxImage GetImage(VideoFrame const& frame) {
	using namespace boost::gil;

	wxImage img(frame.width, frame.height);
	auto src = interleaved_view(frame.width, frame.height, (bgra8_pixel_t*)frame.data.data(), frame.pitch);
	auto dst = interleaved_view(frame.width, frame.height, (rgb8_pixel_t*)img.GetData(), 3 * frame.width);
	if (frame.flipped)
		src = flipped_up_down_view(src);
	copy_and_convert_pixels(src, dst, color_converter());
	return img;
}

wxImage GetImageWithAlpha(VideoFrame const &frame) {
	wxImage img = GetImage(frame);
	img.InitAlpha();
	uint8_t *dst = img.GetAlpha();
	for (int y = 0; y < frame.height; y++) {
		int src_y = frame.flipped ? (frame.height - 1 - y) : y;
		const uint8_t *src = frame.data.data() + src_y * frame.pitch + 3;
		for (int x = 0; x < frame.width; x++) {
			*(dst++) = *src;
			src += 4;
		}
	}
	return img;
}
