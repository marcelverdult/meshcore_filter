#pragma once

#include "CustomSX1262.h"
#include "RadioLibWrappers.h"
#include "SX1262RxPowerSaving.h"
#include "SX126xReset.h"

#ifndef USE_SX1262
#define USE_SX1262
#endif

// RXPS taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6 (MIT, Copyright 2026 Jaroslaw Domanski, github.com/Dom4n), guarded levels 1-8 only
class CustomSX1262Wrapper : public RadioLibWrapper {
public:
  // RXPS
  // startReceiveDutyCycle() subtracts tcxoDelay + 1000 from the sleep and the register underflows below that,
  // so the floor is a property of this board's TCXO. While RXPS is on the delay is MC_TCXO_DELAY_US (applyTcxoDelay),
  // so that is what the sleep floor is calculated with, also before RXPS has been switched on. XTAL boards have none.
  uint32_t rxPowerSavingTransitionUs() const override {
    const auto* radio = (const CustomSX1262 *)_radio;
    return (radio->hasTcxo() ? MC_TCXO_DELAY_US : radio->getTcxoDelay()) + 1000;
  }

  CustomSX1262Wrapper(CustomSX1262& radio, mesh::MainBoard& board) : RadioLibWrapper(radio, board) { }

  void setParams(float freq, float bw, uint8_t sf, uint8_t cr) override {
    prepareForRadioConfig();   // RXPS, no-op unless armed
    ((CustomSX1262 *)_radio)->setFrequency(freq);
    ((CustomSX1262 *)_radio)->setSpreadingFactor(sf);
    ((CustomSX1262 *)_radio)->setBandwidth(bw);
    ((CustomSX1262 *)_radio)->setCodingRate(cr);
    updatePreamble(sf);
    PacketMillis pm = calcMaxPacketMillis(sf, bw, cr, preambleLengthForSF(sf));
    ((CustomSX1262 *)_radio)->setPreambleMillis(pm.preambleMillis);
    ((CustomSX1262 *)_radio)->setMaxPayloadMillis(pm.payloadMillis);
  }

  bool lastRxHadCRC() override {
    bool crc = true;
    ((CustomSX1262 *)_radio)->getLoRaRxHeaderInfo(NULL, &crc);
    return crc;
  }
  bool isReceivingPacket() override { 
    // RXPS: while duty-cycling, BUSY marks the sleep phase and probing IRQ flags over SPI there could wake
    // the chip and break the cycle. Only then the probe is skipped; otherwise this stays a real channel check,
    // since Dispatcher::checkSend() relies on it to avoid transmitting over others.
    if (_rx_ps_armed && ((CustomSX1262 *)_radio)->isChipBusy()) return false;
    return ((CustomSX1262 *)_radio)->isReceiving();
  }
  // RXPS
  bool isChipBusy() override {
    return ((CustomSX1262 *)_radio)->isChipBusy();
  }
  float getCurrentRSSI() override {
    return ((CustomSX1262 *)_radio)->getRSSI(false);
  }
  float getLastRSSI() const override {
    if (_last_metrics_valid || _rx_ps_armed) return RadioLibWrapper::getLastRSSI();   // RXPS
    return ((CustomSX1262 *)_radio)->getRSSI();
  }
  float getLastSNR() const override {
    if (_last_metrics_valid || _rx_ps_armed) return RadioLibWrapper::getLastSNR();    // RXPS
    return ((CustomSX1262 *)_radio)->getSNR();
  }

  uint8_t getSpreadingFactor() const override { return ((CustomSX1262 *)_radio)->spreadingFactor; }
  virtual void powerOff() override {
    if (_rx_ps_armed) stopReceiveDutyCycle();   // RXPS
    ((CustomSX1262 *)_radio)->sleep(false);
  }

