
#define RADIOLIB_STATIC_ONLY 1
#include "RadioLibWrappers.h"
#include "../MillisElapsed.h"

#define STATE_IDLE       0
#define STATE_RX         1
#define STATE_TX_WAIT    3
#define STATE_TX_DONE    4
#define STATE_INT_READY 16

#define NUM_NOISE_FLOOR_SAMPLES  64
#define SAMPLING_THRESHOLD  14

// RXPS taken from github.com/IoTThinks/MeshCore Dev-PS18 257ee7d6 (MIT, Copyright 2026 Jaroslaw Domanski, github.com/Dom4n), guarded levels 1-8 only.
// With RXPS off (_rx_ps_enabled == false) every function below does what it did before RXPS.
#define NF_CALIB_INTERVAL_MS 60000UL
#define NF_CALIB_TIMEOUT_MS 5000UL
#define NF_CALIB_SETTLE_MS 20UL

static volatile uint8_t state = STATE_IDLE;

// this function is called when a complete packet
// is transmitted by the module
static
#if defined(ESP8266) || defined(ESP32)
  ICACHE_RAM_ATTR
#endif
void setFlag(void) {
  // we sent a packet, set the flag
  state |= STATE_INT_READY;
}

void RadioLibWrapper::begin() {
  _radio->setPacketReceivedAction(setFlag);  // this is also SentComplete interrupt
  _preamble_sf = getSpreadingFactor();
  _radio->setPreambleLength(preambleLengthForSF(_preamble_sf)); // longer preamble for lower SF improves reliability
  state = STATE_IDLE;

  if (_board->getStartupReason() == BD_STARTUP_RX_PACKET) {  // received a LoRa packet (while in deep sleep)
    setFlag(); // LoRa packet is already received
  }

  _noise_floor = 0;
  _threshold = 0;
  _cad_enabled = false;

  // start average out some samples
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
}

uint32_t RadioLibWrapper::getRngSeed() {
  return _radio->random(0x7FFFFFFF);
}

void RadioLibWrapper::setTxPower(int8_t dbm) {
  prepareForRadioConfig();   // RXPS, no-op unless armed
#if defined(USE_LR2021)
  idle();
#endif
  _radio->setOutputPower(dbm);
}

void RadioLibWrapper::idle() {
  if (_rx_ps_armed) stopReceiveDutyCycle();   // RXPS
  _radio->standby();
  state = STATE_IDLE;   // need another startReceive()
}

void RadioLibWrapper::triggerNoiseFloorCalibrate(int threshold) {
  _threshold = threshold;
  if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES) {  // ignore trigger if currently sampling
    _num_floor_samples = 0;
    _floor_sample_sum = 0;
  }
}

void RadioLibWrapper::doResetAGC() {
  _radio->sleep();  // warm sleep to reset analog frontend
}

void RadioLibWrapper::resetAGC() {
  // RXPS: nothing to reset while the duty cycle runs. The chip sleeps between the RX windows, which is what
  // the reset below does to it (warm sleep), and every window starts from a fresh front end. The reset itself would
  // first leave the duty cycle and then run a dozen SPI commands that each wait for BUSY to go low (RadioLib waits up
  // to 1000 ms per wait); the receiver is deaf all that time. Bench with agc.reset.interval 16: receiver gaps of
  // 6058 to 6071 ms (the BUSY waits are the suspected cause). Not armed (RXPS off, calibration window):
  // full reset as before.
  if (_rx_ps_armed) return;

  // make sure we're not mid-receive of packet!
  if ((state & STATE_INT_READY) != 0 || isReceivingPacket()) return;

  doResetAGC();
  state = STATE_IDLE;   // trigger a startReceive()

  // Reset noise floor sampling so it reconverges from scratch.
  // Without this, a stuck _noise_floor of -120 makes the sampling threshold
  // too low (-106) to accept normal samples (~-105), self-reinforcing the
  // stuck value even after the receiver has recovered.
  _noise_floor = 0;
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
  if (_rx_ps_enabled) _nf_last_calib = 0;   // RXPS does not sample while it sleeps, so measure again in the next calibration window
}

