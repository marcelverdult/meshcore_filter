// Round trip of the per payload type hop limits through the real NodePrefs of the repeater and room
// server (src/helpers/CommonCLI.h), ie. the same saveSerial/loadSerial path /prefs.json goes through.
// This is the host side proof for "set flood.max.type ..." followed by "get flood.max.type": the CLI
// handlers write the pref with mesh::setFloodMaxForType and read it with mesh::floodMaxTypesToTable,
// and savePrefs/loadPrefs persist it under the key f_max_pt.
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

static std::string save(NodePrefs& prefs) {
  CaptureStream out;
  EXPECT_TRUE(prefs.saveSerial(out));
  return out.text();
}

TEST(FloodMaxTypesPrefs, FreshPrefsHaveNoExceptions) {
  NodePrefs prefs;
  EXPECT_STREQ("", prefs.flood_max_types);
  EXPECT_NE(std::string::npos, save(prefs).find("f_max_pt:\"\""));
}

// set flood.max.type grpdata 4, then get flood.max.type, with a reboot in between
TEST(FloodMaxTypesPrefs, OneEntrySurvivesSaveAndLoad) {
  NodePrefs written;
  ASSERT_TRUE(mesh::setFloodMaxForType(written.flood_max_types, sizeof(written.flood_max_types),
                                       PAYLOAD_TYPE_GRP_DATA, 4));
  std::string json = save(written);
  EXPECT_NE(std::string::npos, json.find("f_max_pt:\"6:4\""));

  NodePrefs read;
  ReplayStream in(json.c_str());
  ASSERT_TRUE(read.loadSerial(in));
  EXPECT_STREQ("6:4", read.flood_max_types);
  EXPECT_EQ(4, mesh::floodMaxForType(read.flood_max_types, PAYLOAD_TYPE_GRP_DATA));
  EXPECT_EQ(FLOOD_MAX_TYPE_NONE, mesh::floodMaxForType(read.flood_max_types, PAYLOAD_TYPE_TRACE));
}

TEST(FloodMaxTypesPrefs, EverySlotFilledSurvivesSaveAndLoad) {
  NodePrefs written;
  for (uint8_t t = 0; t < FLOOD_MAX_TYPE_SLOTS; t++) {
    ASSERT_TRUE(mesh::setFloodMaxForType(written.flood_max_types, sizeof(written.flood_max_types), t, t));
  }
  std::string json = save(written);
  NodePrefs read;
  ReplayStream in(json.c_str());
  ASSERT_TRUE(read.loadSerial(in));
  EXPECT_STREQ(written.flood_max_types, read.flood_max_types);
  for (uint8_t t = 0; t < FLOOD_MAX_TYPE_SLOTS; t++) {
    EXPECT_EQ(t, mesh::floodMaxForType(read.flood_max_types, t)) << "type=" << (int)t;
  }
}

TEST(FloodMaxTypesPrefs, RemovingTheLastEntryIsStoredAsEmptyAgain) {
  NodePrefs written;
  ASSERT_TRUE(mesh::setFloodMaxForType(written.flood_max_types, sizeof(written.flood_max_types),
                                       PAYLOAD_TYPE_TRACE, 3));
  ASSERT_TRUE(mesh::setFloodMaxForType(written.flood_max_types, sizeof(written.flood_max_types),
                                       PAYLOAD_TYPE_TRACE, FLOOD_MAX_TYPE_NONE));
  std::string json = save(written);
  NodePrefs read;
  ReplayStream in(json.c_str());
  ASSERT_TRUE(read.loadSerial(in));
  EXPECT_STREQ("", read.flood_max_types);
}

// Backwards compatibility: a prefs.json written by a firmware that did not know the key. It must load,
// and the node must come up with no exceptions, ie. behaving exactly as it did before.
TEST(FloodMaxTypesPrefs, PrefsWithoutTheKeyLoadWithNoExceptions) {
  const char* old_json =
    "{name:\"Repeater\",pass:\"\",guest:\"\",owner:\"\",adv_int:0,f_adv_int:0,lat:0,lon:0,"
    "repeat:{disable:0,f_max:64,f_max_uns:64,f_max_adv:8,loop:0},room:{rd_only:0},custom:{}}";
  NodePrefs read;
  ReplayStream in(old_json);
  ASSERT_TRUE(read.loadSerial(in));
  EXPECT_EQ(64, read.flood_max);
  EXPECT_EQ(64, read.flood_max_unscoped);
  EXPECT_EQ(8, read.flood_max_advert);
  EXPECT_STREQ("", read.flood_max_types);
}

// And the other direction: prefs.json carrying the key, read by code that ignores it, must still parse.
// loadSerial skips keys it does not know, so an older firmware reading a newer prefs.json keeps working.
TEST(FloodMaxTypesPrefs, UnknownKeysDoNotStopTheParser) {
  const char* newer_json =
    "{name:\"Repeater\",repeat:{disable:0,f_max:64,f_max_uns:64,f_max_adv:8,f_max_pt:\"6:4\","
    "f_max_future:\"x\",loop:2},custom:{}}";
  NodePrefs read;
  ReplayStream in(newer_json);
  ASSERT_TRUE(read.loadSerial(in));
  EXPECT_STREQ("6:4", read.flood_max_types);
  EXPECT_EQ(2, read.loop_detect);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
