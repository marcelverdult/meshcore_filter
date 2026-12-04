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
  EXPECT_EQ("OK aabbcc blocked, no. 1", cmd(f, "filter hop add aabbcc", &changed));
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
  EXPECT_EQ("OK aabbcc blocked, no. 1", cmd(f, ("filter hop add " + key).c_str()));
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
  EXPECT_EQ("Err - at least 6 hex characters (3 bytes)", cmd(f, "filter hop add aabb"));
  EXPECT_EQ("Err - an even number of hex characters", cmd(f, "filter hop add aabbc"));
  EXPECT_EQ("Err - hex of a public key or its first bytes needed", cmd(f, "filter hop add"));
  std::string too_long(66, 'a');
  EXPECT_EQ("Err - at most 64 hex characters", cmd(f, ("filter hop add " + too_long).c_str()));
  EXPECT_EQ("Err - hex characters only", cmd(f, "filter hop add zzbbcc"));
  EXPECT_EQ("Err - one value only; two hops as hexA,hexB without a blank", cmd(f, "filter hop add aabbcc ddeeff"));
  EXPECT_EQ("Err - that is this repeater's own key", cmd(f, "filter hop add deadbe"));
  EXPECT_EQ("Err - that is this repeater's own key", cmd(f, "filter hop add deadbeef0102"));
  EXPECT_EQ(0, f.count());
  EXPECT_EQ("Err - not in the list", cmd(f, "filter hop del aabbcc"));
  EXPECT_EQ("Err - an even number of hex characters", cmd(f, "filter hop del a"));
  EXPECT_EQ("Err - filter hop add|del [start|end|path] <hexA>[,<hexB>] | list [page]", cmd(f, "filter hop frob"));
  EXPECT_EQ("Err - filter hop add|del [start|end|path] <hexA>[,<hexB>] | list [page]", cmd(f, "filter hop"));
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
  EXPECT_EQ("Err - more than one entry starts so, give more characters", cmd(f, "filter hop del aa"));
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
  EXPECT_EQ("OK aabbcc blocked, no. 1, Warn - 1 other neighbour(s) share the first byte aa, e.g. aa1122",
            cmd(f, "filter hop add aabbcc", nullptr, &nb));
  EXPECT_EQ(1, f.count());   // saved anyway
  EXPECT_EQ("OK 550000 blocked, no. 2", cmd(f, "filter hop add 550000", nullptr, &nb));   // the neighbour with first byte 55 has this very prefix: no warning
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


// ---- anchors (start, end, path) and runs of two hops, ported from the reference tests of the filter ---------------------

// the key of this node in the tests below (first bytes abcdef: the "own key" refusals use it)
static const uint8_t ASELF[32] = {0xab, 0xcd, 0xef, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d,
                                  0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d};

struct Res { bool handled; bool changed; std::string reply; };

static Res run(HopFilter& f, const char* c) {
  char reply[HPF_REPLY_MAX + 1];
  strcpy(reply, "untouched-marker");
  Res r;
  r.handled = f.command(c, reply, &r.changed, ASELF, nullptr, nullptr);
  r.reply = reply;
  return r;
}

static HopFilter fresh() {
  HopFilter f;
  f.begin();
  return f;
}

static mesh::Packet pkt(uint8_t route, const std::vector<uint8_t>& path, uint8_t size) {
  return makePacket(route, path, size);
}

static void add(HopFilter& f, const char* hex) {
  Res r = run(f, (std::string("filter hop add ") + hex).c_str());
  ASSERT_TRUE(r.handled);
  ASSERT_TRUE(r.changed) << hex << ": " << r.reply;
}

// all drops of entry i, over the three path hash sizes
static uint32_t drops(const HopFilter& f, int i) { return f.dropped(i, 1) + f.dropped(i, 2) + f.dropped(i, 3); }

static std::vector<uint8_t> fileOf(HopFilter& f) {
  uint8_t buf[HPF_FILE_MAX];
  size_t n = f.save(buf);
  return std::vector<uint8_t>(buf, buf + n);
}

// the CRC at the end of a hand made file
static void fixCrc(std::vector<uint8_t>& v) {
  uint32_t crc = hpfCrc32(v.data(), v.size() - 4);
  for (int k = 0; k < 4; k++) v[v.size() - 4 + k] = (uint8_t)(crc >> (8 * k));
}

// load through a heap buffer of exactly the file size: the sanitizer sees a read behind it
static uint8_t loadExact(HopFilter& f, const std::vector<uint8_t>& v) {
  uint8_t* heap = new uint8_t[v.size() ? v.size() : 1];
  if (v.size()) memcpy(heap, v.data(), v.size());
  uint8_t r = f.load(heap, v.size());
  delete[] heap;
  return r;
}

// the rule prefixes of the tests: first bytes all different, so every hash size tells them apart
static const char* A = "aabbcc";
static const char* B = "112233";
static const char* X = "778899";
static const char* Y = "e1e2e3";

