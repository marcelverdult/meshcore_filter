// RXPS in the prefs and the CLI of the repeater, with the real NodePrefs (src/helpers/CommonCLI.h) and the real
// CommonRadioPrefs.cpp against a fake radio (shim/target.h).
//
//  - The standard is OFF: a fresh NodePrefs, an old /prefs.json without the rxps_* keys, and the legacy /com_prefs loader
//    (which never writes the keys, so the constructor value stays) all come up with RXPS off. The legacy loader itself
//    reads a file system and is not in the host build; what it does not touch is proven by "FreshPrefsAreOff".
//  - A saved config that must never arm does not: level 9, 10, 255 and manual periods outside the datasheet timing.
//  - get/set radio.rxps through the prefs class: strict spelling, error text of the parser passed through, the prefs
//    marked dirty only for an accepted set (the CLI saves them then), config unchanged for every refusal.
//  - A temporary radio set (applyRxPowerSaving with other SF/BW) does not change the stored config.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

// CommonCLI.h reaches IdentityStore/ClientACL/RegionMap, which name the platform's filesystem type; none on the host.
struct FsStub { bool mkdir(const char*) { return true; } };
#define FILESYSTEM FsStub
#include <Arduino.h>
#include <target.h>   // shim: FakeRadioDriver
#include "helpers/CommonCLI.h"
#include "helpers/radiolib/RXPowerSavingCLI.h"

FakeRadioDriver radio_driver;

class CaptureStream : public Stream {
  std::string _text;
  size_t emit(long long value) {
    char text[24];
    int length = snprintf(text, sizeof(text), "%lld", value);
    return write(reinterpret_cast<const uint8_t*>(text), length);
  }
public:
  size_t write(uint8_t value) override { _text.push_back(static_cast<char>(value)); return 1; }
  size_t write(const uint8_t* buffer, size_t size) override {
    _text.append(reinterpret_cast<const char*>(buffer), size);
    return size;
  }
  size_t print(unsigned char v, int = DEC) override { return emit(v); }
  size_t print(int v, int = DEC) override { return emit(v); }
  size_t print(unsigned int v, int = DEC) override { return emit(v); }
  size_t print(long v, int = DEC) override { return emit(v); }
  size_t print(unsigned long v, int = DEC) override { return emit(v); }
  size_t print(long long v, int = DEC) override { return emit(v); }
  size_t print(unsigned long long v, int = DEC) override { return emit(v); }
  size_t print(double v, int digits = 2) override {
    char text[40];
    int length = snprintf(text, sizeof(text), "%.*f", digits, v);
    return write(reinterpret_cast<const uint8_t*>(text), length);
  }
  const std::string& text() const { return _text; }
};

class ReplayStream : public Stream {
  const char* _text;
  int _pos = 0;
  int _len;
public:
  explicit ReplayStream(const char* text) : _text(text), _len(strlen(text)) { }
  int available() override { return _len - _pos; }
  int read() override { return _pos < _len ? _text[_pos++] : -1; }
  int peek() override { return _pos < _len ? _text[_pos] : -1; }
};

static std::string save(NodePrefs& prefs) {
  CaptureStream out;
  EXPECT_TRUE(prefs.saveSerial(out));
  return out.text();
}

static bool load(NodePrefs& prefs, const char* json) {
  ReplayStream in(json);
  return prefs.loadSerial(in);
}

// Same bench radio as the tests: SF7, BW 62.5 kHz
static const uint8_t kSf = 7;
static const float kBw = 62.5f;

static void useBenchRadio(NodePrefs& p) {
  p.freq = 869.4625f;
  p.bw = kBw;
  p.sf = kSf;
  p.cr = 5;
}

// A /prefs.json of the stock firmware and of fork builds before RXPS: no rxps_* key
static const char* const kOldJson =
    "{name:\"Repeater\",pass:\"\",guest:\"\",owner:\"\",adv_int:0,f_adv_int:0,lat:0,lon:0,"
    "radio:{freq:869.4625,bw:62.5,sf:7,cr:5,cad:0,int_thr:0,rxgain:0,tx:1,af:9,rxdelay:0,f_txdelay:0,d_txdelay:0,"
    "agc_int:0,hash_mode:2,multi_ack:0},repeat:{disable:0,f_max:10,f_max_uns:1,f_max_adv:2,loop:0},room:{rd_only:0},custom:{}}";