// RXPS
// Clear the RX/idle state so the next loop calls startRecv() again, without
// dropping an STATE_INT_READY that the ISR may raise while we are in here.
// A plain `state = STATE_IDLE` loses that flag (and with it, a received
// packet) when setFlag() fires between the test and the store.
void RadioLibWrapper::requestRestartRecv() {
  noInterrupts();
  if ((state & ~STATE_INT_READY) != STATE_TX_WAIT) {
    state &= STATE_INT_READY;   // STATE_IDLE, but keep a pending interrupt
  }
  interrupts();
}

// RXPS
bool RadioLibWrapper::isPacketPendingOrReceiving() {
  return (state & STATE_INT_READY) != 0 || isReceivingPacket();
}

// RXPS
// The radio cannot be sampled while it sleeps, so every 60 s the duty cycle gives way to continuous RX
// until 64 samples are in (loop() collects them), at most 5 s.
void RadioLibWrapper::noiseFloorCalibCheck() {
  unsigned long now = millis();
  if (_nf_calib_active) {
    if (!_rx_ps_enabled || (long)(now - _nf_calib_deadline) >= 0) {
      endNoiseFloorCalib(now);
    } else if (_rx_ps_armed && !isPacketPendingOrReceiving()) {
      // A packet may have delayed the RXPS-to-continuous-RX transition.
      requestRestartRecv();
    }
  } else if (_rx_ps_enabled && _rx_ps_armed && state == STATE_RX &&
             (_nf_last_calib == 0 || millisElapsed(now, _nf_last_calib) >= NF_CALIB_INTERVAL_MS) &&
             !isPacketPendingOrReceiving()) {
    _nf_calib_active = true;
    _nf_calib_deadline = now + NF_CALIB_TIMEOUT_MS;
    _nf_sample_from = now + NF_CALIB_SETTLE_MS;
    _num_floor_samples = 0;
    _floor_sample_sum = 0;
    if (!isPacketPendingOrReceiving()) requestRestartRecv();
  }
}

// RXPS
void RadioLibWrapper::endNoiseFloorCalib(unsigned long now) {
  _nf_calib_active = false;
  _nf_last_calib = now;
  if (!isPacketPendingOrReceiving()) requestRestartRecv();
}

void RadioLibWrapper::loop() {
  // RXPS
  if (_rx_ps_apply_pending && (state & ~STATE_INT_READY) != STATE_TX_WAIT) {   // a set that came in during a send
    setRxPowerSaving(_rx_ps_pending_enabled, _rx_ps_pending_rx_us, _rx_ps_pending_sleep_us);   // clears the flag
  }
  if (_rx_ps_restart_pending && (state & ~STATE_INT_READY) != STATE_TX_WAIT &&
      !isPacketPendingOrReceiving()) {
    _rx_ps_restart_pending = false;
    requestRestartRecv();
  }
  if (_rx_ps_enabled) noiseFloorCalibCheck();   // RXPS

  if (state == STATE_RX && _num_floor_samples < NUM_NOISE_FLOOR_SAMPLES) {
    // RXPS: no sample while the radio sleeps, and none right after an RX (re)start (RSSI not valid yet);
    // the check is bounded so a stale stamp cannot cause a long sampling pause.
    bool rx_ps_skip = false;
    if (_rx_ps_enabled) {
      unsigned long settle_left = _nf_sample_from - millis();
      rx_ps_skip = _rx_ps_armed || (settle_left != 0 && settle_left <= NF_CALIB_SETTLE_MS);
    }
    if (!rx_ps_skip && !isReceivingPacket()) {
      int rssi = getCurrentRSSI();
      if (rssi < _noise_floor + SAMPLING_THRESHOLD) {  // only consider samples below current floor + sampling THRESHOLD
        _num_floor_samples++;
        _floor_sample_sum += rssi;
      }
    }
  } else if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES && _floor_sample_sum != 0) {
    _noise_floor = _floor_sample_sum / NUM_NOISE_FLOOR_SAMPLES;
    if (_noise_floor < -120) {
      _noise_floor = -120;    // clamp to lower bound of -120dBi
    }
    _floor_sample_sum = 0;
    if (_nf_calib_active) endNoiseFloorCalib(millis());   // RXPS

    #ifdef MESH_DEBUG_NOISE_FLOOR
    MESH_DEBUG_PRINTLN("RadioLibWrapper: noise_floor = %d", (int)_noise_floor);
    #endif
  }
}