// a flood whose path entries are the named prefixes cut to `size` bytes each
static mesh::Packet fl(const std::vector<const char*>& names, uint8_t size) {
  std::vector<uint8_t> path;
  for (const char* n : names)
    for (uint8_t k = 0; k < size; k++) {
      unsigned v;
      sscanf(n + 2 * k, "%2x", &v);
      path.push_back((uint8_t)v);
    }
  return pkt(ROUTE_TYPE_FLOOD, path, size);
}

static std::string cmdAdd(const std::string& rest) { return "filter hop add " + rest; }

TEST(HopFilterAnchors, EveryRuleAgainstEveryPathForEveryHashSize) {
  // rules: 0 end,1 (A)  1 start,1 (A)  2 end,2 (A,B)  3 start,2 (A,B)  4 path,2 (A,B). Paths and which rules hit, by hand.
  struct Rule { const char* arg; uint8_t mode; const char* reply; };
  const Rule rules[5] = {
    {"aabbcc", 0, "OK aabbcc blocked, no. 1"},
    {"start aabbcc", HPF_ANCHOR_START, "OK start:aabbcc blocked, no. 1"},
    {"end aabbcc,112233", HPF_TWO | HPF_ANCHOR_END, "OK end:aabbcc,112233 blocked, no. 1"},
    {"start aabbcc,112233", HPF_TWO | HPF_ANCHOR_START, "OK start:aabbcc,112233 blocked, no. 1"},
    {"path aabbcc,112233", HPF_TWO | HPF_ANCHOR_PATH, "OK path:aabbcc,112233 blocked, no. 1"},
  };
  struct Case { std::vector<const char*> path; const char* hit; };   // hit: one character per rule, 1 = dropped
  const Case cases[] = {
    {{}, "00000"},
    {{A}, "11000"},
    {{B}, "00000"},
    {{A, B}, "01111"},     // A,B: the end is B, so rule 0 (last = A) does not hit
    {{B, A}, "10000"},     // B,A: A last
    {{X, A, B}, "00101"},
    {{A, B, X}, "01011"},
    {{X, A, B, Y}, "00001"},
    {{A, X, B}, "01000"},  // A,X,B: A first; the run A,B is split
    {{X, Y, A}, "10000"},
    {{X, Y, B}, "00000"},
    {{A, A, B}, "01101"},  // A,A,B: ends in A,B, starts A,A (not A,B)
    {{A, B, A, B}, "01111"},
    {{B, A, B, A}, "10001"},
    {{X, B, A}, "10000"},
  };
  for (uint8_t size = 1; size <= 3; size++)
    for (int r = 0; r < 5; r++)
      for (const Case& c : cases) {
        HopFilter f = fresh();
        Res a = run(f, cmdAdd(rules[r].arg).c_str());
        ASSERT_TRUE(a.changed) << rules[r].arg << ": " << a.reply;
        EXPECT_EQ(a.reply, rules[r].reply);
        EXPECT_EQ(f.entry(0).mode, rules[r].mode);
        mesh::Packet p = fl(c.path, size);
        bool want = c.hit[r] == '1';
        EXPECT_EQ(f.dropsPacket(&p), want) << "size " << (int)size << " rule " << rules[r].arg << " path len " << c.path.size() << " case "
                                           << (&c - cases);
        EXPECT_EQ(drops(f, 0), want ? 1u : 0u);
      }
}

TEST(HopFilterAnchors, TheDecisionExamplesOfRuleAB) {
  for (uint8_t size = 1; size <= 3; size++) {
    HopFilter f = fresh();
    EXPECT_TRUE(run(f, cmdAdd("path aabbcc,112233").c_str()).changed);
    mesh::Packet xaby = fl({X, A, B, Y}, size), ab = fl({A, B}, size), axb = fl({A, X, B}, size), ba = fl({B, A}, size);
    EXPECT_TRUE(f.dropsPacket(&xaby));
    EXPECT_TRUE(f.dropsPacket(&ab));
    EXPECT_FALSE(f.dropsPacket(&axb));
    EXPECT_FALSE(f.dropsPacket(&ba));
  }
}

TEST(HopFilterAnchors, ShortPathsAreNeverHitByALongerRun) {
  for (uint8_t size = 1; size <= 3; size++) {
    HopFilter f = fresh();
    EXPECT_TRUE(run(f, cmdAdd("start aabbcc,112233").c_str()).changed);
    EXPECT_TRUE(run(f, cmdAdd("end aabbcc,112233").c_str()).changed);
    EXPECT_TRUE(run(f, cmdAdd("path aabbcc,112233").c_str()).changed);
    mesh::Packet zero = fl({}, size), one = fl({A}, size), oneB = fl({B}, size);
    EXPECT_FALSE(f.dropsPacket(&zero));
    EXPECT_FALSE(f.dropsPacket(&one));
    EXPECT_FALSE(f.dropsPacket(&oneB));
    for (int i = 0; i < 3; i++) EXPECT_EQ(drops(f, i), 0u);
    // one entry: end and start of one prefix hit, a run of 1 on a path of 1 is fine
    HopFilter g = fresh();
    add(g, A);
    EXPECT_TRUE(run(g, cmdAdd("start aabbcc").c_str()).changed);
    EXPECT_TRUE(g.dropsPacket(&one));
    EXPECT_FALSE(g.dropsPacket(&zero));
  }
}