class RxpsPrefs : public ::testing::Test {
protected:
  void SetUp() override { radio_driver = FakeRadioDriver(); }
  char reply[256];
  bool cmd(NodePrefs& p, const char* command) {
    memset(reply, 0x7f, sizeof(reply));   // the reply must be terminated by the handler
    char text[200];
    strncpy(text, command, sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    bool handled = p.getRadioPrefs()->handleCommand(text, 0, reply);
    if (handled) {
      size_t n = strnlen(reply, sizeof(reply));
      EXPECT_LT(n, 160u) << "reply does not fit the 160 byte CLI buffer: " << command;
    }
    return handled;
  }
};

// ---------------------------------------------------------------------------------------------------------------------
// Standard off, old files
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(RxpsPrefs, FreshPrefsAreOff) {
  NodePrefs p;
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_NE(std::string::npos, save(p).find("rxps_en:0"));   // written as off, not left out
}

TEST_F(RxpsPrefs, OldPrefsWithoutTheKeysLoadOff) {
  NodePrefs p;
  ASSERT_TRUE(load(p, kOldJson));
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_EQ(RX_POWERSAVING_BALANCED_LEVEL, p.rxps.level);   // untouched constructor values, not a bogus 0
  EXPECT_EQ(7, p.sf);   // and the rest of the file did load
  // started with it: the radio is told "off", with no config error
  EXPECT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(p.sf, p.bw));
  EXPECT_EQ(1, radio_driver.set_calls);
  EXPECT_FALSE(radio_driver.last_enabled);
  EXPECT_FALSE(radio_driver.config_error);
}

TEST_F(RxpsPrefs, OffStaysOffWhateverTheOtherKeysSay) {
  // a file that has the keys but rxps_en 0, with periods that would not fit: nothing is validated, nothing armed
  NodePrefs p;
  ASSERT_TRUE(load(p, "{radio:{rxps_en:0,rxps_level:9,rxps_rx_us:5,rxps_sleep_us:5}}"));
  EXPECT_EQ(0, p.rxps.enabled);
  p.getRadioPrefs()->applyRxPowerSaving(kSf, kBw);
  EXPECT_FALSE(radio_driver.last_enabled);
  EXPECT_FALSE(radio_driver.config_error);
}

// ---------------------------------------------------------------------------------------------------------------------
// Round trip
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(RxpsPrefs, LevelConfigSurvivesSaveAndLoad) {
  NodePrefs w;
  w.rxps.enabled = 1; w.rxps.level = 3; w.rxps.preamble = 32; w.rxps.rx_us = 31469; w.rxps.sleep_us = 32366;
  std::string json = save(w);
  EXPECT_NE(std::string::npos, json.find("rxps_en:1"));
  EXPECT_NE(std::string::npos, json.find("rxps_level:3"));
  EXPECT_NE(std::string::npos, json.find("rxps_preamble:32"));
  NodePrefs r;
  ASSERT_TRUE(load(r, json.c_str()));
  EXPECT_EQ(1, r.rxps.enabled);
  EXPECT_EQ(3, r.rxps.level);
  EXPECT_EQ(32, r.rxps.preamble);
  EXPECT_EQ(31469u, r.rxps.rx_us);
  EXPECT_EQ(32366u, r.rxps.sleep_us);
}

TEST_F(RxpsPrefs, ManualConfigSurvivesSaveAndLoad) {
  NodePrefs w;
  w.rxps.enabled = 1; w.rxps.level = 0; w.rxps.preamble = 0; w.rxps.rx_us = 25313; w.rxps.sleep_us = 11882;
  NodePrefs r;
  ASSERT_TRUE(load(r, save(w).c_str()));
  EXPECT_EQ(0, r.rxps.level);
  EXPECT_EQ(25313u, r.rxps.rx_us);
  EXPECT_EQ(11882u, r.rxps.sleep_us);
  EXPECT_EQ(1, r.rxps.enabled);
}

// ---------------------------------------------------------------------------------------------------------------------
// A saved config that must never arm
// ---------------------------------------------------------------------------------------------------------------------