void RadioLibWrapper::startRecv() {
  #if defined(USE_LR2021)
  _radio->standby(); // without this LR2021 can throw -706 when calling startReceive after hardware CAD when side detectors are enabled
  #endif
  int err = startReceiveMode();   // RXPS, plain _radio->startReceive() while RXPS is off
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_RX;
  } else {
    MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
  }
}

// RXPS
int16_t RadioLibWrapper::startReceiveMode() {
  if (!_rx_ps_enabled) {
    if (_rx_ps_armed) stopReceiveDutyCycle();
    return startContinuousReceive();
  }

  // Periodic calibration switches RXPS to continuous RX. Re-check at the
  // hardware transition so a preamble that arrived after the scheduler's
  // idle check is not aborted by stopReceiveDutyCycle().
  if (_nf_calib_active && _rx_ps_armed && isPacketPendingOrReceiving()) {
    return RADIOLIB_ERR_NONE;
  }
  if (_rx_ps_armed) stopReceiveDutyCycle();
  if (_nf_calib_active || !_rx_ps_arm_retry.canAttempt()) {
    // calibration window; or arming has failed repeatedly and a doomed SPI round-trip on
    // every RX restart is not worth it (a config change in setRxPowerSaving() re-enables retries)
    _rx_ps_armed = false;
    const int16_t err = startContinuousReceive();
    if (err == RADIOLIB_ERR_NONE) _nf_sample_from = millis() + NF_CALIB_SETTLE_MS;
    else _rx_ps_last_error = err;
    return err;
  }

  const RadioLibIrqFlags_t irq_flags =
      RADIOLIB_IRQ_RX_DEFAULT_FLAGS |
      (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED);
  const RadioLibIrqFlags_t irq_mask =
      (1UL << RADIOLIB_IRQ_RX_DONE) |
      (1UL << RADIOLIB_IRQ_TIMEOUT) |
      (1UL << RADIOLIB_IRQ_CRC_ERR) |
      (1UL << RADIOLIB_IRQ_HEADER_ERR);

  uint32_t eff_rx_us = _rx_ps_rx_us;
  uint32_t eff_sleep_us = _rx_ps_sleep_us;
  int16_t err = armDutyCycle(irq_flags, irq_mask, &eff_rx_us, &eff_sleep_us);
  if (err == RADIOLIB_ERR_NONE) {
    _rx_ps_armed = true;
    _rx_ps_last_error = RADIOLIB_ERR_NONE;
    _rx_ps_arm_retry.recordSuccess();
    _rx_ps_eff_rx_us = eff_rx_us;
    _rx_ps_eff_sleep_us = eff_sleep_us;
    return err;
  }

  _rx_ps_armed = false;
  _rx_ps_last_error = err;
  _rx_ps_eff_rx_us = 0;
  _rx_ps_eff_sleep_us = 0;
  n_rx_ps_arm_failures++;
  _rx_ps_arm_retry.recordFailure();
  MESH_DEBUG_PRINTLN("RadioLibWrapper: startReceiveDutyCycle(%d), continuous RX fallback", err);
  stopDutyCycleHardware();
  int16_t fallback_err = startContinuousReceive();
  if (fallback_err == RADIOLIB_ERR_NONE) _nf_sample_from = millis() + NF_CALIB_SETTLE_MS;
  else _rx_ps_last_error = fallback_err;
  return fallback_err;
}

