// tests for the RXPS port (src/helpers/radiolib/RXPowerSaving*.{h,cpp}) that the taken-over fork tests do not cover:
//  - exact hand-computed periods at SF7/BW62.5 (the 16-symbol and the 32-symbol profile),
//  - the whole SF7..12 x BW62.5/125/250 x level 1..8 x profile 16/32 grid against the three promises of the calculator,
//  - isRxPowerSavingManualGuarded: one value just inside and one just outside each of its three conditions,
//  - normalizeRxPowerSavingConfig with stored levels 9/10/255 and level 0 periods,
//  - the radio.rxps parser (RXPowerSavingCLI::set) with blanks, case, repeated blanks, leading zeros, a fifth word, long
//    and malformed input. strikt: every spelling that is not exactly "word word" with plain decimal numbers
//    is refused, config unchanged, control not called. "FINDING" comments mark behaviour that is only documented.
// The binary has its main() in test_rx_power_saving.cpp.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#include "helpers/radiolib/RXPowerSaving.h"
#include "helpers/radiolib/RXPowerSavingCLI.h"

namespace {

class TimingControl : public RxPowerSavingControl {
public:
  bool accept = true;
  bool set_called = false;
  bool requested_enabled = false;
  uint32_t requested_rx_us = 0;
  uint32_t requested_sleep_us = 0;
  uint8_t level = 0, level_at_apply = 0;

  void setRxPowerSavingLevel(uint8_t value) override { level = value; }
  bool setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) override {
    set_called = true;
    level_at_apply = level;
    requested_enabled = enabled;
    requested_rx_us = rx_us;
    requested_sleep_us = sleep_us;
    return accept;
  }
};

double symbolUs(uint8_t sf, double bw) { return 1000.0 * (double)(1UL << sf) / bw; }

// Samples of the radio's own tick conversion: RadioLib truncates microseconds to 15.625 us ticks.
uint32_t toTicks(uint32_t us) { return (uint32_t)(((uint64_t)us * 8) / 125); }

const char* const kUsage =
    "ERROR: use off|on|conservative|balanced|max|level <1-8> [preamble 16|32]|<rx_us> <sleep_us>";
const char* const kLevelRange = "ERROR: level range is 1-8 (or max); preamble is 16 or 32";

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// 1. Exact calculation at SF7 / BW62.5
// ---------------------------------------------------------------------------------------------------------------------
//
// Symbol = 1000 * 2^7 / 62.5 = 2048 us. Transition = MC_TCXO_DELAY_US (1600) + 1000 = 2600 us, sleep floor = 2600 + 250 =
// 2850 us. Timer need for the 16-symbol profile: (16 + 4.25 sync + 8 header + 1 slack) * 2048 = 29.25 * 2048 = 59904 us;
// for the 32-symbol profile (32 + 4.25 + 8 + 1) * 2048 = 45.25 * 2048 = 92672 us.
//
// Profile 16, by hand (the code rounds the sleep to nearest tick of 15.625 us measured above the transition, the rx
// window up to a whole tick):
//   level 3 (conservative, catch 13): sleep = 16 - 13 - 0.2 = 2.8 symbols = 5734.4 -> 5734 us. 5734 - 2600 = 3134 us =
//     200.6 ticks -> nearest 201 ticks = 3140.625 us -> reported 3141 us. sleep = 2600 + 3141 = 5741 us (2.803 symbols).
//     Programmed sleep 201 ticks = 3140.625 us. min rx = (59904 - 3140.625) / 2 = 28381.69 -> 28382 us -> up to tick
//     1817 (28390.6 us) -> 28391 us. => rx 28391, sleep 5741.
//   level 6 (balanced, catch 10): 16 - 10 - 0.2 = 5.8 symbols = 11878.4 -> 11878 us. -2600 = 9278 us = 593.8 ticks -> 594
//     ticks = 9281.25 us -> 9282 us. sleep = 11882 us (5.802 symbols). min rx = (59904 - 9281.25) / 2 = 25311.4 -> 25312
//     -> tick 1620 (25312.5 us) -> 25313 us. => rx 25313, sleep 11882.
//   level 8 (max, catch 8): 16 - 8 - 0.2 = 7.8 symbols = 15974.4 -> 15974 us. -2600 = 13374 us = 855.9 ticks -> 856 ticks =
//     13375 us. sleep = 15975 us (7.800 symbols). min rx = (59904 - 13375) / 2 = 23264.5 -> 23265 us -> tick 1489
//     (23265.6 us) -> 23266 us. => rx 23266, sleep 15975.
//   level 1 (catch 15): 0.8 symbols = 1638 us is below the floor 2850 us -> sleep 2850 (1.39 symbols, floor wins, the
//     level delivers a catch of 14.6 instead of 15.2). Programmed sleep 16 ticks = 250 us, min rx = (59904 - 250) / 2 =
//     29827 us -> tick 1909 (29828.1 us) -> 29829 us. => rx 29829, sleep 2850.
// Profile 32 (same method, need 92672 us): level 3 catch 16 -> 15.8 symbols = 32358 us -> sleep 32366, rx 31469;
//   level 6 catch 10 -> 21.8 symbols -> sleep 44647, rx 25329; level 8 catch 8 -> 23.8 symbols -> sleep 48741, rx 23282.
// The full tables below were additionally cross-checked with an independent float32 model of the same arithmetic.
namespace {
struct Sf7Row { uint8_t level; uint8_t preamble; uint32_t sleep_us; uint32_t rx_us; };
// Rows: level 1..8 for profile 16, then level 1..8 for profile 32. Order is sleep_us, rx_us.
const Sf7Row kSf7Bw625[] = {
  {1, 16, 2850, 29829}, {2, 16, 3694, 29407}, {3, 16, 5741, 28391}, {4, 16, 7788, 27360},
  {5, 16, 9835, 26344}, {6, 16, 11882, 25313}, {7, 16, 13929, 24297}, {8, 16, 15975, 23266},
  {1, 32, 15975, 39657}, {2, 32, 24163, 35563}, {3, 32, 32366, 31469}, {4, 32, 36460, 29422},
  {5, 32, 40554, 27375}, {6, 32, 44647, 25329}, {7, 32, 46694, 24297}, {8, 32, 48741, 23282},
};
}  // namespace