TEST(HopFilterAnchors, OnlyTheBytesThePathCarriesAreCompared) {
  HopFilter f = fresh();
  add(f, "aabbcc");
  mesh::Packet one = pkt(ROUTE_TYPE_FLOOD, {0xaa}, 1), two = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbb}, 2), twoOff = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbd}, 2),
               three = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0xcd}, 3);
  EXPECT_TRUE(f.dropsPacket(&one));
  EXPECT_TRUE(f.dropsPacket(&two));
  EXPECT_FALSE(f.dropsPacket(&twoOff));
  EXPECT_FALSE(f.dropsPacket(&three));
  HopFilter g = fresh();
  EXPECT_TRUE(run(g, "filter hop add path aabbcc,112233").changed);
  mesh::Packet s1 = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0x11}, 1), s2 = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0x11, 0x22}, 2),
               s3 = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0x11, 0x23}, 2), s4 = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0xbb, 0xcc, 0x11, 0x22, 0x34}, 3);
  EXPECT_TRUE(g.dropsPacket(&s1));    // with one byte per entry the run is aa,11
  EXPECT_TRUE(g.dropsPacket(&s2));
  EXPECT_FALSE(g.dropsPacket(&s3));
  EXPECT_FALSE(g.dropsPacket(&s4));
}

TEST(HopFilterAnchors, RulesCountSeparatelyAndOnePacketCountsOnceAtTheFirstRule) {
  HopFilter f = fresh();
  add(f, A);                                                  // 1: end A
  EXPECT_TRUE(run(f, cmdAdd("start aabbcc").c_str()).changed);       // 2: start A
  EXPECT_TRUE(run(f, cmdAdd("path 112233,778899").c_str()).changed); // 3: path B,X
  mesh::Packet p1 = fl({X, A}, 1), p2 = fl({A, X}, 1), p3 = fl({Y, B, X, Y}, 1), p4 = fl({A}, 1), p5 = fl({Y, X, B}, 1);
  EXPECT_TRUE(f.dropsPacket(&p1));    // end A
  EXPECT_TRUE(f.dropsPacket(&p2));    // start A
  EXPECT_TRUE(f.dropsPacket(&p3));    // path B,X
  EXPECT_TRUE(f.dropsPacket(&p4));    // end A and start A: counted at rule 1 only
  EXPECT_FALSE(f.dropsPacket(&p5));   // X,B is the other way round
  EXPECT_EQ(drops(f, 0), 2u);
  EXPECT_EQ(drops(f, 1), 1u);
  EXPECT_EQ(drops(f, 2), 1u);
  f.resetCounters();
  for (int i = 0; i < 3; i++) EXPECT_EQ(drops(f, i), 0u);
}

TEST(HopFilterAnchors, DirectPacketsAndSwitchOffAreNotFilteredInAnyRule) {
  HopFilter f = fresh();
  add(f, A);
  EXPECT_TRUE(run(f, cmdAdd("start aabbcc").c_str()).changed);
  EXPECT_TRUE(run(f, cmdAdd("path aabbcc,112233").c_str()).changed);
  mesh::Packet d1 = pkt(ROUTE_TYPE_DIRECT, {0xaa, 0x11}, 1), d2 = pkt(ROUTE_TYPE_TRANSPORT_DIRECT, {0xaa}, 1), t = pkt(ROUTE_TYPE_TRANSPORT_FLOOD, {0xaa, 0x11}, 1);
  EXPECT_FALSE(f.dropsPacket(&d1));
  EXPECT_FALSE(f.dropsPacket(&d2));
  EXPECT_TRUE(f.dropsPacket(&t));
  f.setSwitch(false);
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, {0xaa, 0x11}, 1);
  EXPECT_FALSE(f.dropsPacket(&p));
}

TEST(HopFilterAnchors, EveryPathLenValueIsSafeForEveryRule) {
  HopFilter f = fresh();
  add(f, "aaaaaa");
  EXPECT_TRUE(run(f, cmdAdd("start bbbbbb").c_str()).changed);
  EXPECT_TRUE(run(f, cmdAdd("end aaaaaa,aaaaab").c_str()).changed);
  EXPECT_TRUE(run(f, cmdAdd("path aaaaab,aaaaaa").c_str()).changed);
  for (int len = 0; len < 256; len++) {
    mesh::Packet p;
    p.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
    p.path_len = (uint8_t)len;
    memset(p.path, 0xaa, sizeof(p.path));
    uint8_t size = p.getPathHashSize(), count = p.getPathHashCount();
    bool r = f.dropsPacket(&p);   // an invalid length is never read behind path[]
    if (count == 0 || size > 3 || (size_t)count * size > MAX_PATH_SIZE) EXPECT_FALSE(r) << len;
    else EXPECT_TRUE(r) << len;   // the whole path is 0xaa: the rule end A hits
  }
}

// ---- commands -------------------------------------------------------------------------------------------------------

