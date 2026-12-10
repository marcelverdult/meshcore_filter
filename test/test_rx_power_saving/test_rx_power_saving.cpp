// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Jarosław Domański, https://github.com/Dom4n
//
// RXPS: tests for the window calculator and CLI parser.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
// Overview, usage and version history: src/helpers/radiolib/RXPowerSaving.h

#include <gtest/gtest.h>

#include <cstring>
#include <limits>

#include "helpers/radiolib/RXPowerSaving.h"
#include "helpers/radiolib/RXPowerSavingCLI.h"

class FakeRxPowerSavingControl : public RxPowerSavingControl {
public:
  bool accept = true;
  bool set_called = false;
  bool requested_enabled = false;
  uint32_t requested_rx_us = 0;
  uint32_t requested_sleep_us = 0;
  uint8_t level = 0, level_at_apply = 0;
  RxPowerSavingStatus status;

  void setRxPowerSavingLevel(uint8_t value) override { level = value; }

  bool setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) override {
    set_called = true;
    level_at_apply = level;
    requested_enabled = enabled;
    requested_rx_us = rx_us;
    requested_sleep_us = sleep_us;
    return accept;
  }

  RxPowerSavingStatus getRxPowerSavingStatus() const override { return status; }
};

TEST(RxPowerSaving, DefaultsKeepRepeaterDisabledWithBalancedIntent) {
  const RxPowerSavingConfig config;

  EXPECT_EQ(config.enabled, 0);
  EXPECT_EQ(config.level, RX_POWERSAVING_BALANCED_LEVEL);
  EXPECT_EQ(config.preamble, RX_POWERSAVING_PROFILE_PREAMBLE);
  EXPECT_EQ(config.rx_us, RX_POWERSAVING_DEFAULT_RX_US);
  EXPECT_EQ(config.sleep_us, RX_POWERSAVING_DEFAULT_SLEEP_US);
}

TEST(RxPowerSaving, PassesTheLevelBeforeApplyingStoredPeriods) {
  FakeRxPowerSavingControl control;
  RxPowerSavingConfig config;
  config.enabled = 1;
  config.preamble = 32;
  // levels 10 and 9 are gone; 8 and 7 are the valid ones. Level 0 needs manual periods inside the
  // datasheet timing, so they are taken from level 8 / P16 at SF8/BW62.5 (guarded by test_rxps_timing).
  uint32_t manual_rx = 0, manual_sleep = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(8, 8, 62.5f, 16, &manual_rx, &manual_sleep));
  for (uint8_t level : {8, 7, 0}) {
    config.level = level;
    if (level == 0) {
      config.rx_us = manual_rx;
      config.sleep_us = manual_sleep;
    }
    ASSERT_TRUE(applyRxPowerSavingConfig(&config, 8, 62.5f, &control));
    EXPECT_EQ(control.level_at_apply, level);
  }
}

// the old loop passed levels 10 and 9. Now they are refused: the radio is told "off", apply reports false,
// the stored intent (enabled, level) survives so a later fixed config can still be applied.
TEST(RxPowerSaving, StoredLevelsNineAndTenAreRefusedAndTheRadioFallsBack) {
  for (uint8_t level : {10, 9}) {
    FakeRxPowerSavingControl control;
    RxPowerSavingConfig config;
    config.enabled = 1;
    config.preamble = 32;
    config.level = level;
    EXPECT_FALSE(applyRxPowerSavingConfig(&config, 8, 62.5f, &control)) << (int)level;
    EXPECT_TRUE(control.set_called) << (int)level;
    EXPECT_FALSE(control.requested_enabled) << (int)level;   // radio stays in continuous RX
    EXPECT_EQ(config.enabled, 1) << (int)level;
    EXPECT_EQ(config.level, level) << (int)level;
  }
}

TEST(RxPowerSaving, CliPassesTheNewLevelAndZeroForManualPeriods) {
  FakeRxPowerSavingControl control;
  RxPowerSavingConfig config;
  char reply[160];
  // "level 10/9 preamble 32" became "level 8/7 preamble 32"; the manual "30016 111507" (sleep 111507 us is
  // 27 symbols at SF8/BW62.5, far outside the datasheet timing) became "45235 31944", the periods of
  // level 8 / P16 at SF8/BW62.5 (hand-computed in test_rxps_timing, so guarded).
  const struct { const char* command; uint8_t level; } cases[] = {
    {"level 8 preamble 32", 8}, {"level 7 preamble 32", 7},
    {"45235 31944", 0}, {"level 8 preamble 32", 8}, {"off", 8},
  };
  for (auto c : cases) {
    SCOPED_TRACE(c.command);
    ASSERT_TRUE(RXPowerSavingCLI::set(c.command, 8, 62.5f, &config, &control, reply, sizeof(reply)));
    EXPECT_EQ(control.level_at_apply, c.level);
    EXPECT_EQ(config.level, c.level);
  }
}

// the former cases "level 10 preamble 32", "level 9 preamble 32" and "30016 111507" are refused. The level the
// control saw last stays, nothing is handed to the control, the config is untouched.
TEST(RxPowerSaving, CliRefusesLevelNineTenAndOutOfTimingManualPeriodsWithoutTouchingControl) {
  FakeRxPowerSavingControl control;
  RxPowerSavingConfig config;
  char reply[160];
  ASSERT_TRUE(RXPowerSavingCLI::set("level 7 preamble 32", 8, 62.5f, &config, &control, reply, sizeof(reply)));
  const RxPowerSavingConfig before = config;
  const struct { const char* command; const char* error; } cases[] = {
    {"level 10 preamble 32", "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"level 9 preamble 32", "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"30016 111507", "ERROR: 30016 111507 is outside the datasheet timing, not allowed"},
  };
  for (auto c : cases) {
    SCOPED_TRACE(c.command);
    control.set_called = false;
    EXPECT_FALSE(RXPowerSavingCLI::set(c.command, 8, 62.5f, &config, &control, reply, sizeof(reply)));
    EXPECT_STREQ(reply, c.error);
    EXPECT_FALSE(control.set_called);
    EXPECT_EQ(control.level, 7);
    EXPECT_EQ(config.enabled, before.enabled);
    EXPECT_EQ(config.level, before.level);
    EXPECT_EQ(config.preamble, before.preamble);
    EXPECT_EQ(config.rx_us, before.rx_us);
    EXPECT_EQ(config.sleep_us, before.sleep_us);
  }
}

TEST(RxPowerSaving, BaseControlRejectsEnableAndAcceptsContinuousRx) {
  RxPowerSavingControl control;

  EXPECT_FALSE(control.setRxPowerSaving(true, 12345, 23456));
  EXPECT_TRUE(control.setRxPowerSaving(false, 12345, 23456));

  const RxPowerSavingStatus status = control.getRxPowerSavingStatus();
  EXPECT_FALSE(status.supported);
  EXPECT_FALSE(status.armed);
  EXPECT_EQ(status.arm_failures, 0U);
  EXPECT_EQ(status.effective_rx_us, 0U);
  EXPECT_EQ(status.effective_sleep_us, 0U);
}