TEST(RxpsTiming, TransitionAndFloorFollowTheTcxoDelay) {
  EXPECT_EQ(MC_TCXO_DELAY_US, 1600);
  EXPECT_EQ(RX_POWERSAVING_TRANSITION_US, 2600U);
  EXPECT_EQ(RX_POWERSAVING_MIN_SLEEP_US, 2850U);
}

TEST(RxpsTiming, Sf7Bw625ConservativeBalancedMaxProfile16ExactValues) {
  const struct { uint8_t level; uint32_t rx; uint32_t sleep; double symbols; } cases[] = {
    {RX_POWERSAVING_CONSERVATIVE_LEVEL, 28391, 5741, 2.803},
    {RX_POWERSAVING_BALANCED_LEVEL, 25313, 11882, 5.802},
    {RX_POWERSAVING_MAX_LEVEL, 23266, 15975, 7.800},
  };
  for (auto c : cases) {
    SCOPED_TRACE((int)c.level);
    uint32_t rx = 0, sleep = 0;
    ASSERT_TRUE(calcRxPowerSavingLevel(c.level, 7, 62.5f, 16, &rx, &sleep));
    EXPECT_EQ(rx, c.rx);
    EXPECT_EQ(sleep, c.sleep);
    EXPECT_NEAR((double)sleep / 2048.0, c.symbols, 0.001);
    // balanced sleeps 16 - 10 - 0.2 = 5.8 symbols (+ the tick rounding), the schedule the level promises
    ASSERT_TRUE(recalcRxPowerSavingFromLevel(c.level, 7, 62.5f, 16, &rx, &sleep));
    EXPECT_EQ(rx, c.rx);
    EXPECT_EQ(sleep, c.sleep);
  }
}

TEST(RxpsTiming, Sf7Bw625SleepFloorWinsOverLevelOneOfProfile16) {
  uint32_t rx = 0, sleep = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(1, 7, 62.5f, 16, &rx, &sleep));
  EXPECT_EQ(sleep, 2850U);                         // floor: transition 2600 + margin 250
  EXPECT_EQ(sleep, RX_POWERSAVING_MIN_SLEEP_US);
  EXPECT_EQ(rx, 29829U);
  // Without the floor 0.8 symbols = 1638 us would have been asked; level 2 (1.8 symbols = 3686 us) clears it.
  ASSERT_TRUE(calcRxPowerSavingLevel(2, 7, 62.5f, 16, &rx, &sleep));
  EXPECT_EQ(sleep, 3694U);
  EXPECT_GT(sleep, RX_POWERSAVING_MIN_SLEEP_US);
}

TEST(RxpsTiming, Sf7Bw625FullTableBothProfilesExact) {
  for (const Sf7Row& row : kSf7Bw625) {
    SCOPED_TRACE(std::string("P") + std::to_string(row.preamble) + " level " + std::to_string(row.level));
    uint32_t rx = 0, sleep = 0;
    ASSERT_TRUE(calcRxPowerSavingLevel(row.level, 7, 62.5f, row.preamble, &rx, &sleep));
    EXPECT_EQ(sleep, row.sleep_us);
    EXPECT_EQ(rx, row.rx_us);
    // reported periods are whole ticks of the radio (what the CLI prints is what the hardware runs)
    EXPECT_EQ(((uint64_t)toTicks(rx) * 125 + 7) / 8, rx);
    EXPECT_EQ(((uint64_t)toTicks(sleep - RX_POWERSAVING_TRANSITION_US) * 125 + 7) / 8, sleep - RX_POWERSAVING_TRANSITION_US);
  }
}

