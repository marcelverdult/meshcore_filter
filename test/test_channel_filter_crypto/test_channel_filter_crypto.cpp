// Round trip of the channel filter with the REAL firmware crypto: a channel packet made by mesh::Utils::encryptThenMAC
// (src/Utils.cpp, rweather/Crypto AES128 and SHA256) is recognised by the filter core, and the key derivation of the
// core gives the vectors of the apps. Built only by env native_crypto (-D CHF_REAL_CRYPTO, no fake mocks); in env
// native the file holds one skipped test, so that `pio test -e native` does not try to build it against the mocks.
// Only the software MAC path is covered.
#include <gtest/gtest.h>

#ifdef CHF_REAL_CRYPTO

#include <string>
#include <vector>

#include <SHA256.h>
#include <Utils.h>
#include <Packet.h>
#include "helpers/chfilter/ChannelFilter.h"
#include "helpers/chfilter/ChannelFilterMac.h"

// the software crypto of ChannelFilterNode.cpp: the very MAC function the repeater calls (ChannelFilterMac.h), on the real library
struct RealCrypto {
  static void sha256(uint8_t out[32], const uint8_t* data, size_t len) { mesh::Utils::sha256(out, 32, data, (int)len); }
  static void mac(const uint8_t* key16, const uint8_t* cipher, size_t len, uint8_t out[2]) {
    chfilterMacSoft(key16, cipher, len, out);
  }
};
using Filter = ChannelFilter<RealCrypto>;

static std::string toHex(const uint8_t* p, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; i++) { snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
  return s;
}

// the secret field of a channel: the 16 byte key and 16 zero bytes (32 bytes, as the apps and BaseChatMesh hold it)
struct Channel {
  uint8_t secret[PUB_KEY_SIZE];
  uint8_t hash;
  explicit Channel(const std::string& name) {
    uint8_t h[32];
    mesh::Utils::sha256(h, 32, (const uint8_t*)name.data(), (int)name.size());
    memset(secret, 0, sizeof(secret));
    memcpy(secret, h, 16);
    mesh::Utils::sha256(h, 32, secret, 16);
    hash = h[0];
  }
  // the payload of a GRP_TXT packet: hash, MAC (2), ciphertext, built with the firmware's encryptThenMAC
  std::vector<uint8_t> packet(const std::vector<uint8_t>& plain) const {
    std::vector<uint8_t> dest(2 + plain.size() + 16);
    int n = mesh::Utils::encryptThenMAC(secret, dest.data(), plain.data(), (int)plain.size());
    dest.resize(n);
    dest.insert(dest.begin(), hash);
    return dest;
  }
};

static void startFilter(Filter& f) {
  f.begin();
  bool changed = false;
  char reply[CHF_REPLY_MAX + 1];
  for (const char* n : {"#wardriving", "#bots", "#bot", "#wetter", "#test", "#ping"}) {   // a list without the factory entries
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "filter channel del %s", n);
    ASSERT_TRUE(f.command(cmd, reply, &changed));
    ASSERT_TRUE(changed) << n;
  }
  ASSERT_EQ(0, f.count());
}

// the factory list as the repeater starts without a file, against packets the firmware's own encryptThenMAC makes
TEST(ChannelFilterRealCrypto, FactoryListWithTheRealCrypto) {
  Filter f;
  f.begin();
  ASSERT_EQ(6, f.count());
  static const struct { const char* name; uint8_t hops; unsigned hash; } want[6] = {
    {"#wardriving", 0, 0x81}, {"#bots", 3, 0x44}, {"#bot", 3, 0xca}, {"#wetter", 3, 0x62}, {"#test", 3, 0xd9}, {"#ping", 3, 0x28}};
  std::vector<uint8_t> plain(40, 0x5a);
  for (int i = 0; i < 6; i++) {
    SCOPED_TRACE(want[i].name);
    EXPECT_STREQ(want[i].name, f.entry(i).name);
    EXPECT_EQ(want[i].hops, f.entry(i).hops);
    EXPECT_EQ(want[i].hash, f.entry(i).hash);
    Channel c(want[i].name);
    ASSERT_EQ(want[i].hash, c.hash);
    std::vector<uint8_t> p = c.packet(plain);
    if (want[i].hops == 0) {
      EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
    } else {
      EXPECT_FALSE(f.drops(p.data(), p.size(), 0));
      EXPECT_FALSE(f.drops(p.data(), p.size(), 2));
      EXPECT_TRUE(f.drops(p.data(), p.size(), 3));
    }
  }
  Channel free_channel("#hansemesh");
  std::vector<uint8_t> pf = free_channel.packet(plain);
  EXPECT_FALSE(f.drops(pf.data(), pf.size(), 9));
}

