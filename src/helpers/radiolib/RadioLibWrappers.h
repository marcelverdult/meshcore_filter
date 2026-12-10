#pragma once

#include <Mesh.h>
#include <RadioLib.h>
// RXPS taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6 (MIT, Copyright 2026 Jaroslaw Domanski, github.com/Dom4n), guarded levels 1-8 only:
// everything RXPS adds is dormant while RXPS is off (_rx_ps_enabled == false), the code paths then stay the stock ones
#include "RXPowerSaving.h"

#ifdef USE_CC310_HW_CRYPTO
#include <Adafruit_nRFCrypto.h>
#endif
struct PacketMillis {
  uint32_t preambleMillis;  // preamble-detect -> header-valid deadline
  uint32_t payloadMillis;   // header-valid   -> rx-done deadline
};

class RadioLibWrapper : public mesh::Radio, public RxPowerSavingControl {
protected:
  PhysicalLayer* _radio;
  mesh::MainBoard* _board;
  uint32_t n_recv, n_sent, n_recv_errors;
  int16_t _noise_floor, _threshold;
  bool _cad_enabled;
  uint16_t _num_floor_samples;
  int32_t _floor_sample_sum;
  uint8_t _preamble_sf;

  // RXPS state (see RXPowerSaving.h)
  float _last_rssi = 0, _last_snr = 0;     // packet metrics, kept only for packets received while armed
  bool _last_metrics_valid = false;
  bool _rx_ps_enabled = false;
  bool _rx_ps_armed = false;               // duty cycle is running on the radio right now
  bool _rx_ps_restart_pending = false;
  bool _rx_ps_apply_pending = false;       // a setRxPowerSaving() that needs the TCXO step came in during a send
  bool _rx_ps_pending_enabled = false;
  uint32_t _rx_ps_pending_rx_us = 0;
  uint32_t _rx_ps_pending_sleep_us = 0;
  bool _rx_ps_config_error = false;
  bool _rx_ps_tcxo_fast = false;           // TCXO start-up delay is MC_TCXO_DELAY_US instead of the stock one
  bool _rx_ps_tcxo_stock_known = false;
  uint32_t _rx_ps_tcxo_stock_us = 0;       // delay the radio had before RXPS changed it
  uint8_t _rx_ps_level = 0;
  uint32_t _rx_ps_rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  uint32_t _rx_ps_sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;
  uint32_t _rx_ps_eff_rx_us = 0;           // periods the driver actually armed with
  uint32_t _rx_ps_eff_sleep_us = 0;
  int16_t _rx_ps_last_error = RADIOLIB_ERR_NONE;
  uint32_t n_rx_ps_arm_failures = 0;
  RxPowerSavingArmRetryState _rx_ps_arm_retry;
  bool _nf_calib_active = false;           // periodic noise floor window: continuous RX for a moment
  unsigned long _nf_last_calib = 0;
  unsigned long _nf_calib_deadline = 0;
  unsigned long _nf_sample_from = 0;

  void idle();
  void startRecv();

  // RXPS
  void requestRestartRecv();
  bool isPacketPendingOrReceiving();
  void prepareForRadioConfig();
  void noiseFloorCalibCheck();
  void endNoiseFloorCalib(unsigned long now);
  int16_t startReceiveMode();
  void stopReceiveDutyCycle();
  // eff_rx_us/eff_sleep_us report the periods the driver really programmed,
  // which may be clamped to satisfy a hardware constraint.
  virtual int16_t armDutyCycle(RadioLibIrqFlags_t irq_flags, RadioLibIrqFlags_t irq_mask,
                               uint32_t* eff_rx_us, uint32_t* eff_sleep_us) {
    (void)irq_flags;
    (void)irq_mask;
    (void)eff_rx_us;
    (void)eff_sleep_us;
    return RADIOLIB_ERR_UNSUPPORTED;
  }
  virtual int16_t stopDutyCycleHardware() { return _radio->standby(); }
  virtual int16_t startContinuousReceive() { return _radio->startReceive(); }
  // sets the TCXO start-up delay (fast = MC_TCXO_DELAY_US, else the stock value); only RXPS radios have one
  virtual int16_t applyTcxoDelay(bool fast) { (void)fast; return RADIOLIB_ERR_NONE; }
  // sets the chip's AGC lockup register fix again (chip awake); only the SX1262 wrapper has one
  virtual void reapplyAgcFix() {}
  virtual bool isPacketReady();
  virtual bool isChipBusy() { return false; }

