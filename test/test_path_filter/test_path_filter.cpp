// Host tests of the path1 filter (src/helpers/pathfilter/PathFilter.h, concept: docs/path1_filter.md): the rule
// (path hash size 1, flood only, any number of hops), the switches, the command, the file.
// Every expectation is written out here, nothing is taken from the code under test.
#include <gtest/gtest.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>

#include <Packet.h>

#include "helpers/pathfilter/PathFilter.h"

// a packet of the given route type and payload type with `count` path entries of `size` bytes
static mesh::Packet pkt(uint8_t route, uint8_t type, uint8_t size, uint8_t count) {
  mesh::Packet p;
  p.header = route | (type << PH_TYPE_SHIFT);
  p.setPathHashSizeAndCount(size, count);
  for (size_t i = 0; i < sizeof(p.path); i++) p.path[i] = (uint8_t)(0x10 + i);
  p.payload_len = 20;
  return p;
}

static PathFilter filterOn() {
  PathFilter f;
  f.begin();
  bool changed;
  char reply[CHF_REPLY_MAX + 1];
  EXPECT_TRUE(f.command("filter path1 on", true, reply, &changed));
  EXPECT_TRUE(changed);
  return f;
}

static std::string run(PathFilter& f, const char* cmd, bool main_on, bool* handled, bool* changed) {
  char reply[CHF_REPLY_MAX + 1];
  strcpy(reply, "untouched-marker");
  *handled = f.command(cmd, main_on, reply, changed);
  return reply;
}

// ------------------------------------------------------------------------------------------------------------------
// the rule

TEST(PathFilter, FactoryIsOffAndDropsNothing) {
  PathFilter f;
  f.begin();
  EXPECT_FALSE(f.on());
  EXPECT_EQ(f.fault(), CHF_OK);
  for (uint8_t size = 1; size <= 3; size++)
    for (uint8_t count : {0, 1, 5}) {
      mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, size, count);
      EXPECT_FALSE(f.blocksForward(&p, true));
    }
  EXPECT_EQ(f.blocked(), 0u);
}

TEST(PathFilter, SizeOneIsDroppedAtEveryHopCountSizeTwoAndThreeAreNot) {
  PathFilter f = filterOn();
  for (uint8_t count = 0; count <= 21; count++) {   // 3 bytes per entry: at most 21 entries fit the 64 byte path
    for (uint8_t size = 1; size <= 3; size++) {
      if ((size_t)count * size > MAX_PATH_SIZE) continue;
      mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, size, count);
      EXPECT_EQ(f.blocksForward(&p, true), size == 1) << "size " << (int)size << " count " << (int)count;
    }
  }
  for (uint8_t count : {22, 40, 63}) {   // size 1 up to 63 entries
    mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, count);
    EXPECT_TRUE(f.blocksForward(&p, true)) << (int)count;
  }
}

TEST(PathFilter, ZeroHopsWithSizeOneIsDroppedToo) {
  PathFilter f = filterOn();
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 1, 0);
  EXPECT_EQ(p.getPathHashCount(), 0);
  EXPECT_TRUE(f.blocksForward(&p, true));
  mesh::Packet q = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 2, 0);   // the sender chose 2 bytes: passes
  EXPECT_FALSE(f.blocksForward(&q, true));
}

TEST(PathFilter, TransportFloodCountsAsFlood) {
  PathFilter f = filterOn();
  mesh::Packet p = pkt(ROUTE_TYPE_TRANSPORT_FLOOD, PAYLOAD_TYPE_GRP_TXT, 1, 2);
  EXPECT_TRUE(f.blocksForward(&p, true));
}