  // RXPS
  bool supportsRxPowerSaving() const override { return true; }

protected:
  // RXPS
  int16_t armDutyCycle(RadioLibIrqFlags_t irq_flags, RadioLibIrqFlags_t irq_mask,
                       uint32_t* eff_rx_us, uint32_t* eff_sleep_us) override {
    auto* radio = static_cast<CustomSX1262*>(_radio);
    applyPendingAgcFix();
    const uint32_t transition_us = rxPowerSavingTransitionUs();
    // Less than one 15.625 us tick of programmed sleep.
    if (_rx_ps_sleep_us < transition_us + 16) return RADIOLIB_ERR_INVALID_SLEEP_PERIOD;
    // Levels round R down, by at most 63 ticks: they size it only for the datasheet's 2*R+S, which the reload
    // covers by seconds. A manual window is what was asked for, so it rounds up.
    const bool round_down = _rx_ps_level >= 1 && _rx_ps_level <= RX_POWERSAVING_MAX_LEVEL;
    if (!adjustSX1262RxPowerSavingPeriod(_rx_ps_rx_us, _rx_ps_sleep_us,
          radio->spreadingFactor, radio->bandwidthKhz, transition_us, eff_rx_us,
          round_down)) {
      return RADIOLIB_ERR_INVALID_RX_PERIOD;
    }
    *eff_sleep_us = _rx_ps_sleep_us;
    const uint8_t symbol_timeout = sx1262RxPowerSavingSymbolTimeout(
        *eff_rx_us, radio->spreadingFactor, radio->bandwidthKhz);
    return radio->startReceiveDutyCycle(*eff_rx_us, *eff_sleep_us, irq_flags, irq_mask,
                                        symbol_timeout);
  }

  // Continuous RX; a lost wake in doResetAGC() is made up for here, the chip is awake again by now
  int16_t startContinuousReceive() override {
    applyPendingAgcFix();
    return _radio->startReceive();
  }

  // RXPS
  int16_t stopDutyCycleHardware() override {
    int16_t standby_err = _radio->standby();
    int16_t rtc_err = ((CustomSX1262 *)_radio)->stopRTC();
    // Continuous RX must not keep the duty-cycle symbol timeout.
    int16_t timeout_err = ((CustomSX1262 *)_radio)->setRxSymbolTimeout(0);
    if (standby_err != RADIOLIB_ERR_NONE) return standby_err;
    return rtc_err != RADIOLIB_ERR_NONE ? rtc_err : timeout_err;
  }

  // RXPS: MC_TCXO_DELAY_US while RXPS is on, the delay the radio had before otherwise
  int16_t applyTcxoDelay(bool fast) override {
    auto* radio = static_cast<CustomSX1262*>(_radio);
    if (!_rx_ps_tcxo_stock_known) {
      _rx_ps_tcxo_stock_us = radio->getTcxoDelay();
      _rx_ps_tcxo_stock_known = true;
    }
    return radio->setTcxoDelay(fast ? MC_TCXO_DELAY_US : _rx_ps_tcxo_stock_us);
  }

  // The AGC reset could not wake the chip, so its register fix is still missing (the retention list should keep it
  // through the sleep, this is the second line). Standby wakes the chip like startReceive() would.
  bool _agc_fix_pending = false;
  void applyPendingAgcFix() {
    if (!_agc_fix_pending) return;
    auto* radio = static_cast<CustomSX1262*>(_radio);
    if (radio->standby() == RADIOLIB_ERR_NONE && radio->applyAgcLockupFix() == RADIOLIB_ERR_NONE) _agc_fix_pending = false;
  }

public:

  bool supportsRxBoostedGain() const override { return true; }
  bool setRxBoostedGainMode(bool en) override {
    prepareForRadioConfig();   // RXPS, no-op unless armed
    return ((CustomSX1262 *)_radio)->setRxBoostedGainMode(en) == RADIOLIB_ERR_NONE;
  }
  bool getRxBoostedGainMode() const override {
    return ((CustomSX1262 *)_radio)->getRxBoostedGainMode();
  }

  // the register is only written when the chip woke up (a sleeping chip would run both register accesses into the BUSY timeout);
  // otherwise, or if the write fails, the next startRecv() does it (applyPendingAgcFix)
  void doResetAGC() override {
    _agc_fix_pending = !sx126xResetAGC((SX126x *)_radio, getRxBoostedGainMode()) || ((CustomSX1262 *)_radio)->applyAgcLockupFix() != RADIOLIB_ERR_NONE;
  }

  // RXPS was switched off, the chip is awake and nothing has set the register since the last duty-cycle sleep
  void reapplyAgcFix() override { ((CustomSX1262 *)_radio)->applyAgcLockupFix(); }
};