  float packetScoreInt(float snr, int sf, int packet_len);
  virtual bool isReceivingPacket() =0;
  virtual bool lastRxHadCRC() { return true; }
  virtual void doResetAGC();

public:
  RadioLibWrapper(PhysicalLayer& radio, mesh::MainBoard& board)
    : _radio(&radio), _board(&board), _preamble_sf(0) {
    n_recv = n_sent = n_recv_errors = 0;
  }

  void begin() override;
  virtual void powerOff() {
    if (_rx_ps_armed) stopReceiveDutyCycle();   // RXPS
    _radio->sleep();
  }
  int recvRaw(uint8_t* bytes, int sz) override;
  uint32_t getEstAirtimeFor(int len_bytes) override;
  bool startSendRaw(const uint8_t* bytes, int len) override;
  bool isSendComplete() override;
  void onSendFinished() override;
  bool isInRecvMode() const override;
  bool isChannelActive();

  // RXPS
  virtual bool supportsRxPowerSaving() const { return false; }
  void setRxPowerSavingConfigError(bool invalid) override { _rx_ps_config_error = invalid; }
  bool setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) override;
  void setRxPowerSavingLevel(uint8_t level) override { _rx_ps_level = level; }
  RxPowerSavingStatus getRxPowerSavingStatus() const override;
  bool isRxPowerSavingCalibrationActive() const override { return _nf_calib_active; }

  bool isReceiving() override {
    if (isReceivingPacket()) return true;

    return isChannelActive();
  }

  virtual void setParams(float freq, float bw, uint8_t sf, uint8_t cr) = 0;
  uint32_t getRngSeed();
  void setTxPower(int8_t dbm);

  virtual float getCurrentRSSI() =0;
  virtual uint8_t getSpreadingFactor() const { return LORA_SF; }
  static uint16_t preambleLengthForSF(uint8_t sf) { return sf <= 8 ? 32 : 16; }
  void updatePreamble(uint8_t sf) { _preamble_sf = sf; _radio->setPreambleLength(preambleLengthForSF(sf)); }
  PacketMillis calcMaxPacketMillis(uint8_t sf, float bw, uint8_t cr, uint8_t preambleSymbols);
  virtual int16_t performChannelScan();

  int getNoiseFloor() const override { return _noise_floor; }
  void triggerNoiseFloorCalibrate(int threshold) override;
  void setCADEnabled(bool enable) override { _cad_enabled = enable; }
  void resetAGC() override;

  void loop() override;

  uint32_t getPacketsRecv() const { return n_recv; }
  uint32_t getPacketsRecvErrors() const { return n_recv_errors; }
  uint32_t getPacketsSent() const { return n_sent; }
  void resetStats() {
    n_recv = n_sent = n_recv_errors = n_rx_ps_arm_failures = 0;   // RXPS counter
    _rx_ps_arm_retry.reset();   // clearing diagnostics also grants a fresh set of arm attempts
  }

  virtual float getLastRSSI() const override;
  virtual float getLastSNR() const override;

  // The score depends on the spreading factor, because the SNR a packet needs
  // to be decodable rises as the spreading factor falls. Ask the driver for it
  // rather than assume one: a guess here is wrong on every radio that does not
  // happen to run at that factor, and it silently stays wrong.
  float packetScore(float snr, int packet_len) override { return packetScoreInt(snr, getSpreadingFactor(), packet_len); }

  virtual bool supportsRxBoostedGain() const { return false; }
  virtual bool setRxBoostedGainMode(bool) { return false; }
  virtual bool getRxBoostedGainMode() const { return false; }
  
  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) { return false; }

};

/**
 * \brief  an RNG impl using the noise from the LoRa radio as entropy.
 *         NOTE: this is VERY SLOW!  Use only for things like creating new LocalIdentity
*/
class RadioNoiseListener : public mesh::RNG {
  PhysicalLayer* _radio;
public:
  RadioNoiseListener(PhysicalLayer& radio): _radio(&radio) { }

  void random(uint8_t* dest, size_t sz) override {
#ifdef USE_CC310_HW_CRYPTO
    nRFCrypto.Random.generate(dest, (uint16_t)sz);
    for (int i = 0; i < sz; i++) {
      dest[i] ^= _radio->randomByte() ^ (::random(0, 256) & 0xFF); // combine with Radio's entropy
    }
#else
    for (int i = 0; i < sz; i++) {
      dest[i] = _radio->randomByte() ^ (::random(0, 256) & 0xFF);
    }
#endif
  }
};