TEST(PathFilter, DirectPacketsAreNeverDroppedNotEvenWithPathLenZero) {
  PathFilter f = filterOn();
  // a zero hop packet (Mesh::sendZeroHop) is direct with path_len 0, which reads as size 1: the reason for "flood only"
  for (uint8_t route : {ROUTE_TYPE_DIRECT, ROUTE_TYPE_TRANSPORT_DIRECT})
    for (uint8_t count : {0, 1, 3}) {
      mesh::Packet p = pkt(route, PAYLOAD_TYPE_TXT_MSG, 1, count);
      EXPECT_FALSE(f.blocksForward(&p, true)) << (int)route << "/" << (int)count;
    }
  EXPECT_EQ(f.blocked(), 0u);
}

TEST(PathFilter, EveryPayloadTypeIsDropped) {
  PathFilter f = filterOn();
  for (uint8_t type = 0; type <= PH_TYPE_MASK; type++) {
    mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, type, 1, 1);
    EXPECT_TRUE(f.blocksForward(&p, true)) << (int)type;
  }
}

TEST(PathFilter, EveryPathLenValueDecidesBySizeOnly) {
  PathFilter f = filterOn();
  for (int pl = 0; pl < 256; pl++) {
    mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 0);
    p.path_len = (uint8_t)pl;   // including the invalid ones: only the two size bits are read, never the path
    EXPECT_EQ(f.blocksForward(&p, true), (pl >> 6) == 0) << pl;
  }
}

TEST(PathFilter, MainSwitchOffOwnSwitchOffAndDamagedFileDropNothing) {
  PathFilter f = filterOn();
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 2);
  EXPECT_FALSE(f.blocksForward(&p, false));   // main switch off
  EXPECT_EQ(f.blocked(), 0u);
  EXPECT_TRUE(f.blocksForward(&p, true));
  bool handled, changed;
  run(f, "filter path1 off", true, &handled, &changed);
  EXPECT_FALSE(f.blocksForward(&p, true));     // own switch off
  run(f, "filter path1 on", true, &handled, &changed);
  EXPECT_TRUE(f.blocksForward(&p, true));
  uint8_t bad[PTF_FILE_SIZE] = {};
  EXPECT_NE(f.load(bad, sizeof(bad)), CHF_OK);
  EXPECT_FALSE(f.blocksForward(&p, true));     // damaged file
}

TEST(PathFilter, CounterCountsDropsOnlyAndResets) {
  PathFilter f = filterOn();
  mesh::Packet one = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 2);
  mesh::Packet two = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 2, 2);
  for (int i = 0; i < 5; i++) f.blocksForward(&one, true);
  for (int i = 0; i < 7; i++) f.blocksForward(&two, true);
  EXPECT_EQ(f.blocked(), 5u);
  bool handled, changed;
  EXPECT_EQ(run(f, "filter path1", true, &handled, &changed), "path1 filter on, 5 not forwarded");
  f.resetCounters();
  EXPECT_EQ(f.blocked(), 0u);
  EXPECT_EQ(run(f, "filter path1", true, &handled, &changed), "path1 filter on, 0 not forwarded");
}

// ------------------------------------------------------------------------------------------------------------------
// the command

TEST(PathFilterCommand, StateOnOffAndTheChangeFlag) {
  PathFilter f;
  f.begin();
  bool handled, changed;
  EXPECT_EQ(run(f, "filter path1", true, &handled, &changed), "path1 filter off, 0 not forwarded");
  EXPECT_TRUE(handled);
  EXPECT_FALSE(changed);
  EXPECT_EQ(run(f, "filter path1 on", true, &handled, &changed), "OK path1 filter on");
  EXPECT_TRUE(changed);
  EXPECT_TRUE(f.on());
  EXPECT_EQ(run(f, "filter path1 on", true, &handled, &changed), "OK path1 filter on");
  EXPECT_FALSE(changed);   // nothing new to save
  EXPECT_EQ(run(f, "filter path1 off", true, &handled, &changed), "OK path1 filter off");
  EXPECT_TRUE(changed);
  EXPECT_EQ(run(f, "filter path1 off", true, &handled, &changed), "OK path1 filter off");
  EXPECT_FALSE(changed);
  EXPECT_FALSE(f.on());
}

