// K3 of the review: durations measured with millis() across the wrap. On nRF52 millis() wraps at 4,194,304,000 ms.
#include <gtest/gtest.h>
#include "helpers/MillisElapsed.h"

static const uint32_t kNrf52Wrap = 4194304000UL;

TEST(MillisElapsed, SimpleDifferenceWithoutWrap) {
  EXPECT_EQ(5u, millisElapsed(1005, 1000, kNrf52Wrap));
  EXPECT_EQ(0u, millisElapsed(1000, 1000, kNrf52Wrap));
  EXPECT_EQ(5u, millisElapsed(1005, 1000, 0));
}

TEST(MillisElapsed, AcrossTheNrf52Wrap) {
  // start 3 ms before the wrap, now 4 ms after it: 7 ms, not 100,663,303 ms (what the plain difference gives)
  const uint32_t start = kNrf52Wrap - 3, now = 4;
  EXPECT_EQ(7u, millisElapsed(now, start, kNrf52Wrap));
  EXPECT_EQ(100663303u, (uint32_t)(now - start)) << "the plain difference is wrong across the wrap, that is the bug";
  EXPECT_LT(millisElapsed(now, start, kNrf52Wrap), 5000u);   // MC_USB_STALL_MS is no longer exceeded by a wrap
  EXPECT_LT(millisElapsed(now, start, kNrf52Wrap), 60000u);  // NF_CALIB_INTERVAL_MS no longer reached
}

TEST(MillisElapsed, Wrap2To32OnTheOtherPlatforms) {
  EXPECT_EQ(7u, millisElapsed(4, 0xFFFFFFFDu, 0));
  EXPECT_EQ(100u, millisElapsed(50, 0xFFFFFFFFu - 49u, 0));
}

TEST(MillisElapsed, DefaultIsTheWrapOfThisPlatform) {
  EXPECT_EQ(5u, millisElapsed(1005, 1000));
}
