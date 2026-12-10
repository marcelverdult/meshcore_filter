// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Jarosław Domański, https://github.com/Dom4n
//
// RXPS: parser for the radio.rxps CLI command.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
// Overview, usage and version history: src/helpers/radiolib/RXPowerSaving.h
//
// Taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6, adapted (guarded levels 1-8 only).

#pragma once

#include <stddef.h>

#include "RXPowerSaving.h"

// the longest answer of a set ("OK - off,level=255,preamble=255,rx=4294967295,sleep=4294967295") is
// 62 characters. set() refuses a smaller reply buffer before it changes anything, so an accepted command
// never comes back with a cut answer. The firmware passes 160 bytes.
#define RX_POWERSAVING_CLI_MIN_REPLY 63

class RXPowerSavingCLI {
public:
  static bool set(const char* value, uint8_t sf, float bw, RxPowerSavingConfig* config,
                  RxPowerSavingControl* control, char* reply, size_t reply_size);
  // sf/bw are needed to turn the stored periods back into symbols, which is
  // what the level scale is expressed in.
  static void get(const RxPowerSavingConfig* config, const RxPowerSavingControl* control,
                  uint8_t sf, float bw, char* reply, size_t reply_size);

  // the whole CLI pair in one place, so that the host tests run what the firmware runs.
  // "get radio.rxps" (exactly) and "set radio.rxps <value>" are the only spellings; anything else is not this
  // command and false is returned, reply untouched. For a command that is: true, reply holds the answer;
  // *changed (if not null) is true only when a set was accepted, the caller then persists the prefs.
  // config == nullptr (a prefs class without RXPS) answers "Error: unsupported".
  static bool handleCommand(const char* command, RxPowerSavingConfig* config, RxPowerSavingControl* control,
                            uint8_t sf, float bw, char* reply, size_t reply_size, bool* changed);
};
