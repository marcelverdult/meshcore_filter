// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Jarosław Domański, https://github.com/Dom4n
//
// RXPS: window calculator for the RXPS levels.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
// Overview, usage and version history: src/helpers/radiolib/RXPowerSaving.h
//
// Taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6, adapted (guarded levels 1-8 only)
// (levels past max refused, manual periods only inside the datasheet timing).

#ifndef MC_NO_RXPS   // STM32WLx builds have no RXPS radio and no flash to spare: see platformio.ini, stm32_base

#include "RXPowerSaving.h"
#include <math.h>

static uint32_t ceilRxPowerSavingValue(float value) {
  uint32_t rounded = (uint32_t)value;
  return value > (float)rounded ? rounded + 1 : rounded;
}

// The calculator uses the SX1262's 15.625 us ticks and truncates the
// microsecond value on the way in, so a period of 10013 us is really 10000 us
// on air while the CLI happily reports 10013. Snapping to the nearest tick and
// returning the smallest microsecond value that still lands on it makes the
// reported periods the ones the hardware runs - which matters here, because the
// register value turned out to be what a duty-cycle defect keys on, not the
// microseconds we asked for.
static uint32_t rxPowerSavingTickToUs(uint64_t tick) {
  if (tick == 0) tick = 1;
  return (uint32_t)((tick * 125 + 7) / 8);            // ceil(tick * 15.625)
}

static uint32_t snapRxPowerSavingToTick(uint32_t us) {
  return rxPowerSavingTickToUs(((uint64_t)us * 8 + 62) / 125);   // nearest
}

// Rounding the listen window to the *nearest* tick can shave a few microseconds
// off, and the timer guard below has no room to give: it must hold with the
// register values the radio actually runs. So that one rounds up.
static uint32_t snapRxPowerSavingUpToTick(uint32_t us) {
  return rxPowerSavingTickToUs(((uint64_t)us * 8 + 124) / 125);  // ceil
}

uint8_t rxPowerSavingPreambleForSF(uint8_t sf) {
  return sf <= 8 ? 32 : 16;
}

bool isRxPowerSavingNumeric(const char* value) {
  if (value == nullptr || *value == 0) return false;
  while (*value) {
    if (*value < '0' || *value > '9') return false;
    value++;
  }
  return true;
}

float rxPowerSavingCaptureCost(const RxPowerSavingControl* control) {
  return control != nullptr ? control->rxPowerSavingCaptureCostSymbols()
                            : RX_POWERSAVING_CAPTURE_COST_SYMBOLS;
}

uint32_t rxPowerSavingTransition(const RxPowerSavingControl* control) {
  return control != nullptr ? control->rxPowerSavingTransitionUs()
                            : RX_POWERSAVING_TRANSITION_US;
}

