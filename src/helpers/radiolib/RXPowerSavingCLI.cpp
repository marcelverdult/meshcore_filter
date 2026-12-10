// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Jarosław Domański, https://github.com/Dom4n
//
// RXPS: parser for the radio.rxps CLI command.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
// Overview, usage and version history: src/helpers/radiolib/RXPowerSaving.h
//
// Taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6, adapted (guarded levels 1-8 only)
// (levels past max refused, manual periods only inside the datasheet timing).

#ifndef MC_NO_RXPS   // STM32WLx builds have no RXPS radio and no flash to spare: see platformio.ini, stm32_base

#include "RXPowerSavingCLI.h"

#include <Utils.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool parseRxPowerSavingUint32(const char* value, uint32_t* parsed) {
  if (parsed == nullptr || !isRxPowerSavingNumeric(value)) return false;
  if (value[0] == '0' && value[1] != 0) return false;   // strict, no leading zeros

  uint32_t result = 0;
  while (*value) {
    uint32_t digit = (uint32_t)(*value++ - '0');
    if (result > (UINT32_MAX - digit) / 10U) return false;
    result = result * 10U + digit;
  }
  *parsed = result;
  return true;
}

bool RXPowerSavingCLI::set(const char* value, uint8_t sf, float bw,
                           RxPowerSavingConfig* config, RxPowerSavingControl* control,
                           char* reply, size_t reply_size) {
  if (value == nullptr || config == nullptr || reply == nullptr || reply_size == 0) return false;
  if (reply_size < RX_POWERSAVING_CLI_MIN_REPLY) {   // refuse before anything is applied
    reply[0] = 0;
    return false;
  }

  RxPowerSavingConfig proposed = *config;
  uint8_t level = 0;
  uint8_t preamble = rxPowerSavingPreambleForSF(sf);
  bool level_requested = false;
  bool preamble_overridden = false;

  ensureRxPowerSavingDefaults(&proposed.rx_us, &proposed.sleep_us);

  if (strcmp(value, "off") == 0) {
    proposed.enabled = 0;
  } else if (strcmp(value, "on") == 0 || strcmp(value, "conservative") == 0) {
    proposed.enabled = 1;
    level = RX_POWERSAVING_CONSERVATIVE_LEVEL;
    preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
    level_requested = true;
    preamble_overridden = true;
  } else if (strcmp(value, "max") == 0) {
    // Top of the guarded scale. Like every named preset it assumes the worst
    // case a mixed network can present - a sender using a 16-symbol preamble -
    // so at SF<=8 it is markedly less economical than `level 8`, which follows
    // the SF and picks the 32-symbol profile. `max preamble 32` gets that back.
    proposed.enabled = 1;
    level = RX_POWERSAVING_MAX_LEVEL;
    preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
    level_requested = true;
    preamble_overridden = true;
  } else if (strcmp(value, "overdrive") == 0 || strcmp(value, "riskyWorkingMax") == 0) {
    // the two profiles past `max` break the datasheet's SetRxDutyCycle timer condition, refused
    snprintf(reply, reply_size, "ERROR: %s is outside the datasheet timing, not allowed", value);
    return false;
  } else if (strcmp(value, "balanced") == 0) {
    proposed.enabled = 1;
    level = RX_POWERSAVING_BALANCED_LEVEL;
    preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
    level_requested = true;
    preamble_overridden = true;
  } else {
    char input[128];
    // strict, one space between words only (parseTextParts would drop a trailing
    // space and everything past the fourth word)
    const size_t value_len = strlen(value);
    if (value_len >= sizeof(input) || value_len == 0 || value[0] == ' ' ||
        value[value_len - 1] == ' ' || strstr(value, "  ") != nullptr) {
      snprintf(reply, reply_size,
               "ERROR: use off|on|conservative|balanced|max|level <1-8> [preamble 16|32]|<rx_us> <sleep_us>");
      return false;
    }
    strcpy(input, value);

    const char* parts[5];
    int count = mesh::Utils::parseTextParts(input, parts, 5, ' ');
    uint32_t first = 0;
    uint32_t second = 0;
    if (count == 1 && parseRxPowerSavingUint32(parts[0], &first)) {
      if (first < 1 || first > RX_POWERSAVING_MAX_LEVEL) {
        snprintf(reply, reply_size, "ERROR: level range is 1-%u (or max); preamble is 16 or 32",
                 RX_POWERSAVING_MAX_LEVEL);
        return false;
      }
      level = (uint8_t)first;
      level_requested = true;
      proposed.enabled = 1;
    } else if (count >= 2 && strcmp(parts[1], "preamble") == 0 &&
               (strcmp(parts[0], "overdrive") == 0 || strcmp(parts[0], "riskyWorkingMax") == 0)) {
      snprintf(reply, reply_size, "ERROR: %s is outside the datasheet timing, not allowed", parts[0]);
      return false;
    } else if (count >= 2 && strcmp(parts[1], "preamble") == 0 && strcmp(parts[0], "max") == 0) {
      if (count != 3 || !parseRxPowerSavingUint32(parts[2], &first) ||
          (first != 16 && first != 32)) {
        snprintf(reply, reply_size, "ERROR: use %s preamble <16|32>", parts[0]);
        return false;
      }
      level = RX_POWERSAVING_MAX_LEVEL;
      preamble = (uint8_t)first;
      level_requested = true;
      preamble_overridden = true;
      proposed.enabled = 1;
    } else if (count == 2 && strcmp(parts[0], "level") == 0 &&
               parseRxPowerSavingUint32(parts[1], &first)) {
      if (first < 1 || first > RX_POWERSAVING_MAX_LEVEL) {
        snprintf(reply, reply_size, "ERROR: level range is 1-%u (or max); preamble is 16 or 32",
                 RX_POWERSAVING_MAX_LEVEL);
        return false;
      }
      level = (uint8_t)first;
      level_requested = true;
      proposed.enabled = 1;
    } else if (count == 4 && strcmp(parts[0], "level") == 0 &&
               parseRxPowerSavingUint32(parts[1], &first) &&
               strcmp(parts[2], "preamble") == 0 &&
               parseRxPowerSavingUint32(parts[3], &second)) {
      if (first < 1 || first > RX_POWERSAVING_MAX_LEVEL ||
          (second != 16 && second != 32)) {
        snprintf(reply, reply_size, "ERROR: level range is 1-%u (or max); preamble is 16 or 32",
                 RX_POWERSAVING_MAX_LEVEL);
        return false;
      }
      level = (uint8_t)first;
      preamble = (uint8_t)second;
      level_requested = true;
      preamble_overridden = true;
      proposed.enabled = 1;
    } else if (count == 2 && parseRxPowerSavingUint32(parts[0], &first) &&
               parseRxPowerSavingUint32(parts[1], &second)) {
      proposed.rx_us = first;
      proposed.sleep_us = second;
      proposed.enabled = 1;
    } else {
      snprintf(reply, reply_size,
               "ERROR: use off|on|conservative|balanced|max|level <1-8> [preamble 16|32]|<rx_us> <sleep_us>");
      return false;
    }
  }

  if (proposed.enabled && (sf < 5 || sf > 12 || !isfinite(bw) || bw <= 0)) {
    if (control) {
      control->setRxPowerSaving(false, proposed.rx_us, proposed.sleep_us);
      control->setRxPowerSavingConfigError(true);
    }
    snprintf(reply, reply_size, "ERROR: invalid SF/BW for RXPS");
    return false;
  }
  if (level_requested &&
      !recalcRxPowerSavingFromLevel(level, sf, bw, preamble,
                              &proposed.rx_us, &proposed.sleep_us,
                              rxPowerSavingCaptureCost(control),
                              rxPowerSavingTransition(control))) {
    // Level and preamble were validated above, so the only way to get here is
    // that no sleep exists which both arms the hardware and still lets a
    // preamble of this length be caught - i.e. the symbol is too short for RXPS
    // at this SF/BW. Saying "level range is 1-8" would send the user hunting
    // for the wrong thing.
    if (control) {
      control->setRxPowerSaving(false, proposed.rx_us, proposed.sleep_us);
      control->setRxPowerSavingConfigError(true);
    }
    snprintf(reply, reply_size, "ERROR: RXPS does not fit this SF/BW with preamble %lu",
             (unsigned long)preamble);
    return false;
  }
  if (!isValidRxPowerSavingPeriod(proposed.rx_us) ||
      !isValidRxPowerSavingPeriod(proposed.sleep_us)) {
    snprintf(reply, reply_size, "ERROR: range is %lu-%lu us",
             (unsigned long)RX_POWERSAVING_MIN_PERIOD_US,
             (unsigned long)RX_POWERSAVING_MAX_PERIOD_US);
    return false;
  }
  // manual periods only inside the datasheet timing, judged for a 16-symbol sender
  if (proposed.enabled && !level_requested &&
      !isRxPowerSavingManualGuarded(proposed.rx_us, proposed.sleep_us, sf, bw,
                                    rxPowerSavingCaptureCost(control),
                                    rxPowerSavingTransition(control))) {
    snprintf(reply, reply_size, "ERROR: %lu %lu is outside the datasheet timing, not allowed",
             (unsigned long)proposed.rx_us, (unsigned long)proposed.sleep_us);
    return false;
  }

  if (level_requested) {
    proposed.level = level;
    proposed.preamble = preamble_overridden ? preamble : 0;
  } else if (strcmp(value, "off") != 0) {
    proposed.level = 0;
    proposed.preamble = 0;
  }
  if (control) control->setRxPowerSavingLevel(proposed.level);

  bool applied = control != nullptr
      ? control->setRxPowerSaving(proposed.enabled != 0, proposed.rx_us, proposed.sleep_us)
      : proposed.enabled == 0;
  if (!applied) {
    snprintf(reply, reply_size, "ERROR: RX powersaving unsupported");
    return false;
  }

  if (control) control->setRxPowerSavingConfigError(false);

  *config = proposed;
  snprintf(reply, reply_size, "OK - %s,level=%lu,preamble=%lu,rx=%lu,sleep=%lu",
           config->enabled ? "on" : "off", (unsigned long)config->level,
           (unsigned long)config->preamble, (unsigned long)config->rx_us,
           (unsigned long)config->sleep_us);
  return true;
}