TEST(RxPowerSaving, ArmRetryStopsAfterThreeFailuresAndSuccessResetsIt) {
  RxPowerSavingArmRetryState retry;

  EXPECT_TRUE(retry.canAttempt());
  for (uint8_t expected = 1; expected <= RX_POWERSAVING_MAX_CONSEC_ARM_FAILURES; expected++) {
    retry.recordFailure();
    EXPECT_EQ(retry.consecutiveFailures(), expected);
  }
  EXPECT_FALSE(retry.canAttempt());

  // Saturate instead of wrapping if a caller records another failure.
  retry.recordFailure();
  EXPECT_EQ(retry.consecutiveFailures(), RX_POWERSAVING_MAX_CONSEC_ARM_FAILURES);

  retry.recordSuccess();
  EXPECT_EQ(retry.consecutiveFailures(), 0);
  EXPECT_TRUE(retry.canAttempt());
}

TEST(RxPowerSaving, ClearingRetryStateGrantsThreeFreshAttempts) {
  RxPowerSavingArmRetryState retry;
  for (uint8_t i = 0; i < RX_POWERSAVING_MAX_CONSEC_ARM_FAILURES; i++) {
    retry.recordFailure();
  }
  ASSERT_FALSE(retry.canAttempt());

  retry.reset();
  EXPECT_TRUE(retry.canAttempt());
  EXPECT_EQ(retry.consecutiveFailures(), 0);
}

TEST(RxPowerSaving, RejectsInvalidProfileInputs) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;

  EXPECT_FALSE(calcRxPowerSavingLevel(0, 10, 250.0f, 16, &rx_us, &sleep_us));
  // 8 is the top of the guarded scale.
  EXPECT_TRUE(calcRxPowerSavingLevel(8, 10, 250.0f, 16, &rx_us, &sleep_us));
  // 9 (overdrive) and 10 (riskyWorkingMax) were accepted here, now refused, outputs untouched.
  rx_us = 111;
  sleep_us = 222;
  EXPECT_FALSE(calcRxPowerSavingLevel(9, 10, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_FALSE(calcRxPowerSavingLevel(10, 10, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_EQ(rx_us, 111U);
  EXPECT_EQ(sleep_us, 222U);
  EXPECT_FALSE(calcRxPowerSavingLevel(11, 10, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_FALSE(calcRxPowerSavingLevel(5, 4, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_FALSE(calcRxPowerSavingLevel(5, 10, 0.0f, 16, &rx_us, &sleep_us));
  EXPECT_FALSE(calcRxPowerSavingLevel(5, 10, 250.0f, 24, &rx_us, &sleep_us));
}

TEST(RxPowerSaving, AcceptsPeriodBoundariesOnly) {
  EXPECT_FALSE(isValidRxPowerSavingPeriod(RX_POWERSAVING_MIN_PERIOD_US - 1));
  EXPECT_TRUE(isValidRxPowerSavingPeriod(RX_POWERSAVING_MIN_PERIOD_US));
  EXPECT_TRUE(isValidRxPowerSavingPeriod(RX_POWERSAVING_MAX_PERIOD_US));
  EXPECT_FALSE(isValidRxPowerSavingPeriod(RX_POWERSAVING_MAX_PERIOD_US + 1));
}

TEST(RxPowerSaving, RepairsInvalidPersistedPeriodsIndependently) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 12345;

  ensureRxPowerSavingDefaults(&rx_us, &sleep_us);
  EXPECT_EQ(rx_us, RX_POWERSAVING_DEFAULT_RX_US);
  EXPECT_EQ(sleep_us, 12345U);

  rx_us = 23456;
  sleep_us = RX_POWERSAVING_MAX_PERIOD_US + 1;
  ensureRxPowerSavingDefaults(&rx_us, &sleep_us);
  EXPECT_EQ(rx_us, 23456U);
  EXPECT_EQ(sleep_us, RX_POWERSAVING_DEFAULT_SLEEP_US);
}

TEST(RxPowerSaving, NormalizesPersistedConfigBeforeApplying) {
  RxPowerSavingConfig config;
  config.enabled = 7;
  config.level = RX_POWERSAVING_BALANCED_LEVEL;   // was 255, which mapped to balanced; 255 is refused now
  config.preamble = 24;
  config.rx_us = 0;
  config.sleep_us = 0;

  ASSERT_TRUE(normalizeRxPowerSavingConfig(&config, 10, 250.0f));

  EXPECT_EQ(config.enabled, 1);
  EXPECT_EQ(config.level, RX_POWERSAVING_BALANCED_LEVEL);
  EXPECT_EQ(config.preamble, RX_POWERSAVING_PROFILE_PREAMBLE);
  EXPECT_EQ(config.rx_us, 49329U);
  EXPECT_EQ(config.sleep_us, 23757U);
}

// the old test expected a stored level 255 to turn into balanced. Past max (8) it is refused and the
// stored values stay as they were (a fork build's overdrive/riskyWorkingMax must never arm).
TEST(RxPowerSaving, NormalizeRefusesStoredLevelsPastMaxAndLeavesTheConfigAlone) {
  for (uint8_t level : {9, 10, 11, 255}) {
    RxPowerSavingConfig config;
    config.enabled = 7;
    config.level = level;
    config.preamble = 24;
    config.rx_us = 0;
    config.sleep_us = 0;
    EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 10, 250.0f)) << (int)level;
    EXPECT_EQ(config.enabled, 7) << (int)level;
    EXPECT_EQ(config.level, level) << (int)level;
    EXPECT_EQ(config.preamble, 24) << (int)level;
    EXPECT_EQ(config.rx_us, 0U) << (int)level;
    EXPECT_EQ(config.sleep_us, 0U) << (int)level;
  }
}

TEST(RxPowerSaving, NumericInputIsStrictDecimal) {
  EXPECT_TRUE(isRxPowerSavingNumeric("0"));
  EXPECT_TRUE(isRxPowerSavingNumeric("123456"));
  EXPECT_FALSE(isRxPowerSavingNumeric(nullptr));
  EXPECT_FALSE(isRxPowerSavingNumeric(""));
  EXPECT_FALSE(isRxPowerSavingNumeric("-1"));
  EXPECT_FALSE(isRxPowerSavingNumeric("1.5"));
  EXPECT_FALSE(isRxPowerSavingNumeric("12x"));
  EXPECT_FALSE(isRxPowerSavingNumeric(" 12"));
}

TEST(RxPowerSaving, CompanionProfileIsBalancedPreambleSixteen) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;

  ASSERT_TRUE(calcRxPowerSavingLevel(RX_POWERSAVING_BALANCED_LEVEL, 10, 250.0f, 16,
                                     &rx_us, &sleep_us));
  EXPECT_EQ(rx_us, 49329U);
  EXPECT_EQ(sleep_us, 23757U);
}

TEST(RxPowerSaving, NamedProfilesSitWhereTheScaleSaysTheyDo) {
  EXPECT_EQ(RX_POWERSAVING_CONSERVATIVE_LEVEL, 3);
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_CONSERVATIVE_LEVEL, 16), 13.0f);
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_CONSERVATIVE_LEVEL, 32), 16.0f);
  EXPECT_EQ(RX_POWERSAVING_BALANCED_LEVEL, 6);
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_BALANCED_LEVEL, 16), 10.0f);
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_BALANCED_LEVEL, 32), 10.0f);
  // The floor is shared by both profiles, and is what makes a level mean the
  // same geometry on an SX126x and an LR11x0.
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_MAX_LEVEL, 16),
            RX_POWERSAVING_MIN_CATCH_SYMBOLS);
  EXPECT_EQ(rxPowerSavingLevelCatch(RX_POWERSAVING_MAX_LEVEL, 32),
            RX_POWERSAVING_MIN_CATCH_SYMBOLS);
  EXPECT_EQ(RX_POWERSAVING_PROFILE_PREAMBLE, 16);

  // Margins fall monotonically and end at zero; nothing outside the guarded
  // scale reports one.
  for (uint8_t lv = 2; lv <= RX_POWERSAVING_GUARDED_LEVELS; lv++) {
    EXPECT_LT(rxPowerSavingLevelCatch(lv, 16), rxPowerSavingLevelCatch(lv - 1, 16));
    EXPECT_LT(rxPowerSavingLevelCatch(lv, 32), rxPowerSavingLevelCatch(lv - 1, 32));
  }
  // RX_POWERSAVING_OVERDRIVE_LEVEL is gone; the literal 9 stands for it, level 10 likewise.
  EXPECT_EQ(rxPowerSavingLevelCatch(9, 16), 0.0f);
  EXPECT_EQ(rxPowerSavingLevelCatch(10, 32), 0.0f);
  EXPECT_EQ(rxPowerSavingLevelCatch(0, 16), 0.0f);
}