bool calcRxPowerSavingLevel(uint8_t level, uint8_t sf, float bw, uint8_t preamble,
                            uint32_t* rx_us, uint32_t* sleep_us,
                            float capture_cost_symbols, uint32_t transition_us) {
  if (rx_us == nullptr || sleep_us == nullptr || level < 1 ||
      level > RX_POWERSAVING_MAX_LEVEL || sf < 5 || sf > 12 ||
      !isfinite(bw) || bw <= 0.0f || !isfinite(capture_cost_symbols) ||
      capture_cost_symbols <= 0 || capture_cost_symbols >= preamble || transition_us >= RX_POWERSAVING_MAX_PERIOD_US || (preamble != 16 && preamble != 32)) {
    return false;
  }
  const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
  if (!isfinite(symbol_us) || symbol_us * 64.0f > (float)(UINT32_MAX / 8)) return false;
  // Worst case a preamble starts the instant an RX window closes, so the part
  // that survives into the next window is `preamble - sleep`. The absolute
  // limit is therefore reached when that equals the chip's capture cost.
  const float sleep_edge_symbols = (float)preamble - capture_cost_symbols;

  // Guarded levels state their catch directly, so the sleep is just what is
  // left of the preamble - no capture cost involved. The pad makes the node
  // catch a fifth of a symbol more than promised.
  const float catch_symbols = rxPowerSavingLevelCatch(level, preamble);
  // A level that undertakes to catch less than this radio needs to latch is
  // not usable: say so rather than return a geometry that cannot work.
  if (catch_symbols < capture_cost_symbols) return false;
  float sleep_symbols = (float)preamble - catch_symbols - RX_POWERSAVING_MARGIN_PAD_SYMBOLS;
  if (sleep_symbols < 0.0f) sleep_symbols = 0.0f;

  *sleep_us = (uint32_t)(sleep_symbols * symbol_us);

  // Below the hardware floor the duty cycle cannot be armed at all: the driver
  // returns -708 and the wrapper quietly runs continuous RX, so the node keeps
  // reporting power saving while spending full RX current. Just above that the
  // SX1262 arms with ERR_NONE and then detects no preambles at all, which is
  // worse. Measured floor: 6050-6100 us dead, 6200 us and up lossless.
  const uint32_t min_sleep_us = transition_us + RX_POWERSAVING_MIN_SLEEP_MARGIN_US;
  if (*sleep_us < min_sleep_us) {
    if ((float)min_sleep_us > sleep_edge_symbols * symbol_us) {
      // Even zero margin would not fit above the floor: no level of this
      // profile can duty cycle at this SF/BW. Say so instead of returning
      // something that will silently fall back.
      return false;
    }
    // The floor eats into the margin. Levels below it collapse onto one point;
    // the reply still reports the periods, so the loss of margin is visible.
    *sleep_us = min_sleep_us;
  }
  *sleep_us = transition_us + snapRxPowerSavingToTick(*sleep_us - transition_us);

  // Nominal timer guard: preamble + header <= 2*RX + sleep (register periods).
  // SX1262 applies its measured timer workaround separately when arming RXPS,
  // including manual periods and P32 senders received with the P16 profile.
  const float sync_symbols =
      sf <= 6 ? RX_POWERSAVING_SYNC_SYMBOLS_LOW_SF : RX_POWERSAVING_SYNC_SYMBOLS;
  const float need_us =
      ((float)preamble + sync_symbols + RX_POWERSAVING_HEADER_SYMBOLS +
       RX_POWERSAVING_TIMER_SLACK_SYMBOLS) * symbol_us;
  // Work in the radio's own units: the driver truncates (sleep - transition) to
  // 15.625 us ticks, so the microsecond difference overstates the programmed
  // sleep by up to one tick - enough to leave the condition short on every
  // level of a profile.
  const uint32_t sleep_ticks = ((*sleep_us - transition_us) * 8) / 125;
  const float programmed_sleep_us = (float)sleep_ticks * RX_POWERSAVING_TICK_US;

  const float min_rx_us = (need_us - programmed_sleep_us) / 2.0f;
  *rx_us = ceilRxPowerSavingValue(min_rx_us > 0.0f ? min_rx_us : symbol_us);

  *rx_us = snapRxPowerSavingUpToTick(*rx_us);
  return true;
}

bool isRxPowerSavingManualGuarded(uint32_t rx_us, uint32_t sleep_us, uint8_t sf, float bw,
                                  float capture_cost_symbols, uint32_t transition_us) {
  if (!isValidRxPowerSavingPeriod(rx_us) || !isValidRxPowerSavingPeriod(sleep_us) ||
      sf < 5 || sf > 12 || !isfinite(bw) || bw <= 0.0f || !isfinite(capture_cost_symbols) ||
      capture_cost_symbols <= 0.0f || transition_us >= RX_POWERSAVING_MAX_PERIOD_US) {
    return false;
  }
  // Same hardware floor as the levels: below it arming fails or the radio goes deaf.
  if (sleep_us < transition_us + RX_POWERSAVING_MIN_SLEEP_MARGIN_US) return false;

  // Judged against the 16-symbol profile, the worst case a mixed network presents: the sleep
  // must leave at least the ladder floor (level 8 / `max`) of the preamble, plus the pad. One
  // tick of tolerance because the level calculator rounds the sleep to the nearest tick.
  const float preamble = (float)RX_POWERSAVING_PROFILE_PREAMBLE;
  const float catch_min = capture_cost_symbols > RX_POWERSAVING_MIN_CATCH_SYMBOLS
                              ? capture_cost_symbols : RX_POWERSAVING_MIN_CATCH_SYMBOLS;
  const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
  if (!isfinite(symbol_us)) return false;
  const float max_sleep_us =
      (preamble - catch_min - RX_POWERSAVING_MARGIN_PAD_SYMBOLS) * symbol_us + RX_POWERSAVING_TICK_US;
  if ((float)sleep_us > max_sleep_us) return false;

  // SetRxDutyCycle timer condition with the register values the radio runs (both truncated
  // to ticks): preamble + sync + header + slack <= 2 * rx + programmed sleep.
  const float sync_symbols =
      sf <= 6 ? RX_POWERSAVING_SYNC_SYMBOLS_LOW_SF : RX_POWERSAVING_SYNC_SYMBOLS;
  const float need_us = (preamble + sync_symbols + RX_POWERSAVING_HEADER_SYMBOLS +
                         RX_POWERSAVING_TIMER_SLACK_SYMBOLS) * symbol_us;
  const float rx_prog_us = (float)(((uint64_t)rx_us * 8) / 125) * RX_POWERSAVING_TICK_US;
  const float sleep_prog_us =
      (float)(((uint64_t)(sleep_us - transition_us) * 8) / 125) * RX_POWERSAVING_TICK_US;
  return 2.0f * rx_prog_us + sleep_prog_us >= need_us;
}

