// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#if !defined(__APPLE__) || !defined(__aarch64__) || defined(__arm64e__) || defined(__ARM_FEATURE_PAC_DEFAULT)
#error "SQ2 must be built directly for arm64 without pointer authentication"
#endif
#if __has_feature(ptrauth_calls)
#error "Do not use authenticated calls on this target"
#endif