TEST(PathFilterCommand, MainSwitchOffIsSaidInTheReply) {
  PathFilter f;
  f.begin();
  bool handled, changed;
  std::string r = run(f, "filter path1 on", false, &handled, &changed);
  EXPECT_EQ(r, "OK path1 filter on, but the main switch is off (set filter on)");
  EXPECT_TRUE(f.on());
  EXPECT_EQ(run(f, "filter path1", false, &handled, &changed), "path1 filter on (main switch off, not active), 0 not forwarded");
}

TEST(PathFilterCommand, RefusedInputsLeaveTheSwitchAlone) {
  for (const char* c : {"filter path1 maybe", "filter path1 ON", "filter path1 on off", "filter path1 on x", "filter path1 1", "filter path1 o"}) {
    PathFilter f = filterOn();
    bool handled, changed;
    std::string r = run(f, c, true, &handled, &changed);
    EXPECT_TRUE(handled) << c;
    EXPECT_FALSE(changed) << c;
    EXPECT_EQ(r, "Err - filter path1 [on|off]") << c;
    EXPECT_TRUE(f.on()) << c;
  }
}

TEST(PathFilterCommand, OtherCommandsAreNotHandledAndLeaveTheReplyUntouched) {
  PathFilter f = filterOn();
  for (const char* c : {"filter", "filter hop add a1b2c3", "filter hop list", "filter channel list", "filter path", "filter path11",
                        "filter path1x on", "filter pat", "set filter on", "set filter off", "get filter", "get path1", "path1 on", "",
                        "filterpath1", "filter  hop"}) {
    bool handled, changed;
    std::string r = run(f, c, true, &handled, &changed);
    EXPECT_FALSE(handled) << c;
    EXPECT_FALSE(changed) << c;
    EXPECT_EQ(r, "untouched-marker") << c;
  }
}

TEST(PathFilterCommand, ExtraBlanksAreFine) {
  PathFilter f;
  f.begin();
  bool handled, changed;
  EXPECT_EQ(run(f, "filter   path1   on", true, &handled, &changed), "OK path1 filter on");
  EXPECT_TRUE(handled);
  EXPECT_TRUE(changed);
}

TEST(PathFilterCommand, EveryReplyFitsTheLimitForRandomInputs) {
  PathFilter f = filterOn();
  uint32_t s = 12345;
  const char alphabet[] = "filter path1 onf,:abcdef0123456789 ";
  for (int i = 0; i < 5000; i++) {
    char cmd[80];
    size_t n = 1 + (s = s * 1664525u + 1013904223u) % 70;
    for (size_t k = 0; k < n; k++) cmd[k] = alphabet[(s = s * 1664525u + 1013904223u) % (sizeof(alphabet) - 1)];
    cmd[n] = 0;
    char reply[CHF_REPLY_MAX + 1 + 8];
    memset(reply, 0x55, sizeof(reply));
    bool changed;
    bool handled = f.command(cmd, (s & 1) != 0, reply, &changed);
    if (handled) {
      void* z = memchr(reply, 0, CHF_REPLY_MAX + 1);
      EXPECT_NE(z, nullptr) << cmd;
    }
    for (size_t k = CHF_REPLY_MAX + 1; k < sizeof(reply); k++) EXPECT_EQ(reply[k], 0x55) << cmd;   // nothing written behind the limit
  }
}

TEST(PathFilterCommand, GetFilterGetsTheStateAppended) {
  PathFilter f;
  f.begin();
  char reply[CHF_REPLY_MAX + 1];
  snprintf(reply, sizeof(reply), "filter on, 6 of 16 entries, factory list");
  f.appendState(reply, sizeof(reply));
  EXPECT_STREQ(reply, "filter on, 6 of 16 entries, factory list; path1 off");
  bool handled, changed;
  run(f, "filter path1 on", true, &handled, &changed);
  snprintf(reply, sizeof(reply), "filter on, 6 of 16 entries");
  f.appendState(reply, sizeof(reply));
  EXPECT_STREQ(reply, "filter on, 6 of 16 entries; path1 on");
  // an answer that is too long to take more stays as it is
  memset(reply, 'x', CHF_REPLY_MAX - 5);
  reply[CHF_REPLY_MAX - 5] = 0;
  f.appendState(reply, sizeof(reply));
  EXPECT_EQ(strlen(reply), (size_t)CHF_REPLY_MAX - 5);
}