TEST(HopFilterAnchors, AddTakesAnAnchorAndOneOrTwoHops) {
  HopFilter f = fresh();
  EXPECT_EQ(run(f, "filter hop add 112233").reply, "OK 112233 blocked, no. 1");                // the old form: end, one prefix
  EXPECT_EQ(run(f, "filter hop add end 112233").reply, "Err - already in the list");           // end is the default, said or not
  EXPECT_EQ(run(f, "filter hop add start 112233").reply, "OK start:112233 blocked, no. 2");    // same prefix, other anchor
  EXPECT_EQ(run(f, "filter hop add start 112233").reply, "Err - already in the list");
  EXPECT_EQ(run(f, "filter hop add start 112233aabb445566").reply, "Err - already in the list");   // longer value: 3 bytes count
  EXPECT_EQ(run(f, "filter hop add  AABBCC00,445566FF ").reply, "OK end:aabbcc,445566 blocked, no. 3");   // no anchor with two: end
  EXPECT_EQ(run(f, "filter hop add end aabbcc,445566").reply, "Err - already in the list");
  EXPECT_EQ(run(f, "filter hop add 445566,aabbcc").reply, "OK end:445566,aabbcc blocked, no. 4");   // the other order is its own rule
  EXPECT_EQ(run(f, "filter hop add start aabbcc,445566").reply, "OK start:aabbcc,445566 blocked, no. 5");
  EXPECT_EQ(run(f, "filter hop add path aabbcc,445566").reply, "OK path:aabbcc,445566 blocked, no. 6");
  EXPECT_EQ(f.count(), 6);
  EXPECT_EQ(f.entry(0).mode, 0);
  EXPECT_EQ(f.entry(1).mode, HPF_ANCHOR_START);
  EXPECT_EQ(f.entry(2).mode, HPF_TWO);
  EXPECT_EQ(f.entry(2).prefix2[2], 0x66);
  EXPECT_EQ(f.entry(3).prefix[0], 0x44);
  EXPECT_EQ(f.entry(3).prefix2[0], 0xaa);
  EXPECT_EQ(f.entry(4).mode, HPF_TWO | HPF_ANCHOR_START);
  EXPECT_EQ(f.entry(5).mode, HPF_TWO | HPF_ANCHOR_PATH);
  EXPECT_EQ(f.entry(0).prefix2[0], 0);
  EXPECT_EQ(f.entry(1).prefix2[0], 0);
  EXPECT_EQ(f.entry(5).reserve, 0);
}

TEST(HopFilterAnchors, RejectedCombinationsAndInputs) {
  HopFilter f = fresh();
  struct { const char* cmd; const char* reply; } cases[] = {
    {"filter hop add path 112233", "Err - path needs two hops: hexA,hexB"},
    {"filter hop add path", "Err - hex of a public key or its first bytes needed"},
    {"filter hop add start", "Err - hex of a public key or its first bytes needed"},
    {"filter hop add 112233,445566,778899", "Err - an even number of hex characters"},
    {"filter hop add 112233 445566", "Err - one value only; two hops as hexA,hexB without a blank"},
    {"filter hop add start 112233 445566", "Err - one value only; two hops as hexA,hexB without a blank"},
    {"filter hop add 112233,", "Err - hex of a public key or its first bytes needed"},
    {"filter hop add ,112233", "Err - hex of a public key or its first bytes needed"},
    {"filter hop add 112233,4455", "Err - at least 6 hex characters (3 bytes)"},
    {"filter hop add 112233,44556", "Err - an even number of hex characters"},
    {"filter hop add 112233,44556g", "Err - hex characters only"},
    {"filter hop add 112233,44556z", "Err - hex characters only"},
    {"filter hop add 112233,112233", "Err - both hops are the same repeater"},
    {"filter hop add 112233,112233ff", "Err - both hops are the same repeater"},
    {"filter hop add path 112233,112233", "Err - both hops are the same repeater"},
    {"filter hop add 112233,abcdef", "Err - that is this repeater's own key"},
    {"filter hop add abcdef0102,112233", "Err - that is this repeater's own key"},
    {"filter hop add start abcdef", "Err - that is this repeater's own key"},
    {"filter hop add first 112233", "Err - one value only; two hops as hexA,hexB without a blank"},
    {"filter hop add END 112233", "Err - one value only; two hops as hexA,hexB without a blank"},
    {"filter hop add 1122", "Err - at least 6 hex characters (3 bytes)"},
    {"filter hop add 112233,1", "Err - an even number of hex characters"},
  };
  for (auto& c : cases) {
    Res r = run(f, c.cmd);
    EXPECT_TRUE(r.handled) << c.cmd;
    EXPECT_FALSE(r.changed) << c.cmd;
    EXPECT_EQ(r.reply, c.reply) << c.cmd;
  }
  std::string k65(130, 'a');
  EXPECT_EQ(run(f, ("filter hop add " + k65).c_str()).reply, "Err - at most 64 hex characters");
  EXPECT_EQ(run(f, ("filter hop add 112233," + k65).c_str()).reply, "Err - at most 64 hex characters");
  EXPECT_EQ(run(f, ("filter hop add " + k65 + "," + k65 + k65).c_str()).reply, "Err - at most 64 hex characters");
  EXPECT_EQ(f.count(), 0);
}