static void expectNeverArms(RxpsPrefs* t, const char* json) {
  (void)t;
  radio_driver = FakeRadioDriver();
  NodePrefs p;
  ASSERT_TRUE(load(p, json)) << json;
  ASSERT_EQ(1, p.rxps.enabled) << json;
  EXPECT_FALSE(normalizeRxPowerSavingConfig(&p.rxps, kSf, kBw)) << json;
  EXPECT_FALSE(p.getRadioPrefs()->applyRxPowerSaving(kSf, kBw)) << json;
  EXPECT_EQ(1, radio_driver.set_calls) << json;
  EXPECT_FALSE(radio_driver.last_enabled) << "the radio was told to arm: " << json;
  EXPECT_TRUE(radio_driver.config_error) << json;
}

TEST_F(RxpsPrefs, StoredLevelAboveEightNeverArms) {
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:9,rxps_preamble:16}}");    // overdrive of the fork
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:10,rxps_preamble:16}}");   // riskyWorkingMax of the fork
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:255,rxps_preamble:32}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:9,rxps_preamble:32,rxps_rx_us:25313,rxps_sleep_us:11882}}");
}

TEST_F(RxpsPrefs, StoredLevelOrPreamblePastAByteNeverWrapsIntoAValidOne) {
  // a uint8_t would wrap: 257 -> 1, 264 -> 8, 256 -> 0 (manual periods), -255 -> 1
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:257,rxps_preamble:16}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:264,rxps_preamble:16}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:256,rxps_preamble:0,rxps_rx_us:25313,rxps_sleep_us:11882}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:-255,rxps_preamble:16}}");
  // an unknown preamble falls back to the safe profile 16 (normalize); a wrap must not turn it into profile 32
  // (288 -> 32, -224 -> 32), which sleeps longer than a 16 symbol sender allows
  for (const char* json : {"{radio:{rxps_en:1,rxps_level:6,rxps_preamble:288}}",
                           "{radio:{rxps_en:1,rxps_level:6,rxps_preamble:-224}}"}) {
    NodePrefs w, ref;
    ASSERT_TRUE(load(w, json)) << json;
    ASSERT_TRUE(load(ref, "{radio:{rxps_en:1,rxps_level:6,rxps_preamble:16}}"));
    ASSERT_TRUE(normalizeRxPowerSavingConfig(&w.rxps, kSf, kBw)) << json;
    ASSERT_TRUE(normalizeRxPowerSavingConfig(&ref.rxps, kSf, kBw));
    EXPECT_EQ(16, w.rxps.preamble) << json;
    EXPECT_EQ(ref.rxps.sleep_us, w.rxps.sleep_us) << json;
    EXPECT_EQ(ref.rxps.rx_us, w.rxps.rx_us) << json;
  }
  NodePrefs p;
  ASSERT_TRUE(load(p, "{radio:{rxps_en:1,rxps_level:65539,rxps_preamble:65552}}"));
  EXPECT_EQ(255, p.rxps.level);
  EXPECT_EQ(255, p.rxps.preamble);
}

// CommonCLI::sanitisePrefs calls sanitiseRxPowerSavingConfig after both loaders: what cannot be valid never arms
TEST_F(RxpsPrefs, SanitiseAfterLoadKeepsValidConfigsAsTheyAre) {
  for (const char* json : {"{radio:{rxps_en:1,rxps_level:6,rxps_preamble:16}}",
                           "{radio:{rxps_en:1,rxps_level:8,rxps_preamble:32}}",
                           "{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:25313,rxps_sleep_us:11882}}",
                           "{radio:{rxps_en:0,rxps_level:3}}"}) {
    NodePrefs w, ref;
    ASSERT_TRUE(load(w, json)) << json;
    ref = w;
    sanitiseRxPowerSavingConfig(&w.rxps);
    EXPECT_EQ(ref.rxps.enabled, w.rxps.enabled) << json;
    EXPECT_EQ(ref.rxps.level, w.rxps.level) << json;
    EXPECT_EQ(ref.rxps.preamble, w.rxps.preamble) << json;
    EXPECT_EQ(ref.rxps.rx_us, w.rxps.rx_us) << json;
    EXPECT_EQ(ref.rxps.sleep_us, w.rxps.sleep_us) << json;
  }
}

