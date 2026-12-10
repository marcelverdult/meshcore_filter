#pragma once
// Host stand-in for a board's target.h: just the radio_driver CommonRadioPrefs.cpp talks to (WRAPPER_CLASS), a recording
// fake of the RXPS control. The real RadioLibWrapper is covered by test_rxps_wrapper.
#include <stdint.h>
#include <helpers/radiolib/RXPowerSaving.h>

class FakeRadioDriver : public RxPowerSavingControl {
public:
  // what the prefs code told the radio
  int set_calls = 0;
  bool last_enabled = false;
  uint32_t last_rx_us = 0, last_sleep_us = 0;
  uint8_t last_level = 0;
  bool config_error = false;
  int tx_power_calls = 0;
  // what the radio answers
  bool accept = true;
  bool supported = true;
  bool armed = false;
  bool calibrating = false;

  void setRxPowerSavingLevel(uint8_t level) override { last_level = level; }
  bool setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) override {
    set_calls++;
    last_enabled = enabled;
    last_rx_us = rx_us;
    last_sleep_us = sleep_us;
    return accept;
  }
  void setRxPowerSavingConfigError(bool invalid) override { config_error = invalid; }
  bool isRxPowerSavingCalibrationActive() const override { return calibrating; }
  RxPowerSavingStatus getRxPowerSavingStatus() const override {
    RxPowerSavingStatus s;
    s.supported = supported;
    s.armed = armed;
    return s;
  }

  bool setRxBoostedGainMode(bool) { return true; }
  void setTxPower(int8_t) { tx_power_calls++; }
};

#define WRAPPER_CLASS FakeRadioDriver
extern FakeRadioDriver radio_driver;