void RXPowerSavingCLI::get(const RxPowerSavingConfig* config,
                           const RxPowerSavingControl* control,
                           uint8_t sf, float bw, char* reply, size_t reply_size) {
  if (config == nullptr || reply == nullptr || reply_size == 0) return;

  RxPowerSavingStatus status = control != nullptr
      ? control->getRxPowerSavingStatus()
      : RxPowerSavingStatus{};
  // Preamble symbols the node actually catches. Not simply the number the level
  // asked for: the sleep floor can shorten the sleep further, and at SF6 with
  // the 16-symbol profile that collapses the first few levels onto the same
  // point. Reporting the requested value there would be a lie.
  char margin[24];
  margin[0] = 0;
  if (status.last_error == 0 && isValidRxPowerSavingPeriod(config->sleep_us) &&
      config->level >= 1 && config->level <= RX_POWERSAVING_GUARDED_LEVELS &&
      sf >= 5 && sf <= 12 && isfinite(bw) && bw > 0.0f) {
    const uint8_t preamble = config->preamble ? config->preamble : rxPowerSavingPreambleForSF(sf);
    const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
    const float effective = (float)preamble - (float)config->sleep_us / symbol_us;
    // No %f on this platform's printf, and rounding the whole and fractional
    // parts separately overflows: 4.999 came out as "4.10".
    const float scaled = effective * 10.0f + (effective < 0.0f ? -0.5f : 0.5f);
    if (isfinite(scaled) && scaled > (float)INT_MIN && scaled < (float)INT_MAX) {
      const int tenths = (int)scaled;
      snprintf(margin, sizeof(margin), ",catch=%d.%d", tenths / 10,
               tenths < 0 ? -(tenths % 10) : tenths % 10);
    }
  }

  int len = snprintf(reply, reply_size,
           "> desired=%s,effective=%s,supported=%s,err=%d,fail=%lu,level=%lu%s,preamble=%lu,rx=%lu,sleep=%lu",
           config->enabled ? "on" : "off", status.armed ? "armed" : "continuous",
           status.supported ? "yes" : "no", (int)status.last_error,
           (unsigned long)status.arm_failures, (unsigned long)config->level, margin,
           (unsigned long)config->preamble, (unsigned long)config->rx_us,
           (unsigned long)config->sleep_us);

  // Only report the periods the hardware really runs with when a driver changed
  // them - printing them always would not fit the 160 byte reply buffer.
  if (len > 0 && (size_t)len < reply_size && status.armed &&
      (status.effective_rx_us != config->rx_us ||
       status.effective_sleep_us != config->sleep_us)) {
    snprintf(reply + len, reply_size - (size_t)len, ",erx=%lu,eslp=%lu",
             (unsigned long)status.effective_rx_us,
             (unsigned long)status.effective_sleep_us);
  }
}