TEST_F(RxpsPrefs, SanitiseAfterLoadSwitchesOffWhatCannotBeValid) {
  struct Case { const char* json; uint8_t level; };
  for (const Case& c : {Case{"{radio:{rxps_en:1,rxps_level:9,rxps_preamble:16}}", RX_POWERSAVING_BALANCED_LEVEL},
                        Case{"{radio:{rxps_en:1,rxps_level:255}}", RX_POWERSAVING_BALANCED_LEVEL},
                        Case{"{radio:{rxps_en:1,rxps_level:65539}}", RX_POWERSAVING_BALANCED_LEVEL},   // wide: 255
                        Case{"{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:5,rxps_sleep_us:11882}}", 0},
                        Case{"{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:25313,rxps_sleep_us:99999999}}", 0}}) {
    NodePrefs w;
    ASSERT_TRUE(load(w, c.json)) << c.json;
    sanitiseRxPowerSavingConfig(&w.rxps);
    EXPECT_EQ(0, w.rxps.enabled) << c.json;
    EXPECT_EQ(c.level, w.rxps.level) << c.json;
    EXPECT_TRUE(isValidRxPowerSavingPeriod(w.rxps.rx_us)) << c.json;
    EXPECT_TRUE(isValidRxPowerSavingPeriod(w.rxps.sleep_us)) << c.json;
  }
}

TEST_F(RxpsPrefs, SanitiseAfterLoadFixesTheRestWithoutSwitchingOff) {
  NodePrefs w;
  ASSERT_TRUE(load(w, "{radio:{rxps_en:7,rxps_level:6,rxps_preamble:48,rxps_rx_us:5}}"));
  sanitiseRxPowerSavingConfig(&w.rxps);
  EXPECT_EQ(1, w.rxps.enabled);                                         // any non-zero is on, as in normalize
  EXPECT_EQ(RX_POWERSAVING_PROFILE_PREAMBLE, w.rxps.preamble);          // unknown preamble: the safe profile
  EXPECT_EQ(RX_POWERSAVING_DEFAULT_RX_US, w.rxps.rx_us);                // level 6 recomputes the periods anyway
  EXPECT_TRUE(normalizeRxPowerSavingConfig(&w.rxps, kSf, kBw));
}

TEST_F(RxpsPrefs, LevelAndPreambleStillLoadEveryByteValueUnchanged) {
  for (int v = 0; v <= 255; v++) {
    char json[80];
    snprintf(json, sizeof(json), "{radio:{rxps_level:%d,rxps_preamble:%d}}", v, v);
    NodePrefs p;
    ASSERT_TRUE(load(p, json)) << json;
    EXPECT_EQ(v, p.rxps.level) << json;
    EXPECT_EQ(v, p.rxps.preamble) << json;
  }
}

TEST_F(RxpsPrefs, StoredManualPeriodsOutsideTheDatasheetNeverArm) {
  // sleep below the hardware floor, a sleep longer than a 16 symbol sender allows, a window that is too short for the timer
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:25313,rxps_sleep_us:1000}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:25313,rxps_sleep_us:60000}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:1000,rxps_sleep_us:11882}}");
  expectNeverArms(this, "{radio:{rxps_en:1,rxps_level:0,rxps_rx_us:0,rxps_sleep_us:0}}");
}

TEST_F(RxpsPrefs, StoredValidConfigArmsWithThePeriodsOfTheLevel) {
  NodePrefs p;
  ASSERT_TRUE(load(p, "{radio:{rxps_en:1,rxps_level:6,rxps_preamble:16}}"));
  EXPECT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(kSf, kBw));
  EXPECT_TRUE(radio_driver.last_enabled);
  EXPECT_FALSE(radio_driver.config_error);
  EXPECT_EQ(6, radio_driver.last_level);
  EXPECT_EQ(11882u, radio_driver.last_sleep_us);   // balanced, SF7/BW62.5, profile 16, hand-computed in test_rxps_timing
  EXPECT_EQ(25313u, radio_driver.last_rx_us);
}