TEST(HopFilterAnchors, FullListRefusesEveryRule) {
  HopFilter f = fresh();
  for (int i = 0; i < HPF_MAX_ENTRIES; i++) {
    char hex[16];
    snprintf(hex, sizeof(hex), "40%02x00", i);
    add(f, hex);
  }
  EXPECT_EQ(run(f, "filter hop add start 500000").reply, "Err - list full (8 entries)");
  EXPECT_EQ(run(f, "filter hop add 500000,600000").reply, "Err - list full (8 entries)");
  EXPECT_EQ(run(f, "filter hop add start 400000").reply, "Err - list full (8 entries)");   // a new rule, not a duplicate
  EXPECT_EQ(run(f, "filter hop add 400000").reply, "Err - already in the list");
  EXPECT_EQ(f.count(), HPF_MAX_ENTRIES);
}

TEST(HopFilterAnchors, DelNamesTheRuleByAnchorAndNumberOfHops) {
  HopFilter f = fresh();
  add(f, "112233");
  EXPECT_TRUE(run(f, "filter hop add start 112233").changed);
  EXPECT_TRUE(run(f, "filter hop add 112233,445566").changed);
  EXPECT_TRUE(run(f, "filter hop add 112244,445566").changed);
  EXPECT_TRUE(run(f, "filter hop add path 445566,112233").changed);
  mesh::Packet hit = fl({X, B}, 1);
  EXPECT_EQ(run(f, "filter hop del 998877").reply, "Err - not in the list");
  EXPECT_EQ(run(f, "filter hop del 445566").reply, "Err - not in the list");            // only as a run of two listed
  EXPECT_EQ(run(f, "filter hop del start 445566").reply, "Err - not in the list");
  EXPECT_EQ(run(f, "filter hop del start 112233,445566").reply, "Err - not in the list");   // end is listed, start is not
  EXPECT_EQ(run(f, "filter hop del 11,445566").reply, "Err - more than one entry starts so, give more characters");
  EXPECT_EQ(run(f, "filter hop del 1122,4455").reply, "Err - more than one entry starts so, give more characters");   // 112233 and 112244
  EXPECT_EQ(run(f, "filter hop del 112233,4455").reply, "OK deleted end:112233,445566");   // a prefix of the second hop is enough
  EXPECT_EQ(f.count(), 4);
  EXPECT_EQ(run(f, "filter hop del path 445566,112233").reply, "OK deleted path:445566,112233");
  EXPECT_EQ(run(f, "filter hop del end 112244,445566").reply, "OK deleted end:112244,445566");
  EXPECT_EQ(f.count(), 2);
  Res d = run(f, "filter hop del start 112233");
  EXPECT_TRUE(d.changed);
  EXPECT_EQ(d.reply, "OK deleted start:112233");
  EXPECT_EQ(f.count(), 1);
  EXPECT_EQ(f.entry(0).mode, 0);   // the end rule is still there
  EXPECT_EQ(f.entry(1).prefix[0], 0);
  EXPECT_TRUE(f.dropsPacket(&hit));
  Res e = run(f, "filter hop del end 112233");
  EXPECT_TRUE(e.changed);
  EXPECT_EQ(e.reply, "OK deleted 112233");
  EXPECT_EQ(f.count(), 0);
  // a whole key
  EXPECT_TRUE(run(f, "filter hop add path aabbcc00112233445566778899aabbccddeeff00112233445566778899aabbcc,112233ff").changed);
  EXPECT_EQ(run(f, "filter hop del path aabbcc,11").reply, "OK deleted path:aabbcc,112233");
  // refusals of the argument
  EXPECT_EQ(run(f, "filter hop del path 112233").reply, "Err - path needs two hops: hexA,hexB");
  EXPECT_EQ(run(f, "filter hop del 11 22").reply, "Err - one value only; two hops as hexA,hexB without a blank");
  EXPECT_EQ(run(f, "filter hop del 112233 1").reply, "Err - one value only; two hops as hexA,hexB without a blank");
  EXPECT_EQ(run(f, "filter hop del 11,zz").reply, "Err - hex characters only");
}

TEST(HopFilterAnchors, DelKeepsTheCounterOfTheRulesThatMoveUp) {
  HopFilter f = fresh();
  add(f, "112233");
  EXPECT_TRUE(run(f, "filter hop add start 445566").changed);
  EXPECT_TRUE(run(f, "filter hop add path 778899,aabbcc").changed);
  mesh::Packet p = fl({"778899", "aabbcc"}, 3), q = fl({"445566", "ffeedd"}, 3);
  EXPECT_TRUE(f.dropsPacket(&p));
  EXPECT_TRUE(f.dropsPacket(&q));
  EXPECT_TRUE(f.dropsPacket(&q));
  EXPECT_EQ(drops(f, 1), 2u);
  EXPECT_EQ(drops(f, 2), 1u);
  EXPECT_TRUE(run(f, "filter hop del 112233").changed);
  EXPECT_EQ(drops(f, 0), 2u);
  EXPECT_EQ(drops(f, 1), 1u);
  EXPECT_EQ(drops(f, 2), 0u);
  EXPECT_EQ(f.entry(0).mode, HPF_ANCHOR_START);
  EXPECT_EQ(f.entry(1).mode, HPF_TWO | HPF_ANCHOR_PATH);
}

