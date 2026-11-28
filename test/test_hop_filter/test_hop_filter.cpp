// Host tests of the hop filter (src/helpers/hopfilter/HopFilter.h): the rule, the path hash sizes, the commands,
// the file. The header has no platform dependency and no crypto.
#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>

#include <Packet.h>

#define private public
#include "helpers/hopfilter/HopFilter.h"
#undef private

static const uint8_t SELF[32] = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x02};

static mesh::Packet makePacket(uint8_t route, const std::vector<uint8_t>& path, uint8_t hash_size) {
  mesh::Packet p;
  memset(&p, 0, sizeof(p));
  p.header = route | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
  p.setPathHashSizeAndCount(hash_size, (uint8_t)(path.size() / hash_size));
  memcpy(p.path, path.data(), path.size());
  return p;
}

struct Neighbours {
  std::vector<std::vector<uint8_t>> keys;
  static bool next(void* ctx, uint16_t i, const uint8_t** key) {
    Neighbours* n = (Neighbours*)ctx;
    if (i >= n->keys.size()) return false;
    *key = n->keys[i].data();
    return true;
  }
};

static std::string cmd(HopFilter& f, const char* c, bool* changed = nullptr, Neighbours* nb = nullptr) {
  char reply[HPF_REPLY_MAX + 1];
  memset(reply, 'X', sizeof(reply));
  bool ch;
  bool handled = f.command(c, reply, &ch, SELF, nb ? Neighbours::next : nullptr, nb);
  EXPECT_TRUE(handled) << c;
  EXPECT_LE(strlen(reply), (size_t)HPF_REPLY_MAX) << c;
  if (changed) *changed = ch;
  return reply;
}

TEST(HopFilter, FactoryIsOnAndEmpty) {
  HopFilter f;
  f.begin();
  EXPECT_TRUE(f.on());
  EXPECT_EQ(0, f.count());
  EXPECT_FALSE(f.active());
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0xaa}, 1);
  EXPECT_FALSE(f.dropsPacket(&p));
  EXPECT_EQ("hop list empty", cmd(f, "filter hop list"));
}

TEST(HopFilter, AddedEntryDropsFloodWithMatchingLastHop) {
  HopFilter f;
  f.begin();
  bool changed;
  EXPECT_EQ("OK aabbcc blocked", cmd(f, "filter hop add aabbcc", &changed));
  EXPECT_TRUE(changed);
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0x11, 0xaa}, 1);   // last hop aa
  EXPECT_TRUE(f.dropsPacket(&p));
  mesh::Packet q = makePacket(ROUTE_TYPE_FLOOD, {0xaa, 0x11}, 1);   // aa only in the middle
  EXPECT_FALSE(f.dropsPacket(&q));
  mesh::Packet t = makePacket(ROUTE_TYPE_TRANSPORT_FLOOD, {0xaa}, 1);
  EXPECT_TRUE(f.dropsPacket(&t));
}

TEST(HopFilter, PathHashSizes1_2_3Bytes) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aabbcc");
  mesh::Packet p1 = makePacket(ROUTE_TYPE_FLOOD, {0x01, 0xaa}, 1);
  mesh::Packet p2 = makePacket(ROUTE_TYPE_FLOOD, {0x01, 0x02, 0xaa, 0xbb}, 2);
  mesh::Packet p3 = makePacket(ROUTE_TYPE_FLOOD, {0x01, 0x02, 0x03, 0xaa, 0xbb, 0xcc}, 3);
  EXPECT_TRUE(f.dropsPacket(&p1));
  EXPECT_TRUE(f.dropsPacket(&p2));
  EXPECT_TRUE(f.dropsPacket(&p3));
  // same first byte, the rest differs: only the 1 byte path is caught
  mesh::Packet n2 = makePacket(ROUTE_TYPE_FLOOD, {0xaa, 0xff}, 2);
  mesh::Packet n3 = makePacket(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0xff}, 3);
  EXPECT_FALSE(f.dropsPacket(&n2));
  EXPECT_FALSE(f.dropsPacket(&n3));
  EXPECT_EQ(1u, f.dropped(0, 1));
  EXPECT_EQ(1u, f.dropped(0, 2));
  EXPECT_EQ(1u, f.dropped(0, 3));
  EXPECT_EQ("1/1\n1 aabbcc 1/1/1", cmd(f, "filter hop list"));
}

TEST(HopFilter, DirectAndZeroHopAreNotFiltered) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aabbcc");
  mesh::Packet d = makePacket(ROUTE_TYPE_DIRECT, {0xaa}, 1);
  mesh::Packet td = makePacket(ROUTE_TYPE_TRANSPORT_DIRECT, {0xaa}, 1);
  mesh::Packet zero = makePacket(ROUTE_TYPE_FLOOD, {}, 1);
  zero.path[0] = 0xaa;   // stale byte behind a path of length 0
  EXPECT_FALSE(f.dropsPacket(&d));
  EXPECT_FALSE(f.dropsPacket(&td));
  EXPECT_FALSE(f.dropsPacket(&zero));
  EXPECT_EQ(0u, f.dropped(0, 1));
}

