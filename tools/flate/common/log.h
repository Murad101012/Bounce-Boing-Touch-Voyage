#pragma once
#include <cstdio>
// Minimal stub: flate.cpp only uses the LOG_ERROR macro.
#define LOG_1(cls, ...)  do { std::fprintf(stderr, "EKA2L1-LOG: "); std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); } while (0)
#define LOG_ERROR(cls, ...) LOG_1(cls, __VA_ARGS__)
#define LOG_WARN(cls, ...)  LOG_1(cls, __VA_ARGS__)
#define LOG_INFO(cls, ...)  LOG_1(cls, __VA_ARGS__)
#define LOG_TRACE(cls, ...) do {} while (0)