// RXPS
void RadioLibWrapper::stopReceiveDutyCycle() {
  int16_t err = stopDutyCycleHardware();
  _rx_ps_armed = false;
  _rx_ps_eff_rx_us = 0;
  _rx_ps_eff_sleep_us = 0;
  if (err != RADIOLIB_ERR_NONE) _rx_ps_last_error = err;
}

// RXPS
// While armed, every DIO1 IRQ (also RX timeout, CRC or header error of the duty cycle) sets STATE_INT_READY;
// only RX_DONE means a packet is waiting. Not armed: always true, as before.
bool RadioLibWrapper::isPacketReady() {
  if (!_rx_ps_armed) return true;
  return _radio->checkIrq(RADIOLIB_IRQ_RX_DONE) != 0;
}

// RXPS
// Radio configuration commands (frequency, SF, TX power, RX gain) are standby-only: leave the duty cycle first
// and have the next recvRaw() arm it again.
void RadioLibWrapper::prepareForRadioConfig() {
  if (!_rx_ps_armed) return;

  stopReceiveDutyCycle();
  requestRestartRecv();
}

// RXPS
bool RadioLibWrapper::setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) {
  _rx_ps_apply_pending = false;   // the latest call wins over one that was put off while transmitting
  bool ok = true;
  if (enabled && (!isValidRxPowerSavingPeriod(rx_us) || !isValidRxPowerSavingPeriod(sleep_us))) {
    enabled = false;
    _rx_ps_last_error = RX_POWERSAVING_ERR_TIMING;
    ok = false;
  } else if (enabled && !supportsRxPowerSaving()) {
    return false;
  }
  if (!enabled && !_rx_ps_enabled) {   // stays off: nothing runs differently, no restart
    if (ok) {
      _rx_ps_rx_us = rx_us;
      _rx_ps_sleep_us = sleep_us;
    }
    return ok;
  }

  // The TCXO start-up delay is MC_TCXO_DELAY_US only while RXPS is on; off, the radio has its stock delay again.
  // Changing it is standby + calibration + a 50 ms delay on the chip: never while it transmits (the packet would be lost).
  // The whole call is put off until the send is over, loop() makes it then.
  if (enabled != _rx_ps_tcxo_fast && (state & ~STATE_INT_READY) == STATE_TX_WAIT) {
    _rx_ps_apply_pending = true;
    _rx_ps_pending_enabled = enabled;
    _rx_ps_pending_rx_us = rx_us;
    _rx_ps_pending_sleep_us = sleep_us;
    return ok;
  }
  if (_rx_ps_armed) stopReceiveDutyCycle();
  if (enabled != _rx_ps_tcxo_fast) {
    const int16_t err = applyTcxoDelay(enabled);
    if (err != RADIOLIB_ERR_NONE) {
      if (enabled) {   // stay off: the sleep floor was calculated for the fast delay
        _rx_ps_enabled = false;
        _rx_ps_last_error = err;
        requestRestartRecv();
        return false;
      }
      _rx_ps_last_error = err;   // could not restore the stock delay; RXPS goes off anyway
    } else {
      _rx_ps_tcxo_fast = enabled;
    }
  }

  _rx_ps_enabled = enabled;
  if (!enabled) {
    _nf_calib_active = false;
    _last_metrics_valid = false;
    reapplyAgcFix();   // the duty-cycle sleeps and the TCXO recalibration are over, the chip is awake
  }
  if (ok) {
    _rx_ps_rx_us = rx_us;
    _rx_ps_sleep_us = sleep_us;
    _rx_ps_last_error = RADIOLIB_ERR_NONE;
  }
  _rx_ps_arm_retry.reset();   // new config, give the hardware a fresh chance
  _rx_ps_restart_pending = true;
  if ((state & ~STATE_INT_READY) != STATE_TX_WAIT && !isPacketPendingOrReceiving()) {
    _rx_ps_restart_pending = false;
    requestRestartRecv();
  }
  return ok;
}

