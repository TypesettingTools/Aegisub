// Copyright (c) 2026, Aegisub contributors
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted.

/// @file shared_memory.h
/// @brief Memory which can be shared with other processes

#pragma once

#include <libaegisub/exception.h>

#include <cstddef>

DEFINE_EXCEPTION(SharedMemoryError, agi::Exception);

/// A block of memory which can also be mapped into other processes, such as
/// sandboxed ones. A process which it's been mapped into can write to it at
/// any time, so its contents have to be treated as untrusted from then on.
///
/// Only implemented on Windows so far.
class SharedMemory {
	/// Handle to the file mapping object
	void *section = nullptr;
	unsigned char *view = nullptr;
	size_t size;

public:
	/// Allocate zeroed memory, throwing SharedMemoryError on failure
	explicit SharedMemory(size_t size);
	~SharedMemory();
	SharedMemory(SharedMemory const&) = delete;
	SharedMemory& operator=(SharedMemory const&) = delete;

	unsigned char *Data() const { return view; }
	size_t Size() const { return size; }
	/// The HANDLE to give to other processes with DuplicateHandle
	void *Section() const { return section; }
};