TEST(RxPowerSaving, HigherLevelTradesListenTimeForSleepTime) {
  uint32_t conservative_rx_us = 0;
  uint32_t conservative_sleep_us = 0;
  uint32_t aggressive_rx_us = 0;
  uint32_t aggressive_sleep_us = 0;

  ASSERT_TRUE(calcRxPowerSavingLevel(1, 10, 250.0f, 16,
                                     &conservative_rx_us, &conservative_sleep_us));
  // the aggressive end is level 8 (max), level 10 does not exist
  ASSERT_TRUE(calcRxPowerSavingLevel(8, 10, 250.0f, 16,
                                     &aggressive_rx_us, &aggressive_sleep_us));
  EXPECT_GT(conservative_rx_us, aggressive_rx_us);
  EXPECT_LT(conservative_sleep_us, aggressive_sleep_us);
}

TEST(RxPowerSaving, AutoPreambleTracksSpreadingFactor) {
  EXPECT_EQ(rxPowerSavingPreambleForSF(7), 32);
  EXPECT_EQ(rxPowerSavingPreambleForSF(8), 32);
  EXPECT_EQ(rxPowerSavingPreambleForSF(9), 16);
  EXPECT_EQ(rxPowerSavingPreambleForSF(12), 16);
}

TEST(RxPowerSaving, LevelIntentRetunesAfterRadioChange) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;

  ASSERT_TRUE(recalcRxPowerSavingFromLevel(5, 8, 62.5f, 16, &rx_us, &sleep_us));
  uint32_t old_rx_us = rx_us;
  uint32_t old_sleep_us = sleep_us;

  ASSERT_TRUE(recalcRxPowerSavingFromLevel(5, 9, 62.5f, 16, &rx_us, &sleep_us));
  // Sleep is pure symbols, so it doubles with the symbol time. The listen
  // window no longer does: the SetRxDutyCycle timer guard adds half of the
  // sleep->RX transition, which is a fixed number of microseconds and does not
  // scale with SF. So the window grows, but by less than a factor of two.
  EXPECT_NEAR((double)sleep_us, (double)old_sleep_us * 2.0, 32.0);
  EXPECT_GT(rx_us, old_rx_us);
  EXPECT_LT((double)rx_us, (double)old_rx_us * 2.0);
}

TEST(RxPowerSaving, AutomaticPreambleRetunesAcrossSfBoundary) {
  uint32_t automatic_rx_us = 0;
  uint32_t automatic_sleep_us = 0;
  uint32_t explicit_rx_us = 0;
  uint32_t explicit_sleep_us = 0;

  ASSERT_TRUE(recalcRxPowerSavingFromLevel(5, 8, 250.0f, 0,
                                           &automatic_rx_us, &automatic_sleep_us));
  ASSERT_TRUE(calcRxPowerSavingLevel(5, 8, 250.0f, 32,
                                     &explicit_rx_us, &explicit_sleep_us));
  EXPECT_EQ(automatic_rx_us, explicit_rx_us);
  EXPECT_EQ(automatic_sleep_us, explicit_sleep_us);

  ASSERT_TRUE(recalcRxPowerSavingFromLevel(5, 9, 250.0f, 0,
                                           &automatic_rx_us, &automatic_sleep_us));
  ASSERT_TRUE(calcRxPowerSavingLevel(5, 9, 250.0f, 16,
                                     &explicit_rx_us, &explicit_sleep_us));
  EXPECT_EQ(automatic_rx_us, explicit_rx_us);
  EXPECT_EQ(automatic_sleep_us, explicit_sleep_us);
}