// ------------------------------------------------------------------------------------------------------------------
// the file

TEST(PathFileTest, LayoutOfTheFileOffAndOn) {
  PathFilter f;
  f.begin();
  uint8_t buf[PTF_FILE_SIZE + 4];
  EXPECT_EQ(f.save(buf), (size_t)12);
  const uint8_t off[8] = {'P', 'S', 'F', '1', 1, 0, 0, 0};
  EXPECT_EQ(0, memcmp(buf, off, 8));
  bool handled, changed;
  run(f, "filter path1 on", true, &handled, &changed);
  EXPECT_EQ(f.save(buf), (size_t)12);
  const uint8_t on[8] = {'P', 'S', 'F', '1', 1, 1, 0, 0};
  EXPECT_EQ(0, memcmp(buf, on, 8));
  // the CRC-32 of the first 8 bytes, little endian, as zlib computes it (written out here bit by bit)
  uint32_t c = 0xFFFFFFFFu;
  for (int i = 0; i < 8; i++) {
    c ^= on[i];
    for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : (c >> 1);
  }
  c = ~c;
  EXPECT_EQ(buf[8], (uint8_t)c);
  EXPECT_EQ(buf[9], (uint8_t)(c >> 8));
  EXPECT_EQ(buf[10], (uint8_t)(c >> 16));
  EXPECT_EQ(buf[11], (uint8_t)(c >> 24));
}

TEST(PathFileTest, RoundTripKeepsTheSwitchAndStartsTheCounterAtZero) {
  for (bool on : {false, true}) {
    PathFilter a;
    a.begin();
    bool handled, changed;
    if (on) run(a, "filter path1 on", true, &handled, &changed);
    uint8_t buf[PTF_FILE_SIZE];
    size_t n = a.save(buf);
    PathFilter b;
    b.begin();
    mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 1);
    b.load(buf, n);
    EXPECT_EQ(b.fault(), CHF_OK);
    EXPECT_EQ(b.on(), on);
    EXPECT_EQ(b.blocksForward(&p, true), on);
    EXPECT_EQ(b.blocked(), on ? 1u : 0u);
  }
}

TEST(PathFileTest, MissingFileIsTheFactoryStateOff) {
  // the node reads no file: begin() alone
  PathFilter f;
  f.begin();
  EXPECT_FALSE(f.on());
  EXPECT_EQ(f.fault(), CHF_OK);
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 1);
  EXPECT_FALSE(f.blocksForward(&p, true));
  // an empty read (read error, zero length file)
  EXPECT_EQ(f.load(NULL, 0), CHF_FAULT_SHORT);
  EXPECT_FALSE(f.on());
}

static void goodFile(uint8_t* buf, bool on) {
  PathFilter f = filterOn();
  if (!on) {
    bool handled, changed;
    run(f, "filter path1 off", true, &handled, &changed);
  }
  f.save(buf);
}

static void fixCrc(uint8_t* buf) {
  uint32_t c = chfCrc32(buf, 8);
  for (int k = 0; k < 4; k++) buf[8 + k] = (uint8_t)(c >> (8 * k));
}