TEST(RxpsTiming, Sf7Bw625CliPresetsUseProfile16AndLevelsFollowTheSfToProfile32) {
  // Named presets and `max` assume the worst case sender (16 symbols). `level N` follows the SF: SF7 is profile 32.
  const struct { const char* command; uint8_t level; uint8_t stored_preamble; uint8_t table_preamble; } cases[] = {
    {"conservative", 3, 16, 16}, {"balanced", 6, 16, 16}, {"max", 8, 16, 16},
    {"level 3", 3, 0, 32}, {"level 6", 6, 0, 32}, {"level 8", 8, 0, 32},
    {"level 6 preamble 16", 6, 16, 16}, {"level 6 preamble 32", 6, 32, 32},
    {"max preamble 32", 8, 32, 32},
  };
  for (auto c : cases) {
    SCOPED_TRACE(c.command);
    RxPowerSavingConfig config;
    TimingControl control;
    char reply[192];
    ASSERT_TRUE(RXPowerSavingCLI::set(c.command, 7, 62.5f, &config, &control, reply, sizeof(reply)));
    EXPECT_EQ(config.level, c.level);
    EXPECT_EQ(config.preamble, c.stored_preamble);
    const Sf7Row* row = nullptr;
    for (const Sf7Row& r : kSf7Bw625) if (r.level == c.level && r.preamble == c.table_preamble) row = &r;
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(config.rx_us, row->rx_us);
    EXPECT_EQ(config.sleep_us, row->sleep_us);
    char expected[160];
    snprintf(expected, sizeof(expected), "OK - on,level=%u,preamble=%u,rx=%lu,sleep=%lu", (unsigned)c.level,
             (unsigned)c.stored_preamble,
             (unsigned long)row->rx_us, (unsigned long)row->sleep_us);
    EXPECT_STREQ(reply, expected);
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// 2. Grid: SF7..12 x BW62.5/125/250 x level 1..8 x profile 16/32
// ---------------------------------------------------------------------------------------------------------------------
TEST(RxpsTiming, EveryAcceptedLevelKeepsFloorCatchTimerAndTheManualGuardOnTheWholeGrid) {
  const float bws[] = {62.5f, 125.0f, 250.0f};
  const uint8_t preambles[] = {16, 32};
  const uint32_t floor_us = RX_POWERSAVING_TRANSITION_US + RX_POWERSAVING_MIN_SLEEP_MARGIN_US;
  uint32_t accepted = 0, rejected = 0, floored = 0, guarded16 = 0;

  for (uint8_t sf = 7; sf <= 12; sf++) {
    for (float bw : bws) {
      const double sym = symbolUs(sf, bw);
      for (uint8_t preamble : preambles) {
        for (uint8_t level = 1; level <= RX_POWERSAVING_GUARDED_LEVELS; level++) {
          SCOPED_TRACE("SF" + std::to_string(sf) + " BW" + std::to_string(bw) + " P" + std::to_string(preamble) +
                       " level " + std::to_string(level));
          uint32_t rx = 0, sleep = 0;
          const bool ok = calcRxPowerSavingLevel(level, sf, bw, preamble, &rx, &sleep);
          const double catch_symbols = rxPowerSavingLevelCatch(level, preamble);
          const double ideal_sleep = (preamble - catch_symbols - RX_POWERSAVING_MARGIN_PAD_SYMBOLS) * sym;
          if (!ok) {
            // A refusal is only allowed when even the floor leaves less than the capture cost of the preamble.
            rejected++;
            EXPECT_GT((double)floor_us, (preamble - RX_POWERSAVING_CAPTURE_COST_SYMBOLS) * sym);
            continue;
          }
          accepted++;

          // (1) hardware floor
          EXPECT_GE(sleep, floor_us);

          // (2) catch: what is left of the preamble after the sleep, one tick of rounding allowed. If the floor
          // raised the sleep above the ideal one (ideal < floor), the level cannot hold its number any more; then
          // the capture cost is the only promise left.
          const double caught = preamble - (double)sleep / sym;
          const double tick_in_symbols = RX_POWERSAVING_TICK_US / sym;
          if (ideal_sleep < (double)floor_us) {
            floored++;
            EXPECT_EQ(sleep, RX_POWERSAVING_MIN_SLEEP_US);
            EXPECT_GE(caught + tick_in_symbols, (double)RX_POWERSAVING_CAPTURE_COST_SYMBOLS);
            EXPECT_LT(caught, catch_symbols + RX_POWERSAVING_MARGIN_PAD_SYMBOLS);   // the floor ate margin
          } else {
            EXPECT_GE(caught + tick_in_symbols, catch_symbols);
          }

          // (3) datasheet timer condition on the register values: rx and (sleep - transition) truncated to ticks
          const double need = (preamble + RX_POWERSAVING_SYNC_SYMBOLS + RX_POWERSAVING_HEADER_SYMBOLS +
                               RX_POWERSAVING_TIMER_SLACK_SYMBOLS) * sym;
          const double rx_prog = (double)toTicks(rx) * 15.625;
          const double sleep_prog = (double)toTicks(sleep - RX_POWERSAVING_TRANSITION_US) * 15.625;
          EXPECT_GE(2.0 * rx_prog + sleep_prog, need);

          // (4) the manual guard accepts what the 16-symbol profile hands out
          if (preamble == 16) {
            EXPECT_TRUE(isRxPowerSavingManualGuarded(rx, sleep, sf, bw));
            guarded16++;
          }
        }
      }
    }
  }
  // 6 SF x 3 BW x 2 profiles x 8 levels = 288 combinations; none is refused on this grid (cross-checked with a model).
  EXPECT_EQ(accepted, 288U);
  EXPECT_EQ(rejected, 0U);
  EXPECT_EQ(guarded16, 144U);
  // Only profile 16 hits the floor: SF7/BW62.5 L1, SF7/BW125 L1-2, SF7/BW250 L1-5, SF8/BW125 L1, SF8/BW250 L1-2, SF9/BW250 L1.
  EXPECT_EQ(floored, 12U);
}

// ---------------------------------------------------------------------------------------------------------------------
// 3. Manual periods: just inside and just outside each of the three conditions of isRxPowerSavingManualGuarded
// ---------------------------------------------------------------------------------------------------------------------
//
// SF10/BW250: symbol = 4096 us. Conditions (16-symbol profile, cost 6 -> catch floor 8, transition 2600):
//   floor   sleep >= 2600 + 250 = 2850
//   catch   sleep <= (16 - 8 - 0.2) * 4096 + 15.625 = 31948.8 + 15.625 = 31964.4 -> 31964 passes, 31965 does not
//   timer   2 * rx_ticks * 15.625 + sleep_ticks * 15.625 >= 29.25 * 4096 = 119808 us
//             sleep 23456: (23456 - 2600) = 20856 us -> 1334 ticks = 20843.75 us; rx must give >= 98964.25 us
//             = 49482.1 us = 3166.86 ticks -> 3167 ticks -> rx >= 3167 * 15.625 = 49484.375 -> 49485 passes (3167 ticks),
//             49484 (3166 ticks after truncation) does not.
TEST(RxpsTimingManual, Sf10Bw250FloorCatchAndTimerBoundaries) {
  // floor (timer satisfied by the large rx)
  EXPECT_TRUE(isRxPowerSavingManualGuarded(60000, 2850, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(60000, 2849, 10, 250.0f));
  // catch
  EXPECT_TRUE(isRxPowerSavingManualGuarded(60000, 31964, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(60000, 31965, 10, 250.0f));
  // timer
  EXPECT_TRUE(isRxPowerSavingManualGuarded(49485, 23456, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49484, 23456, 10, 250.0f));
  // the example from the review: far from the timer condition (2*12343.75 + 20843.75 = 45531.25 us < 119808 us)
  EXPECT_FALSE(isRxPowerSavingManualGuarded(12345, 23456, 10, 250.0f));
}

// SF7/BW62.5, symbol 2048 us. catch: 7.8 * 2048 + 15.625 = 15990.0 -> 15990 passes, 15991 not. timer: sleep 11882 (the
// balanced sleep, 594 ticks = 9281.25 us) needs rx >= 25312.4 us after truncation: 25313 us = 1620 ticks passes,
// 25312 us = 1619 ticks does not (2 * 25296.875 + 9281.25 = 59875 < 59904 us).
TEST(RxpsTimingManual, Sf7Bw625CatchAndTimerBoundaries) {
  EXPECT_TRUE(isRxPowerSavingManualGuarded(100000, 15990, 7, 62.5f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(100000, 15991, 7, 62.5f));
  EXPECT_TRUE(isRxPowerSavingManualGuarded(25313, 11882, 7, 62.5f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(25312, 11882, 7, 62.5f));
  EXPECT_EQ(toTicks(25313), 1620U);
  EXPECT_EQ(toTicks(25312), 1619U);
}

// SF12/BW125, symbol 32768 us. Floor sleep 2850 = 250 us programmed (16 ticks); timer need 29.25 * 32768 = 958464 us:
// rx >= (958464 - 250) / 2 = 479107 us = 30662.9 ticks -> 30663 ticks = 479109.4 us -> 479110 us passes (30663 ticks),
// 479109 us truncates to 30662 ticks and does not.
TEST(RxpsTimingManual, Sf12Bw125TimerBoundaryAtTheFloor) {
  EXPECT_TRUE(isRxPowerSavingManualGuarded(479110, 2850, 12, 125.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(479109, 2850, 12, 125.0f));
  EXPECT_EQ(toTicks(479110), 30663U);
  EXPECT_EQ(toTicks(479109), 30662U);
}

TEST(RxpsTimingManual, CaptureCostAndTransitionOfTheRadioMoveTheBoundaries) {
  // A radio that needs 10 symbols to latch: catch floor 10, max sleep (16 - 10 - 0.2) * 4096 + 15.625 = 23772.4
  EXPECT_TRUE(isRxPowerSavingManualGuarded(100000, 23772, 10, 250.0f, 10.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(100000, 23773, 10, 250.0f, 10.0f));
  // LR11x0 (8) equals the ladder floor, an SX126x (6) is raised to it: same boundary 31964
  EXPECT_TRUE(isRxPowerSavingManualGuarded(100000, 31964, 10, 250.0f, RX_POWERSAVING_CAPTURE_COST_SYMBOLS_LR11X0));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(100000, 31965, 10, 250.0f, RX_POWERSAVING_CAPTURE_COST_SYMBOLS_LR11X0));
  // A slow TCXO (transition 6000 us): floor 6250. 2850 is no longer enough.
  EXPECT_TRUE(isRxPowerSavingManualGuarded(200000, 6250, 10, 250.0f, 6.0f, 6000));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(200000, 6249, 10, 250.0f, 6.0f, 6000));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(200000, 2850, 10, 250.0f, 6.0f, 6000));
  // and the timer follows the transition: sleep 6250 leaves 250 us programmed, rx 59782 us (3826 ticks) is the minimum
  EXPECT_TRUE(isRxPowerSavingManualGuarded(59782, 6250, 10, 250.0f, 6.0f, 6000));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(59781, 6250, 10, 250.0f, 6.0f, 6000));
}

TEST(RxpsTimingManual, RejectsOutOfRangeAndNonsenseArguments) {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  EXPECT_TRUE(isRxPowerSavingManualGuarded(49485, 23456, 10, 250.0f));            // reference: valid
  EXPECT_FALSE(isRxPowerSavingManualGuarded(0, 23456, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(999, 23456, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(RX_POWERSAVING_MAX_PERIOD_US + 1, 23456, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 0, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 999, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, RX_POWERSAVING_MAX_PERIOD_US + 1, 10, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 23456, 4, 250.0f));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 23456, 13, 250.0f));
  for (float bw : {0.0f, -1.0f, nan, inf}) EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 23456, 10, bw));
  for (float cost : {0.0f, -1.0f, nan}) EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 23456, 10, 250.0f, cost));
  EXPECT_FALSE(isRxPowerSavingManualGuarded(49485, 23456, 10, 250.0f, 6.0f, RX_POWERSAVING_MAX_PERIOD_US));
}

