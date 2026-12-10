#pragma once

#include "CustomLR1110.h"
#include "RadioLibWrappers.h"
#include "LR11x0Reset.h"

// RXPS taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6 (MIT, Copyright 2026 Jaroslaw Domanski, github.com/Dom4n), guarded levels 1-8 only
class CustomLR1110Wrapper : public RadioLibWrapper {
public:
  // RXPS
  // Measured on ThinkNode M3 and T1000-E: this family needs roughly one symbol
  // more margin than SX126x before a duty-cycled receiver latches a preamble.
  float rxPowerSavingCaptureCostSymbols() const override {
    return RX_POWERSAVING_CAPTURE_COST_SYMBOLS_LR11X0;
  }

  // RXPS
  // Same reasoning as the SX126x wrapper: the sleep floor follows the TCXO delay RXPS runs with.
  uint32_t rxPowerSavingTransitionUs() const override {
    const auto* radio = (const CustomLR1110 *)_radio;
    return (radio->hasTcxo() ? MC_TCXO_DELAY_US : radio->getTcxoDelay()) + 1000;
  }

  CustomLR1110Wrapper(CustomLR1110& radio, mesh::MainBoard& board) : RadioLibWrapper(radio, board) { }

  void setParams(float freq, float bw, uint8_t sf, uint8_t cr) override {
    prepareForRadioConfig();   // RXPS, no-op unless armed
    ((CustomLR1110 *)_radio)->setFrequency(freq);
    ((CustomLR1110 *)_radio)->setSpreadingFactor(sf);
    ((CustomLR1110 *)_radio)->setBandwidth(bw);
    ((CustomLR1110 *)_radio)->setCodingRate(cr);
    updatePreamble(sf);
    PacketMillis pm = calcMaxPacketMillis(sf, bw, cr, preambleLengthForSF(sf));
    ((CustomLR1110 *)_radio)->setPreambleMillis(pm.preambleMillis);
    ((CustomLR1110 *)_radio)->setMaxPayloadMillis(pm.payloadMillis);
  }

  bool lastRxHadCRC() override {
    bool crc = true;
    ((CustomLR1110 *)_radio)->getLoRaRxHeaderInfo(NULL, &crc);
    return crc;
  }
  bool isReceivingPacket() override {
    // RXPS: while duty-cycling, BUSY marks the sleep phase and probing IRQ status over SPI there could wake
    // the chip and break the cycle. Only then the probe is skipped; otherwise this stays a real channel check,
    // since Dispatcher::checkSend() relies on it to avoid transmitting over others.
    if (_rx_ps_armed && ((CustomLR1110 *)_radio)->isChipBusy()) return false;
    return ((CustomLR1110 *)_radio)->isReceiving();
  }
  // RXPS
  bool isChipBusy() override {
    return ((CustomLR1110 *)_radio)->isChipBusy();
  }
  float getCurrentRSSI() override {
    float rssi = -110;
    ((CustomLR1110 *)_radio)->getRssiInst(&rssi);
    return rssi;
  }

  uint32_t getEstAirtimeFor(int len_bytes) override {
    auto airtime = RadioLibWrapper::getEstAirtimeFor(len_bytes);
    return airtime < 200 ? 200 : airtime;   // at least 200 millis
  }

  void onSendFinished() override {
    RadioLibWrapper::onSendFinished();
    _radio->setPreambleLength(preambleLengthForSF(getSpreadingFactor())); // overcomes weird issues with small and big pkts
  }

  float getLastRSSI() const override {
    if (_last_metrics_valid || _rx_ps_armed) return RadioLibWrapper::getLastRSSI();   // RXPS
    return ((CustomLR1110 *)_radio)->getRSSI();
  }
  float getLastSNR() const override {
    if (_last_metrics_valid || _rx_ps_armed) return RadioLibWrapper::getLastSNR();    // RXPS
    return ((CustomLR1110 *)_radio)->getSNR();
  }

  // RXPS
  bool supportsRxPowerSaving() const override { return true; }

protected:
  // RXPS
  int16_t startContinuousReceive() override {
    if (!_rx_ps_enabled) return _radio->startReceive();   // RXPS off: as before
    // Also covers a stopDutyCycleHardware() whose clock restore failed.
    int16_t err = _radio->standby();
    if (err == RADIOLIB_ERR_NONE) err = ((CustomLR1110*)_radio)->restoreLfClock();
    return err == RADIOLIB_ERR_NONE ? _radio->startReceive() : err;
  }

  // RXPS
  int16_t armDutyCycle(RadioLibIrqFlags_t irq_flags, RadioLibIrqFlags_t irq_mask,
                       uint32_t* eff_rx_us, uint32_t* eff_sleep_us) override {
    *eff_sleep_us = _rx_ps_sleep_us;   // only the RX window can get clamped
    return ((CustomLR1110 *)_radio)->startReceiveDutyCycle(
        _rx_ps_rx_us, _rx_ps_sleep_us, irq_flags, irq_mask, eff_rx_us);
  }

  // RXPS
  int16_t stopDutyCycleHardware() override {
    const int16_t state = _radio->standby();
    const int16_t clock = ((CustomLR1110 *)_radio)->restoreLfClock();
    return state != RADIOLIB_ERR_NONE ? state : clock;
  }

  // RXPS: MC_TCXO_DELAY_US while RXPS is on, the delay the radio had before otherwise
  int16_t applyTcxoDelay(bool fast) override {
    auto* radio = static_cast<CustomLR1110*>(_radio);
    if (!_rx_ps_tcxo_stock_known) {
      _rx_ps_tcxo_stock_us = radio->getTcxoDelay();
      _rx_ps_tcxo_stock_known = true;
    }
    return radio->setTcxoDelay(fast ? MC_TCXO_DELAY_US : _rx_ps_tcxo_stock_us);
  }

public:

  uint8_t getSpreadingFactor() const override { return ((CustomLR1110 *)_radio)->getSpreadingFactor(); }
  
  bool supportsRxBoostedGain() const override { return true; }
  bool setRxBoostedGainMode(bool en) override {
    prepareForRadioConfig();   // RXPS, no-op unless armed
    return ((CustomLR1110 *)_radio)->setRxBoostedGainMode(en) == RADIOLIB_ERR_NONE;
  }
  bool getRxBoostedGainMode() const override {
    return ((CustomLR1110 *)_radio)->getRxBoostedGainMode();
  }

  void doResetAGC() override { lr11x0ResetAGC((LR11x0 *)_radio, ((CustomLR1110 *)_radio)->getFreqMHz(), getRxBoostedGainMode()); }
};