TEST(HopFilter, ReservedHashSizeOf4BytesIsNotFiltered) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aabbcc");
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0xcc, 0xdd}, 4);   // the size bits allow 4, no node writes it
  EXPECT_FALSE(f.dropsPacket(&p));
}

TEST(HopFilter, SwitchOffStopsFiltering) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aabbcc");
  EXPECT_TRUE(f.setSwitch(false));
  EXPECT_FALSE(f.setSwitch(false));   // no change, nothing to save
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0xaa}, 1);
  EXPECT_FALSE(f.dropsPacket(&p));
  EXPECT_TRUE(f.setSwitch(true));
  EXPECT_TRUE(f.dropsPacket(&p));
}

TEST(HopFilter, PrefixComparisonWithLongKeyUsesFirstThreeBytes) {
  HopFilter f;
  f.begin();
  // a whole public key (64 hex): only the first 3 bytes are kept
  std::string key = "aabbcc";
  for (int i = 0; i < 29; i++) key += "ee";
  EXPECT_EQ("OK aabbcc blocked", cmd(f, ("filter hop add " + key).c_str()));
  EXPECT_EQ(0xaa, f.entry(0).prefix[0]);
  EXPECT_EQ(0xcc, f.entry(0).prefix[2]);
  EXPECT_EQ("Err - already in the list", cmd(f, "filter hop add AABBCC"));   // upper case is the same entry
  // delete with the first 3 bytes of the long key
  EXPECT_EQ("OK deleted aabbcc", cmd(f, ("filter hop del " + key).c_str()));
  EXPECT_EQ(0, f.count());
}

TEST(HopFilter, Refusals) {
  HopFilter f;
  f.begin();
  EXPECT_EQ("Err - hex of 6 to 64 characters (a public key or its first 3 bytes or more)", cmd(f, "filter hop add aabb"));
  EXPECT_EQ("Err - hex of 6 to 64 characters (a public key or its first 3 bytes or more)", cmd(f, "filter hop add aabbc"));
  EXPECT_EQ("Err - hex of 6 to 64 characters (a public key or its first 3 bytes or more)", cmd(f, "filter hop add"));
  std::string too_long(66, 'a');
  EXPECT_EQ("Err - hex of 6 to 64 characters (a public key or its first 3 bytes or more)",
            cmd(f, ("filter hop add " + too_long).c_str()));
  EXPECT_EQ("Err - not hex", cmd(f, "filter hop add zzbbcc"));
  EXPECT_EQ("Err - one hex value only", cmd(f, "filter hop add aabbcc ddeeff"));
  EXPECT_EQ("Err - that is this repeater's own key", cmd(f, "filter hop add deadbe"));
  EXPECT_EQ("Err - that is this repeater's own key", cmd(f, "filter hop add deadbeef0102"));
  EXPECT_EQ(0, f.count());
  EXPECT_EQ("Err - not in the list", cmd(f, "filter hop del aabbcc"));
  EXPECT_EQ("Err - hex of 2 to 64 characters", cmd(f, "filter hop del a"));
  EXPECT_EQ("Err - filter hop add <hex> | del <hex> | list [page]", cmd(f, "filter hop frob"));
  EXPECT_EQ("Err - filter hop add <hex> | del <hex> | list [page]", cmd(f, "filter hop"));
}

TEST(HopFilter, ListFullAt8) {
  HopFilter f;
  f.begin();
  for (int i = 0; i < 8; i++) {
    char c[40];
    snprintf(c, sizeof(c), "filter hop add 0%x0000", i + 1);
    EXPECT_EQ(0u, cmd(f, c).rfind("OK", 0)) << c;
  }
  EXPECT_EQ("Err - list full (8 entries)", cmd(f, "filter hop add 990000"));
  EXPECT_EQ(8, f.count());
  EXPECT_EQ("OK deleted 050000", cmd(f, "filter hop del 05"));   // a 1 byte prefix is enough when it is unique
  EXPECT_EQ(7, f.count());
  EXPECT_EQ(0u, cmd(f, "filter hop add 990000").rfind("OK", 0));
}

TEST(HopFilter, DelWithAmbiguousPrefixIsRefused) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aa0001");
  cmd(f, "filter hop add aa0002");
  EXPECT_EQ("Err - 2 entries begin with this, give more bytes", cmd(f, "filter hop del aa"));
  EXPECT_EQ(2, f.count());
  EXPECT_EQ("OK deleted aa0002", cmd(f, "filter hop del aa0002"));
}

