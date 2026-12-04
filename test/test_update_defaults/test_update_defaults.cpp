// Update of an existing repeater to this firmware: the factory values must apply where the old files say nothing, and
// every value the old files do hold must stay. The repeater's boot (MyMesh::begin) does, in this order:
//   mesh::applyFactoryFloodMaxTypes(prefs), chfilter_node::begin(), hopfilter_node::begin(), CommonCLI::loadPrefs()
// and loadPrefs reads /prefs.json with NodePrefs::loadSerial. The host test runs the same calls on the same classes;
// only the file system (open, exists) is left out, the bytes of the files come from the test.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

// CommonCLI.h reaches IdentityStore/ClientACL/RegionMap, which name the platform's filesystem type.
// There is none on the host, and these tests never touch a file, so a stub with the one method the
// headers call is enough.
struct FsStub { bool mkdir(const char*) { return true; } };
#define FILESYSTEM FsStub
// LocationProvider.h (via CommonCLI.h) calls millis() without including Arduino.h, the host mock supplies it.
#include <Arduino.h>
#include "helpers/CommonCLI.h"
#include "helpers/chfilter/ChannelFilter.h"
#include "helpers/hopfilter/HopFilter.h"

// CommonRadioPrefs.cpp is not in the native build (it includes the platform's target.h), and the radio
// section is not what these tests are about. saveSerial/loadSerial never call these two.
bool CommonRadioPrefs::setByKey(const char*, const char*) { return false; }
bool CommonRadioPrefs::getByKey(const char*, char*, size_t) { return false; }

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
  size_t print(double v, int digits = 2) override {
    char text[40];
    int length = snprintf(text, sizeof(text), "%.*f", digits, v);
    return write(reinterpret_cast<const uint8_t*>(text), length);
  }
  size_t print(unsigned long long v, int = DEC) override { return emit(v); }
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


struct NoCrypto {   // the factory list is built by name and hops: the hash bytes are not looked at here
  static void sha256(uint8_t out[32], const uint8_t* data, size_t len) {   // not SHA-256, but different names give different keys
    uint32_t h = 2166136261u;
    for (int i = 0; i < 32; i++) {
      for (size_t k = 0; k < len; k++) h = (h ^ data[k]) * 16777619u;
      h = (h ^ (uint32_t)i) * 16777619u;
      out[i] = (uint8_t)(h >> 13);
    }
  }
  static void mac(const uint8_t*, const uint8_t*, size_t, uint8_t out[2]) { out[0] = out[1] = 0; }
};

static std::string save(NodePrefs& prefs) {
  CaptureStream out;
  EXPECT_TRUE(prefs.saveSerial(out));
  return out.text();
}

// the prefs.json a stock repeater-v1.18.0 writes: what this firmware writes, minus the key f_max_pt that stock lacks.
// Settings that differ from every default, to see that they stay.
static std::string stock118Json() {
  NodePrefs p;
  strcpy(p.node_name, "Dach Repeater");
  p.flood_max = 20;
  p.flood_max_unscoped = 12;
  p.flood_max_advert = 9;
  p.tx_power_dbm = 14;
  p.freq = 869.618f;
  p.advert_interval = 77;
  p.loop_detect = 2;
  std::string json = save(p);
  size_t k = json.find("f_max_pt:\"\",");
  EXPECT_NE(std::string::npos, k);
  json.erase(k, strlen("f_max_pt:\"\","));
  EXPECT_EQ(std::string::npos, json.find("f_max_pt"));
  return json;
}

// the boot of the repeater up to and including loadPrefs, with the bytes of /prefs.json (NULL: no file)
static void boot(NodePrefs& prefs, const char* prefs_json) {
  mesh::applyFactoryFloodMaxTypes(prefs.flood_max_types, sizeof(prefs.flood_max_types));
  if (prefs_json) {
    ReplayStream in(prefs_json);
    ASSERT_TRUE(prefs.loadSerial(in));
  }
}