TEST(ChannelFilterRealCrypto, KeyDerivationWithTheRealSha256GivesTheAppVectors) {
  Filter f;
  startFilter(f);
  struct V { const char* name; const char* key; unsigned hash; } v[] = {
    {"#wardriving", "e3c26491e9cd321e3a6be50d57d54acf", 0x81},
    {"#test", "9cd8fcf22a47333b591d96a2b848b73f", 0xd9},
    {"#hansemesh", "21ddee26dc5215153c3903165fd4262f", 0xfc},
    {"#hashtags", "88c15b16b2b54bbd53dbbfef457bf38b", 0x34},
  };
  for (size_t i = 0; i < 4; i++) {
    char cmd[64], reply[CHF_REPLY_MAX + 1];
    bool changed = false;
    snprintf(cmd, sizeof(cmd), "filter channel add %s", v[i].name);
    ASSERT_TRUE(f.command(cmd, reply, &changed));
    ASSERT_TRUE(changed) << reply;
    EXPECT_EQ(v[i].key, toHex(f.entry(i).key, 16)) << v[i].name;
    EXPECT_EQ(v[i].hash, f.entry(i).hash) << v[i].name;
    Channel c(v[i].name);
    EXPECT_EQ(v[i].key, toHex(c.secret, 16));
    EXPECT_EQ(v[i].hash, c.hash);
  }
}

TEST(ChannelFilterRealCrypto, PacketFromEncryptThenMacIsRecognised) {
  Filter f;
  startFilter(f);
  char reply[CHF_REPLY_MAX + 1];
  bool changed = false;
  ASSERT_TRUE(f.command("filter channel add #wardriving", reply, &changed));
  ASSERT_TRUE(f.command("filter channel add #test hops 3", reply, &changed));
  Channel wd("#wardriving"), test("#test"), fosdem("#fosdem");
  ASSERT_EQ(0x81, fosdem.hash) << "same hash byte as #wardriving";

  const size_t plain_lens[] = {1, 5, 15, 16, 17, 31, 32, 100, 160, 176};
  for (size_t pl : plain_lens) {
    SCOPED_TRACE("plaintext " + std::to_string(pl));
    std::vector<uint8_t> plain(pl);
    for (size_t i = 0; i < pl; i++) plain[i] = (uint8_t)(i * 13 + 7);

    std::vector<uint8_t> p = wd.packet(plain);
    ASSERT_GE(p.size(), 3u + 16u);
    ASSERT_EQ(0u, (p.size() - 3) % 16);
    // the firmware itself takes the packet: MAC valid, plaintext back
    uint8_t out[MAX_PACKET_PAYLOAD + 16];
    int got = mesh::Utils::MACThenDecrypt(wd.secret, out, p.data() + 1, (int)p.size() - 1);
    ASSERT_GT(got, 0) << "MACThenDecrypt refuses its own packet";
    EXPECT_EQ(0, memcmp(out, plain.data(), pl));
    // the filter drops it
    EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
    EXPECT_TRUE(f.drops(p.data(), p.size(), 9));
    mesh::Packet pk;
    pk.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT);
    pk.setPathHashSizeAndCount(1, 4);
    pk.payload_len = (uint16_t)p.size();
    memcpy(pk.payload, p.data(), p.size());
    EXPECT_TRUE(f.dropsPacket(&pk));
    pk.header = ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT);
    EXPECT_TRUE(f.dropsPacket(&pk));
    pk.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT);
    EXPECT_FALSE(f.dropsPacket(&pk));

    // the same packet with one bit flipped in the MAC or in the ciphertext is not a packet of the channel
    for (size_t idx : {(size_t)1, (size_t)2, (size_t)3, p.size() - 1}) {
      std::vector<uint8_t> bad = p;
      bad[idx] ^= 0x04;
      EXPECT_FALSE(f.drops(bad.data(), bad.size(), 0)) << "idx " << idx;
      EXPECT_EQ(0, mesh::Utils::MACThenDecrypt(wd.secret, out, bad.data() + 1, (int)bad.size() - 1)) << "idx " << idx;
    }

    // another channel with the same hash byte (#fosdem) is not dropped, one with a hop limit is forwarded below it
    std::vector<uint8_t> pf = fosdem.packet(plain);
    ASSERT_EQ(0x81, pf[0]);
    EXPECT_FALSE(f.drops(pf.data(), pf.size(), 0));
    std::vector<uint8_t> pt = test.packet(plain);
    EXPECT_FALSE(f.drops(pt.data(), pt.size(), 2));
    EXPECT_TRUE(f.drops(pt.data(), pt.size(), 3));
  }
  EXPECT_GT(f.hits(0), 0u);
  EXPECT_EQ(0u, f.hits(0) - f.dropped(0)) << "#wardriving drops every hit";
}

#else

TEST(ChannelFilterRealCrypto, OnlyInEnvNativeCrypto) {
  GTEST_SKIP() << "built with the real crypto only: pio test -e native_crypto -f test_channel_filter_crypto";
}

#endif

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