void ensureRxPowerSavingDefaults(uint32_t* rx_us, uint32_t* sleep_us) {
  if (!isValidRxPowerSavingPeriod(*rx_us)) *rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  if (!isValidRxPowerSavingPeriod(*sleep_us)) *sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;
}

bool recalcRxPowerSavingFromLevel(uint8_t level, uint8_t sf, float bw, uint8_t preamble,
                                  uint32_t* rx_us, uint32_t* sleep_us,
                                  float capture_cost_symbols, uint32_t transition_us) {
  if (level < 1 || level > RX_POWERSAVING_MAX_LEVEL) return false;
  if (preamble == 0) preamble = rxPowerSavingPreambleForSF(sf);

  uint32_t calculated_rx_us = 0;
  uint32_t calculated_sleep_us = 0;
  if (!calcRxPowerSavingLevel(level, sf, bw, preamble, &calculated_rx_us, &calculated_sleep_us,
                              capture_cost_symbols, transition_us) ||
      !isValidRxPowerSavingPeriod(calculated_rx_us) ||
      !isValidRxPowerSavingPeriod(calculated_sleep_us)) {
    return false;
  }

  *rx_us = calculated_rx_us;
  *sleep_us = calculated_sleep_us;
  return true;
}

bool normalizeRxPowerSavingConfig(RxPowerSavingConfig* config, uint8_t sf, float bw,
                                  float capture_cost_symbols, uint32_t transition_us) {
  if (config == nullptr || sf < 5 || sf > 12 || !isfinite(bw) || bw <= 0) return false;
  RxPowerSavingConfig proposed = *config;
  proposed.enabled = proposed.enabled ? 1 : 0;
  // a stored level past max (overdrive/riskyWorkingMax from a fork build) never arms
  if (proposed.level > RX_POWERSAVING_MAX_LEVEL) return false;
  
  if (proposed.preamble != 0 && proposed.preamble != 16 && proposed.preamble != 32) {
    proposed.preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
  }
  if (proposed.level == 0) {
    if (!isRxPowerSavingManualGuarded(proposed.rx_us, proposed.sleep_us, sf, bw,
                                      capture_cost_symbols, transition_us)) return false;
  } else if (!recalcRxPowerSavingFromLevel(proposed.level, sf, bw, proposed.preamble,
                                         &proposed.rx_us, &proposed.sleep_us,
                                         capture_cost_symbols, transition_us)) {
    return false;
  }
  *config = proposed;
  return true;
}

bool applyRxPowerSavingConfig(RxPowerSavingConfig* config, uint8_t sf, float bw,
                              RxPowerSavingControl* control) {
  if (config == nullptr) return false;
  const bool valid = !config->enabled || normalizeRxPowerSavingConfig(
      config, sf, bw, rxPowerSavingCaptureCost(control), rxPowerSavingTransition(control));
  if (control == nullptr) return !config->enabled;
  control->setRxPowerSavingLevel(config->level);
  const bool accepted = control->setRxPowerSaving(
      config->enabled && valid, config->rx_us, config->sleep_us);
  control->setRxPowerSavingConfigError(!valid);
  return valid && accepted;
}

#endif  // MC_NO_RXPS