TEST(UpdateFromStock118, FactoryValuesApplyAndStockValuesStay) {
  std::string json = stock118Json();
  NodePrefs prefs;
  boot(prefs, json.c_str());
  // new in this firmware: the factory value
  EXPECT_STREQ("0:5,1:5,7:5", prefs.flood_max_types);
  char reply[160];
  mesh::formatFloodMaxTypes(prefs.flood_max_types, reply, sizeof(reply));
  printf("get flood.max.type -> %s\n", reply);
  // from the old file, unchanged
  EXPECT_STREQ("Dach Repeater", prefs.node_name);
  EXPECT_EQ(20, prefs.flood_max);
  EXPECT_EQ(12, prefs.flood_max_unscoped);
  EXPECT_EQ(9, prefs.flood_max_advert);
  EXPECT_EQ(14, prefs.tx_power_dbm);
  EXPECT_FLOAT_EQ(869.618f, prefs.freq);
  EXPECT_EQ(77, prefs.advert_interval);
  EXPECT_EQ(2, prefs.loop_detect);
}

TEST(UpdateFromStock118, ASecondSaveKeepsEverythingAndWritesTheKey) {
  std::string json = stock118Json();
  NodePrefs prefs;
  boot(prefs, json.c_str());
  std::string again = save(prefs);   // what the first "set ..." after the update writes
  NodePrefs reread;
  boot(reread, again.c_str());
  EXPECT_STREQ("0:5,1:5,7:5", reread.flood_max_types);
  EXPECT_EQ(20, reread.flood_max);
  EXPECT_STREQ("Dach Repeater", reread.node_name);
}

TEST(UpdateFromStock118, NoPrefsFileAtAllGetsTheFactoryValueToo) {
  NodePrefs prefs;
  boot(prefs, nullptr);
  EXPECT_STREQ("0:5,1:5,7:5", prefs.flood_max_types);
}

TEST(UpdateFromStock118, AnExistingKeyWins) {
  std::string base = stock118Json();
  size_t at = base.find("loop:");
  ASSERT_NE(std::string::npos, at);
  struct Case { const char* value; const char* expect; } cases[] = {
    {"\"6:4\"", "6:4"},            // set by the admin: only this one, the factory entries are gone
    {"\"\"", ""},                  // set flood.max.type ... off for all: empty wins over the factory value
    {"\"0:5,1:5,7:5\"", "0:5,1:5,7:5"},
    {"\"0:2,7:64\"", "0:2,7:64"},
  };
  for (auto& c : cases) {
    std::string json = base;
    json.insert(at, std::string("f_max_pt:") + c.value + ",");
    NodePrefs prefs;
    boot(prefs, json.c_str());
    EXPECT_STREQ(c.expect, prefs.flood_max_types) << c.value;
    EXPECT_EQ(20, prefs.flood_max) << c.value;
  }
}

TEST(UpdateFromStock118, ChannelFilterAndHopFilterWithoutFiles) {
  ChannelFilter<NoCrypto> ch;
  ch.begin();   // no /chfilter
  EXPECT_TRUE(ch.on());
  EXPECT_TRUE(ch.active());
  ASSERT_EQ(6, ch.count());
  EXPECT_STREQ("#wardriving", ch.entry(0).name);
  EXPECT_EQ(0, ch.entry(0).hops);
  const char* names[] = {"#bots", "#bot", "#wetter", "#test", "#ping"};
  for (int i = 0; i < 5; i++) {
    EXPECT_STREQ(names[i], ch.entry(i + 1).name);
    EXPECT_EQ(3, ch.entry(i + 1).hops);
  }
  char reply[CHF_REPLY_MAX + 1];
  bool changed;
  ch.command("get filter", reply, &changed);
  EXPECT_STREQ("filter on, 6 of 16 entries, factory list", reply);

  HopFilter hop;
  hop.begin();   // no /hopfilter
  EXPECT_TRUE(hop.on());
  EXPECT_EQ(0, hop.count());
  EXPECT_FALSE(hop.active());
  hop.summary(reply, sizeof(reply));
  EXPECT_STREQ("hop filter on, 0 of 8 entries", reply);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