// RXPS
RxPowerSavingStatus RadioLibWrapper::getRxPowerSavingStatus() const {
  RxPowerSavingStatus status;
  status.supported = supportsRxPowerSaving();
  status.armed = _rx_ps_armed;
  status.last_error = _rx_ps_config_error ? RX_POWERSAVING_ERR_TIMING : _rx_ps_last_error;
  status.arm_failures = n_rx_ps_arm_failures;
  status.effective_rx_us = _rx_ps_eff_rx_us;
  status.effective_sleep_us = _rx_ps_eff_sleep_us;
  return status;
}

bool RadioLibWrapper::isInRecvMode() const {
  return (state & ~STATE_INT_READY) == STATE_RX;
}

int RadioLibWrapper::recvRaw(uint8_t* bytes, int sz) {
  int len = 0;
  if (state & STATE_INT_READY) {
    const bool was_armed = _rx_ps_armed;                // RXPS
    const bool packet_ready = isPacketReady();          // always true while not armed
    if (was_armed && packet_ready) stopReceiveDutyCycle();
    len = packet_ready ? _radio->getPacketLength() : 0;
    if (len > 0) {
      if (len > sz) { len = sz; }
      // RXPS: the radio is in standby now, so remember RSSI/SNR of this packet for getLastRSSI()/getLastSNR()
      // (the radio re-arms right after this packet and the values would be gone)
      if (was_armed) {
        _last_snr = _radio->getSNR();
        _last_rssi = _radio->getRSSI();
      }
      _last_metrics_valid = was_armed;
      int err = _radio->readData(bytes, len);
      if (err == RADIOLIB_ERR_NONE && !lastRxHadCRC()) {
        err = RADIOLIB_ERR_LORA_HEADER_DAMAGED;  // header says no CRC, so the payload was never checked
      }
      if (err != RADIOLIB_ERR_NONE) {
        MESH_DEBUG_PRINTLN("RadioLibWrapper: error: readData(%d)", err);
        len = 0;
        n_recv_errors++;
      } else {
      //  Serial.print("  readData() -> "); Serial.println(len);
        n_recv++;
      }
    }
    #if defined(USE_LR2021)
    state = STATE_RX;     // LR2021 stays in Rx after readData, calling startReceive while still in Rx throws -706 errors
    #else
    state = STATE_IDLE;   // need another startReceive()
    #endif
  }

  if (state != STATE_RX) {
    int err = startReceiveMode();   // RXPS, plain _radio->startReceive() while RXPS is off
    if (err == RADIOLIB_ERR_NONE) {
      state = STATE_RX;
    } else {
      MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
    }
  }
  return len;
}

uint32_t RadioLibWrapper::getEstAirtimeFor(int len_bytes) {
  return _radio->getTimeOnAir(len_bytes) / 1000;
}

bool RadioLibWrapper::startSendRaw(const uint8_t* bytes, int len) {
  if (_rx_ps_armed) stopReceiveDutyCycle();   // RXPS
  _board->onBeforeTransmit();
  int err = _radio->startTransmit((uint8_t *) bytes, len);
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_TX_WAIT;
    return true;
  }
  MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startTransmit(%d)", err);
  idle();   // trigger another startRecv()
  _board->onAfterTransmit();
  return false;
}

bool RadioLibWrapper::isSendComplete() {
  if (state & STATE_INT_READY) {
    state = STATE_IDLE;
    n_sent++;
    return true;
  }
  return false;
}

