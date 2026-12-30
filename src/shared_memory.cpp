// Copyright (c) 2026, Aegisub contributors
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted.

#include "shared_memory.h"

#ifdef _WIN32
#include <libaegisub/util.h>

#include <cstdint>
#include <string>

#include <windows.h>

SharedMemory::SharedMemory(size_t size) : size(size) {
	section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
		static_cast<DWORD>(uint64_t(size) >> 32), static_cast<DWORD>(size), nullptr);
	if (!section)
		throw SharedMemoryError("Could not allocate shared memory: " + agi::util::ErrorString(GetLastError()));

	view = static_cast<unsigned char *>(MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, size));
	if (!view) {
		auto error = GetLastError();
		CloseHandle(section);
		throw SharedMemoryError("Could not map shared memory: " + agi::util::ErrorString(error));
	}
}

SharedMemory::~SharedMemory() {
	UnmapViewOfFile(view);
	CloseHandle(section);
}
#else
SharedMemory::SharedMemory(size_t size) : size(size) {
	throw SharedMemoryError("Shared memory is not supported on this platform");
}

SharedMemory::~SharedMemory() = default;
#endif
