// Copyright (c) 2026, Aegisub contributors
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted.

/// @file client.h
/// @brief Launching and talking to a sandboxed aegisub-csri-host process

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct VideoFrame;

namespace csri_host {

/// Any failure to start or talk to the host. The Host which threw it is no
/// longer usable and should be destroyed, which kills the process.
struct Error : std::runtime_error {
	using std::runtime_error::runtime_error;
};

/// A running aegisub-csri-host process. Not thread-safe.
class Host {
	struct Impl;
	std::unique_ptr<Impl> impl;

public:
	/// Start a new sandboxed host process which may use up to memory_limit
	/// bytes, or any amount if it's 0
	explicit Host(uint64_t memory_limit);
	~Host();

	std::vector<std::string> ListRenderers();
	/// Select the renderer to use, returning false if it doesn't exist
	bool OpenRenderer(std::string const& name);
	/// Load a script, returning false if the renderer couldn't load it
	bool LoadSubtitles(const char *data, size_t len);
	/// Render subtitles onto a BGRx frame in shared memory. The host can also
	/// write to that memory at any time afterwards.
	void Render(VideoFrame &frame, double time);
};

}