void RadioLibWrapper::onSendFinished() {
  _radio->finishTransmit();
  _board->onAfterTransmit();
  state = STATE_IDLE;
}

int16_t RadioLibWrapper::performChannelScan() {
  return _radio->scanChannel();
}

bool RadioLibWrapper::isChannelActive() {
  // int.thresh: RSSI-based interference detection (relative to noise floor)
  if (_threshold != 0 && !(_rx_ps_armed && isChipBusy()) &&   // RXPS, no RSSI probe while the radio sleeps
      getCurrentRSSI() > _noise_floor + _threshold) return true;

  // cad: hardware channel activity detection
  if (_cad_enabled) {
    if (_rx_ps_armed) stopReceiveDutyCycle();   // RXPS
    int16_t result = performChannelScan();
    // scanChannel() triggers DIO interrupt (CAD done) which sets STATE_INT_READY
    // via setFlag() ISR. Clear it before restarting RX so recvRaw() doesn't
    // try to read a non-existent packet and count a spurious recv error.
    state = STATE_IDLE;
    startRecv();
    if (result != RADIOLIB_CHANNEL_FREE) return true;
  }

  return false;
}

float RadioLibWrapper::getLastRSSI() const {
  // RXPS: a packet read while armed is gone from the radio once it re-arms, use the copy taken at that time
  if (_last_metrics_valid) return _last_rssi;
  return _rx_ps_armed ? 0 : _radio->getRSSI();
}
float RadioLibWrapper::getLastSNR() const {
  if (_last_metrics_valid) return _last_snr;
  return _rx_ps_armed ? 0 : _radio->getSNR();
}

// Approximate SNR threshold per SF for successful reception (based on Semtech datasheets)
static float snr_threshold[] = {
    -7.5,  // SF7 needs at least -7.5 dB SNR
    -10,   // SF8 needs at least -10 dB SNR
    -12.5, // SF9 needs at least -12.5 dB SNR
    -15,  // SF10 needs at least -15 dB SNR
    -17.5,// SF11 needs at least -17.5 dB SNR
    -20   // SF12 needs at least -20 dB SNR
};

float RadioLibWrapper::packetScoreInt(float snr, int sf, int packet_len) {
  if (sf < 7) return 0.0f;

  if (snr < snr_threshold[sf - 7]) return 0.0f;    // Below threshold, no chance of success

  auto success_rate_based_on_snr = (snr - snr_threshold[sf - 7]) / 10.0;
  auto collision_penalty = 1 - (packet_len / 256.0);   // Assuming max packet of 256 bytes

  return max(0.0, min(1.0, success_rate_based_on_snr * collision_penalty));
}

PacketMillis RadioLibWrapper::calcMaxPacketMillis(uint8_t sf, float bw, uint8_t cr, uint8_t preambleSymbols) {
  // based on RadioLib's calculateTimeOnAir()
  uint32_t tsym_us = ((uint32_t)10000 << sf) / (bw * 10);
  uint32_t sfCoeff1_x4 = (sf == 5 || sf == 6) ? 25 : 17; // 6.25 : 4.25, semtech magic numbers to account for sync word + sfd

  // preamble + syncword + sfd + header
  uint32_t preamble_us = (((preambleSymbols + 8) * 4 + sfCoeff1_x4) * tsym_us) / 4;

  // airtime for max packet at current radio settings
  uint32_t total_us   = _radio->getTimeOnAir(MAX_TRANS_UNIT);
  // airtime for payload only (no preamble, header or SOF)
  uint32_t payload_us = total_us > preamble_us ? total_us - preamble_us : 4000 - preamble_us; // fallback to 4 secs at worst case
  // rescale payload_us for max possible CR
  if (cr >= 5 && cr < 8) { payload_us = (payload_us * 8) / cr; }

  return PacketMillis {(preamble_us + 999) / 1000, (payload_us + 999) / 1000};
}
