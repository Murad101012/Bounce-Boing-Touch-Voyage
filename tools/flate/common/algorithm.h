#pragma once
// Minimal stub: flate.cpp only needs common::min.
namespace eka2l1 {
    namespace common {
        template <typename T>
        constexpr T min(const T &a, const T &b) { return a < b ? a : b; }
        template <typename T>
        constexpr T max(const T &a, const T &b) { return a > b ? a : b; }
    }
}
