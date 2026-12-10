// MonotonicMillis (src/helpers/ArduinoHelpers.h) across the wrap of the nRF52 tick counter.
//
// On the Adafruit nRF52 core millis() is tick2ms(xTaskGetTickCount()) with a 1024 Hz tick, so it wraps at
// 4,194,304,000 ms and not at 2^32 ms: a uint32 subtraction across that wrap gives a phantom 100,663,296 ms (27 h 57 m).
// MonotonicMillis counts raw ticks, which wrap at exactly 2^32. The test runs the nRF52 branch with a mocked tick counter
// (NRF52_PLATFORM, xTaskGetTickCount, configTICK_RATE_HZ) and the plain millis() branch of the other platforms.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

#include <Arduino.h>

// StdRNG in the same header calls the Arduino random functions
inline void randomSeed(long) { }
inline long random(long, long) { return 0; }

#define NRF52_PLATFORM 1
#define configTICK_RATE_HZ 1024
static uint32_t g_ticks = 0;
inline uint32_t xTaskGetTickCount() { return g_ticks; }

#include "helpers/ArduinoHelpers.h"

TEST(MonotonicMillisNrf52, CountsTicksAsMilliseconds) {
  g_ticks = 1000;
  MonotonicMillis m;
  g_ticks += 1024;
  m.update();
  EXPECT_EQ(1000u, m.getMillis());
  EXPECT_EQ(1u, m.getSeconds());
}

TEST(MonotonicMillisNrf52, NoJumpAtTheTickWrap) {
  g_ticks = 0xFFFFFC00u;   // 1024 ticks (one second) before the 32 bit wrap of the tick counter
  MonotonicMillis m;
  g_ticks += 512;
  m.update();
  EXPECT_EQ(500u, m.getMillis());
  g_ticks += 1024;         // now past the wrap: g_ticks == 0x200
  m.update();
  EXPECT_LT(g_ticks, 0x400u);
  EXPECT_EQ(1500u, m.getMillis());   // the old subtraction on millis() would add 100,663,296 ms here
  EXPECT_EQ(1u, m.getSeconds());
}

TEST(MonotonicMillisNrf52, GetSecondsIsGetMillisDividedBy1000) {
  g_ticks = 12345;
  MonotonicMillis m;
  for (int i = 0; i < 5000; i++) {
    g_ticks += 97 + (i % 13);
    m.update();
    EXPECT_EQ(m.getMillis() / 1000, m.getSeconds());
  }
}

TEST(MonotonicMillisNrf52, VolatileRTCClockKeepsTimeAcrossTheWrap) {
  g_ticks = 0xFFFFFF00u;
  VolatileRTCClock rtc;
  uint32_t t0 = rtc.getCurrentTime();
  g_ticks += 256 + 10 * 1024;   // 10 s and a bit, over the wrap
  rtc.tick();
  EXPECT_EQ(t0 + 10, rtc.getCurrentTime());
  rtc.setCurrentTime(2000000000u);
  g_ticks += 3 * 1024;
  rtc.tick();
  EXPECT_EQ(2000000003u, rtc.getCurrentTime());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