TEST(RxPowerSaving, ManualTimingsAreNotRetuned) {
  uint32_t rx_us = 12345;
  uint32_t sleep_us = 23456;

  EXPECT_FALSE(recalcRxPowerSavingFromLevel(0, 10, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_EQ(rx_us, 12345U);
  EXPECT_EQ(sleep_us, 23456U);
}

TEST(RxPowerSavingCLI, AppliesNamedAndManualProfiles) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  char reply[192];

  ASSERT_TRUE(RXPowerSavingCLI::set("conservative", 10, 250.0f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_EQ(config.level, 3);
  EXPECT_EQ(config.preamble, 16);

  ASSERT_TRUE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_TRUE(control.set_called);
  EXPECT_TRUE(control.requested_enabled);
  EXPECT_EQ(config.enabled, 1);
  EXPECT_EQ(config.level, RX_POWERSAVING_BALANCED_LEVEL);
  EXPECT_EQ(config.level, 6);
  EXPECT_EQ(config.preamble, RX_POWERSAVING_PROFILE_PREAMBLE);
  EXPECT_EQ(config.rx_us, 49329U);
  EXPECT_EQ(config.sleep_us, 23757U);

  control.set_called = false;
  // "12345 23456" at SF10/BW250 is outside the datasheet timing (2*rx + sleep = 45531 us against the 119808 us a
  // 16-symbol preamble plus header needs) and is refused, see test_rxps_timing. "49485 23456" is the smallest
  // rx for that sleep that meets the timer condition (3167 ticks).
  ASSERT_TRUE(RXPowerSavingCLI::set("49485 23456", 10, 250.0f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_TRUE(control.set_called);
  EXPECT_EQ(config.level, 0);
  EXPECT_EQ(config.preamble, 0);
  EXPECT_EQ(config.rx_us, 49485U);
  EXPECT_EQ(config.sleep_us, 23456U);
}

TEST(RxPowerSavingCLI, StoresAutomaticPreambleIntentForLevel) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  char reply[192];

  ASSERT_TRUE(RXPowerSavingCLI::set("level 5", 8, 250.0f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_EQ(config.level, 5);
  EXPECT_EQ(config.preamble, 0);

  uint32_t expected_rx_us = 0;
  uint32_t expected_sleep_us = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(5, 8, 250.0f, 32,
                                     &expected_rx_us, &expected_sleep_us));
  EXPECT_EQ(config.rx_us, expected_rx_us);
  EXPECT_EQ(config.sleep_us, expected_sleep_us);
}

TEST(RxPowerSavingCLI, DoesNotPersistRejectedOrInvalidChanges) {
  RxPowerSavingConfig config;
  RxPowerSavingConfig original = config;
  FakeRxPowerSavingControl control;
  char reply[192];

  EXPECT_FALSE(RXPowerSavingCLI::set("level 0", 10, 250.0f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_EQ(config.enabled, original.enabled);
  EXPECT_EQ(config.level, original.level);
  // the range text lost "overdrive|riskyWorkingMax" and ends at 8
  EXPECT_STREQ(reply, "ERROR: level range is 1-8 (or max); preamble is 16 or 32");

  control.accept = false;
  EXPECT_FALSE(RXPowerSavingCLI::set("balanced", 10, 250.0f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_EQ(config.enabled, original.enabled);
  EXPECT_EQ(config.level, original.level);
  EXPECT_STREQ(reply, "ERROR: RX powersaving unsupported");
}

TEST(RxPowerSavingCLI, RejectsValuesBeforeNarrowingOrOverflow) {
  RxPowerSavingConfig config;
  const RxPowerSavingConfig original = config;
  FakeRxPowerSavingControl control;
  char reply[192];

  const char* invalid_values[] = {
    "261",                         // used to alias to level 5 after uint8_t truncation
    "level 266",                   // used to alias to level 10
    "level 5 preamble 272",        // used to alias to preamble 16
    "4294967296 1000",             // one above UINT32_MAX
    "999999999999999999999999999", // must not wrap during parsing
  };

  for (const char* value : invalid_values) {
    control.set_called = false;
    EXPECT_FALSE(RXPowerSavingCLI::set(value, 10, 250.0f, &config, &control,
                                       reply, sizeof(reply))) << value;
    EXPECT_FALSE(control.set_called) << value;
    EXPECT_EQ(config.enabled, original.enabled) << value;
    EXPECT_EQ(config.level, original.level) << value;
    EXPECT_EQ(config.preamble, original.preamble) << value;
    EXPECT_EQ(config.rx_us, original.rx_us) << value;
    EXPECT_EQ(config.sleep_us, original.sleep_us) << value;
  }
}

TEST(RxPowerSavingCLI, DisablingKeepsTimingIntent) {
  RxPowerSavingConfig config;
  config.enabled = 1;
  config.level = 7;
  config.preamble = 32;
  config.rx_us = 34567;
  config.sleep_us = 45678;
  FakeRxPowerSavingControl control;
  char reply[192];

  ASSERT_TRUE(RXPowerSavingCLI::set("off", 10, 250.0f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_FALSE(control.requested_enabled);
  EXPECT_EQ(config.enabled, 0);
  EXPECT_EQ(config.level, 7);
  EXPECT_EQ(config.preamble, 32);
  EXPECT_EQ(config.rx_us, 34567U);
  EXPECT_EQ(config.sleep_us, 45678U);
}

TEST(RxPowerSavingCLI, FormatsDesiredAndEffectiveStateSeparately) {
  RxPowerSavingConfig config;
  config.enabled = 1;
  FakeRxPowerSavingControl control;
  control.status = {true, false, -706, 2, 0, 0};
  char reply[192];

  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));

  EXPECT_NE(std::strstr(reply, "desired=on,effective=continuous,supported=yes"), nullptr);
  EXPECT_NE(std::strstr(reply, "err=-706,fail=2"), nullptr);
  EXPECT_EQ(std::strstr(reply, "erx="), nullptr);   // nothing armed, nothing to report
}

TEST(RxPowerSavingCLI, ReportsClampedPeriodsOnlyWhenTheyDiffer) {
  RxPowerSavingConfig config;
  config.enabled = 1;
  FakeRxPowerSavingControl control;
  char reply[192];

  // driver armed exactly what was asked for -> no extra fields
  control.status = {true, true, 0, 0, config.rx_us, config.sleep_us};
  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));
  EXPECT_NE(std::strstr(reply, "effective=armed"), nullptr);
  EXPECT_EQ(std::strstr(reply, "erx="), nullptr);

  // driver had to stretch the RX window -> surface the real values
  control.status = {true, true, 0, 0, config.rx_us + 4000, config.sleep_us};
  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));
  EXPECT_NE(std::strstr(reply, "erx=69625,eslp=60000"), nullptr);
}

TEST(RxPowerSavingCLI, GetDoesNotMutateStoredConfig) {
  RxPowerSavingConfig config;
  config.rx_us = 0;         // invalid, e.g. from an older persisted prefs file
  config.sleep_us = 999;
  FakeRxPowerSavingControl control;
  char reply[192];

  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));

  EXPECT_EQ(config.rx_us, 0U);
  EXPECT_EQ(config.sleep_us, 999U);
}


int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// Measured on SX1262 at SF6/BW62.5: the P16 profile's own sleep is below the
// driver's arming floor on levels 1-5 (and on levels 1-2 at SF7), where
// startReceiveDutyCycle answers -708 and the wrapper falls back to continuous
// RX while the config still reports power saving as on.
TEST(RxPowerSaving, ShortSleepIsRaisedToTheArmingFloor) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;

  // SF6/BW62.5: level 1 of the P16 profile asks for 2 symbols = 2048 us.
  ASSERT_TRUE(calcRxPowerSavingLevel(1, 6, 62.5f, 16, &rx_us, &sleep_us));
  EXPECT_EQ(sleep_us, RX_POWERSAVING_MIN_SLEEP_US);
  // Raising it must not break capture: the budget is preamble - cost symbols.
  EXPECT_LE(sleep_us, (uint32_t)((16.0f - RX_POWERSAVING_CAPTURE_COST_SYMBOLS) * 1024.0f));

  // Only level 2 still lands under the floor. Before MC_TCXO_DELAY_US dropped
  // the transition from 6000 to 2600 us the floor was 6250 us and swallowed
  // levels 2-6 as well, so most of the 16-symbol ladder collapsed onto one
  // point at SF6 - the node quietly slept longer, and caught fewer symbols,
  // than the level it was set to promised.
  for (uint8_t lv = 2; lv <= 2; lv++) {
    uint32_t rx_n = 0;
    uint32_t sleep_n = 0;
    ASSERT_TRUE(calcRxPowerSavingLevel(lv, 6, 62.5f, 16, &rx_n, &sleep_n)) << (int)lv;
    EXPECT_EQ(sleep_n, RX_POWERSAVING_MIN_SLEEP_US) << (int)lv;
    EXPECT_EQ(rx_n, rx_us) << (int)lv;
  }

  // Level 4 sleeps 3.8 symbols, which now fits above the floor, so it gets its
  // own point and saves more power than the collapsed ones.
  uint32_t rx5_us = 0;
  uint32_t sleep5_us = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(4, 6, 62.5f, 16, &rx5_us, &sleep5_us));
  EXPECT_GT(sleep5_us, RX_POWERSAVING_MIN_SLEEP_US);
  EXPECT_LT((double)rx5_us / (rx5_us + sleep5_us),
            (double)rx_us / (rx_us + sleep_us));
}

TEST(RxPowerSaving, RejectsProfilesWhoseFloorWouldBreakCapture) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;

  // SF6/BW250: the symbol is 256 us, so the whole P16 capture budget is
  // 10 symbols = 2560 us - under the arming floor. No level can duty cycle
  // here, and the caller has to hear that rather than get a silent fallback.
  //
  // This used to be SF7/BW250, which the lower transition has since brought
  // within reach: its budget is 5120 us against a floor that fell from 6250 to
  // 2850, so the whole P16 ladder became armable there. The refusal path still
  // needs a setting that is genuinely out of reach, so the example moved down
  // one SF rather than away.
  EXPECT_FALSE(calcRxPowerSavingLevel(1, 6, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_FALSE(calcRxPowerSavingLevel(RX_POWERSAVING_MAX_LEVEL, 6, 250.0f, 16,
                                     &rx_us, &sleep_us));

  // The P32 profile has 26 symbols of budget at the same setting and survives.
  EXPECT_TRUE(calcRxPowerSavingLevel(1, 6, 250.0f, 32, &rx_us, &sleep_us));
  EXPECT_GE(sleep_us, RX_POWERSAVING_MIN_SLEEP_US);

  // And the setting that moved: SF7/BW250 with P16 now arms on every level.
  EXPECT_TRUE(calcRxPowerSavingLevel(1, 7, 250.0f, 16, &rx_us, &sleep_us));
  EXPECT_TRUE(calcRxPowerSavingLevel(RX_POWERSAVING_MAX_LEVEL, 7, 250.0f, 16,
                                     &rx_us, &sleep_us));
}

TEST(RxPowerSaving, TransitionTimeComesFromTheRadioLikeCaptureCost) {
  class SlowTcxoControl : public RxPowerSavingControl {
  public:
    uint32_t rxPowerSavingTransitionUs() const override { return 11750; }
  } slow;

  EXPECT_EQ(rxPowerSavingTransition(nullptr), RX_POWERSAVING_TRANSITION_US);
  EXPECT_EQ(rxPowerSavingTransition(&slow), 11750u);

  // SF7 rather than SF6: a 12 ms floor does not fit inside the 10-symbol
  // capture budget of a 1024 us symbol, which is the rejection case above.
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(1, 7, 62.5f, 16, &rx_us, &sleep_us,
                                     RX_POWERSAVING_CAPTURE_COST_SYMBOLS,
                                     rxPowerSavingTransition(&slow)));
  // Floor is transition + margin, snapped to a whole 15.625 us tick.
  EXPECT_GE(sleep_us, 12000u);
  EXPECT_LT(sleep_us, 12020u);
}

TEST(RxPowerSavingCLI, ReportsWhenNoLevelCanDutyCycleAtThisRadioSetting) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  char reply[160];

  // SF6/BW250 with the P16 profile: nothing between the arming floor and the
  // capture budget, so the level must be refused with a message that names the
  // real reason instead of blaming the level range.
  EXPECT_FALSE(RXPowerSavingCLI::set("level 5 preamble 16", 6, 250.0f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_NE(strstr(reply, "SF/BW"), nullptr);
  EXPECT_TRUE(control.set_called);
  EXPECT_FALSE(control.requested_enabled);
  EXPECT_EQ(config.enabled, 0);
}

// SX1261/2 datasheet, SetRxDutyCycle: on preamble detection the radio restarts
// its timer with 2*rxPeriod + sleepPeriod and requires
//     Tpreamble + Theader <= 2 * rxPeriod + sleepPeriod
// The SX1262 wrapper separately adjusts R for the measured timer quirk.
TEST(RxPowerSaving, GuardedLevelsSatisfyTheNominalDutyCycleTimerCondition) {
  const uint8_t sfs[] = {6, 7, 8, 10, 12};
  const float bws[] = {62.5f, 250.0f};
  const uint8_t preambles[] = {16, 32};

  for (uint8_t sf : sfs) {
    for (float bw : bws) {
      for (uint8_t preamble : preambles) {
        for (uint8_t level = 1; level <= RX_POWERSAVING_GUARDED_LEVELS; level++) {
          uint32_t rx_us = 0;
          uint32_t sleep_us = 0;
          if (!calcRxPowerSavingLevel(level, sf, bw, preamble, &rx_us, &sleep_us)) {
            continue;   // rejected outright; nothing is armed, nothing to check
          }
          const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
          const float sync = sf <= 6 ? RX_POWERSAVING_SYNC_SYMBOLS_LOW_SF
                                     : RX_POWERSAVING_SYNC_SYMBOLS;
          const float need =
              ((float)preamble + sync + RX_POWERSAVING_HEADER_SYMBOLS) * symbol_us;
          // Compare on the register values the radio really runs, not on the
          // microseconds we asked for: the driver truncates to 15.625 us ticks.
          const uint32_t rx_ticks = (rx_us * 8) / 125;
          const uint32_t sleep_ticks =
              ((sleep_us - RX_POWERSAVING_TRANSITION_US) * 8) / 125;
          const float restarted = (2.0f * rx_ticks + sleep_ticks) * 15.625f;
          EXPECT_GE(restarted, need)
              << "SF" << (int)sf << " BW" << bw << " P" << (int)preamble
              << " level " << (int)level;
          // And the periods handed out must themselves be whole ticks, so the
          // CLI reports what the hardware runs.
          EXPECT_EQ((rx_ticks * 125 + 7) / 8, rx_us);
        }
      }
    }
  }
}

// levels 9 (overdrive) and 10 (riskyWorkingMax) are not ported. The former "OverdriveIsTheMeasuredGeometryAtEverySf"
// test now states the refusal at every SF and both profiles; outputs stay untouched.
TEST(RxPowerSaving, OverdriveIsRefusedAtEverySf) {
  const uint8_t sfs[] = {6, 7, 8, 10};
  for (uint8_t sf : sfs) {
    for (uint8_t preamble : {16, 32}) {
      for (uint8_t level : {9, 10}) {
        uint32_t rx_us = 111;
        uint32_t sleep_us = 222;
        EXPECT_FALSE(calcRxPowerSavingLevel(level, sf, 62.5f, preamble, &rx_us, &sleep_us))
            << "SF" << (int)sf << " P" << (int)preamble << " L" << (int)level;
        EXPECT_FALSE(recalcRxPowerSavingFromLevel(level, sf, 62.5f, preamble, &rx_us, &sleep_us))
            << "SF" << (int)sf << " P" << (int)preamble << " L" << (int)level;
        EXPECT_EQ(rx_us, 111U);
        EXPECT_EQ(sleep_us, 222U);
      }
    }
  }
}

// the former "OverdriveDeliberatelyBreaksTheTimerCondition" proved that level 9 sat outside the datasheet rule.
// Now the rule has no exception: level 9 is refused, and the top of the scale (level 8) satisfies the timer condition.
TEST(RxPowerSaving, TopOfTheScaleSatisfiesTheTimerConditionAndOverdriveDoesNotExist) {
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;
  EXPECT_FALSE(calcRxPowerSavingLevel(9, 6, 62.5f, 32, &rx_us, &sleep_us));

  const float symbol_us = (1000.0f * 64.0f) / 62.5f;
  const float need = (32.0f + RX_POWERSAVING_SYNC_SYMBOLS_LOW_SF +
                      RX_POWERSAVING_HEADER_SYMBOLS) * symbol_us;
  uint32_t g_rx = 0;
  uint32_t g_sleep = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(RX_POWERSAVING_MAX_LEVEL, 6, 62.5f, 32, &g_rx, &g_sleep));
  const uint32_t g_rx_ticks = (g_rx * 8) / 125;
  const uint32_t g_sleep_ticks = ((g_sleep - RX_POWERSAVING_TRANSITION_US) * 8) / 125;
  EXPECT_GE((2.0f * g_rx_ticks + g_sleep_ticks) * RX_POWERSAVING_TICK_US, need);
  // stage 9/10 not ported: the old "EXPECT_LT(rx_us, g_rx)" (overdrive listens less than max) is dropped.
}

TEST(RxPowerSaving, CalculatorLeavesChipSpecificTickAdjustmentsToTheWrapper) {
  // this test used overdrive (8 symbols window, tick 320 at a 625 us symbol). Level 8 (max) replaces it: SF6/BW102.4
  // has a 625 us symbol. P32, level 8: sleep = 23.8 symbols = 14875 us; the calculator lands on rx = 8625 us =
  // 552 ticks (R%64 = 40, not the SX1262 workaround remainder 1). The shared calculator must not apply SX1262's
  // timer workaround to other radios. Hand-computed: need = (32 + 6.25 + 8 + 1) * 625 = 29531.25 us,
  // programmed sleep 786 ticks = 12281.25 us, min rx = (29531.25 - 12281.25) / 2 = 8625 us exactly on tick 552.
  uint32_t rx_us = 0;
  uint32_t sleep_us = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(RX_POWERSAVING_MAX_LEVEL, 6, 102.4f, 32,
                                     &rx_us, &sleep_us));
  EXPECT_EQ((rx_us * 8) / 125, 552u);
  EXPECT_EQ(rx_us, 8625u);
  EXPECT_NE(((rx_us * 8) / 125) % 64, 1u);

  // SF6/BW51.2: 1250 us symbol, need 59062.5 us, rx 15969 us = 1022 ticks (R%64 = 62).
  ASSERT_TRUE(calcRxPowerSavingLevel(RX_POWERSAVING_MAX_LEVEL, 6, 51.2f, 32,
                                     &rx_us, &sleep_us));
  EXPECT_EQ((rx_us * 8) / 125, 1022u);
  EXPECT_EQ(rx_us, 15969u);
}

