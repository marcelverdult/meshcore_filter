#include "CommonRadioPrefs.h"
#include "TxtDataHelpers.h"
#include "Utils.h"
#include "target.h"
#include "CliStrict.h"   // numbers and on/off only when all of the text is understood
#include <ctype.h>
#include "radiolib/RXPowerSavingCLI.h"   // RXPS

namespace {

// RXPS. The radio of this build, or nullptr when the target has none
RxPowerSavingControl* rxpsControl() {
#ifdef WRAPPER_CLASS
  return &radio_driver;
#else
  return nullptr;
#endif
}

// strtof() and atof() also read "nan" and "inf". A NaN cannot be refused by a
// range check: no ordered comparison is true for it, and under -ffast-math,
// which nRF52 builds use, the compiler may assume it never occurs and fold any
// test on the parsed value away. So the text is checked before it is parsed:
// after optional white space and sign, a number starts with a digit or a '.'.
bool looksLikeANumber(const char* s) {
  while (isspace((unsigned char)*s)) s++;
  if (*s == '+' || *s == '-') s++;
  return isdigit((unsigned char)*s) || *s == '.';
}

}  // namespace

// RXPS
bool CommonRadioPrefs::applyRxPowerSaving(uint8_t sf, float bw) {
#ifdef MC_NO_RXPS
  return false;
#else
  _active_sf = sf;
  _active_bw = bw;
  RxPowerSavingConfig* config = getRxPowerSavingConfig();
  if (!config) return false;
  RxPowerSavingConfig active = *config;   // a temporary radio set must not replace the stored level and periods
  return applyRxPowerSavingConfig(&active, sf, bw, rxpsControl());
#endif
}

// RXPS
bool CommonRadioPrefs::isRxPowerSavingCalibrationActive() const {
  const RxPowerSavingControl* control = rxpsControl();
  return control && control->isRxPowerSavingCalibrationActive();
}

bool CommonRadioPrefs::getByKey(const char* key, char* value, size_t max_len) {
  if (strcmp(key, "fem_rxgain") == 0) {
    snprintf(value, max_len, "%d", (uint32_t)getFEMRxGain());
    return true;
  }
  if (strcmp(key, "fem_txgain") == 0) {
    snprintf(value, max_len, "%d", (uint32_t)getFEMTxGain());
    return true;
  }
  return false;
}
bool CommonRadioPrefs::setByKey(const char* key, const char* value) {
  if (strcmp(key, "fem_rxgain") == 0) {
    setFEMRxGain(atoi(value));
    markDirty();
    return true;
  }
  if (strcmp(key, "fem_txgain") == 0) {
    setFEMTxGain(atoi(value));
    markDirty();
    return true;
  }
  return false;
}