TEST(PathFileTest, EveryFaultKindIsNamedAndSwitchesTheFilterOff) {
  struct Case { const char* what; uint8_t fault; };
  uint8_t good[PTF_FILE_SIZE];
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 1);
  auto expectFault = [&](const uint8_t* buf, size_t len, uint8_t fault, const char* what) {
    PathFilter f = filterOn();
    EXPECT_EQ(f.load(buf, len), fault) << what;
    EXPECT_EQ(f.fault(), fault) << what;
    EXPECT_FALSE(f.on()) << what;
    EXPECT_FALSE(f.blocksForward(&p, true)) << what;
  };
  goodFile(good, true);
  {   // too short, too long
    uint8_t big[PTF_FILE_SIZE + 1];
    memcpy(big, good, PTF_FILE_SIZE);
    big[PTF_FILE_SIZE] = 0;
    for (size_t len = 0; len < PTF_FILE_SIZE; len++) expectFault(good, len, CHF_FAULT_SHORT, "short");
    expectFault(big, sizeof(big), CHF_FAULT_SHORT, "long");
  }
  uint8_t b[PTF_FILE_SIZE];
  memcpy(b, good, sizeof(b)); b[0] = 'H';                     fixCrc(b); expectFault(b, sizeof(b), CHF_FAULT_MAGIC, "magic");
  memcpy(b, good, sizeof(b)); memcpy(b, "HPF1", 4);           fixCrc(b); expectFault(b, sizeof(b), CHF_FAULT_MAGIC, "the hop filter's magic");
  // an old or a newer version with an intact CRC: not guessed at
  for (uint8_t v : {0, 2, 255}) { memcpy(b, good, sizeof(b)); b[4] = v; fixCrc(b); expectFault(b, sizeof(b), CHF_FAULT_VERSION, "version"); }
  memcpy(b, good, sizeof(b)); b[8] ^= 1;                                 expectFault(b, sizeof(b), CHF_FAULT_CRC, "crc");
  memcpy(b, good, sizeof(b)); b[11] ^= 0x80;                             expectFault(b, sizeof(b), CHF_FAULT_CRC, "crc");
  // intact CRC, but a value the format does not have
  memcpy(b, good, sizeof(b)); b[5] = 2; fixCrc(b);                       expectFault(b, sizeof(b), CHF_FAULT_ENTRY, "switch 2");
  memcpy(b, good, sizeof(b)); b[5] = 255; fixCrc(b);                     expectFault(b, sizeof(b), CHF_FAULT_ENTRY, "switch 255");
  memcpy(b, good, sizeof(b)); b[6] = 1; fixCrc(b);                       expectFault(b, sizeof(b), CHF_FAULT_ENTRY, "reserve 6");
  memcpy(b, good, sizeof(b)); b[7] = 1; fixCrc(b);                       expectFault(b, sizeof(b), CHF_FAULT_ENTRY, "reserve 7");
}

TEST(PathFileTest, EverySingleFlippedBitIsRefused) {
  for (bool on : {false, true}) {
    uint8_t good[PTF_FILE_SIZE];
    goodFile(good, on);
    for (size_t byte = 0; byte < PTF_FILE_SIZE; byte++)
      for (int bit = 0; bit < 8; bit++) {
        uint8_t b[PTF_FILE_SIZE];
        memcpy(b, good, sizeof(b));
        b[byte] ^= (uint8_t)(1 << bit);
        PathFilter f = filterOn();
        EXPECT_NE(f.load(b, sizeof(b)), CHF_OK) << byte << "." << bit;
        EXPECT_FALSE(f.on()) << byte << "." << bit;
      }
  }
}