TEST(HopFilter, CollisionWarningNamesOtherNeighboursWithTheSameFirstByte) {
  HopFilter f;
  f.begin();
  Neighbours nb;
  std::vector<uint8_t> target(32, 0), other(32, 0), unrelated(32, 0);
  target[0] = 0xaa; target[1] = 0xbb; target[2] = 0xcc;
  other[0] = 0xaa; other[1] = 0x11; other[2] = 0x22;
  unrelated[0] = 0x55;
  nb.keys = {target, other, unrelated};
  EXPECT_EQ("OK aabbcc blocked, Warn - 1 other neighbour(s) share the first byte aa, e.g. aa1122",
            cmd(f, "filter hop add aabbcc", nullptr, &nb));
  EXPECT_EQ(1, f.count());   // saved anyway
  EXPECT_EQ("OK 550000 blocked", cmd(f, "filter hop add 550000", nullptr, &nb));   // the neighbour with first byte 55 has this very prefix: no warning
}

TEST(HopFilter, CountersByHashSizeResetAndSurviveDelete) {
  HopFilter f;
  f.begin();
  cmd(f, "filter hop add aa0000");
  cmd(f, "filter hop add bb0000");
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0xbb}, 1);
  f.dropsPacket(&p);
  f.dropsPacket(&p);
  EXPECT_EQ(2u, f.dropped(1, 1));
  cmd(f, "filter hop del aa0000");   // bb moves to slot 0 with its counter
  EXPECT_EQ(2u, f.dropped(0, 1));
  f.resetCounters();
  EXPECT_EQ(0u, f.dropped(0, 1));
}

TEST(HopFilter, ListPagesFitTheReply) {
  HopFilter f;
  f.begin();
  for (int i = 0; i < 8; i++) {
    char c[40];
    snprintf(c, sizeof(c), "filter hop add 0%x0000", i + 1);
    cmd(f, c);
  }
  for (int i = 0; i < 8; i++) f._dropped[i][0] = f._dropped[i][1] = f._dropped[i][2] = 4294967295u;   // the longest lines
  std::string p1 = cmd(f, "filter hop list");
  EXPECT_EQ(0u, p1.rfind("1/", 0));
  size_t total = p1[2] - '0';
  EXPECT_GE(total, 2u);
  std::string all = p1;
  for (size_t pg = 2; pg <= total; pg++) all += cmd(f, ("filter hop list " + std::to_string(pg)).c_str());
  for (int i = 1; i <= 8; i++) EXPECT_NE(std::string::npos, all.find("\n" + std::to_string(i) + " 0" + std::to_string(i) + "0000 "));
  EXPECT_EQ("Err - page 1 to " + std::to_string(total), cmd(f, ("filter hop list " + std::to_string(total + 1)).c_str()));
  EXPECT_EQ("Err - page 1 to " + std::to_string(total), cmd(f, "filter hop list 0"));
  EXPECT_EQ("Err - page 1 to " + std::to_string(total), cmd(f, "filter hop list x"));
}

TEST(HopFilter, OtherCommandsAreNotHandled) {
  HopFilter f;
  f.begin();
  char reply[HPF_REPLY_MAX + 1] = "untouched";
  bool ch;
  EXPECT_FALSE(f.command("filter channel list", reply, &ch, SELF, nullptr, nullptr));
  EXPECT_FALSE(f.command("get filter", reply, &ch, SELF, nullptr, nullptr));
  EXPECT_FALSE(f.command("set filter on", reply, &ch, SELF, nullptr, nullptr));
  EXPECT_FALSE(f.command("filterhop add aabbcc", reply, &ch, SELF, nullptr, nullptr));
  EXPECT_STREQ("untouched", reply);
}

// ---- file ----

static std::vector<uint8_t> fileOf(const HopFilter& f) {
  uint8_t buf[HPF_FILE_MAX];
  size_t n = f.save(buf);
  return std::vector<uint8_t>(buf, buf + n);
}

TEST(HopFilterFile, RoundTrip) {
  HopFilter a;
  a.begin();
  cmd(a, "filter hop add aabbcc");
  cmd(a, "filter hop add 010203");
  a.setSwitch(false);
  std::vector<uint8_t> file = fileOf(a);
  EXPECT_EQ(HPF_FILE_HEAD + 2 * HPF_ENTRY_SIZE + 4, file.size());
  HopFilter b;
  b.begin();
  EXPECT_EQ(HPF_OK, b.load(file.data(), file.size()));
  EXPECT_EQ(2, b.count());
  EXPECT_FALSE(b.on());
  EXPECT_EQ(0xaa, b.entry(0).prefix[0]);
  EXPECT_EQ(0x03, b.entry(1).prefix[2]);
}