bool RXPowerSavingCLI::handleCommand(const char* command, RxPowerSavingConfig* config,
                                     RxPowerSavingControl* control, uint8_t sf, float bw,
                                     char* reply, size_t reply_size, bool* changed) {
  if (changed) *changed = false;
  if (command == nullptr || reply == nullptr || reply_size == 0) return false;

  const bool is_get = strcmp(command, "get radio.rxps") == 0;
  const bool is_set = strcmp(command, "set radio.rxps") == 0 || strncmp(command, "set radio.rxps ", 15) == 0;
  if (!is_get && !is_set) return false;

  if (config == nullptr) {
    snprintf(reply, reply_size, "Error: unsupported");
    return true;
  }
  if (is_get) {
    // Show the periods the radio runs with at the current SF/BW (a level is stored, its periods follow the
    // radio parameters). A config that does not fit stays as stored; the status line then carries the error.
    RxPowerSavingConfig shown = *config;
    normalizeRxPowerSavingConfig(&shown, sf, bw, rxPowerSavingCaptureCost(control),
                                 rxPowerSavingTransition(control));
    get(&shown, control, sf, bw, reply, reply_size);
    return true;
  }
  // "set radio.rxps" without a value is handed on as the empty text, which the parser answers with its usage line
  const char* value = command[14] == 0 ? "" : command + 15;
  if (set(value, sf, bw, config, control, reply, reply_size) && changed) *changed = true;
  return true;
}

#endif  // MC_NO_RXPS