bool CommonRadioPrefs::handleCommand(const char* command, uint32_t sender_timestamp, char* reply) {
#ifndef MC_NO_RXPS
  // RXPS: get/set radio.rxps; a set that is accepted marks the prefs dirty, the caller saves them
  {
    bool changed = false;
    if (RXPowerSavingCLI::handleCommand(command, getRxPowerSavingConfig(), rxpsControl(),
                                        _active_sf ? _active_sf : getSpreadFactor(),
                                        _active_sf ? _active_bw : getBandwidth(), reply, 160, &changed)) {
      if (changed) markDirty();
      return true;
    }
  }
#endif
  if (strcmp(command, "get radio") == 0) {
    char freq[16], bw[16];
    strcpy(freq, StrHelper::ftoa(getFreq()));
    strcpy(bw, StrHelper::ftoa3(getBandwidth()));
    sprintf(reply, "> %s,%s,%d,%d", freq, bw, (uint32_t)getSpreadFactor(), (uint32_t)getCodingRate());
    return true;
  }
  if (memcmp(command, "set radio ", 10) == 0) {
    char tmp[132];
    strcpy(tmp, &command[10]);
    const char *parts[4];
    int num = mesh::Utils::parseTextParts(tmp, parts, 4);
    float freq  = num > 0 ? strtof(parts[0], nullptr) : 0.0f;
    float bw    = num > 1 ? strtof(parts[1], nullptr) : 0.0f;
    uint8_t sf  = num > 2 ? atoi(parts[2]) : 0;
    uint8_t cr  = num > 3 ? atoi(parts[3]) : 0;
    if (freq >= 150.0f && freq <= 2500.0f && sf >= 5 && sf <= 12 && cr >= 5 && cr <= 8 && bw >= 7.0f && bw <= 500.0f) {
      setSpreadFactor(sf);
      setCodingRate(cr);
      setFreq(freq);
      setBandwidth(bw);
      strcpy(reply, "OK - reboot to apply");
#ifndef MC_NO_RXPS
      // RXPS: tell now that the stored RXPS config does not fit the new SF/BW (it will run continuous after the reboot)
      RxPowerSavingConfig* rxps = getRxPowerSavingConfig();
      if (rxps && rxps->enabled) {
        RxPowerSavingConfig check = *rxps;
        if (!normalizeRxPowerSavingConfig(&check, sf, bw, rxPowerSavingCaptureCost(rxpsControl()),
                                          rxPowerSavingTransition(rxpsControl()))) {
          strcpy(reply, "OK - reboot to apply; RXPS continuous: invalid timing");
        }
      }
#endif
    } else {
      strcpy(reply, "Error, invalid radio params");
    }
    return true;
  }

  if (strcmp(command, "get freq") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getFreq()));
    return true;
  }

  if (strcmp(command, "get af") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getAirtimeFactor()));
    return true;
  }
  if (memcmp(command, "set af ", 7) == 0) {
    char* end;
    float af = strtof(&command[7], &end);
    if (end == &command[7] || !looksLikeANumber(&command[7]) || af < 0 || af > 9) {
      strcpy(reply, "ERROR: af must be 0-9");
    } else {
      setAirtimeFactor(af);
      strcpy(reply, "OK");
    }
    return true;
  }

  if (strcmp(command, "get dutycycle") == 0) {
    float dc = 100.0f / (getAirtimeFactor() + 1.0f);
    int dc_int = (int)dc;
    int dc_frac = (int)((dc - dc_int) * 10.0f + 0.5f);
    sprintf(reply, "> %d.%d%%", dc_int, dc_frac);
    return true;
  }
  if (memcmp(command, "set dutycycle ", 14) == 0) {
    float dc = atof(&command[14]);
    if (!looksLikeANumber(&command[14]) || dc < 1 || dc > 100) {
      strcpy(reply, "ERROR: dutycycle must be 1-100");
    } else {
      setAirtimeFactor((100.0f / dc) - 1.0f);
      float actual = 100.0f / (getAirtimeFactor() + 1.0f);
      int a_int = (int)actual;
      int a_frac = (int)((actual - a_int) * 10.0f + 0.5f);
      sprintf(reply, "OK - %d.%d%%", a_int, a_frac);
    }
    return true;
  }

  if (strcmp(command, "get int.thresh") == 0) {
    sprintf(reply, "> %d", (uint32_t) getIntThresh());
    return true;
  }
  if (memcmp(command, "set int.thresh ", 15) == 0) {
    long thresh;
    if (!cliParseInt(&command[15], 0, 255, &thresh)) {   // atoi wrapped around in the uint8_t: 300 became 44, abc became 0
      strcpy(reply, "Error, must be 0-255");
      return true;
    }
    setIntThresh((uint8_t)thresh);
    strcpy(reply, "OK");
    return true;
  }

  if (strcmp(command, "get cad") == 0) {
    sprintf(reply, "> %s", isCadEnabled() ? "on" : "off");
    return true;
  }
  if (memcmp(command, "set cad ", 8) == 0) {
    bool cad_on;
    if (!cliParseOnOff(&command[8], &cad_on)) {   // the prefix test turned the check off for ON, onx and every other text
      strcpy(reply, CLI_ERR_ON_OFF);
      return true;
    }
    setCadEnabled(cad_on);
    strcpy(reply, "OK");
    return true;
  }

  if (strcmp(command, "get radio.rxgain") == 0) {
    sprintf(reply, "> %s", getRxGain() != 0 ? "on" : "off");
    return true;
  }
  if (memcmp(command, "set radio.rxgain ", 17) == 0) {
    bool enabled;
    if (!cliParseOnOff(&command[17], &enabled)) {   // nothing is stored for a text that is not on or off
      strcpy(reply, CLI_ERR_ON_OFF);
      return true;
    }
    setRxGain(enabled);
    if (radio_driver.setRxBoostedGainMode(enabled)) {
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: unsupported");
    }
    return true;
  }

  if (memcmp(command, "get tx", 6) == 0 && (command[6] == 0 || command[6] == ' ')) {
    sprintf(reply, "> %d", (int32_t) getTxPower());
    return true;
  }
  if (memcmp(command, "set tx ", 7) == 0) {
    long dbm;
    if (!cliParseInt(&command[7], CLI_TX_MIN_DBM, CLI_TX_MAX_DBM, &dbm)) {   // the range the legacy loader clamps to as well; nothing stored, the radio keeps its power
      strcpy(reply, CLI_TX_ERROR);
      return true;
    }
    setTxPower((int8_t)dbm);
    radio_driver.setTxPower(getTxPower());
    strcpy(reply, "OK");
    return true;
  }

  if (strcmp(command, "get rxdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getRxDelay()));
    return true;
  }
  if (memcmp(command, "set rxdelay ", 12) == 0) {
    float db = atof(&command[12]);
    if (db >= 0 && db <= 20.0f) {
      setRxDelay(db);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-20");
    }
    return true;
  }

  if (strcmp(command, "get agc.reset.interval") == 0) {
    sprintf(reply, "> %d", (uint32_t) getAgcResetInt());
    return true;
  }
  if (memcmp(command, "set agc.reset.interval ", 23) == 0) {
    long secs;
    if (!cliParseIntClampHigh(&command[23], 0, 255 * 4, &secs)) {   // abc was 0 (off), -5 was 0; 5000 is 1020 as in Stock, the reply shows it
      strcpy(reply, "Error, must be 0-1020");
      return true;
    }
    setAgcResetInt((uint16_t) secs);
    sprintf(reply, "OK - interval rounded to %d", (uint32_t) getAgcResetInt());
    return true;
  }

  if (strcmp(command, "get path.hash.mode") == 0) {
    sprintf(reply, "> %d", (uint32_t)getHashMode());
    return true;
  }
  if (memcmp(command, "set path.hash.mode ", 19) == 0) {
    const char* config = command + 19;
    long mode = -1;
    if (cliParseInt(config, 0, 2, &mode)) {   // atoi in a uint8_t: 256 and abc became 0 and were accepted
      setHashMode((uint8_t)mode);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0,1, or 2");
    }
    return true;
  }

  if (strcmp(command, "get multi.acks") == 0) {
    sprintf(reply, "> %d", (uint32_t) getMultiAcks());
    return true;
  }
  if (memcmp(command, "set multi.acks ", 15) == 0) {
    long acks;
    if (!cliParseInt(&command[15], 0, 1, &acks)) {   // no check at all before; the legacy loader clamps to 0..1 as well
      strcpy(reply, "Error, must be 0-1");
      return true;
    }
    setMultiAcks((uint8_t)acks);
    strcpy(reply, "OK");
    return true;
  }

  if (strcmp(command, "get txdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getFloodTxDelay()));
    return true;
  }
  if (memcmp(command, "set txdelay ", 12) == 0) {
    float f = atof(&command[12]);
    if (f >= 0 && f <= 2.0f) {
      setFloodTxDelay(f);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
    return true;
  }

  if (strcmp(command, "get direct.txdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getDirectTxDelay()));
    return true;
  }
  if (memcmp(command, "set direct.txdelay ", 19) == 0) {
    float f = atof(&command[19]);
    if (f >= 0 && f <= 2.0f) {
      setDirectTxDelay(f);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
    return true;
  }

  return false; // not handled
}
