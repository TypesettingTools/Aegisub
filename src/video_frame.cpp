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

#include <boost/gil.hpp>
#include <cstring>
#include <wx/image.h>

namespace {
	class HeapStorage final : public FrameStorage {
		std::unique_ptr<unsigned char[]> memory;
		size_t capacity;

	public:
		explicit HeapStorage(size_t capacity)
		: memory(new unsigned char[capacity])
		, capacity(capacity)
		{
		}

		unsigned char *Data() const override { return memory.get(); }
		size_t Capacity() const override { return capacity; }
	};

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

std::unique_ptr<FrameStorage> FrameBuffer::NewStorage(size_t size) const {
	if (allocator) {
		if (auto allocated = allocator(size); allocated && allocated->Capacity() >= size)
			return allocated;
	}
	return std::make_unique<HeapStorage>(size);
}

FrameBuffer::FrameBuffer(FrameBuffer const& other) {
	assign(other.data(), other.data() + other.size());
}

FrameBuffer::FrameBuffer(FrameBuffer&& other) noexcept
: storage(std::move(other.storage))
, used(other.used)
{
	other.used = 0;
}

FrameBuffer& FrameBuffer::operator=(FrameBuffer const& other) {
	if (this != &other)
		assign(other.data(), other.data() + other.size());
	return *this;
}

FrameBuffer& FrameBuffer::operator=(FrameBuffer&& other) noexcept {
	if (this != &other) {
		storage = std::move(other.storage);
		used = other.used;
		other.used = 0;
	}
	return *this;
}

void FrameBuffer::assign(const unsigned char *first, const unsigned char *last) {
	size_t size = last - first;
	if (!storage || storage->Capacity() < size) {
		// Free the old memory first, as frames can be large
		storage.reset();
		used = 0;
		storage = NewStorage(size);
	}
	if (size)
		memcpy(storage->Data(), first, size);
	used = size;
}

void FrameBuffer::resize(size_t size, unsigned char value) {
	if (!storage || storage->Capacity() < size) {
		auto new_storage = NewStorage(size);
		if (used)
			memcpy(new_storage->Data(), storage->Data(), used);
		storage = std::move(new_storage);
	}
	if (size > used)
		memset(storage->Data() + used, value, size - used);
	used = size;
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