TEST(RxpsTimingManual, CliAcceptsAndRefusesTheSameBoundariesWithTheExactText) {
  const struct { const char* command; bool accepted; } cases[] = {
    {"60000 2850", true},  {"60000 2849", false},       // floor
    {"60000 31964", true}, {"60000 31965", false},      // catch
    {"49485 23456", true}, {"49484 23456", false},      // timer
    {"12345 23456", false},
  };
  for (auto c : cases) {
    SCOPED_TRACE(c.command);
    RxPowerSavingConfig config;
    TimingControl control;
    char reply[192];
    ASSERT_TRUE(RXPowerSavingCLI::set("level 5", 10, 250.0f, &config, &control, reply, sizeof(reply)));
    const RxPowerSavingConfig before = config;
    control.set_called = false;
    const bool ok = RXPowerSavingCLI::set(c.command, 10, 250.0f, &config, &control, reply, sizeof(reply));
    EXPECT_EQ(ok, c.accepted);
    if (c.accepted) {
      EXPECT_TRUE(control.set_called);
      EXPECT_EQ(config.level, 0);
      EXPECT_EQ(config.preamble, 0);
      EXPECT_EQ(config.enabled, 1);
      EXPECT_EQ(control.requested_rx_us, config.rx_us);
      EXPECT_EQ(control.requested_sleep_us, config.sleep_us);
      EXPECT_EQ(control.level_at_apply, 0);
    } else {
      char expected[96];
      snprintf(expected, sizeof(expected), "ERROR: %s is outside the datasheet timing, not allowed", c.command);
      EXPECT_STREQ(reply, expected);
      EXPECT_FALSE(control.set_called);
      EXPECT_EQ(control.level, 5);
      EXPECT_EQ(config.enabled, before.enabled);
      EXPECT_EQ(config.level, before.level);
      EXPECT_EQ(config.preamble, before.preamble);
      EXPECT_EQ(config.rx_us, before.rx_us);
      EXPECT_EQ(config.sleep_us, before.sleep_us);
    }
  }
}