TEST_F(RxpsPrefs, ATemporaryRadioSetDoesNotChangeTheStoredConfig) {
  NodePrefs p;
  ASSERT_TRUE(load(p, "{radio:{rxps_en:1,rxps_level:6,rxps_preamble:16,rxps_rx_us:111111,rxps_sleep_us:222222}}"));
  EXPECT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(9, 125.0f));    // tempradio: SF9, BW125
  const uint32_t rx9 = radio_driver.last_rx_us, sleep9 = radio_driver.last_sleep_us;
  EXPECT_NE(11882u, sleep9);                                         // the periods follow SF/BW ...
  EXPECT_EQ(111111u, p.rxps.rx_us);                                  // ... the stored ones do not
  EXPECT_EQ(222222u, p.rxps.sleep_us);
  EXPECT_EQ(6, p.rxps.level);
  EXPECT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(kSf, kBw));      // revert
  EXPECT_EQ(11882u, radio_driver.last_sleep_us);
  EXPECT_NE(rx9, radio_driver.last_rx_us);
}

// ---------------------------------------------------------------------------------------------------------------------
// get / set radio.rxps through the prefs class
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(RxpsPrefs, GetShowsConfigAndStatus) {
  NodePrefs p; useBenchRadio(p);
  ASSERT_TRUE(cmd(p, "get radio.rxps"));
  EXPECT_NE(nullptr, strstr(reply, "> desired=off,effective=continuous,supported=yes,err=0,fail=0"));
  EXPECT_FALSE(p.getRadioPrefs()->isDirty());   // a get never saves
  p.rxps.enabled = 1; p.rxps.level = 6; p.rxps.preamble = 16;
  radio_driver.armed = true;
  ASSERT_TRUE(cmd(p, "get radio.rxps"));
  EXPECT_NE(nullptr, strstr(reply, "desired=on,effective=armed"));
  EXPECT_NE(nullptr, strstr(reply, "level=6,catch=10.2,preamble=16,rx=25313,sleep=11882")) << reply;
  radio_driver.armed = false;
  p.rxps.enabled = 0;
  ASSERT_TRUE(cmd(p, "get radio.rxps"));
  EXPECT_NE(nullptr, strstr(reply, "desired=off,effective=continuous")) << reply;
}

TEST_F(RxpsPrefs, SetIsAppliedAndMarksThePrefsForSaving) {
  NodePrefs p; useBenchRadio(p);
  ASSERT_FALSE(p.getRadioPrefs()->isDirty());
  ASSERT_TRUE(cmd(p, "set radio.rxps balanced"));
  EXPECT_STREQ("OK - on,level=6,preamble=16,rx=25313,sleep=11882", reply);
  EXPECT_TRUE(p.getRadioPrefs()->isDirty());   // CommonCLI::handleCommand then calls savePrefs()
  EXPECT_EQ(1, p.rxps.enabled);
  EXPECT_EQ(6, p.rxps.level);
  EXPECT_TRUE(radio_driver.last_enabled);      // live at once, no reboot
  // and it is what a reboot finds
  NodePrefs r;
  ASSERT_TRUE(load(r, save(p).c_str()));
  EXPECT_EQ(1, r.rxps.enabled);
  EXPECT_EQ(6, r.rxps.level);
  p.getRadioPrefs()->clearDirty();
  ASSERT_TRUE(cmd(p, "set radio.rxps off"));
  EXPECT_STREQ("OK - off,level=6,preamble=16,rx=25313,sleep=11882", reply);
  EXPECT_TRUE(p.getRadioPrefs()->isDirty());
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_FALSE(radio_driver.last_enabled);
}