TEST(HopFilterAnchors, ListShowsEveryRuleAndStaysUnchangedForEndWithOneHop) {
  HopFilter f = fresh();
  add(f, "102030");
  EXPECT_TRUE(run(f, "filter hop add start 405060").changed);
  EXPECT_TRUE(run(f, "filter hop add path 708090,a0b0c0").changed);
  EXPECT_TRUE(run(f, "filter hop add d1d2d3,e1e2e3").changed);
  EXPECT_TRUE(run(f, "filter hop add start f1f2f3,f4f5f6").changed);
  mesh::Packet p = fl({"102030"}, 3), q = fl({"405060", "ffeedd"}, 3);
  f.dropsPacket(&p);
  f.dropsPacket(&q);
  f.dropsPacket(&q);
  EXPECT_EQ(run(f, "filter hop list").reply,
            "1/1\n1 102030 0/0/1\n2 start:405060 0/0/2\n3 path:708090,a0b0c0 0/0/0\n4 end:d1d2d3,e1e2e3 0/0/0\n5 start:f1f2f3,f4f5f6 0/0/0");
  // full list of the longest lines: every page within the limit, every rule seen once
  HopFilter g = fresh();
  for (int i = 0; i < HPF_MAX_ENTRIES; i++) {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "filter hop add start %02x%02x%02x,%02x%02x%02x", 0x10 + i, 0x20 + i, 0x30 + i, 0x80 + i, 0x90 + i, 0xa0 + i);
    EXPECT_TRUE(run(g, cmd).changed) << cmd;
  }
  mesh::Packet big = pkt(ROUTE_TYPE_FLOOD, {0x10, 0x20, 0x30, 0x80, 0x90, 0xa0}, 3);
  for (int i = 0; i < 100; i++) g.dropsPacket(&big);
  g._dropped[7][0] = 4294967295u;
  uint8_t first[HPF_MAX_ENTRIES + 1];
  uint8_t pages = g.pages(first);
  EXPECT_GE(pages, 2);
  std::string all;
  for (int pg = 1; pg <= pages; pg++) {
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "filter hop list %d", pg);
    Res r = run(g, cmd);
    EXPECT_LE(r.reply.size(), (size_t)HPF_REPLY_MAX) << "page " << pg;
    all += r.reply;
  }
  EXPECT_NE(all.find("\n1 start:102030,8090a0 0/0/100"), std::string::npos) << all;
  EXPECT_NE(all.find("\n8 start:172737,8797a7 4294967295/0/0"), std::string::npos) << all;
  // every reply of add and del with whole keys is within the limit, too
  HopFilter h = fresh();
  std::string key64 = "aabbcc00112233445566778899aabbccddeeff00112233445566778899aabbcc";
  std::string args = "path " + key64 + "," + "ddeeff" + key64.substr(6);
  Res a = run(h, ("filter hop add " + args).c_str());
  EXPECT_TRUE(a.changed);
  EXPECT_LE(a.reply.size(), (size_t)HPF_REPLY_MAX);
  Res d = run(h, ("filter hop del " + args).c_str());
  EXPECT_TRUE(d.changed);
  EXPECT_LE(d.reply.size(), (size_t)HPF_REPLY_MAX);
}

TEST(HopFilterAnchors, EveryReplyOfRandomInputsIsWithinTheLimit) {
  static const char* words[] = {"add", "del", "list", "start", "end", "path", "112233", "aabbcc", "abcdef", "1", "ab", "zz", "99999999", "", ",",
                                "112233,445566", "112233,", ",112233", "445566,112233,aabbcc",
                                "112233445566778899aabbccddeeff00112233445566778899aabbccddeeff0011"};
  uint32_t seed = 12345;
  HopFilter f = fresh();
  for (int n = 0; n < 6000; n++) {
    std::string cmd = "filter hop";
    for (int k = 0; k < 4; k++) {
      seed = seed * 1664525u + 1013904223u;
      cmd += std::string(" ") + words[(seed >> 16) % (sizeof(words) / sizeof(words[0]))];
    }
    Res r = run(f, cmd.c_str());
    ASSERT_TRUE(r.handled) << cmd;
    ASSERT_LE(r.reply.size(), (size_t)HPF_REPLY_MAX) << cmd;
    ASSERT_LE((int)f.count(), HPF_MAX_ENTRIES) << cmd;
    if (n % 97 == 0) f.factory();
  }
}

// ---- file -----------------------------------------------------------------------------------------------------------

// The file of the first version (reserve 0 in every entry), made with Python's zlib.crc32, not with the code under test
static const uint8_t OLD_FILE[28] = {0x48, 0x50, 0x46, 0x31, 0x01, 0x02, 0x01, 0x00, 0x11, 0x22, 0x33, 0x00, 0x00, 0x00,
                                     0x00, 0x00, 0x44, 0x55, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc3, 0x72, 0x4c, 0xeb};