TEST(RxpsTimingManual, CliRefusesManualPeriodsBeforeTheTimingCheckWhenTheRangeIsWrong) {
  // below 1000 us the range check answers first (it comes before the datasheet check)
  for (const char* command : {"999 999", "0 0", "999 23456", "49485 999", "30000001 23456"}) {
    SCOPED_TRACE(command);
    RxPowerSavingConfig config;
    TimingControl control;
    char reply[192];
    const RxPowerSavingConfig before = config;
    EXPECT_FALSE(RXPowerSavingCLI::set(command, 10, 250.0f, &config, &control, reply, sizeof(reply)));
    EXPECT_STREQ(reply, "ERROR: range is 1000-30000000 us");
    EXPECT_FALSE(control.set_called);
    EXPECT_EQ(config.enabled, before.enabled);
    EXPECT_EQ(config.rx_us, before.rx_us);
    EXPECT_EQ(config.sleep_us, before.sleep_us);
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// 4. normalizeRxPowerSavingConfig
// ---------------------------------------------------------------------------------------------------------------------
TEST(RxpsTimingNormalize, StoredLevelsNineTenAndTwoFiftyFiveAreRefusedWhateverElseIsStored) {
  const struct { uint8_t sf; float bw; } radios[] = {{8, 62.5f}, {10, 250.0f}, {7, 62.5f}};
  for (auto radio : radios) {
    for (uint8_t level : {9, 10, 11, 100, 255}) {
      for (uint8_t preamble : {0, 16, 32, 24}) {
        for (uint8_t enabled : {0, 1, 7}) {
          RxPowerSavingConfig config;
          config.enabled = enabled;
          config.level = level;
          config.preamble = preamble;
          config.rx_us = 49485;       // valid manual periods; the level alone must be the reason
          config.sleep_us = 23456;
          const RxPowerSavingConfig before = config;
          EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, radio.sf, radio.bw))
              << "level " << (int)level << " P" << (int)preamble << " enabled " << (int)enabled;
          EXPECT_EQ(config.enabled, before.enabled);
          EXPECT_EQ(config.level, before.level);
          EXPECT_EQ(config.preamble, before.preamble);
          EXPECT_EQ(config.rx_us, before.rx_us);
          EXPECT_EQ(config.sleep_us, before.sleep_us);
        }
      }
    }
  }
}

TEST(RxpsTimingNormalize, LevelZeroWithPeriodsOutsideTheDatasheetTimingIsRefusedAndKept) {
  // SF10/BW250, see the boundaries above
  const struct { uint32_t rx, sleep; const char* why; } bad[] = {
    {0, 0, "zero"}, {0, 23456, "rx zero"}, {49485, 0, "sleep zero"},
    {999, 23456, "rx below 1000"}, {49485, 999, "sleep below 1000"},
    {30000001, 23456, "rx above 30 s"}, {49485, 30000001, "sleep above 30 s"},
    {60000, 2849, "below the floor"}, {60000, 31965, "above the catch limit"},
    {49484, 23456, "timer one tick short"}, {12345, 23456, "the old default test periods"},
    {RX_POWERSAVING_DEFAULT_RX_US, RX_POWERSAVING_DEFAULT_SLEEP_US, "defaults 65625/60000, sleep above the catch limit"},
  };
  for (auto b : bad) {
    SCOPED_TRACE(b.why);
    RxPowerSavingConfig config;
    config.enabled = 1;
    config.level = 0;
    config.preamble = 0;
    config.rx_us = b.rx;
    config.sleep_us = b.sleep;
    EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 10, 250.0f));
    EXPECT_EQ(config.enabled, 1);
    EXPECT_EQ(config.level, 0);
    EXPECT_EQ(config.preamble, 0);
    EXPECT_EQ(config.rx_us, b.rx);
    EXPECT_EQ(config.sleep_us, b.sleep);
  }
}