TEST_F(RxpsPrefs, EveryRefusalLeavesConfigAndPrefsAlone) {
  struct Case { const char* command; const char* error; };
  const Case cases[] = {
    {"set radio.rxps overdrive",           "ERROR: overdrive is outside the datasheet timing, not allowed"},
    {"set radio.rxps riskyWorkingMax",     "ERROR: riskyWorkingMax is outside the datasheet timing, not allowed"},
    {"set radio.rxps level 9",             "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"set radio.rxps level 10",            "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"set radio.rxps level 0",             "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"set radio.rxps level 8 preamble 24", "ERROR: level range is 1-8 (or max); preamble is 16 or 32"},
    {"set radio.rxps 1000 1000",           "ERROR: 1000 1000 is outside the datasheet timing, not allowed"},
    {"set radio.rxps 25313 60000",         "ERROR: 25313 60000 is outside the datasheet timing, not allowed"},
    {"set radio.rxps 5 5",                 "ERROR: range is 1000-30000000 us"},
  };
  for (const Case& c : cases) {
    NodePrefs p; useBenchRadio(p);
    ASSERT_TRUE(cmd(p, c.command)) << c.command;
    EXPECT_STREQ(c.error, reply) << c.command;
    EXPECT_EQ(0, p.rxps.enabled) << c.command;
    EXPECT_FALSE(p.getRadioPrefs()->isDirty()) << c.command;
  }
}

TEST_F(RxpsPrefs, OnlyTheExactSpellingIsAnAnswerToo) {
  const char* const usage = "ERROR: use off|on|conservative|balanced|max|level <1-8> [preamble 16|32]|<rx_us> <sleep_us>";
  const char* const bad[] = {
    "set radio.rxps",                  // no value
    "set radio.rxps ",
    "set radio.rxps  balanced",        // two blanks
    "set radio.rxps balanced ",        // blank at the end
    "set radio.rxps BALANCED",
    "set radio.rxps Balanced",
    "set radio.rxps balancedx",
    "set radio.rxps level 8 preamble 16 extra",
    "set radio.rxps level  8",
    "set radio.rxps ON",
    "set radio.rxps 0",                // bare numbers are levels 1-8 (or two periods), not a switch
    "set radio.rxps 9",
  };
  for (const char* c : bad) {
    NodePrefs p; useBenchRadio(p);
    ASSERT_TRUE(cmd(p, c)) << c;
    EXPECT_EQ(0, strncmp(reply, "ERROR", 5)) << c << " -> " << reply;
    EXPECT_EQ(0, p.rxps.enabled) << c;
    EXPECT_FALSE(p.getRadioPrefs()->isDirty()) << c;
    EXPECT_EQ(0, radio_driver.set_calls) << "the radio must not hear a refused command: " << c;
  }
  NodePrefs p; useBenchRadio(p);
  ASSERT_TRUE(cmd(p, "set radio.rxps"));
  EXPECT_STREQ(usage, reply);
  // no get with a tail: not an RXPS command, the prefs class does not claim it (the CLI answers "??: ...")
  EXPECT_FALSE(cmd(p, "get radio.rxps "));
  EXPECT_FALSE(cmd(p, "get radio.rxpsx"));
  EXPECT_FALSE(cmd(p, "get radio.rxps level"));
  EXPECT_FALSE(cmd(p, "set radio.rxpsx balanced"));
  EXPECT_FALSE(cmd(p, "get radio.rx"));
}

TEST_F(RxpsPrefs, ARadioThatRefusesLeavesTheConfigAlone) {
  NodePrefs p; useBenchRadio(p);
  radio_driver.accept = false;   // a radio without RXPS, or one that could not arm
  ASSERT_TRUE(cmd(p, "set radio.rxps balanced"));
  EXPECT_STREQ("ERROR: RX powersaving unsupported", reply);
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_FALSE(p.getRadioPrefs()->isDirty());
}

TEST_F(RxpsPrefs, SetWithoutRadioParametersIsRefused) {
  NodePrefs p;   // sf 0, bw 0: prefs not loaded
  ASSERT_TRUE(cmd(p, "set radio.rxps balanced"));
  EXPECT_STREQ("ERROR: invalid SF/BW for RXPS", reply);
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_FALSE(p.getRadioPrefs()->isDirty());
}

TEST_F(RxpsPrefs, SetUsesTheTemporaryRadioParametersWhileTheyRun) {
  NodePrefs p; useBenchRadio(p);
  ASSERT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(9, 125.0f));   // tempradio SF9/BW125 is running (RXPS off in the config)
  ASSERT_TRUE(cmd(p, "set radio.rxps balanced"));
  EXPECT_NE(nullptr, strstr(reply, "OK - on,level=6")) << reply;
  const uint32_t sleep9 = p.rxps.sleep_us;
  EXPECT_NE(11882u, sleep9) << "calculated for SF7 instead of the SF9 the radio runs";
  uint32_t rx = 0, sl = 0;
  ASSERT_TRUE(calcRxPowerSavingLevel(6, 9, 125.0f, 16, &rx, &sl));
  EXPECT_EQ(sl, sleep9);
}