// A file of five rules (end 1, start 1, end 2, start 2, path 2): the bytes written out, the CRC from Python
static const uint8_t NEW_FILE[52] = {0x48, 0x50, 0x46, 0x31, 0x01, 0x05, 0x01, 0x00, 0xaa, 0xbb, 0xcc, 0x00, 0x00, 0x00, 0x00, 0x00,
                                     0x11, 0x22, 0x33, 0x01, 0x00, 0x00, 0x00, 0x00, 0x44, 0x55, 0x66, 0x04, 0x77, 0x88, 0x99, 0x00,
                                     0x01, 0x02, 0x03, 0x05, 0x04, 0x05, 0x06, 0x00, 0xa1, 0xa2, 0xa3, 0x06, 0xb1, 0xb2, 0xb3, 0x00,
                                     0x24, 0xbd, 0x74, 0x5c};

TEST(HopFilterAnchorFile, AFileOfTheFirstVersionLoadsAsRulesOfEndWithOneHop) {
  HopFilter f = fresh();
  std::vector<uint8_t> v(OLD_FILE, OLD_FILE + sizeof(OLD_FILE));
  ASSERT_EQ(loadExact(f, v), HPF_OK);
  EXPECT_EQ(f.count(), 2);
  EXPECT_TRUE(f.on());
  EXPECT_EQ(f.entry(0).mode, 0);
  EXPECT_EQ(f.entry(1).mode, 0);
  EXPECT_EQ(f.entry(1).prefix[2], 0x66);
  mesh::Packet p = fl({"778899", "445566"}, 3), q = fl({"112233", "778899"}, 3);
  EXPECT_TRUE(f.dropsPacket(&p));
  EXPECT_FALSE(f.dropsPacket(&q));   // 112233 is first here, the old rule is the last entry
  EXPECT_EQ(run(f, "filter hop list").reply, "1/1\n1 112233 0/0/0\n2 445566 0/0/1");
  EXPECT_EQ(fileOf(f), v);           // saved again it is the very same file
}

TEST(HopFilterAnchorFile, TheLayoutOfAFileWithEveryKindOfRule) {
  HopFilter f = fresh();
  add(f, "aabbcc");
  EXPECT_TRUE(run(f, "filter hop add start 112233").changed);
  EXPECT_TRUE(run(f, "filter hop add end 445566,778899").changed);
  EXPECT_TRUE(run(f, "filter hop add start 010203,040506").changed);
  EXPECT_TRUE(run(f, "filter hop add path a1a2a3,b1b2b3").changed);
  std::vector<uint8_t> v(NEW_FILE, NEW_FILE + sizeof(NEW_FILE));
  EXPECT_EQ(fileOf(f), v);
  HopFilter g = fresh();
  ASSERT_EQ(loadExact(g, v), HPF_OK);
  EXPECT_EQ(g.count(), 5);
  EXPECT_EQ(g.entry(1).mode, HPF_ANCHOR_START);
  EXPECT_EQ(g.entry(2).mode, HPF_TWO);
  EXPECT_EQ(g.entry(2).prefix2[1], 0x88);
  EXPECT_EQ(g.entry(4).mode, HPF_TWO | HPF_ANCHOR_PATH);
  EXPECT_EQ(fileOf(g), v);
  mesh::Packet p = fl({"778899", "445566", "778899", "ffeedd"}, 3);
  EXPECT_TRUE(g.dropsPacket(&p) == false);
  mesh::Packet q = fl({"ffeedd", "445566", "778899"}, 3);
  EXPECT_TRUE(g.dropsPacket(&q));
  EXPECT_EQ(drops(g, 2), 1u);
}

TEST(HopFilterAnchorFile, RoundTripOfEveryRuleMixWithZeroToEightRules) {
  for (int n = 0; n <= HPF_MAX_ENTRIES; n++) {
    HopFilter f = fresh();
    for (int i = 0; i < n; i++) {
      static const char* const forms[] = {"", "start ", "end ", "path ", "start ", "end "};
      int m = i % 6;
      char cmd[96], two[24] = "";
      if (m >= 2) snprintf(two, sizeof(two), ",%02x%02x%02x", 0x70 + i, 0x71 + i, 0x72 + i);
      snprintf(cmd, sizeof(cmd), "filter hop add %s%02x%02x%02x%s", forms[m], 0x40 + i, 0x50 + 2 * i, 0x60 + 3 * i, two);
      EXPECT_TRUE(run(f, cmd).changed) << cmd;
    }
    std::vector<uint8_t> file = fileOf(f);
    EXPECT_EQ(file.size(), (size_t)(HPF_FILE_HEAD + n * HPF_ENTRY_SIZE + 4));
    HopFilter g = fresh();
    EXPECT_EQ(loadExact(g, file), HPF_OK) << n;
    EXPECT_EQ(g.count(), n);
    for (int i = 0; i < n; i++) EXPECT_EQ(memcmp(&g.entry(i), &f.entry(i), HPF_ENTRY_SIZE), 0) << n << "/" << i;
    EXPECT_EQ(fileOf(g), file) << n;
  }
}