TEST(RxpsTimingNormalize, LevelZeroWithValidPeriodsIsAcceptedAndUnchanged) {
  const struct { uint32_t rx, sleep; uint8_t sf; float bw; } good[] = {
    {49485, 23456, 10, 250.0f}, {60000, 2850, 10, 250.0f}, {60000, 31964, 10, 250.0f},
    {25313, 11882, 7, 62.5f}, {479110, 2850, 12, 125.0f},
  };
  for (auto g : good) {
    SCOPED_TRACE(std::to_string(g.rx) + " " + std::to_string(g.sleep));
    RxPowerSavingConfig config;
    config.enabled = 1;
    config.level = 0;
    config.preamble = 0;
    config.rx_us = g.rx;
    config.sleep_us = g.sleep;
    ASSERT_TRUE(normalizeRxPowerSavingConfig(&config, g.sf, g.bw));
    EXPECT_EQ(config.enabled, 1);
    EXPECT_EQ(config.level, 0);
    EXPECT_EQ(config.preamble, 0);
    EXPECT_EQ(config.rx_us, g.rx);
    EXPECT_EQ(config.sleep_us, g.sleep);
  }
}

TEST(RxpsTimingNormalize, ApplyTurnsRefusedStoredConfigsIntoContinuousRxAndKeepsTheIntent) {
  TimingControl control;
  RxPowerSavingConfig config;
  config.enabled = 1;
  config.level = 0;
  config.rx_us = 12345;
  config.sleep_us = 23456;
  EXPECT_FALSE(applyRxPowerSavingConfig(&config, 10, 250.0f, &control));
  EXPECT_TRUE(control.set_called);
  EXPECT_FALSE(control.requested_enabled);    // the radio stays in continuous RX
  EXPECT_EQ(config.enabled, 1);
  EXPECT_EQ(config.rx_us, 12345U);
  EXPECT_EQ(config.sleep_us, 23456U);

  // FINDING (harmless, documented): a stored but disabled config with level 9 is not normalized (apply skips it for
  // enabled == 0), so apply answers true, the radio is told "off" and the stale level 9 stays in the config.
  TimingControl off_control;
  RxPowerSavingConfig off;
  off.enabled = 0;
  off.level = 9;
  EXPECT_TRUE(applyRxPowerSavingConfig(&off, 10, 250.0f, &off_control));
  EXPECT_FALSE(off_control.requested_enabled);
  EXPECT_EQ(off.level, 9);
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&off, 10, 250.0f));   // but normalize itself refuses it
}

// ---------------------------------------------------------------------------------------------------------------------
// 5. radio.rxps parser, strict
// ---------------------------------------------------------------------------------------------------------------------
namespace {
struct CliCase {
  const char* input;
  bool accepted;
  const char* reply;          // exact reply
};

// strikt for every rejected input: usage or range text, config unchanged, control not called.
// Runs one input from the same non-default starting point (level 5 on SF10/BW250). Rejected: config and control untouched.
void runCliCase(const CliCase& c, uint8_t sf, float bw) {
  SCOPED_TRACE(std::string("SF") + std::to_string(sf) + " input '" + c.input + "'");
  RxPowerSavingConfig config;
  TimingControl control;
  char reply[192];
  ASSERT_TRUE(RXPowerSavingCLI::set("level 5", 10, 250.0f, &config, &control, reply, sizeof(reply)));
  const RxPowerSavingConfig before = config;
  control.set_called = false;
  memset(reply, 0, sizeof(reply));

  const bool ok = RXPowerSavingCLI::set(c.input, sf, bw, &config, &control, reply, sizeof(reply));
  EXPECT_EQ(ok, c.accepted);
  EXPECT_STREQ(reply, c.reply);
  if (!c.accepted) {
    EXPECT_FALSE(control.set_called);
    EXPECT_EQ(control.level, 5);
    EXPECT_EQ(config.enabled, before.enabled);
    EXPECT_EQ(config.level, before.level);
    EXPECT_EQ(config.preamble, before.preamble);
    EXPECT_EQ(config.rx_us, before.rx_us);
    EXPECT_EQ(config.sleep_us, before.sleep_us);
  } else {
    EXPECT_TRUE(control.set_called);
    EXPECT_EQ(control.requested_enabled, config.enabled != 0);
    EXPECT_EQ(control.requested_rx_us, config.rx_us);
    EXPECT_EQ(control.requested_sleep_us, config.sleep_us);
    EXPECT_EQ(control.level_at_apply, config.level);
  }
}
}  // namespace