TEST_F(RxpsPrefs, SetRadioSaysWhenTheStoredConfigDoesNotFitTheNewParameters) {
  NodePrefs p; useBenchRadio(p);
  // fits SF7/BW62.5 as manual periods (the balanced ones) ...
  p.rxps.enabled = 1; p.rxps.level = 0; p.rxps.preamble = 0; p.rxps.rx_us = 25313; p.rxps.sleep_us = 11882;
  ASSERT_TRUE(cmd(p, "set radio 869.4625,62.5,7,5"));
  EXPECT_STREQ("OK - reboot to apply", reply);
  // ... but not SF8: the symbol is twice as long, the window is too short for the timer condition
  RxPowerSavingConfig check = p.rxps;
  ASSERT_FALSE(normalizeRxPowerSavingConfig(&check, 8, 62.5f));
  ASSERT_TRUE(cmd(p, "set radio 869.4625,62.5,8,5"));
  EXPECT_STREQ("OK - reboot to apply; RXPS continuous: invalid timing", reply);
  // a level follows the radio parameters and fits
  p.rxps.level = 6; p.rxps.preamble = 16;
  ASSERT_TRUE(cmd(p, "set radio 869.4625,62.5,8,5"));
  EXPECT_STREQ("OK - reboot to apply", reply);
  // RXPS off: nothing to say
  p.rxps.enabled = 0; p.rxps.level = 0; p.rxps.rx_us = 25313; p.rxps.sleep_us = 11882;
  ASSERT_TRUE(cmd(p, "set radio 869.4625,62.5,8,5"));
  EXPECT_STREQ("OK - reboot to apply", reply);
}

// ---------------------------------------------------------------------------------------------------------------------
// The CLI pair without a prefs class that has RXPS (companion): unsupported, nothing else
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(RxpsPrefs, PrefsWithoutAnRxpsConfigAnswerUnsupported) {
  char r[160];
  bool changed = true;
  EXPECT_TRUE(RXPowerSavingCLI::handleCommand("get radio.rxps", nullptr, &radio_driver, 7, 62.5f, r, sizeof(r), &changed));
  EXPECT_STREQ("Error: unsupported", r);
  EXPECT_FALSE(changed);
  EXPECT_TRUE(RXPowerSavingCLI::handleCommand("set radio.rxps balanced", nullptr, &radio_driver, 7, 62.5f, r, sizeof(r), &changed));
  EXPECT_STREQ("Error: unsupported", r);
  EXPECT_FALSE(changed);
  EXPECT_EQ(0, radio_driver.set_calls);
  EXPECT_FALSE(RXPowerSavingCLI::handleCommand("get radio", nullptr, &radio_driver, 7, 62.5f, r, sizeof(r), &changed));
}

// ---------------------------------------------------------------------------------------------------------------------
// Update from Stock repeater-v1.19.0 or repeater-v1.19.0-filter1 (neither knows rxps_*), and the way back to Stock.
// The /prefs.json of both is what this firmware writes minus the rxps_* keys (the keys sit last in the "radio" object).
// ---------------------------------------------------------------------------------------------------------------------

// A /prefs.json of an old build: this firmware's file, non-default values, without the rxps_* keys.
static std::string oldBuildJson() {
  NodePrefs p;
  strcpy(p.node_name, "Dach Repeater");
  p.freq = 869.618f; p.bw = 62.5f; p.sf = 8; p.cr = 6;
  p.tx_power_dbm = 14; p.advert_interval = 77; p.flood_max = 20; p.loop_detect = 2;
  p.agc_reset_interval = 12; p.path_hash_mode = 1; p.multi_acks = 1; p.cad_enabled = 1;
  std::string json = save(p);
  size_t from = json.find(",rxps_en:");
  size_t to = json.find('}', from);
  EXPECT_NE(std::string::npos, from);
  EXPECT_NE(std::string::npos, to);
  json.erase(from, to - from);
  EXPECT_EQ(std::string::npos, json.find("rxps"));
  return json;
}

