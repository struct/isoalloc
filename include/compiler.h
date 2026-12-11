/* compiler.h - A secure memory allocator
 * Copyright 2023 - chris.rohlf@gmail.com */

#pragma once

#define INTERNAL_HIDDEN __attribute__((visibility("hidden")))
#define ASSUME_ALIGNED __attribute__((assume_aligned(8)))
#define CONST __attribute__((const))

/* This isn't standard in C as [[nodiscard]] until C23 */
#define NO_DISCARD __attribute__((warn_unused_result))

#if UNIT_TESTING
#define EXTERNAL_API __attribute__((visibility("default")))
#endif

#if PERF_TEST_BUILD
#define INLINE
#define FLATTEN
#else
#if __clang__
#define INLINE __attribute__((always_inline))
#else
/* GCC has no inline attribute, the one that used to be here was
 * ignored with a warning. always_inline is not an option either:
 * GCC makes it an error when the body is in another file, which
 * it is for several of these. The release build uses link time
 * optimization instead, which lets GCC inline the hot path
 * across files on its own judgment */
#define INLINE
#endif
#define FLATTEN __attribute__((flatten))
#endif

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

#if __clang__
#if __has_feature(address_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#if __has_feature(memory_sanitizer)
#define __SANITIZE_MEMORY__ 1
#endif
#endif

/* The NEON paths use vmaxvq, an AArch64 only across
 * vector reduction, so 32 bit ARM with NEON is excluded */
#if DONT_USE_NEON == 0 && __ARM_NEON && __aarch64__
#include <arm_neon.h>
#define USE_NEON 1
#else
#define USE_NEON 0
#endif

#if defined(__SANITIZE_ADDRESS__)
static_assert(ENABLE_ASAN == 1, "ENABLE_ASAN should be 1 to enable asan instead");
#endif

#if defined(__SANITIZE_MEMORY__)
static_assert(ENABLE_MSAN == 1, "ENABLE_MSAN should be 1 to enable msan instead");
#endif