TEST(HopFilterFile, EmptyListFileIs16Bytes) {
  HopFilter a;
  a.begin();
  EXPECT_EQ(HPF_FILE_HEAD + 4u, fileOf(a).size());
  EXPECT_EQ((size_t)HPF_FILE_MAX, 76u);
}

TEST(HopFilterFile, DamagedFileSwitchesTheFilterOffAndOnRestoresEmptyList) {
  HopFilter a;
  a.begin();
  cmd(a, "filter hop add aabbcc");
  std::vector<uint8_t> file = fileOf(a);
  struct Case { const char* name; std::vector<uint8_t> bytes; uint8_t fault; };
  std::vector<Case> cases;
  { auto b = file; b[b.size() - 1] ^= 1; cases.push_back({"crc", b, HPF_FAULT_CRC}); }
  { auto b = file; b[0] = 'X'; cases.push_back({"magic", b, HPF_FAULT_MAGIC}); }
  { auto b = file; b.pop_back(); cases.push_back({"length", b, HPF_FAULT_SHORT}); }
  { cases.push_back({"empty", {}, HPF_FAULT_SHORT}); }
  { auto b = file; b.push_back(0); cases.push_back({"long", b, HPF_FAULT_SHORT}); }
  for (auto& c : cases) {
    HopFilter f;
    f.begin();
    cmd(f, "filter hop add 112233");
    EXPECT_EQ(c.fault, f.load(c.bytes.data(), c.bytes.size())) << c.name;
    EXPECT_FALSE(f.on()) << c.name;
    EXPECT_EQ(0, f.count()) << c.name;
    mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, {0xaa}, 1);
    EXPECT_FALSE(f.dropsPacket(&p)) << c.name;
    bool changed;
    EXPECT_EQ(0u, cmd(f, "filter hop add aabbcc", &changed).rfind("Err - hop filter file damaged", 0)) << c.name;
    EXPECT_FALSE(changed) << c.name;
    EXPECT_FALSE(f.setSwitch(false)) << c.name;   // stays damaged, nothing to save
    EXPECT_TRUE(f.setSwitch(true)) << c.name;     // restores the empty list
    EXPECT_TRUE(f.on());
    EXPECT_EQ(HPF_OK, f.fault());
  }
}

TEST(HopFilterFile, ValidCrcButBadContentIsAFault) {
  auto make = [](uint8_t count, uint8_t sw, std::vector<std::vector<uint8_t>> entries, uint8_t head7) {
    std::vector<uint8_t> b = {'H', 'P', 'F', '1', 1, count, sw, head7};
    for (auto& e : entries) b.insert(b.end(), e.begin(), e.end());
    uint32_t crc = hpfCrc32(b.data(), b.size());
    for (int k = 0; k < 4; k++) b.push_back((uint8_t)(crc >> (8 * k)));
    return b;
  };
  HopFilter f;
  auto load = [&](std::vector<uint8_t> b) { return f.load(b.data(), b.size()); };
  EXPECT_EQ(HPF_OK, load(make(1, 1, {{1, 2, 3, 0, 0, 0, 0, 0}}, 0)));
  EXPECT_EQ(HPF_FAULT_ENTRY, load(make(1, 1, {{1, 2, 3, 0, 0, 0, 0, 1}}, 0)));                       // reserve
  EXPECT_EQ(HPF_FAULT_ENTRY, load(make(2, 1, {{1, 2, 3, 0, 0, 0, 0, 0}, {1, 2, 3, 0, 0, 0, 0, 0}}, 0)));   // duplicate
  EXPECT_EQ(HPF_FAULT_ENTRY, load(make(0, 2, {}, 0)));   // switch byte
  EXPECT_EQ(HPF_FAULT_ENTRY, load(make(0, 1, {}, 1)));   // head reserve
  EXPECT_EQ(HPF_FAULT_COUNT, load(make(9, 1, {}, 0)));
  std::vector<uint8_t> v = make(0, 1, {}, 0);
  v[4] = 2;   // version 2: not guessed at
  uint32_t crc = hpfCrc32(v.data(), v.size() - 4);
  for (int k = 0; k < 4; k++) v[v.size() - 4 + k] = (uint8_t)(crc >> (8 * k));
  EXPECT_EQ(HPF_FAULT_VERSION, load(v));
}

TEST(HopFilterFile, SummaryForGetFilter) {
  HopFilter f;
  f.begin();
  char s[64];
  f.summary(s, sizeof(s));
  EXPECT_STREQ("hop filter on, 0 of 8 entries", s);
  cmd(f, "filter hop add aabbcc");
  f.setSwitch(false);
  f.summary(s, sizeof(s));
  EXPECT_STREQ("hop filter off, 1 of 8 entries", s);
  uint8_t bad[4] = {0};
  f.load(bad, sizeof(bad));
  f.summary(s, sizeof(s));
  EXPECT_STREQ("hop filter off, file damaged (length)", s);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
