#pragma once
// Host shim: only what RadioLibWrappers.cpp needs from the Arduino core (RadioLib.h pulls it in on a real target).
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <algorithm>
using std::max;
using std::min;

inline uint32_t g_mock_millis = 0;
inline uint32_t millis() { return g_mock_millis; }
inline void delay(uint32_t ms) { g_mock_millis += ms; }
inline void noInterrupts() {}
inline void interrupts() {}
inline long random(long lo, long hi) { return lo + (hi - lo) / 2; }