TEST(RxpsTimingCli, RejectedInputsAnswerTheUsageTextAndLeaveEverythingUntouched) {
  const char* inputs[] = {
    // case: only the exact lower case words are known
    "OFF", "Off", "ON", "On", "Balanced", "BALANCED", "MAX", "Max", "Conservative", "LEVEL 8", "Level 8", "level 8 PREAMBLE 16",
    // blanks: leading, doubled, and trailing blanks after a plain word (the word compare is exact)
    " balanced", "balanced ", "balanced  ", " off", "off ", "on ", " on", "max ", "conservative ", " max",
    "level  8", " level 8", " 8", "level 8  ", "49485  23456", " 49485 23456", "49485 23456  ", "max  preamble 32",
    "\tbalanced", "balanced\t", "balanced\n", "balanced\r",
    // wrong word counts and unknown words
    "", " ", "level", "level ", "level preamble 16", "level 8 preamble", "preamble 16", "off 5", "on 5", "off preamble 16",
    "max foo", "max 8", "balanced preamble 32", "conservative preamble 32", "49485 23456 99", "49485 23456 extra",
    "overdrive ", "OVERDRIVE", "overdrive foo", "riskyworkingmax",
    // not plain decimal digits
    "-5", "-1 5", "level -1", "+8", "1e1", "level 8.0", "level 8x", "49485,23456", "0x10 23456",
    "4294967296 1", "1 4294967296", "99999999999999999999 1", "level 4294967304",
    // strikt. Leading zeros (parseRxPowerSavingUint32 refuses them), a single leading or trailing blank and more
    // than four words are refused with the usage text too; they were accepted before the parser was made strict.
    "level 08", "08", "00", "level 8 preamble 016", "049485 23456", "49485 023456", "level 008",
    "level 8 ", "8 ", "level 8 preamble 16 ", "max preamble 32 ", "49485 23456 ",
    "level 8 preamble 16 extra", "level 8 preamble 32 1 2 3", "level 8 preamble 16 level 9", "level 8 preamble 16 x y",
  };
  for (const char* input : inputs) {
    runCliCase({input, false, kUsage}, 10, 250.0f);
    runCliCase({input, false, kUsage}, 8, 62.5f);
  }
}

TEST(RxpsTimingCli, LevelOutsideOneToEightAnswersTheLevelRangeText) {
  for (const char* input : {"level 0", "level 9", "level 10", "level 255", "level 256", "level 266", "0", "9", "10", "261",
                            "level 8 preamble 24", "level 8 preamble 0", "level 8 preamble 15", "level 8 preamble 17",
                            "level 0 preamble 16", "level 9 preamble 32", "level 10 preamble 32", "level 5 preamble 272"}) {
    runCliCase({input, false, kLevelRange}, 10, 250.0f);
    runCliCase({input, false, kLevelRange}, 8, 62.5f);
  }
}

TEST(RxpsTimingCli, MaxPresetPreambleErrorsAnswerTheirOwnText) {
  for (const char* input : {"max preamble", "max preamble 24", "max preamble 0", "max preamble x", "max preamble 32 extra",
                            "max preamble -16", "max preamble 4294967312",
                            "max preamble 016", "max preamble 032"}) {   // strikt, leading zeros
    runCliCase({input, false, "ERROR: use max preamble <16|32>"}, 10, 250.0f);
  }
}

TEST(RxpsTimingCli, OverdriveAndRiskyWorkingMaxAreRefusedWithTheirNameOnlyAsExactWords) {
  for (const char* word : {"overdrive", "riskyWorkingMax"}) {
    char expected[96];
    snprintf(expected, sizeof(expected), "ERROR: %s is outside the datasheet timing, not allowed", word);
    runCliCase({word, false, expected}, 10, 250.0f);
    for (const char* tail : {" preamble 32", " preamble 16", " preamble 24", " preamble"}) {
      const std::string input = std::string(word) + tail;
      runCliCase({input.c_str(), false, expected}, 10, 250.0f);
      runCliCase({input.c_str(), false, expected}, 8, 62.5f);
    }
  }
}

TEST(RxpsTimingCli, OutOfRangeManualPeriodsAndTimingFailuresAnswerTheirOwnText) {
  runCliCase({"999 999", false, "ERROR: range is 1000-30000000 us"}, 10, 250.0f);
  runCliCase({"0 0", false, "ERROR: range is 1000-30000000 us"}, 10, 250.0f);
  runCliCase({"1000 1000", false, "ERROR: 1000 1000 is outside the datasheet timing, not allowed"}, 10, 250.0f);
  runCliCase({"12345 23456", false, "ERROR: 12345 23456 is outside the datasheet timing, not allowed"}, 10, 250.0f);
  runCliCase({"65625 60000", false, "ERROR: 65625 60000 is outside the datasheet timing, not allowed"}, 10, 250.0f);
  // exactly the same periods that the CLI used to answer OK for in the fork
  runCliCase({"30016 111507", false, "ERROR: 30016 111507 is outside the datasheet timing, not allowed"}, 8, 62.5f);
}

TEST(RxpsTimingCli, VeryLongInputIsRefusedWithoutOverflow) {
  const std::string letters(200, 'a');
  std::string numbers_build;
  for (int i = 0; i < 100; i++) numbers_build += "1 ";                     // 200 characters of valid looking numbers
  const std::string numbers = numbers_build;
  const std::string blanks = "level 8" + std::string(193, ' ');       // 200 characters, mostly trailing blanks
  const std::string near_limit_letters(127, 'a');                     // the longest input the parser copies (buffer 128)
  const std::string at_limit_letters(128, 'a');
  const std::string long_level = "level " + std::string(300, '0') + "8";
  for (const std::string* input : {&letters, &numbers, &blanks, &near_limit_letters, &at_limit_letters, &long_level}) {
    runCliCase({input->c_str(), false, kUsage}, 10, 250.0f);
  }
}

