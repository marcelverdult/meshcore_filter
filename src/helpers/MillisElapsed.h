#pragma once

#include <stdint.h>

// Elapsed milliseconds between two millis() readings, also across the wrap of millis().
// On nRF52 millis() counts a 1024 Hz tick as 1000/1024 ms in a uint32_t and wraps when the tick counter does,
// at 4,194,304,000 ms (every 48.5 days), not at 2^32: the plain difference of two readings is then 100,663,296 ms
// too large across the wrap. The other platforms wrap at 2^32, where the unsigned difference is exact.
#if defined(NRF52_PLATFORM)
#define MC_MILLIS_WRAP_AT 4194304000UL
#else
#define MC_MILLIS_WRAP_AT 0UL   // 2^32
#endif

/** \param wrap_at  the value after which millis() starts again at 0; 0 means 2^32 */
inline uint32_t millisElapsed(uint32_t now, uint32_t start, uint32_t wrap_at = MC_MILLIS_WRAP_AT) {
  if (now >= start || wrap_at == 0) return now - start;   // unsigned: exact across 2^32
  return (wrap_at - start) + now;
}
