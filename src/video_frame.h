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

#pragma once

#include <cstddef>
#include <memory>
#include <vector>

class SharedMemory;
class wxImage;

/// The memory for a frame's pixels. Whether it can be shared with other
/// processes is decided when it's created. Frames which subtitles are drawn
/// on may have to be (see SubtitlesProvider::NeedsSharedFrames), so that
/// sandboxed renderers can draw on them without copying them.
///
/// It can be moved but not copied, so that frames are never copied by accident.
class FrameBuffer {
	bool use_shared;
	/// Only one of these is used, depending on use_shared
	std::vector<unsigned char> heap;
	std::shared_ptr<SharedMemory> shared;

public:
	explicit FrameBuffer(bool use_shared = false) : use_shared(use_shared) { }
	FrameBuffer(FrameBuffer&&) noexcept = default;
	FrameBuffer& operator=(FrameBuffer&&) noexcept = default;

	/// Make room for at least size bytes. The contents aren't kept if that
	/// needs a new allocation. Throws SharedMemoryError if it fails to
	/// allocate shared memory.
	void Allocate(size_t size);
	/// Replace the contents with a copy of size bytes from src
	void Assign(const unsigned char *src, size_t size);

	unsigned char *data();
	const unsigned char *data() const;
	/// Number of bytes allocated, which may be more than the frame needs
	size_t size() const;

	/// The shared memory which the pixels are in, or null if they aren't in any
	std::shared_ptr<SharedMemory> const& Shared() const { return shared; }
};

struct VideoFrame {
	FrameBuffer data;
	int width = 0;
	int height = 0;
	int pitch = 0;
	bool flipped = false;

	/// @param shared Whether to use memory which can be shared with other processes
	explicit VideoFrame(bool shared = false) : data(shared) { }

	/// Copy another frame's pixels into this frame's own memory
	void CopyFrom(VideoFrame const& other);
};

wxImage GetImage(VideoFrame const& frame);
wxImage GetImageWithAlpha(VideoFrame const& frame);
