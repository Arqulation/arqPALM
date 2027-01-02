/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Memory in the host's large pages where it gives them when asked: small cores know only a few pages at a time, and lose much
// of a frame looking the others up
#ifndef T3_LARGE_H
#define T3_LARGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(__linux__) || defined(T3_NATIVE)
#include <sys/mman.h>
#include "codemem.h"

enum { T3_LARGE = 2 << 20 };

static inline size_t t3LargeSize(size_t size) { return (size + T3_LARGE - 1) & ~(size_t) (T3_LARGE - 1); }

// All zeros, or NULL
static inline void* t3LargeNew(size_t size, bool code) {
	size = t3LargeSize(size);
	uint8_t* const all = mmap(NULL, size + T3_LARGE, PROT_READ | PROT_WRITE | (code ? PROT_EXEC : 0), code ? CODEMEM_FLAGS : MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (all == MAP_FAILED) {
		return NULL;
	}
	size_t const before = -(uintptr_t) all & (T3_LARGE - 1);
	if (before) {
		munmap(all, before);
	}
	munmap(all + before + size, T3_LARGE - before);
#ifdef MADV_HUGEPAGE
	madvise(all + before, size, MADV_HUGEPAGE);
#endif
	return all + before;
}

static inline void t3LargeFree(void* p, size_t size) {
	if (p) {
		munmap(p, t3LargeSize(size));
	}
}
#else
static inline void* t3LargeNew(size_t size, bool code) { return code ? NULL : calloc(1, size); }
static inline void t3LargeFree(void* p, size_t size) {
	(void) size;
	free(p);
}
#endif

#endif