// "overdrive" and "riskyWorkingMax" are refused with "ERROR: <word> is outside the datasheet timing, not allowed"
// (also with " preamble N"); the tests that selected them now check the refusal. `max` and `level 8` are unchanged.
TEST(RxPowerSavingCLI, OverdriveAndMaxPresetsSelectTheRightLevels) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  char reply[160];

  // `max` is the top of the guarded scale, and like every named preset it
  // assumes a 16-symbol sender, so at SF<=8 it is deliberately less economical
  // than `level 8`, which follows the SF onto the 32-symbol profile.
  ASSERT_TRUE(RXPowerSavingCLI::set("max", 8, 62.5f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_EQ(config.level, RX_POWERSAVING_MAX_LEVEL);
  EXPECT_EQ(config.level, 8);
  EXPECT_EQ(rxPowerSavingLevelCatch(config.level, 16), RX_POWERSAVING_MIN_CATCH_SYMBOLS);
  EXPECT_EQ(config.preamble, 16);
  EXPECT_EQ(strstr(reply, "overdrive"), nullptr);
  const uint32_t max_rx = config.rx_us;
  const uint32_t max_sleep = config.sleep_us;

  ASSERT_TRUE(RXPowerSavingCLI::set("level 8", 8, 62.5f, &config, &control,
                                    reply, sizeof(reply)));
  EXPECT_EQ(config.preamble, 0);
  EXPECT_LT((double)config.rx_us / (config.rx_us + config.sleep_us),
            (double)max_rx / (max_rx + max_sleep));

  // `overdrive` (one step past max) is refused; config, level and control stay as `level 8` left them.
  const RxPowerSavingConfig before = config;
  control.set_called = false;
  EXPECT_FALSE(RXPowerSavingCLI::set("overdrive", 8, 62.5f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: overdrive is outside the datasheet timing, not allowed");
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.enabled, before.enabled);
  EXPECT_EQ(config.level, before.level);
  EXPECT_EQ(config.preamble, before.preamble);
  EXPECT_EQ(config.rx_us, before.rx_us);
  EXPECT_EQ(config.sleep_us, before.sleep_us);

  // get() has no "(overdrive)" suffix any more.
  control.status.supported = true;
  control.status.armed = true;
  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));
  EXPECT_EQ(strstr(reply, "(overdrive)"), nullptr);
  EXPECT_NE(strstr(reply, "level=8,catch="), nullptr);

  // `max` still takes an explicit preamble, which is how the 32-symbol profile is reached; `overdrive preamble N`
  // is refused with the same error whatever N is (also the invalid 24).
  EXPECT_FALSE(RXPowerSavingCLI::set("overdrive preamble 32", 8, 62.5f, &config,
                                     &control, reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: overdrive is outside the datasheet timing, not allowed");
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.level, 8);
  EXPECT_EQ(config.preamble, 0);
  ASSERT_TRUE(RXPowerSavingCLI::set("max preamble 32", 8, 62.5f, &config,
                                    &control, reply, sizeof(reply)));
  EXPECT_EQ(config.level, RX_POWERSAVING_MAX_LEVEL);
  EXPECT_EQ(config.preamble, 32);

  EXPECT_FALSE(RXPowerSavingCLI::set("overdrive preamble 24", 8, 62.5f, &config,
                                     &control, reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: overdrive is outside the datasheet timing, not allowed");
  EXPECT_FALSE(RXPowerSavingCLI::set("max preamble", 8, 62.5f, &config,
                                     &control, reply, sizeof(reply)));
  EXPECT_FALSE(RXPowerSavingCLI::set("level 11", 8, 62.5f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_EQ(config.level, RX_POWERSAVING_MAX_LEVEL);
  EXPECT_EQ(config.preamble, 32);
}

// was "RiskyWorkingMaxIsTheMeasuredEdgeAndCostsDelivery" (levels 9/10 geometry at SF8/BW62.5). The levels are not
// ported; calc/recalc refuse them, so there is no geometry to measure. The lost delivery of the old edge
// is the reason: sleep beyond the capture budget (preamble - 6 symbols) loses packets, and no level 1-8 does that.
TEST(RxPowerSaving, RiskyWorkingMaxIsRefusedAndNoGuardedLevelSleepsBeyondTheCaptureBudget) {
  const float symbol_us = (1000.0f * 256.0f) / 62.5f;   // SF8 / BW62.5
  uint32_t rx = 111;
  uint32_t sleep = 222;
  EXPECT_FALSE(calcRxPowerSavingLevel(10, 8, 62.5f, 32, &rx, &sleep));
  EXPECT_FALSE(calcRxPowerSavingLevel(10, 8, 62.5f, 16, &rx, &sleep));
  EXPECT_EQ(rx, 111U);
  EXPECT_EQ(sleep, 222U);

  for (uint8_t preamble : {16, 32}) {
    for (uint8_t level = 1; level <= RX_POWERSAVING_GUARDED_LEVELS; level++) {
      ASSERT_TRUE(calcRxPowerSavingLevel(level, 8, 62.5f, preamble, &rx, &sleep));
      EXPECT_LE(sleep / symbol_us, (float)preamble - RX_POWERSAVING_CAPTURE_COST_SYMBOLS)
          << "P" << (int)preamble << " L" << (int)level;
    }
  }
}

// was "RiskyWorkingMaxUsesOneNameEverywhere" (the name, its preamble form and the "(riskyWorkingMax)" suffix).
// The name is refused, the preamble form too, and the lowercase spelling stays an ordinary usage error.
TEST(RxPowerSavingCLI, RiskyWorkingMaxUsesOneNameEverywhere) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  char reply[160];

  ASSERT_TRUE(RXPowerSavingCLI::set("level 8", 8, 62.5f, &config, &control, reply, sizeof(reply)));
  const RxPowerSavingConfig before = config;
  control.set_called = false;

  EXPECT_FALSE(RXPowerSavingCLI::set("riskyWorkingMax", 8, 62.5f, &config,
                                     &control, reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: riskyWorkingMax is outside the datasheet timing, not allowed");
  EXPECT_FALSE(RXPowerSavingCLI::set("riskyWorkingMax preamble 32", 8, 62.5f,
                                     &config, &control, reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: riskyWorkingMax is outside the datasheet timing, not allowed");
  EXPECT_FALSE(RXPowerSavingCLI::set("riskyworkingmax", 8, 62.5f, &config, &control,
                                     reply, sizeof(reply)));
  EXPECT_STREQ(reply, "ERROR: use off|on|conservative|balanced|max|level <1-8> [preamble 16|32]|<rx_us> <sleep_us>");
  EXPECT_FALSE(control.set_called);
  EXPECT_EQ(config.enabled, before.enabled);
  EXPECT_EQ(config.level, before.level);
  EXPECT_EQ(config.preamble, before.preamble);
  EXPECT_EQ(config.rx_us, before.rx_us);
  EXPECT_EQ(config.sleep_us, before.sleep_us);

  // get() has no "(riskyWorkingMax)" suffix any more
  control.status.supported = true;
  control.status.armed = true;
  RXPowerSavingCLI::get(&config, &control, 10, 250.0f, reply, sizeof(reply));
  EXPECT_EQ(strstr(reply, "(riskyWorkingMax)"), nullptr);
}

// The whole point of the scale: level N means "a sender's preamble may be N
// symbols shorter than this profile assumes and still be caught". That has to
// hold on every SF, bandwidth and profile, because being dimensionless is the
// reason the scale is expressed this way rather than in microseconds or in
// milliamperes - both of which differ per board.
TEST(RxPowerSaving, EveryGuardedLevelDeliversTheMarginItPromises) {
  const uint8_t sfs[] = {7, 8, 9, 10, 12};
  const float bws[] = {62.5f, 125.0f, 250.0f};
  const uint8_t preambles[] = {16, 32};

  for (uint8_t sf : sfs) {
    for (float bw : bws) {
      for (uint8_t preamble : preambles) {
        for (uint8_t level = 1; level <= RX_POWERSAVING_GUARDED_LEVELS; level++) {
          uint32_t rx_us = 0;
          uint32_t sleep_us = 0;
          if (!calcRxPowerSavingLevel(level, sf, bw, preamble, &rx_us, &sleep_us)) {
            continue;   // rejected outright, nothing to check
          }
          if (sleep_us == RX_POWERSAVING_MIN_SLEEP_US) {
            continue;   // the floor ate the margin; reported by the CLI, not a bug
          }
          const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
          const float caught = (float)preamble - (float)sleep_us / symbol_us;
          // The delivered catch is the ladder value plus the capture margin pad.
          EXPECT_NEAR(caught,
                      rxPowerSavingLevelCatch(level, preamble) + RX_POWERSAVING_MARGIN_PAD_SYMBOLS,
                      0.05f)
              << "SF" << (int)sf << " BW" << bw << " P" << (int)preamble
              << " level " << (int)level;
        }
      }
    }
  }
}

TEST(RxPowerSaving, ALevelMeansTheSameGeometryOnBothRadioFamilies) {
  // This is what the catch scale buys that the old margin scale could not: the
  // capture cost is no longer part of the arithmetic, so a level produces the
  // same periods whether the driver declares 6 symbols (SX126x) or 8 (LR11x0).
  // Before, the same level number meant two different sleeps on the two chips.
  for (uint8_t level = 1; level <= RX_POWERSAVING_GUARDED_LEVELS; level++) {
    for (uint8_t preamble : {16, 32}) {
      uint32_t rx_sx = 0, sleep_sx = 0, rx_lr = 0, sleep_lr = 0;
      ASSERT_TRUE(calcRxPowerSavingLevel(level, 8, 62.5f, preamble, &rx_sx, &sleep_sx,
                                         RX_POWERSAVING_CAPTURE_COST_SYMBOLS));
      ASSERT_TRUE(calcRxPowerSavingLevel(level, 8, 62.5f, preamble, &rx_lr, &sleep_lr,
                                         RX_POWERSAVING_CAPTURE_COST_SYMBOLS_LR11X0));
      EXPECT_EQ(sleep_sx, sleep_lr) << "level " << (int)level << " P" << (int)preamble;
      EXPECT_EQ(rx_sx, rx_lr) << "level " << (int)level << " P" << (int)preamble;
    }
  }
}

TEST(RxPowerSaving, FailedNormalizationCannotAcceptStalePeriods) {
  RxPowerSavingConfig config;
  config.enabled = 1;
  const auto before = config;
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 6, 250));
  EXPECT_EQ(before.rx_us, config.rx_us);
  EXPECT_EQ(before.sleep_us, config.sleep_us);
  EXPECT_EQ(1, config.enabled);
}
TEST(RxPowerSaving, RejectsNonFiniteAndExtremeBandwidthBeforeIntegerConversion) {
  RxPowerSavingConfig config;
  for (float bw : {0.0f, -1.0f, 1.0e-30f, std::numeric_limits<float>::infinity(),
                   std::numeric_limits<float>::quiet_NaN()}) {
    EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 8, bw));
  }
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 4, 62.5f));
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 13, 62.5f));
}
TEST(RxPowerSaving, NormalizePreservesManualTimingsAcrossRadioChanges) {
  RxPowerSavingConfig config;
  // 12345/23456 over SF 6, 8, 12 at BW250 is outside the datasheet timing at every one of them. The periods are
  // now 57719/7000 us over SF 8, 9, 10 at BW250 (sleep 7000 us fits the 7.8 symbol limit and the 2850 us floor of
  // SF8 and above; rx 57719 us = 3694 ticks meets the SF10 timer condition, the hardest of the three).
  config.enabled = 1; config.level = 0; config.rx_us = 57719; config.sleep_us = 7000;
  for (uint8_t sf : {8, 9, 10}) {
    ASSERT_TRUE(normalizeRxPowerSavingConfig(&config, sf, 250)) << (int)sf;
    EXPECT_EQ(57719U, config.rx_us); EXPECT_EQ(7000U, config.sleep_us);
  }
  // SF6/SF12 at BW250: not valid for these periods (SF6: sleep above 7.8 symbols * 256 us; SF12: the timer condition)
  for (uint8_t sf : {6, 12}) {
    const RxPowerSavingConfig before = config;
    EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, sf, 250)) << (int)sf;
    EXPECT_EQ(before.rx_us, config.rx_us); EXPECT_EQ(before.sleep_us, config.sleep_us);
    EXPECT_EQ(before.level, config.level); EXPECT_EQ(before.enabled, config.enabled);
  }
  config.rx_us = 0;
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 8, 250));
  EXPECT_EQ(0U, config.rx_us);
}
TEST(RxPowerSaving, InvalidTimingFallsBackThenRecoversWithoutLosingIntent) {
  RxPowerSavingConfig config;
  FakeRxPowerSavingControl control;
  config.enabled = 1;
  ASSERT_TRUE(applyRxPowerSavingConfig(&config, 8, 62.5, &control));
  EXPECT_TRUE(control.requested_enabled);
  ASSERT_FALSE(applyRxPowerSavingConfig(&config, 6, 250, &control));
  EXPECT_FALSE(control.requested_enabled);
  EXPECT_EQ(1, config.enabled); EXPECT_EQ(6, config.level);
  ASSERT_TRUE(applyRxPowerSavingConfig(&config, 8, 62.5, &control));
  EXPECT_TRUE(control.requested_enabled);
  config.enabled = 0;
  ASSERT_TRUE(applyRxPowerSavingConfig(&config, 6, 250, &control));
  EXPECT_FALSE(control.requested_enabled);
}