TEST(HopFilterAnchorFile, EveryValidModeLoadsAndEveryInvalidOneIsRefused) {
  for (int mode = 0; mode < 256; mode++) {
    HopFilter base = fresh();
    add(base, "112233");
    std::vector<uint8_t> v = fileOf(base);
    v[HPF_FILE_HEAD + 3] = (uint8_t)mode;
    if (mode & HPF_TWO) { v[HPF_FILE_HEAD + 4] = 0x44; v[HPF_FILE_HEAD + 5] = 0x55; v[HPF_FILE_HEAD + 6] = 0x66; }
    fixCrc(v);
    bool valid = mode == 0 || mode == 1 || mode == 4 || mode == 5 || mode == 6;
    HopFilter f = fresh();
    EXPECT_EQ(loadExact(f, v), valid ? HPF_OK : HPF_FAULT_ENTRY) << mode;
    EXPECT_EQ(f.on(), valid) << mode;
    EXPECT_EQ(f.count(), valid ? 1 : 0) << mode;
  }
}

TEST(HopFilterAnchorFile, TheSamePrefixWithAnotherAnchorIsNoDuplicateButTheSameRuleTwiceIs) {
  HopFilter f = fresh();
  add(f, "112233");
  EXPECT_TRUE(run(f, "filter hop add start 112233").changed);
  EXPECT_TRUE(run(f, "filter hop add 112233,445566").changed);
  EXPECT_TRUE(run(f, "filter hop add path 112233,445566").changed);
  EXPECT_TRUE(run(f, "filter hop add path 445566,112233").changed);
  std::vector<uint8_t> good = fileOf(f);
  HopFilter g = fresh();
  EXPECT_EQ(loadExact(g, good), HPF_OK);
  EXPECT_EQ(g.count(), 5);
  for (int dup = 0; dup < 5; dup++) {   // each rule twice in a file of two
    auto v = good;
    v.resize(HPF_FILE_HEAD + 2 * HPF_ENTRY_SIZE + 4);
    memcpy(&v[HPF_FILE_HEAD], &good[HPF_FILE_HEAD + dup * HPF_ENTRY_SIZE], HPF_ENTRY_SIZE);
    memcpy(&v[HPF_FILE_HEAD + HPF_ENTRY_SIZE], &good[HPF_FILE_HEAD + dup * HPF_ENTRY_SIZE], HPF_ENTRY_SIZE);
    v[5] = 2;
    fixCrc(v);
    HopFilter h = fresh();
    EXPECT_EQ(loadExact(h, v), HPF_FAULT_ENTRY) << dup;
    EXPECT_FALSE(h.on()) << dup;
  }
}

TEST(HopFilterAnchorFile, EverySingleFlippedBitOfAFileWithEveryKindOfRuleIsRefused) {
  std::vector<uint8_t> good(NEW_FILE, NEW_FILE + sizeof(NEW_FILE));
  for (size_t byte = 0; byte < good.size(); byte++)
    for (int bit = 0; bit < 8; bit++) {
      auto v = good;
      v[byte] ^= (uint8_t)(1 << bit);
      HopFilter f = fresh();
      EXPECT_NE(loadExact(f, v), HPF_OK) << byte << "." << bit;
      EXPECT_FALSE(f.on()) << byte << "." << bit;
      EXPECT_EQ(f.count(), 0) << byte << "." << bit;
    }
}


// The collision warning looks at both prefixes of a run of two, and the reply stays within the limit.
TEST(HopFilterAnchors, CollisionWarningCoversBothPrefixesOfARun) {
  Neighbours nb;
  auto key = [](uint8_t a, uint8_t b, uint8_t c) { std::vector<uint8_t> k(32, 0); k[0] = a; k[1] = b; k[2] = c; return k; };
  nb.keys = {key(0xaa, 0x11, 0x22), key(0x11, 0x99, 0x99), key(0x11, 0x98, 0x98), key(0x55, 0, 0)};
  auto go = [&](const char* c) {
    HopFilter f = fresh();
    char reply[HPF_REPLY_MAX + 1];
    bool ch;
    EXPECT_TRUE(f.command(c, reply, &ch, ASELF, Neighbours::next, &nb));
    EXPECT_LE(strlen(reply), (size_t)HPF_REPLY_MAX) << c;
    return std::string(reply);
  };
  // only the first prefix collides
  EXPECT_EQ("OK start:aabbcc,550000 blocked, no. 1, Warn - 1 other neighbour(s) share the first byte aa, e.g. aa1122",
            go("filter hop add start aabbcc,550000"));
  // only the second prefix collides
  EXPECT_EQ("OK end:550000,112233 blocked, no. 1, Warn - 2 other neighbour(s) share the first byte 11, e.g. 119999",
            go("filter hop add 550000,112233"));
  // both collide: the second part is the short form
  EXPECT_EQ("OK path:aabbcc,112233 blocked, no. 1, Warn - 1 other neighbour(s) share the first byte aa, e.g. aa1122; 2 for 11, e.g. 119999",
            go("filter hop add path aabbcc,112233"));
  // none collides
  EXPECT_EQ("OK start:660000 blocked, no. 1", go("filter hop add start 660000"));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