// Inputs the parser accepts: exactly one space between words, plain decimal numbers without leading zeros, at most four
// words. strikt. The spellings that used to slip through (leading zeros, one trailing blank, a fifth word) are in
// RejectedInputsAnswerTheUsageTextAndLeaveEverythingUntouched.
TEST(RxpsTimingCli, AcceptedSpellingsAndWhatTheyStore) {
  const CliCase cases[] = {
    {"level 8", true, "OK - on,level=8,preamble=0,rx=45235,sleep=31944"},
    {"8", true, "OK - on,level=8,preamble=0,rx=45235,sleep=31944"},
    {"max preamble 16", true, "OK - on,level=8,preamble=16,rx=45235,sleep=31944"},
    {"max preamble 32", true, "OK - on,level=8,preamble=32,rx=45235,sleep=97491"},
    {"level 8 preamble 16", true, "OK - on,level=8,preamble=16,rx=45235,sleep=31944"},
    {"level 8 preamble 32", true, "OK - on,level=8,preamble=32,rx=45235,sleep=97491"},
    {"49485 23456", true, "OK - on,level=0,preamble=0,rx=49485,sleep=23456"},
    {"max", true, "OK - on,level=8,preamble=16,rx=45235,sleep=31944"},
  };
  for (const CliCase& c : cases) runCliCase(c, 10, 250.0f);
}

TEST(RxpsTimingCli, OffKeepsTheStoredIntentAndTheAutoProfileFollowsTheSf) {
  RxPowerSavingConfig config;
  TimingControl control;
  char reply[192];
  ASSERT_TRUE(RXPowerSavingCLI::set("level 5", 10, 250.0f, &config, &control, reply, sizeof(reply)));
  const RxPowerSavingConfig before = config;
  ASSERT_TRUE(RXPowerSavingCLI::set("off", 10, 250.0f, &config, &control, reply, sizeof(reply)));
  EXPECT_EQ(config.enabled, 0);
  EXPECT_EQ(config.level, before.level);
  EXPECT_EQ(config.preamble, before.preamble);
  EXPECT_EQ(config.rx_us, before.rx_us);
  EXPECT_EQ(config.sleep_us, before.sleep_us);
  EXPECT_FALSE(control.requested_enabled);
  char expected[160];
  snprintf(expected, sizeof(expected), "OK - off,level=5,preamble=0,rx=%lu,sleep=%lu",
           (unsigned long)before.rx_us, (unsigned long)before.sleep_us);
  EXPECT_STREQ(reply, expected);

  // the same "level 8" on SF8/BW62.5 is profile 32 (SF <= 8): longer sleep (97491 instead of 31944), same rx window
  runCliCase({"level 8", true, "OK - on,level=8,preamble=0,rx=45235,sleep=97491"}, 8, 62.5f);
}

TEST(RxpsTimingCli, NullAndZeroSizedArgumentsAreRefusedAndATinyReplyBufferDoesNotOverflow) {
  RxPowerSavingConfig config;
  TimingControl control;
  char reply[192];
  const RxPowerSavingConfig before = config;
  EXPECT_FALSE(RXPowerSavingCLI::set(nullptr, 10, 250.0f, &config, &control, reply, sizeof(reply)));
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, nullptr, &control, reply, sizeof(reply)));
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control, nullptr, sizeof(reply)));
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control, reply, 0));
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.enabled, before.enabled);
  EXPECT_EQ(config.level, before.level);

  // A reply buffer too small for the longest OK answer is refused before anything is applied (it used to
  // carry the command out and answer a cut "OK - on").
  char tiny[8];
  memset(tiny, 'x', sizeof(tiny));
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control, tiny, sizeof(tiny)));
  EXPECT_EQ(tiny[0], 0);
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.enabled, before.enabled);
  EXPECT_EQ(config.level, before.level);
  char short_reply[RX_POWERSAVING_CLI_MIN_REPLY - 1];
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control, short_reply, sizeof(short_reply)));
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.level, before.level);
}

TEST(RxpsTimingCli, TheLongestOkAnswerFitsTheSmallestAcceptedReplyBuffer) {
  // the OK format with every field at its widest (set() puts defaults in for out-of-range periods, so it
  // cannot produce these itself): exactly the minimum minus the terminating zero
  char widest[96];
  const int len = snprintf(widest, sizeof(widest), "OK - %s,level=%lu,preamble=%lu,rx=%lu,sleep=%lu", "off",
                           255UL, 255UL, (unsigned long)UINT32_MAX, (unsigned long)UINT32_MAX);
  EXPECT_EQ(len, RX_POWERSAVING_CLI_MIN_REPLY - 1);

  // a set at the minimum size is carried out and answers in full
  RxPowerSavingConfig config;
  config.level = 255;
  config.preamble = 255;
  TimingControl control;
  char reply[RX_POWERSAVING_CLI_MIN_REPLY];
  memset(reply, 'x', sizeof(reply));
  EXPECT_TRUE(RXPowerSavingCLI::set("off", 10, 250.0f, &config, &control, reply, sizeof(reply)));
  char expected[96];
  snprintf(expected, sizeof(expected), "OK - off,level=255,preamble=255,rx=%lu,sleep=%lu",
           (unsigned long)config.rx_us, (unsigned long)config.sleep_us);
  EXPECT_STREQ(reply, expected);
  // the firmware passes 160 bytes (CommonRadioPrefs::handleCommand)
  EXPECT_GE(160, RX_POWERSAVING_CLI_MIN_REPLY);
}