TEST(RxPowerSaving, NarrowBandwidthIsNotRejectedByAnOverconservativeOverflowGuard) {
  RxPowerSavingConfig config;
  config.enabled = 1;
  // levels 1-8; levels 9 and 10 are refused (checked below), they used to be in this loop
  for (uint8_t level = 1; level <= 8; ++level) {
    config.level = level;
    ASSERT_TRUE(normalizeRxPowerSavingConfig(&config, 12, 7.8f));
    EXPECT_TRUE(isValidRxPowerSavingPeriod(config.rx_us));
    EXPECT_TRUE(isValidRxPowerSavingPeriod(config.sleep_us));
  }
  for (uint8_t level : {9, 10}) {
    config.level = level;
    EXPECT_FALSE(normalizeRxPowerSavingConfig(&config, 12, 7.8f)) << (int)level;
  }
}

TEST(RxPowerSaving, ManualCLIRejectsInvalidRadioAndOffRemainsAvailable) {
  RxPowerSavingConfig config;config.enabled=1;
  FakeRxPowerSavingControl control;char reply[160];
  for(float bw:{0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
    EXPECT_FALSE(RXPowerSavingCLI::set("12345 23456",8,bw,&config,&control,reply,sizeof(reply)));
    EXPECT_FALSE(control.requested_enabled);EXPECT_EQ(1,config.enabled);
  }
  EXPECT_FALSE(RXPowerSavingCLI::set("12345 23456",4,125,&config,&control,reply,sizeof(reply)));
  EXPECT_TRUE(RXPowerSavingCLI::set("off",4,0,&config,&control,reply,sizeof(reply)));
  EXPECT_EQ(0,config.enabled);
}
TEST(RxPowerSaving, DiagnosticRetainsIntentStateAndErrorForExtremeInputs) {
  RxPowerSavingConfig config;config.enabled=1;config.level=10;  /* constant removed; a stored fork level 10 must still be shown without crashing get() */
  config.rx_us=RX_POWERSAVING_MAX_PERIOD_US;config.sleep_us=RX_POWERSAVING_MAX_PERIOD_US;
  FakeRxPowerSavingControl control;control.status.last_error=-10001;control.status.arm_failures=UINT32_MAX;
  char reply[160];
  for(float bw:{std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN(),1.0e30f,62.5f}) {
    RXPowerSavingCLI::get(&config,&control,8,bw,reply,sizeof(reply));
    EXPECT_NE(nullptr,strstr(reply,"desired=on"));EXPECT_NE(nullptr,strstr(reply,"effective=continuous"));
    EXPECT_NE(nullptr,strstr(reply,"err=-10001"));EXPECT_NE(nullptr,strstr(reply,"fail=4294967295"));
  }
  config.level=6;
  RXPowerSavingCLI::get(&config,&control,8,1.0e30f,reply,sizeof(reply));
  EXPECT_EQ(nullptr,strstr(reply,"catch="));
}

TEST(RxPowerSaving, RejectsImpossibleCaptureCostBeforeConvertingPeriods) {
  for(float cost:{16.0f,32.0f,1.0e30f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
    for(uint8_t level=1;level<=10;level++) {
      uint32_t rx=12345,sleep=23456;
      EXPECT_FALSE(calcRxPowerSavingLevel(level,8,62.5f,16,&rx,&sleep,cost,2600));
      EXPECT_EQ(12345u,rx);EXPECT_EQ(23456u,sleep);
    }
  }
}