TEST_F(RxpsPrefs, UpdateFromAnOldBuildKeepsRxpsOffAndEveryValue) {
  std::string json = oldBuildJson();
  NodePrefs p;
  ASSERT_TRUE(load(p, json.c_str()));
  EXPECT_EQ(0, p.rxps.enabled);
  EXPECT_EQ(RX_POWERSAVING_BALANCED_LEVEL, p.rxps.level);
  EXPECT_STREQ("Dach Repeater", p.node_name);
  EXPECT_FLOAT_EQ(869.618f, p.freq);
  EXPECT_FLOAT_EQ(62.5f, p.bw);
  EXPECT_EQ(8, p.sf);
  EXPECT_EQ(6, p.cr);
  EXPECT_EQ(14, p.tx_power_dbm);
  EXPECT_EQ(77, p.advert_interval);
  EXPECT_EQ(20, p.flood_max);
  EXPECT_EQ(2, p.loop_detect);
  EXPECT_EQ(12, p.agc_reset_interval);
  EXPECT_EQ(1, p.path_hash_mode);
  EXPECT_EQ(1, p.multi_acks);
  EXPECT_EQ(1, p.cad_enabled);
  // boot: the radio is told "off", no config error, nothing marked dirty
  EXPECT_TRUE(p.getRadioPrefs()->applyRxPowerSaving(p.sf, p.bw));
  EXPECT_FALSE(radio_driver.last_enabled);
  EXPECT_FALSE(radio_driver.config_error);
  EXPECT_FALSE(p.getRadioPrefs()->isDirty());
}

TEST_F(RxpsPrefs, TheSecondSaveWritesTheKeysOffAndChangesNothingElse) {
  std::string json = oldBuildJson();
  NodePrefs p;
  ASSERT_TRUE(load(p, json.c_str()));
  std::string again = save(p);   // what the first "set ..." after the update writes
  EXPECT_NE(std::string::npos, again.find("rxps_en:0"));
  // cut the rxps keys out again: byte for byte the file the old build wrote, nothing else moved
  size_t from = again.find(",rxps_en:");
  size_t to = again.find('}', from);
  ASSERT_NE(std::string::npos, from);
  again.erase(from, to - from);
  EXPECT_EQ(json, again);
  NodePrefs reread;
  ASSERT_TRUE(load(reread, save(p).c_str()));
  EXPECT_EQ(0, reread.rxps.enabled);
  EXPECT_EQ(8, reread.sf);
}

// A minimal "Stock" reader: the radio keys of the stock repeater-v1.19.0 file and nothing about rxps_*.
class StockRadio : public ConfigSerializer {
public:
  float freq = 0, bw = 0; uint8_t sf = 0, cr = 0; uint8_t agc = 0;
  void structure() override { def("freq", freq); def("bw", bw); def("sf", sf); def("cr", cr); def("agc_int", agc); }
};
class StockPrefs : public ConfigSerializer {
public:
  StockRadio radio;
  uint8_t adv = 0;
  void structure() override { def("adv_int", adv); def("radio", radio); }
};

TEST_F(RxpsPrefs, WayBackToStockIgnoresTheRxpsKeysAndKeepsTheRest) {
  NodePrefs p;
  useBenchRadio(p);
  p.rxps.enabled = 1; p.rxps.level = 3; p.rxps.preamble = 32; p.rxps.rx_us = 31469; p.rxps.sleep_us = 32366;
  p.advert_interval = 77; p.agc_reset_interval = 12;
  std::string json = save(p);
  ASSERT_NE(std::string::npos, json.find("rxps_en:1"));
  StockPrefs stock;
  ReplayStream in(json.c_str());
  ASSERT_TRUE(stock.loadSerial(in));   // the unknown keys are skipped, not an error
  EXPECT_EQ(77, stock.adv);
  EXPECT_EQ(7, stock.radio.sf);
  EXPECT_EQ(5, stock.radio.cr);
  EXPECT_EQ(12, stock.radio.agc);
  EXPECT_FLOAT_EQ(62.5f, stock.radio.bw);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