TEST(PathFileTest, DamagedFileSaysSoAndOnRestoresItOffDoesNot) {
  uint8_t good[PTF_FILE_SIZE];
  goodFile(good, true);
  good[0] ^= 1;
  PathFilter f;
  f.begin();
  ASSERT_NE(f.load(good, sizeof(good)), CHF_OK);
  bool handled, changed;
  EXPECT_EQ(run(f, "filter path1", true, &handled, &changed), "path1 filter off, file damaged (magic)");
  EXPECT_FALSE(changed);
  std::string r = run(f, "filter path1 off", true, &handled, &changed);
  EXPECT_EQ(0u, r.find("Err - path1 filter file damaged (magic)")) << r;
  EXPECT_FALSE(changed);
  EXPECT_EQ(f.fault(), CHF_FAULT_MAGIC);
  char reply[CHF_REPLY_MAX + 1];
  snprintf(reply, sizeof(reply), "filter off, file damaged (crc)");
  f.appendState(reply, sizeof(reply));
  EXPECT_STREQ(reply, "filter off, file damaged (crc); path1 off, file damaged");
  EXPECT_EQ(run(f, "filter path1 on", true, &handled, &changed), "OK path1 filter on");
  EXPECT_TRUE(changed);   // the caller replaces the file
  EXPECT_EQ(f.fault(), CHF_OK);
  EXPECT_TRUE(f.on());
  uint8_t out[PTF_FILE_SIZE];
  EXPECT_EQ(f.save(out), (size_t)PTF_FILE_SIZE);
  PathFilter g;
  g.begin();
  EXPECT_EQ(g.load(out, sizeof(out)), CHF_OK);
  EXPECT_TRUE(g.on());
}

TEST(PathFileTest, ExactSizeHeapBufferIsReadWithinItsBounds) {
  // under AddressSanitizer: a file of exactly the length, and every shorter one, on the heap
  for (size_t len = 0; len <= PTF_FILE_SIZE + 1; len++) {
    uint8_t* h = new uint8_t[len ? len : 1];
    uint8_t good[PTF_FILE_SIZE + 1] = {};
    goodFile(good, true);
    memcpy(h, good, len);
    PathFilter f;
    f.begin();
    uint8_t r = f.load(h, len);
    EXPECT_EQ(r == CHF_OK, len == PTF_FILE_SIZE) << len;
    delete[] h;
  }
}

// ------------------------------------------------------------------------------------------------------------------
// the node: the main switch of the channel filter and the order of the commands

struct NullCrypto {
  static void sha256(uint8_t out[32], const uint8_t* data, size_t len) {
    memset(out, 0, 32);
    for (size_t i = 0; i < len; i++) out[i % 32] ^= data[i];
  }
  static void mac(const uint8_t*, const uint8_t*, size_t, uint8_t out[2]) { out[0] = out[1] = 0; }
};

TEST(PathFilterIntegration, TheMainSwitchIsTheChannelFilterSwitchAndTheOwnSwitchIsNotMovedByIt) {
  ChannelFilter<NullCrypto> cf;
  cf.begin();
  PathFilter f = filterOn();
  mesh::Packet p = pkt(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 1, 2);
  char buf[400];
  bool changed;
  EXPECT_TRUE(f.blocksForward(&p, cf.on()));
  ASSERT_TRUE(cf.command("set filter off", buf, &changed));
  ASSERT_EQ(0, strncmp(buf, "OK", 2)) << buf;
  EXPECT_FALSE(f.blocksForward(&p, cf.on()));
  EXPECT_TRUE(f.on());   // the own switch stays on
  ASSERT_TRUE(cf.command("set filter on", buf, &changed));
  EXPECT_TRUE(f.blocksForward(&p, cf.on()));
  // a path1 filter that is off stays off when the main switch goes on
  PathFilter g;
  g.begin();
  EXPECT_FALSE(g.blocksForward(&p, cf.on()));
}

TEST(PathFilterIntegration, ChannelFilterWouldAnswerFilterPath1WithItsUsageSoTheNodeAsksThePath1FilterFirst) {
  ChannelFilter<NullCrypto> cf;
  cf.begin();
  char buf[400];
  bool changed;
  ASSERT_TRUE(cf.command("filter path1 on", buf, &changed));
  EXPECT_EQ(0u, std::string(buf).find("Err - filter channel add")) << buf;
  EXPECT_FALSE(changed);
  PathFilter f;
  f.begin();
  bool handled;
  EXPECT_EQ(run(f, "filter path1 on", cf.on(), &handled, &changed), "OK path1 filter on");   // answered before the channel filter is asked
  EXPECT_TRUE(handled);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  if (RUN_ALL_TESTS()) return 1;
  return 0;
}
