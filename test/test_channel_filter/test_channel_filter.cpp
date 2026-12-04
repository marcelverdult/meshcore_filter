// Host tests of the channel filter (src/helpers/chfilter/ChannelFilter.h).
//
// The mocks in test/mocks (SHA256.h, Utils.h) are FAKES, they compute no real SHA-256. The filter therefore gets a
// real crypto here: a small stand-alone FIPS 180-4 SHA-256 and RFC 2104 HMAC (namespace ref). Their correctness is
// proven first, against vectors made with python3 -I (hashlib, hmac, zlib), see ReferenceCrypto below. Every other
// test builds on that reference: keys, hash bytes and MACs of the test packets come from it, never from the filter.
//
// `#define private public` before the include is used only to set counters directly and to read internal state.
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include <Packet.h>

#define private public
#include "helpers/chfilter/ChannelFilter.h"
#undef private

// ------------------------------------------------------------------------------------------------------------------
// reference crypto (stand-alone, no dependency on the mocks or on the code under test)

namespace ref {

static const uint32_t K[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256(uint8_t out[32], const uint8_t* data, size_t len) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while (m.size() % 64 != 56) m.push_back(0);
  uint64_t bits = (uint64_t)len * 8;
  for (int i = 7; i >= 0; i--) m.push_back((uint8_t)(bits >> (8 * i)));
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[64];
    for (int t = 0; t < 16; t++)
      w[t] = (uint32_t)m[off + 4 * t] << 24 | (uint32_t)m[off + 4 * t + 1] << 16 | (uint32_t)m[off + 4 * t + 2] << 8 |
             (uint32_t)m[off + 4 * t + 3];
    for (int t = 16; t < 64; t++) {
      uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
      uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int t = 0; t < 64; t++) {
      uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + K[t] + w[t];
      uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + maj;
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  for (int i = 0; i < 8; i++)
    for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(h[i] >> (24 - 8 * k));
}

static void hmac(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]) {
  uint8_t k[64];
  memset(k, 0, sizeof(k));
  if (klen > 64) sha256(k, key, klen);
  else memcpy(k, key, klen);
  std::vector<uint8_t> in(64 + mlen);
  for (int i = 0; i < 64; i++) in[i] = k[i] ^ 0x36;
  if (mlen) memcpy(in.data() + 64, msg, mlen);
  uint8_t inner[32];
  sha256(inner, in.data(), in.size());
  uint8_t outer[96];
  for (int i = 0; i < 64; i++) outer[i] = k[i] ^ 0x5c;
  memcpy(outer + 64, inner, 32);
  sha256(out, outer, sizeof(outer));
}

// what Utils::MACThenDecrypt computes: HMAC-SHA256, key = 16 byte key + 16 zero bytes, first 2 bytes
static void mac16(const uint8_t key16[16], const uint8_t* cipher, size_t len, uint8_t out[2]) {
  uint8_t k[32];
  memset(k, 0, sizeof(k));
  memcpy(k, key16, 16);
  uint8_t full[32];
  hmac(k, sizeof(k), cipher, len, full);
  out[0] = full[0];
  out[1] = full[1];
}

}  // namespace ref

// the crypto the filter gets: the reference, plus counters to see how often and with what it was called
struct TestCrypto {
  static inline int mac_calls = 0;
  static inline int sha_calls = 0;
  static inline std::vector<uint8_t> last_key;
  static inline const uint8_t* last_cipher = nullptr;
  static inline size_t last_len = 0;

  static void reset() {
    mac_calls = sha_calls = 0;
    last_key.clear();
    last_cipher = nullptr;
    last_len = 0;
  }
  static void sha256(uint8_t out[32], const uint8_t* data, size_t len) {
    sha_calls++;
    ref::sha256(out, data, len);
  }
  static void mac(const uint8_t key16[16], const uint8_t* cipher, size_t len, uint8_t out[2]) {
    mac_calls++;
    last_key.assign(key16, key16 + 16);
    last_cipher = cipher;
    last_len = len;
    ref::mac16(key16, cipher, len, out);
  }
};

using Filter = ChannelFilter<TestCrypto>;

// ------------------------------------------------------------------------------------------------------------------
// helpers

static std::vector<uint8_t> fromHex(const std::string& s) {
  std::vector<uint8_t> v;
  for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back((uint8_t)strtoul(s.substr(i, 2).c_str(), NULL, 16));
  return v;
}

static std::string toHex(const uint8_t* p, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; i++) { snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
  return s;
}

static bool contains(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }
static bool startsWith(const std::string& s, const char* pre) { return s.compare(0, strlen(pre), pre) == 0; }

static std::vector<uint8_t> patternBytes(size_t n, int mul, int add) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; i++) v[i] = (uint8_t)((i * mul + add) & 255);
  return v;
}

// a channel key of some other channel (hash byte 0x7c), not on any list: its packets must never be dropped
static std::vector<uint8_t> otherKey() { return fromHex("4abfaaba8dff189c6aef3a4afed5aa80"); }

// key of a hashtag channel: SHA256(name)[:16]
static std::vector<uint8_t> keyOf(const std::string& name) {
  uint8_t h[32];
  ref::sha256(h, (const uint8_t*)name.data(), name.size());
  return std::vector<uint8_t>(h, h + 16);
}

static uint8_t hashOfKey(const uint8_t* key16) {
  uint8_t h[32];
  ref::sha256(h, key16, 16);
  return h[0];
}

static std::vector<uint8_t> cipherBytes(size_t n, uint32_t seed) {
  std::vector<uint8_t> c(n);
  uint32_t s = seed * 2654435761u + 12345u;
  for (size_t i = 0; i < n; i++) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    c[i] = (uint8_t)(s >> 7);
  }
  return c;
}

// payload of a channel packet: hash, MAC (2), ciphertext, MAC made with the reference
static std::vector<uint8_t> chanPayload(const std::vector<uint8_t>& key, size_t cipher_len, uint32_t seed = 1) {
  std::vector<uint8_t> c = cipherBytes(cipher_len, seed);
  uint8_t m[2];
  ref::mac16(key.data(), c.data(), c.size(), m);
  std::vector<uint8_t> p;
  p.push_back(hashOfKey(key.data()));
  p.push_back(m[0]);
  p.push_back(m[1]);
  p.insert(p.end(), c.begin(), c.end());
  return p;
}

static mesh::Packet makePacket(uint8_t route, uint8_t ptype, const std::vector<uint8_t>& payload, uint8_t hops,
                               uint8_t hash_size = 1) {
  mesh::Packet p;
  p.header = route | (ptype << PH_TYPE_SHIFT);
  p.setPathHashSizeAndCount(hash_size, hops);
  p.payload_len = (uint16_t)payload.size();
  memcpy(p.payload, payload.data(), std::min(payload.size(), (size_t)MAX_PACKET_PAYLOAD));
  return p;
}

struct Res {
  bool handled = false;
  bool changed = false;
  std::string reply;
};

static const char REPLY_MARKER[] = "untouched-marker";

// runs a command with a 400 byte reply buffer filled with 0xAA: the reply must end within CHF_REPLY_MAX characters and
// nothing behind that may be written. A command the filter does not take must leave buffer and switch as they were.
static Res run(Filter& f, const std::string& cmd) {
  unsigned char buf[400];
  memset(buf, 0xAA, sizeof(buf));
  memcpy(buf, REPLY_MARKER, sizeof(REPLY_MARKER));
  unsigned char orig[400];
  memcpy(orig, buf, sizeof(buf));
  bool changed = true;   // command() has to set it to false itself
  Res r;
  r.handled = f.command(cmd.c_str(), (char*)buf, &changed);
  r.changed = changed;
  if (r.handled) {
    const void* nul = memchr(buf, 0, sizeof(buf));
    bool ended = nul != NULL && (const unsigned char*)nul - buf <= CHF_REPLY_MAX;
    EXPECT_TRUE(ended) << "reply not terminated within 150 characters, command: " << cmd;
    if (ended) r.reply = (const char*)buf;
    for (size_t i = CHF_REPLY_MAX + 1; i < sizeof(buf); i++)
      if (buf[i] != 0xAA) { ADD_FAILURE() << "wrote behind the reply limit at " << i << ", command: " << cmd; break; }
    EXPECT_NE(r.reply, REPLY_MARKER) << "handled command left no reply: " << cmd;
  } else {
    EXPECT_EQ(0, memcmp(buf, orig, sizeof(buf))) << "reply touched for a command that is not ours: " << cmd;
    EXPECT_FALSE(changed) << cmd;
  }
  return r;
}

// the factory list of a node without a file: begin() alone
static void startFactory(Filter& f) {
  f.begin();
}

// the five factory entries that forward up to 3 hops, in the order of the factory list
static const char* const FACTORY_HOPS3[5] = {"#bots", "#bot", "#wetter", "#test", "#ping"};

// a list with "#wardriving" (dropped) alone, the base of most tests: the factory list with the five hops 3 entries
// deleted (the only way to get such a list: begin(), then del). It is a list with a file, not the factory list.
static void startWardriving(Filter& f) {
  startFactory(f);
  for (const char* n : FACTORY_HOPS3) {
    Res r = run(f, std::string("filter channel del ") + n);
    EXPECT_TRUE(r.changed) << n;
  }
  EXPECT_EQ(1, f.count());
}

// a list without any entry (begin(), then del of all six)
static void startEmpty(Filter& f) {
  startWardriving(f);
  Res r = run(f, "filter channel del #wardriving");
  EXPECT_TRUE(r.changed);
  EXPECT_EQ(0, f.count());
}

// everything that can change: the file bytes, the fault, the counters, the origin flag
static std::vector<uint8_t> snap(const Filter& f) {
  uint8_t buf[CHF_FILE_MAX];
  size_t n = f.save(buf);
  std::vector<uint8_t> v(buf, buf + n);
  v.push_back(f._fault);
  v.push_back(f._from_file ? 1 : 0);
  for (int i = 0; i < CHF_MAX_ENTRIES; i++)
    for (int k = 0; k < 4; k++) { v.push_back((uint8_t)(f._hits[i] >> (8 * k))); v.push_back((uint8_t)(f._dropped[i] >> (8 * k))); }
  return v;
}

static std::vector<uint8_t> saveOf(const Filter& f) {
  uint8_t buf[CHF_FILE_MAX];
  size_t n = f.save(buf);
  return std::vector<uint8_t>(buf, buf + n);
}

class ChannelFilterTest : public ::testing::Test {
protected:
  void SetUp() override { TestCrypto::reset(); }
};

// the factory list: name, key, hash byte, hops. Vectors: python3 -I, k = hashlib.sha256(name.encode()).digest()[:16],
// hash = hashlib.sha256(k).digest()[0]
struct FactoryVector { const char* name; const char* key; unsigned hash; unsigned hops; };
static const FactoryVector FACTORY_VECTORS[6] = {
  {"#wardriving", "e3c26491e9cd321e3a6be50d57d54acf", 0x81, 0},
  {"#bots", "0d24f5830b449668b8c221759b6c50d2", 0x44, 3},
  {"#bot", "eb50a1bcb3e4e5d7bf69a57c9dada211", 0xca, 3},
  {"#wetter", "afc5276e0d18bdeddbda96dcd722b60e", 0x62, 3},
  {"#test", "9cd8fcf22a47333b591d96a2b848b73f", 0xd9, 3},
  {"#ping", "3cae16fd067ba9c32a98be22e9b98525", 0x28, 3},
};

// the list holds exactly these six entries in this order, the switch is on and the filter is active
static void expectFactoryEntries(const Filter& f) {
  ASSERT_EQ(6, f.count());
  for (int i = 0; i < 6; i++) {
    EXPECT_STREQ(FACTORY_VECTORS[i].name, f.entry(i).name) << i;
    EXPECT_EQ(FACTORY_VECTORS[i].key, toHex(f.entry(i).key, 16)) << i;
    EXPECT_EQ(FACTORY_VECTORS[i].hash, f.entry(i).hash) << i;
    EXPECT_EQ(FACTORY_VECTORS[i].hops, f.entry(i).hops) << i;
    EXPECT_EQ(0, f.entry(i).flags) << i;
  }
  EXPECT_TRUE(f.on());
  EXPECT_TRUE(f.active());
  EXPECT_EQ(CHF_OK, f.fault());
}

// ------------------------------------------------------------------------------------------------------------------
// 0. the reference crypto and the CRC are proven against vectors made outside of this file

// Vectors: python3 -I, hashlib.sha256 / hmac.new(key, msg, hashlib.sha256) / zlib.crc32.
//   data100[i]  = (i*7+3) & 255, i < 100        msg[i] = (i*5+1) & 255        key = bytes 0x10..0x1f + 16 zero bytes
TEST_F(ChannelFilterTest, ReferenceSha256MatchesPythonVectors) {
  auto sha_hex = [](const std::vector<uint8_t>& d) {
    uint8_t h[32];
    ref::sha256(h, d.data(), d.size());
    return toHex(h, 32);
  };
  const std::string abc = "abc";
  EXPECT_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            sha_hex(std::vector<uint8_t>(abc.begin(), abc.end())));
  EXPECT_EQ("5a2cda2351d1cdd9dd7957e57c0b3c8522451f25b6494569b7e94388c46f0980", sha_hex(patternBytes(100, 7, 3)));
  // padding boundaries of the last block, data[i] = (i*7+3) & 255
  EXPECT_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", sha_hex(patternBytes(0, 7, 3)));
  EXPECT_EQ("e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b", sha_hex(patternBytes(55, 7, 3)));
  EXPECT_EQ("4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27", sha_hex(patternBytes(56, 7, 3)));
  EXPECT_EQ("81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055", sha_hex(patternBytes(63, 7, 3)));
  EXPECT_EQ("39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241", sha_hex(patternBytes(64, 7, 3)));
  EXPECT_EQ("aacca6ff74fdbb296d165a45cecfa04e5127bc008770fbbdd48006f2d2fae95e", sha_hex(patternBytes(65, 7, 3)));
  EXPECT_EQ("9ce7368e4daf32341631b492e80359dc9f594b48453cd0dd5bf0b19279cc177e", sha_hex(patternBytes(119, 7, 3)));
  EXPECT_EQ("7836b787757e95e58b3ca5aec90b1b004e8deba1e50e9675af9cabf1a13a04b5", sha_hex(patternBytes(120, 7, 3)));
}

TEST_F(ChannelFilterTest, ReferenceHmacMatchesPythonVectors) {
  std::vector<uint8_t> key = patternBytes(16, 1, 0x10);
  key.resize(32, 0);
  ASSERT_EQ("101112131415161718191a1b1c1d1e1f00000000000000000000000000000000", toHex(key.data(), 32));
  uint8_t out[32];
  std::vector<uint8_t> m16 = patternBytes(16, 5, 1);
  ref::hmac(key.data(), 32, m16.data(), m16.size(), out);
  EXPECT_EQ("a60eff67f9c99ccd3d4ff2ac2f016e4b6bce6398d45b26c31319096e8af51cd8", toHex(out, 32));
  std::vector<uint8_t> m176 = patternBytes(176, 5, 1);
  ref::hmac(key.data(), 32, m176.data(), m176.size(), out);
  EXPECT_EQ("a1ac326b19a0e70aa108cd33380e2f6cc85f5168b73fa3ae3d5b4a8503f17faa", toHex(out, 32));
  // mac16 is the first two bytes of the same thing, with the 16 byte key padded by the function itself
  uint8_t m[2];
  ref::mac16(key.data(), m16.data(), m16.size(), m);
  EXPECT_EQ("a60e", toHex(m, 2));
  ref::mac16(key.data(), m176.data(), m176.size(), m);
  EXPECT_EQ("a1ac", toHex(m, 2));
}

TEST_F(ChannelFilterTest, Crc32MatchesZlib) {
  const std::string s = "123456789";
  EXPECT_EQ(0xCBF43926u, chfCrc32((const uint8_t*)s.data(), s.size()));   // zlib.crc32(b"123456789")
  std::vector<uint8_t> d = patternBytes(100, 7, 3);
  EXPECT_EQ(0xaa316b09u, chfCrc32(d.data(), d.size()));                    // zlib.crc32(data100)
  EXPECT_EQ(0u, chfCrc32(d.data(), 0));
}

TEST_F(ChannelFilterTest, FixedKeysMatchTheirDerivation) {
  EXPECT_EQ(0x7c, hashOfKey(otherKey().data()));
  // the public channel: base64 "izOH6cXN6mrJ5e26oRXNcg==", hash 0x11
  EXPECT_EQ("8b3387e9c5cdea6ac9e5edbaa115cd72", toHex(CHF_PUBLIC_KEY, 16));
  EXPECT_EQ(0x11, hashOfKey(CHF_PUBLIC_KEY));
}

// ------------------------------------------------------------------------------------------------------------------
// 1. key derivation

// Vectors: python3 -I, k = hashlib.sha256(name.encode()).digest()[:16]; hash = sha256(k)[0]; fp = sha256(k)[1]
TEST_F(ChannelFilterTest, KeyDerivationGivesTheAppVectors) {
  struct V { const char* name; const char* key; unsigned hash; unsigned fp; };
  static const V v[] = {
    {"#wardriving", "e3c26491e9cd321e3a6be50d57d54acf", 0x81, 0x4a},
    {"#test", "9cd8fcf22a47333b591d96a2b848b73f", 0xd9, 0xf4},
    {"#hansemesh", "21ddee26dc5215153c3903165fd4262f", 0xfc, 0x1e},
    {"#hashtags", "88c15b16b2b54bbd53dbbfef457bf38b", 0x34, 0x8b},
    {"#WarDriving", "81067453d4ac42b8a1ca61a6f47c5f04", 0xa0, 0x7c},   // the name is hashed as typed
  };
  Filter f;
  startEmpty(f);
  for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
    Res r = run(f, std::string("filter channel add ") + v[i].name);
    EXPECT_TRUE(r.handled) << v[i].name;
    EXPECT_TRUE(r.changed) << v[i].name;
    char want[80];
    snprintf(want, sizeof(want), "OK %s hash %02x fp %02x drop", v[i].name, v[i].hash, v[i].fp);
    EXPECT_EQ(want, r.reply);
    ASSERT_EQ(i + 1, f.count());
    EXPECT_EQ(v[i].key, toHex(f.entry(i).key, 16)) << v[i].name;
    EXPECT_EQ(v[i].hash, f.entry(i).hash) << v[i].name;
    EXPECT_STREQ(v[i].name, f.entry(i).name);
    EXPECT_EQ(0, f.entry(i).hops);
    EXPECT_EQ(0, f.entry(i).flags);
  }
  // #WarDriving and #wardriving are two channels with two keys
  EXPECT_NE(toHex(f.entry(0).key, 16), toHex(f.entry(4).key, 16));
}

// ------------------------------------------------------------------------------------------------------------------
// 2. MAC hit and the rules

TEST_F(ChannelFilterTest, MacHitWithoutHopsAlwaysDrops) {
  std::vector<uint8_t> key = keyOf("#wardriving");
  for (size_t cl = 16; cl <= 176; cl += 16) {
    Filter f;
    startEmpty(f);
    ASSERT_TRUE(run(f, "filter channel add #wardriving").changed);
    std::vector<uint8_t> p = chanPayload(key, cl, (uint32_t)cl);
    ASSERT_EQ(3 + cl, p.size());
    TestCrypto::reset();
    EXPECT_TRUE(f.drops(p.data(), p.size(), 0)) << cl;
    EXPECT_TRUE(f.drops(p.data(), p.size(), 5)) << cl;
    EXPECT_EQ(2, TestCrypto::mac_calls) << cl;
    EXPECT_EQ(cl, TestCrypto::last_len) << "the MAC is over the ciphertext only";
    EXPECT_EQ(p.data() + 3, TestCrypto::last_cipher);
    EXPECT_EQ(key, TestCrypto::last_key) << "the entry key goes to the MAC";
    EXPECT_EQ(2u, f.hits(0));
    EXPECT_EQ(2u, f.dropped(0));
  }
}

TEST_F(ChannelFilterTest, HopsRuleForwardsBelowTheLimitOnly) {
  std::vector<uint8_t> key = keyOf("#wardriving");
  for (size_t cl : {16, 176}) {
    Filter f;
    startEmpty(f);
    ASSERT_TRUE(run(f, "filter channel add #wardriving hops 2").changed);
    EXPECT_EQ(2, f.entry(0).hops);
    std::vector<uint8_t> p = chanPayload(key, cl);
    EXPECT_FALSE(f.drops(p.data(), p.size(), 0));
    EXPECT_FALSE(f.drops(p.data(), p.size(), 1));
    EXPECT_EQ(2u, f.hits(0));
    EXPECT_EQ(0u, f.dropped(0)) << "a forwarded hit is a hit, not a drop";
    EXPECT_TRUE(f.drops(p.data(), p.size(), 2));
    EXPECT_TRUE(f.drops(p.data(), p.size(), 3));
    EXPECT_TRUE(f.drops(p.data(), p.size(), 63));
    EXPECT_EQ(5u, f.hits(0));
    EXPECT_EQ(3u, f.dropped(0));
  }
  // limit 1: forwarded at hop 0 only
  Filter g;
  startEmpty(g);
  ASSERT_TRUE(run(g, "filter channel add #wardriving hops 1").changed);
  std::vector<uint8_t> p = chanPayload(key, 32);
  EXPECT_FALSE(g.drops(p.data(), p.size(), 0));
  EXPECT_TRUE(g.drops(p.data(), p.size(), 1));
}

TEST_F(ChannelFilterTest, SwitchOffLetsAHitThroughWithoutCounting) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 48);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
  EXPECT_EQ(1u, f.hits(0));
  ASSERT_TRUE(run(f, "set filter off").changed);
  TestCrypto::reset();
  EXPECT_FALSE(f.drops(p.data(), p.size(), 0));
  EXPECT_EQ(0, TestCrypto::mac_calls) << "a switched off filter computes nothing";
  EXPECT_EQ(1u, f.hits(0));
  ASSERT_TRUE(run(f, "set filter on").changed);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
  EXPECT_EQ(2u, f.hits(0));
}

// ------------------------------------------------------------------------------------------------------------------
// 3. collisions and near misses

TEST_F(ChannelFilterTest, ForeignChannelWithTheSameHashByteIsNotDropped) {
  Filter f;
  startWardriving(f);   // only #wardriving, hash 0x81
  std::vector<uint8_t> fosdem = chanPayload(keyOf("#fosdem"), 64);   // valid MAC for ITS key, hash 0x81 as well
  ASSERT_EQ(0x81, fosdem[0]);
  ASSERT_EQ(0x81, f.entry(0).hash);
  TestCrypto::reset();
  EXPECT_FALSE(f.drops(fosdem.data(), fosdem.size(), 0));
  EXPECT_EQ(1, TestCrypto::mac_calls) << "same hash byte: the MAC is checked, once";
  EXPECT_EQ(0u, f.hits(0));
  EXPECT_EQ(0u, f.dropped(0));
}

TEST_F(ChannelFilterTest, RightHashWrongMacOrCiphertextIsNotDropped) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> good = chanPayload(keyOf("#wardriving"), 48);
  ASSERT_TRUE(f.drops(good.data(), good.size(), 0));   // the baseline really drops: the flips below matter
  f.resetCounters();
  struct Flip { size_t idx; uint8_t bit; };
  const Flip flips[] = {{1, 0x01}, {1, 0x80}, {2, 0x01}, {2, 0x80}, {3, 0x01}, {20, 0x10}, {good.size() - 1, 0x80}};
  for (const Flip& fl : flips) {
    std::vector<uint8_t> bad = good;
    bad[fl.idx] ^= fl.bit;
    TestCrypto::reset();
    EXPECT_FALSE(f.drops(bad.data(), bad.size(), 0)) << "idx " << fl.idx;
    EXPECT_EQ(1, TestCrypto::mac_calls) << "idx " << fl.idx;
  }
  EXPECT_EQ(0u, f.hits(0));
  EXPECT_EQ(0u, f.dropped(0));
}

TEST_F(ChannelFilterTest, WrongHashByteCostsNoMacComputation) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> good = chanPayload(keyOf("#wardriving"), 32);
  ASSERT_EQ(0x81, good[0]);
  TestCrypto::reset();
  for (int hv = 0; hv < 256; hv++) {
    if (hv == 0x81) continue;
    std::vector<uint8_t> p = good;
    p[0] = (uint8_t)hv;   // MAC and ciphertext stay valid for the key: only the hash byte differs
    EXPECT_FALSE(f.drops(p.data(), p.size(), 0)) << hv;
  }
  EXPECT_EQ(0, TestCrypto::mac_calls) << "the hash byte is the pre-filter";
  EXPECT_EQ(0u, f.hits(0));
}

// ------------------------------------------------------------------------------------------------------------------
// 4. refusals

// a refused command: answers Err (and the text), does not set `changed`, leaves list, switch, counters and fault as they were
static void expectRefused(Filter& f, const std::string& cmd, const char* text) {
  std::vector<uint8_t> before = snap(f);
  Res r = run(f, cmd);
  EXPECT_TRUE(r.handled) << cmd;
  EXPECT_FALSE(r.changed) << cmd;
  EXPECT_TRUE(startsWith(r.reply, "Err")) << cmd << " -> " << r.reply;
  if (text) EXPECT_TRUE(contains(r.reply, text)) << cmd << " -> " << r.reply;
  EXPECT_EQ(before, snap(f)) << "a refused command changed the filter: " << cmd;
}

// The channel filter takes every "filter ..." the other filters do not, so its usage line has to name them
TEST_F(ChannelFilterTest, UsageNamesTheHopAndPath1Commands) {
  Filter f;
  startFactory(f);
  for (const char* c : {"filter", "filter foo", "filter channel", "filter channel foo", "filter hop add a1b2c3"}) {
    Res r = run(f, c);
    EXPECT_TRUE(r.handled) << c;
    EXPECT_FALSE(r.changed) << c;
    EXPECT_NE(std::string::npos, r.reply.find("filter hop add|del|list")) << c << " -> " << r.reply;
    EXPECT_NE(std::string::npos, r.reply.find("filter path1 [on|off]")) << c << " -> " << r.reply;
  }
}

TEST_F(ChannelFilterTest, PublicKeyIsRefused) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> before = snap(f);
  uint8_t info[2];
  const char* e = f.addEntry("#anything", 0, info, CHF_PUBLIC_KEY);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "the public channel")) << e;
  EXPECT_EQ(0x11, info[0]);
  EXPECT_EQ(before, snap(f));
  // a key that is neither is taken (the given key path works at all)
  std::vector<uint8_t> other = keyOf("#abc");
  e = f.addEntry("#custom", 2, info, other.data());
  EXPECT_EQ(nullptr, e) << (e ? e : "");
  ASSERT_EQ(2, f.count());
  EXPECT_EQ(other, std::vector<uint8_t>(f.entry(1).key, f.entry(1).key + 16));
  EXPECT_EQ(2, f.entry(1).hops);
}

TEST_F(ChannelFilterTest, NameRulesAreEnforced) {
  Filter f;
  startEmpty(f);
  expectRefused(f, "filter channel add wardriving", "must start with #");
  expectRefused(f, "filter channel add #", "must start with #");
  expectRefused(f, "filter channel add", "must start with #");
  expectRefused(f, "filter channel add   ", "must start with #");
  expectRefused(f, "filter channel add #" + std::string(31, 'a'), "too long");    // 32 characters
  expectRefused(f, "filter channel add #" + std::string(100, 'a'), "too long");
  expectRefused(f, "filter channel add #a\tb", "space or control");
  expectRefused(f, "filter channel add #a\x01", "space or control");
  expectRefused(f, "filter channel add #a\x7f", "space or control");
  expectRefused(f, "filter channel add #\x1f", "space or control");
  // a blank splits the name from the next word: "#a b" is the name "#a" and a bad hops part, not a name with a blank
  expectRefused(f, "filter channel add #a b", "hops 1 to 64");

  uint8_t info[2];
  const char* e = f.addEntry("#a b", 0, info);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "space or control")) << e;
  e = f.addEntry("", 0, info);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "must start with #")) << e;
  e = f.addEntry("#", 0, info);
  ASSERT_NE(nullptr, e);
  e = f.addEntry(("#" + std::string(31, 'a')).c_str(), 0, info);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "too long")) << e;
  EXPECT_EQ(0, f.count());

  // 31 characters ("#" and 30) are allowed, and 2 ("#a")
  std::string n31 = "#" + std::string(30, 'b');
  Res r = run(f, "filter channel add " + n31);
  EXPECT_TRUE(r.changed) << r.reply;
  ASSERT_EQ(1, f.count());
  EXPECT_EQ(n31, f.entry(0).name);
  EXPECT_EQ(0, f.entry(0).name[31]);
  EXPECT_TRUE(run(f, "filter channel add #a").changed);
  EXPECT_EQ(2, f.count());
}

TEST_F(ChannelFilterTest, DuplicatesAreRefused) {
  Filter f;
  startEmpty(f);
  ASSERT_TRUE(run(f, "filter channel add #test").changed);
  expectRefused(f, "filter channel add #test", "already in the list");
  expectRefused(f, "filter channel add #test hops 3", "already in the list");
  uint8_t info[2];
  std::vector<uint8_t> before = snap(f);
  std::vector<uint8_t> k_test = keyOf("#test"), k_x = keyOf("#x");
  const char* e = f.addEntry("#other", 0, info, k_test.data());   // same key, other name
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "already in the list")) << e;
  e = f.addEntry("#test", 0, info, k_x.data());                    // same name, other key
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "already in the list")) << e;
  EXPECT_EQ(before, snap(f));
  // the case is part of the name: #Test is another channel
  EXPECT_TRUE(run(f, "filter channel add #Test").changed);
  EXPECT_EQ(2, f.count());
}

TEST_F(ChannelFilterTest, HopsArgumentRules) {
  Filter f;
  startEmpty(f);
  const char* bad[] = {"hops 0", "hops 65", "hops abc", "hops", "hops  ", "hops 2 extra", "hops -1", "hops 1.5",
                       "hops 2x", "hops 12345678", "hops 99999999999", "2", "hop 2", "hops 1 2", "hops +2", "HOPS 2"};
  for (const char* b : bad) expectRefused(f, std::string("filter channel add #h ") + b, "hops 1 to 64");
  uint8_t info[2];
  const char* e = f.addEntry("#h", 65, info);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "hops 1 to 64")) << e;
  EXPECT_EQ(0, f.count());
  // the edges that are valid
  Res r = run(f, "filter channel add #h1 hops 1");
  uint8_t h1[32];
  ref::sha256(h1, keyOf("#h1").data(), 16);   // hash and fingerprint byte: sha256(key)[0], [1]
  EXPECT_EQ("OK #h1 hash " + toHex(h1, 1) + " fp " + toHex(h1 + 1, 1) + " hops1", r.reply);
  EXPECT_TRUE(run(f, "filter channel add #h64 hops 64").changed);
  EXPECT_TRUE(run(f, "filter channel add #h7 hops 007").changed);
  ASSERT_EQ(3, f.count());
  EXPECT_EQ(1, f.entry(0).hops);
  EXPECT_EQ(64, f.entry(1).hops);
  EXPECT_EQ(7, f.entry(2).hops);
}

TEST_F(ChannelFilterTest, SeventeenthEntryIsRefused) {
  Filter f;
  startWardriving(f);
  for (int i = 1; i <= 15; i++) ASSERT_TRUE(run(f, "filter channel add #c" + std::to_string(i)).changed) << i;
  ASSERT_EQ(16, f.count());
  expectRefused(f, "filter channel add #seventeenth", "list full (16 entries)");
  expectRefused(f, "filter channel add #seventeenth hops 2", "list full");
  uint8_t info[2];
  std::vector<uint8_t> before = snap(f);
  const char* e = f.addEntry("#seventeenth", 0, info);
  ASSERT_NE(nullptr, e);
  EXPECT_NE(nullptr, strstr(e, "list full")) << e;
  EXPECT_EQ(before, snap(f));
  EXPECT_EQ(16, f.count());
  // after a delete there is room again, in the freed place at the end
  ASSERT_TRUE(run(f, "filter channel del #c3").changed);
  EXPECT_EQ(15, f.count());
  EXPECT_TRUE(run(f, "filter channel add #seventeenth").changed);
  EXPECT_EQ(16, f.count());
  EXPECT_STREQ("#seventeenth", f.entry(15).name);
  EXPECT_STREQ("#c4", f.entry(3).name) << "del closes the gap and keeps the order";
}

TEST_F(ChannelFilterTest, DeleteKeepsCountersWithTheirEntries) {
  Filter f;
  startEmpty(f);
  for (const char* n : {"#a1", "#b2", "#c3", "#d4"}) ASSERT_TRUE(run(f, std::string("filter channel add ") + n).changed);
  for (int i = 0; i < 4; i++) { f._hits[i] = 10 + i; f._dropped[i] = 100 + i; }
  Res d = run(f, "filter channel del #b2");
  EXPECT_TRUE(d.changed);
  ASSERT_EQ(3, f.count());
  EXPECT_STREQ("#a1", f.entry(0).name);
  EXPECT_STREQ("#c3", f.entry(1).name);
  EXPECT_STREQ("#d4", f.entry(2).name);
  const uint32_t want_hits[] = {10, 12, 13, 0}, want_dropped[] = {100, 102, 103, 0};
  for (int i = 0; i < 4; i++) {
    EXPECT_EQ(want_hits[i], f.hits(i)) << i;
    EXPECT_EQ(want_dropped[i], f.dropped(i)) << i;
  }
  EXPECT_EQ(0, f.entry(3).name[0]) << "the freed slot is cleared";
  // a new entry starts at 0, also in a slot that held another entry
  ASSERT_TRUE(run(f, "filter channel add #e5").changed);
  EXPECT_EQ(0u, f.hits(3));
  EXPECT_EQ(0u, f.dropped(3));
  EXPECT_EQ("1/1\n1 #a1 " + toHex(&f.entry(0).hash, 1) + " drop 10/100\n2 #c3 " + toHex(&f.entry(1).hash, 1) +
            " drop 12/102\n3 #d4 " + toHex(&f.entry(2).hash, 1) + " drop 13/103\n4 #e5 " + toHex(&f.entry(3).hash, 1) + " drop 0/0",
            run(f, "filter channel list").reply);
}

// ------------------------------------------------------------------------------------------------------------------
// 5. the file

static ChFilterEntry goodEntry(const std::string& name, uint8_t hops) {
  ChFilterEntry e;
  memset(&e, 0, sizeof(e));
  memcpy(e.name, name.data(), std::min(name.size(), sizeof(e.name)));
  std::vector<uint8_t> k = keyOf(name);
  memcpy(e.key, k.data(), 16);
  e.hash = hashOfKey(e.key);
  e.hops = hops;
  return e;
}

struct FileOpts {
  std::string magic = "CHF1";
  uint8_t version = 1;
  int count = -1;     // -1: as many as there are entries
  uint8_t sw = 1;
  uint8_t reserve = 0;
};

// a file as ChannelFilterNode would write it, with a valid CRC (computed by chfCrc32, proven against zlib above)
static std::vector<uint8_t> buildFile(const std::vector<ChFilterEntry>& es, const FileOpts& o = FileOpts()) {
  std::vector<uint8_t> b(o.magic.begin(), o.magic.end());
  b.push_back(o.version);
  b.push_back((uint8_t)(o.count < 0 ? es.size() : o.count));
  b.push_back(o.sw);
  b.push_back(o.reserve);
  for (const ChFilterEntry& e : es) {
    const uint8_t* p = (const uint8_t*)&e;
    b.insert(b.end(), p, p + CHF_ENTRY_SIZE);
  }
  uint32_t crc = chfCrc32(b.data(), b.size());
  for (int k = 0; k < 4; k++) b.push_back((uint8_t)(crc >> (8 * k)));
  return b;
}

static std::vector<ChFilterEntry> baseEntries() { return {goodEntry("#test", 2), goodEntry("#hansemesh", 0)}; }

TEST_F(ChannelFilterTest, SaveLoadRoundTrip) {
  Filter f;
  startWardriving(f);
  ASSERT_TRUE(run(f, "filter channel add #test hops 3").changed);
  ASSERT_TRUE(run(f, "filter channel add #hansemesh").changed);
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 32);
  ASSERT_TRUE(f.drops(p.data(), p.size(), 0));
  ASSERT_EQ(1u, f.hits(0));   // counters exist before the save
  ASSERT_TRUE(run(f, "set filter off").changed);
  std::vector<uint8_t> file = saveOf(f);
  ASSERT_EQ((size_t)(CHF_FILE_HEAD + 3 * CHF_ENTRY_SIZE + 4), file.size());
  EXPECT_EQ("CHF1", std::string(file.begin(), file.begin() + 4));
  EXPECT_EQ(1, file[4]);
  EXPECT_EQ(3, file[5]);
  EXPECT_EQ(0, file[6]) << "switch off";
  EXPECT_EQ(0, file[7]);

  Filter g;
  startWardriving(g);
  ASSERT_EQ(CHF_OK, g.load(file.data(), file.size()));
  ASSERT_EQ(3, g.count());
  for (int i = 0; i < 3; i++) EXPECT_EQ(0, memcmp(&f.entry(i), &g.entry(i), CHF_ENTRY_SIZE)) << i;
  EXPECT_STREQ("#wardriving", g.entry(0).name);
  EXPECT_EQ(3, g.entry(1).hops);
  EXPECT_EQ(0, g.entry(2).hops);
  EXPECT_FALSE(g.on());
  EXPECT_FALSE(g.active());
  EXPECT_EQ(CHF_OK, g.fault());
  for (int i = 0; i < CHF_MAX_ENTRIES; i++) {
    EXPECT_EQ(0u, g.hits(i)) << i;
    EXPECT_EQ(0u, g.dropped(i)) << i;
  }
  EXPECT_EQ(file, saveOf(g)) << "load then save gives the same bytes";
  EXPECT_EQ("filter off, 3 of 16 entries", run(g, "get filter").reply) << "a loaded list is not the factory list";

  // the switch on, and the rules, come back as well
  ASSERT_TRUE(run(g, "set filter on").changed);
  std::vector<uint8_t> file2 = saveOf(g);
  Filter h;
  startWardriving(h);
  ASSERT_EQ(CHF_OK, h.load(file2.data(), file2.size()));
  EXPECT_TRUE(h.on());
  EXPECT_TRUE(h.active());
  EXPECT_TRUE(h.drops(p.data(), p.size(), 0));
  std::vector<uint8_t> pt = chanPayload(keyOf("#test"), 16);
  EXPECT_FALSE(h.drops(pt.data(), pt.size(), 2));
  EXPECT_TRUE(h.drops(pt.data(), pt.size(), 3));
}

TEST_F(ChannelFilterTest, SixteenEntriesFillTheMaximumFile) {
  Filter f;
  startEmpty(f);
  for (int i = 0; i < 16; i++) ASSERT_TRUE(run(f, "filter channel add #e" + std::to_string(i) + " hops " + std::to_string(i + 1)).changed);
  std::vector<uint8_t> file = saveOf(f);
  ASSERT_EQ((size_t)CHF_FILE_MAX, file.size());
  ASSERT_EQ(828u, file.size());
  Filter g;
  startWardriving(g);
  ASSERT_EQ(CHF_OK, g.load(file.data(), file.size()));
  EXPECT_EQ(16, g.count());
  EXPECT_EQ(file, saveOf(g));
  // and a file of zero entries is valid too: 8 + 4 bytes, the filter then holds nothing
  Filter e;
  startEmpty(e);
  std::vector<uint8_t> empty = saveOf(e);
  EXPECT_EQ(12u, empty.size());
  Filter h;
  startWardriving(h);
  EXPECT_EQ(CHF_OK, h.load(empty.data(), empty.size()));
  EXPECT_EQ(0, h.count());
  EXPECT_EQ(CHF_OK, h.fault());
}

// 1.18.1 holds 16 entries, 1.18.0 held 8: a file of 1.18.0 (0 to 8 entries, same format, version 1) loads unchanged
// and every size between 0 and 16 round-trips byte for byte (exact size heap copy: ASan sees a read behind the buffer)
TEST_F(ChannelFilterTest, FilesOf1180WithFiveToEightEntriesAndLargerOnesLoad) {
  for (int n = 0; n <= 16; n++) {
    SCOPED_TRACE("entries " + std::to_string(n));
    std::vector<ChFilterEntry> es;
    for (int i = 0; i < n; i++) es.push_back(goodEntry("#old" + std::to_string(i), i % 3 ? i + 1 : 0));
    std::vector<uint8_t> file = buildFile(es);
    ASSERT_EQ((size_t)(CHF_FILE_HEAD + n * CHF_ENTRY_SIZE + 4), file.size());
    uint8_t* exact = (uint8_t*)malloc(file.size());
    memcpy(exact, file.data(), file.size());
    Filter g;
    startWardriving(g);
    uint8_t r = g.load(exact, file.size());
    free(exact);
    ASSERT_EQ(CHF_OK, r);
    EXPECT_EQ(n, g.count());
    for (int i = 0; i < n; i++) EXPECT_STREQ(es[i].name, g.entry(i).name) << i;
    EXPECT_EQ(file, saveOf(g)) << "load then save gives the same bytes";
    EXPECT_EQ("filter on, " + std::to_string(n) + " of 16 entries", run(g, "get filter").reply);
  }
}

struct FaultCase {
  std::string what;
  std::vector<uint8_t> file;
  uint8_t code;
};

static std::vector<FaultCase> faultCases() {
  std::vector<FaultCase> v;
  const std::vector<uint8_t> good = buildFile(baseEntries());
  auto flipped = [&](size_t idx, uint8_t bit) { std::vector<uint8_t> b = good; b[idx] ^= bit; return b; };
  auto withEntry = [&](const ChFilterEntry& e) { std::vector<ChFilterEntry> es = baseEntries(); es.push_back(e); return buildFile(es); };

  // length
  v.push_back({"empty", {}, CHF_FAULT_SHORT});
  v.push_back({"5 bytes", std::vector<uint8_t>(good.begin(), good.begin() + 5), CHF_FAULT_SHORT});
  v.push_back({"11 bytes", std::vector<uint8_t>(good.begin(), good.begin() + 11), CHF_FAULT_SHORT});
  v.push_back({"12 byte prefix of a 2 entry file", std::vector<uint8_t>(good.begin(), good.begin() + 12), CHF_FAULT_SHORT});
  v.push_back({"one byte missing", std::vector<uint8_t>(good.begin(), good.end() - 1), CHF_FAULT_SHORT});
  {
    std::vector<uint8_t> b = good;
    b.push_back(0);
    v.push_back({"one byte too many", b, CHF_FAULT_SHORT});
  }
  {
    FileOpts o;
    o.count = 2;
    v.push_back({"count 2, one entry", buildFile({goodEntry("#test", 2)}, o), CHF_FAULT_SHORT});
    o.count = 1;
    v.push_back({"count 1, two entries", buildFile(baseEntries(), o), CHF_FAULT_SHORT});
  }
  {   // longer than the biggest file (828 bytes)
    std::vector<ChFilterEntry> es;
    for (int i = 0; i < 16; i++) es.push_back(goodEntry("#e" + std::to_string(i), 0));
    std::vector<uint8_t> b = buildFile(es);
    b.push_back(0);
    v.push_back({"829 bytes", b, CHF_FAULT_SHORT});
    b.resize(1000, 0x55);
    v.push_back({"1000 bytes", b, CHF_FAULT_SHORT});
  }
  // magic, version, count
  {
    FileOpts o;
    o.magic = "CHF2";
    v.push_back({"magic CHF2, valid CRC", buildFile(baseEntries(), o), CHF_FAULT_MAGIC});
    o.magic = "chf1";
    v.push_back({"magic chf1", buildFile(baseEntries(), o), CHF_FAULT_MAGIC});
    v.push_back({"100 zero bytes", std::vector<uint8_t>(100, 0), CHF_FAULT_MAGIC});
  }
  {
    FileOpts o;
    o.version = 2;
    v.push_back({"version 2, valid CRC", buildFile(baseEntries(), o), CHF_FAULT_VERSION});
    o.version = 0;
    v.push_back({"version 0", buildFile(baseEntries(), o), CHF_FAULT_VERSION});
  }
  {
    std::vector<ChFilterEntry> many;
    for (int i = 0; i < 17; i++) many.push_back(goodEntry("#n" + std::to_string(i), 0));
    v.push_back({"count 17 (seventeen valid entries)", buildFile(many), CHF_FAULT_COUNT});
    FileOpts o;
    o.count = 255;
    v.push_back({"count 255", buildFile(baseEntries(), o), CHF_FAULT_COUNT});
  }
  // CRC
  v.push_back({"entry byte flipped (name)", flipped(CHF_FILE_HEAD + 3, 0x01), CHF_FAULT_CRC});
  v.push_back({"entry byte flipped (key)", flipped(CHF_FILE_HEAD + 40, 0x80), CHF_FAULT_CRC});
  v.push_back({"entry byte flipped (hops)", flipped(CHF_FILE_HEAD + 49, 0x01), CHF_FAULT_CRC});
  v.push_back({"switch byte flipped", flipped(6, 0x01), CHF_FAULT_CRC});
  v.push_back({"CRC field flipped (first byte)", flipped(good.size() - 4, 0x01), CHF_FAULT_CRC});
  v.push_back({"CRC field flipped (last byte)", flipped(good.size() - 1, 0x80), CHF_FAULT_CRC});
  // entries that are not valid, each with a valid CRC
  {
    ChFilterEntry e = goodEntry("#pub", 0);
    memcpy(e.key, CHF_PUBLIC_KEY, 16);
    e.hash = 0x11;
    v.push_back({"public key, consistent hash, valid CRC", withEntry(e), CHF_FAULT_ENTRY});
  }
  {
    ChFilterEntry e = goodEntry("#bad", 0);
    e.hash ^= 1;
    v.push_back({"hash byte does not fit the key", withEntry(e), CHF_FAULT_ENTRY});
  }
  {
    ChFilterEntry e = goodEntry("#other", 0);
    std::vector<uint8_t> k = keyOf("#test");   // the key of the first entry
    memcpy(e.key, k.data(), 16);
    e.hash = hashOfKey(e.key);
    v.push_back({"duplicate key", withEntry(e), CHF_FAULT_ENTRY});
  }
  {
    ChFilterEntry e = goodEntry("#wardriving", 0);
    std::vector<uint8_t> k = keyOf("#somethingelse");   // a name that carries the key of another channel, hash consistent
    memcpy(e.key, k.data(), 16);
    e.hash = hashOfKey(e.key);
    v.push_back({"name does not give the key", withEntry(e), CHF_FAULT_ENTRY});
  }
  v.push_back({"hops 65", withEntry(goodEntry("#h65", 65)), CHF_FAULT_ENTRY});
  v.push_back({"hops 255", withEntry(goodEntry("#h255", 255)), CHF_FAULT_ENTRY});
  v.push_back({"name without #", withEntry(goodEntry("nohash", 0)), CHF_FAULT_ENTRY});
  v.push_back({"name is only #", withEntry(goodEntry("#", 0)), CHF_FAULT_ENTRY});
  v.push_back({"name empty", withEntry(goodEntry("", 0)), CHF_FAULT_ENTRY});
  v.push_back({"name 32 characters, no terminator", withEntry(goodEntry("#" + std::string(31, 'a'), 0)), CHF_FAULT_ENTRY});
  {
    ChFilterEntry e = goodEntry("#flags", 0);
    e.flags = 1;
    v.push_back({"reserved flags 1", withEntry(e), CHF_FAULT_ENTRY});
    e.flags = 0x80;
    v.push_back({"reserved flags 0x80", withEntry(e), CHF_FAULT_ENTRY});
  }
  {
    FileOpts o;
    o.sw = 2;
    v.push_back({"switch byte 2", buildFile(baseEntries(), o), CHF_FAULT_ENTRY});
    o = FileOpts();
    o.reserve = 1;
    v.push_back({"reserve byte 1", buildFile(baseEntries(), o), CHF_FAULT_ENTRY});
  }
  return v;
}

TEST_F(ChannelFilterTest, EveryDefectiveFileSwitchesTheFilterOff) {
  // the baseline of all cases loads, so each case fails because of its one defect and nothing else
  {
    Filter g;
    startWardriving(g);
    std::vector<uint8_t> good = buildFile(baseEntries());
    ASSERT_EQ(CHF_OK, g.load(good.data(), good.size()));
    ASSERT_EQ(2, g.count());
  }
  std::vector<FaultCase> cases = faultCases();
  ASSERT_GE(cases.size(), 30u);
  std::vector<uint8_t> wd = keyOf("#wardriving");
  std::vector<uint8_t> pkt = chanPayload(wd, 32);
  for (const FaultCase& c : cases) {
    SCOPED_TRACE(c.what);
    Filter f;
    startWardriving(f);
    ASSERT_TRUE(f.drops(pkt.data(), pkt.size(), 0)) << "baseline: the factory list drops this packet";
    // exact size heap copy: ASan sees a read behind the buffer
    uint8_t* exact = c.file.empty() ? NULL : (uint8_t*)malloc(c.file.size());
    if (exact) memcpy(exact, c.file.data(), c.file.size());
    uint8_t r = f.load(exact, c.file.size());
    free(exact);
    EXPECT_EQ(c.code, r);
    EXPECT_EQ(c.code, f.fault());
    EXPECT_FALSE(f.active());
    EXPECT_FALSE(f.drops(pkt.data(), pkt.size(), 0)) << "damaged file: nothing is filtered";
    EXPECT_EQ(0, f.count());
    EXPECT_FALSE(f.on());
    for (int i = 0; i < CHF_MAX_ENTRIES; i++) { EXPECT_EQ(0u, f.hits(i)); EXPECT_EQ(0u, f.dropped(i)); }
  }
}

TEST_F(ChannelFilterTest, ALoadedGoodFileRepairsADamagedState) {
  Filter f;
  startWardriving(f);
  uint8_t junk[3] = {1, 2, 3};
  ASSERT_EQ(CHF_FAULT_SHORT, f.load(junk, 3));
  std::vector<uint8_t> good = buildFile(baseEntries());
  ASSERT_EQ(CHF_OK, f.load(good.data(), good.size()));
  EXPECT_EQ(CHF_OK, f.fault());
  EXPECT_EQ(2, f.count());
  EXPECT_TRUE(f.active());
  // and a bad file after a good one wipes the list again
  ASSERT_EQ(CHF_FAULT_MAGIC, f.load(std::vector<uint8_t>(100, 0).data(), 100));
  EXPECT_EQ(0, f.count());
}

// ------------------------------------------------------------------------------------------------------------------
// 6. the damaged state

TEST_F(ChannelFilterTest, DamagedFilterReportsAndRefusesEditing) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> file = buildFile(baseEntries());
  file[file.size() - 1] ^= 0x01;   // CRC field
  ASSERT_EQ(CHF_FAULT_CRC, f.load(file.data(), file.size()));

  Res l = run(f, "filter channel list");
  EXPECT_TRUE(l.handled);
  EXPECT_TRUE(contains(l.reply, "damaged")) << l.reply;
  EXPECT_TRUE(contains(l.reply, "crc")) << l.reply;
  EXPECT_FALSE(l.changed);
  Res g = run(f, "get filter");
  EXPECT_TRUE(contains(g.reply, "damaged")) << g.reply;
  EXPECT_FALSE(g.changed);

  expectRefused(f, "filter channel add #test", "damaged");
  expectRefused(f, "filter channel add #test hops 2", "damaged");
  expectRefused(f, "filter channel del #test", "damaged");
  expectRefused(f, "filter channel del #wardriving", "damaged");
  expectRefused(f, "set filter off", "damaged");
  EXPECT_EQ(CHF_FAULT_CRC, f.fault());
  EXPECT_EQ(0, f.count());

  Res on = run(f, "set filter on");
  EXPECT_TRUE(on.changed) << on.reply;
  EXPECT_TRUE(startsWith(on.reply, "OK")) << on.reply;
  EXPECT_EQ(CHF_OK, f.fault());
  EXPECT_TRUE(f.on());
  EXPECT_TRUE(f.active());
  expectFactoryEntries(f);   // all six come back, not only #wardriving
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 32);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
  std::vector<uint8_t> pt = chanPayload(keyOf("#test"), 32);
  EXPECT_FALSE(f.drops(pt.data(), pt.size(), 2));
  EXPECT_TRUE(f.drops(pt.data(), pt.size(), 3));
  // and the file the caller now writes is the factory list
  Filter h;
  startFactory(h);
  std::vector<uint8_t> out = saveOf(f);
  ASSERT_EQ(CHF_OK, h.load(out.data(), out.size()));
  EXPECT_EQ(6, h.count());
  expectFactoryEntries(h);
}

TEST_F(ChannelFilterTest, DamagedFilterNamesEachFault) {
  struct C { uint8_t code; const char* word; } cs[] = {{CHF_FAULT_SHORT, "length"}, {CHF_FAULT_MAGIC, "magic"},
    {CHF_FAULT_VERSION, "version"}, {CHF_FAULT_COUNT, "count"}, {CHF_FAULT_CRC, "crc"}, {CHF_FAULT_ENTRY, "entry"}};
  for (const C& c : cs) {
    Filter f;
    startWardriving(f);
    f._fault = c.code;
    f._on = false;
    f._count = 0;
    Res r = run(f, "get filter");
    EXPECT_TRUE(contains(r.reply, "damaged")) << r.reply;
    EXPECT_TRUE(contains(r.reply, c.word)) << r.reply;
    r = run(f, "filter channel add #x");
    EXPECT_TRUE(contains(r.reply, c.word)) << r.reply;
  }
}

// ------------------------------------------------------------------------------------------------------------------
// 7. factory list

TEST_F(ChannelFilterTest, FactoryListIsWardrivingDroppedAndFiveChannelsUpToThreeHops) {
  Filter f;
  startFactory(f);
  expectFactoryEntries(f);
  Res g = run(f, "get filter");
  EXPECT_EQ("filter on, 6 of 16 entries, factory list", g.reply);
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 32);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));
  EXPECT_TRUE(f.drops(p.data(), p.size(), 30));
  // the five others: forwarded while the packet has made fewer than 3 hops, dropped from the third hop on
  for (int i = 1; i < 6; i++) {
    std::vector<uint8_t> q = chanPayload(keyOf(FACTORY_VECTORS[i].name), 48);
    EXPECT_FALSE(f.drops(q.data(), q.size(), 0)) << FACTORY_VECTORS[i].name;
    EXPECT_FALSE(f.drops(q.data(), q.size(), 2)) << FACTORY_VECTORS[i].name;
    EXPECT_TRUE(f.drops(q.data(), q.size(), 3)) << FACTORY_VECTORS[i].name;
    EXPECT_TRUE(f.drops(q.data(), q.size(), 40)) << FACTORY_VECTORS[i].name;
  }
  // a free channel is not touched
  std::vector<uint8_t> free_pkt = chanPayload(keyOf("#hansemesh"), 48);
  EXPECT_FALSE(f.drops(free_pkt.data(), free_pkt.size(), 0));
  EXPECT_FALSE(f.drops(free_pkt.data(), free_pkt.size(), 40));
}

TEST_F(ChannelFilterTest, FactoryListShowsSixLinesOnOnePage) {
  Filter f;
  startFactory(f);
  std::vector<uint8_t> p = chanPayload(keyOf("#test"), 32);
  EXPECT_EQ("1/1\n1 #wardriving 81 drop 0/0\n2 #bots 44 hops3 0/0\n3 #bot ca hops3 0/0\n4 #wetter 62 hops3 0/0\n5 #test d9 hops3 0/0\n"
            "6 #ping 28 hops3 0/0",
            run(f, "filter channel list").reply);
  EXPECT_FALSE(f.drops(p.data(), p.size(), 2));
  EXPECT_TRUE(f.drops(p.data(), p.size(), 3));
  EXPECT_EQ("1/1\n1 #wardriving 81 drop 0/0\n2 #bots 44 hops3 0/0\n3 #bot ca hops3 0/0\n4 #wetter 62 hops3 0/0\n5 #test d9 hops3 2/1\n"
            "6 #ping 28 hops3 0/0",
            run(f, "filter channel list").reply) << "hits 2 (one forwarded, one dropped), dropped 1";
}

TEST_F(ChannelFilterTest, FactoryListWithBothCountersAtTheMaximumTakesTwoPages) {
  Filter f;
  startFactory(f);
  for (int i = 0; i < 6; i++) f._hits[i] = f._dropped[i] = 4294967295u;
  Res p1 = run(f, "filter channel list");
  Res p2 = run(f, "filter channel list 2");   // run() checks that no reply goes beyond 150 characters
  EXPECT_TRUE(startsWith(p1.reply, "1/2\n1 #wardriving")) << p1.reply;
  EXPECT_TRUE(startsWith(p2.reply, "2/2\n")) << p2.reply;
  EXPECT_TRUE(contains(p2.reply, "6 #ping 28 hops3 4294967295/4294967295")) << p2.reply;
  expectRefused(f, "filter channel list 3", "page 1 to 2");
}

TEST_F(ChannelFilterTest, FactoryListFillsUpWithTenMoreEntries) {
  Filter f;
  startFactory(f);
  EXPECT_TRUE(run(f, "filter channel add #hansemesh").changed);
  EXPECT_TRUE(run(f, "filter channel add #hashtags hops 2").changed);
  EXPECT_TRUE(run(f, "filter channel add #maschen").changed);
  for (int i = 0; i < 7; i++) EXPECT_TRUE(run(f, "filter channel add #more" + std::to_string(i)).changed) << i;
  ASSERT_EQ(16, f.count());
  expectRefused(f, "filter channel add #seventeenth", "list full");
  EXPECT_EQ("filter on, 16 of 16 entries", run(f, "get filter").reply);
  EXPECT_STREQ("#wardriving", f.entry(0).name);
  EXPECT_STREQ("#ping", f.entry(5).name);
  EXPECT_STREQ("#hansemesh", f.entry(6).name);
  EXPECT_STREQ("#maschen", f.entry(8).name);
  EXPECT_STREQ("#more6", f.entry(15).name);
}

TEST_F(ChannelFilterTest, DeletedFactoryEntryStaysDeletedOnlyWithAFile) {
  Filter f;
  startFactory(f);
  for (int i = 1; i < 6; i++) ASSERT_TRUE(run(f, std::string("filter channel del ") + FACTORY_VECTORS[i].name).changed);
  Res d = run(f, "filter channel del #wardriving");
  EXPECT_TRUE(d.changed);
  EXPECT_EQ("OK deleted #wardriving", d.reply);
  EXPECT_EQ(0, f.count());
  std::vector<uint8_t> file = saveOf(f);
  EXPECT_EQ(12u, file.size());

  Filter g;   // the node restarts with the file
  startFactory(g);
  ASSERT_EQ(6, g.count()) << "begin() alone: no file, factory list";
  ASSERT_EQ(CHF_OK, g.load(file.data(), file.size()));
  EXPECT_EQ(0, g.count());
  EXPECT_FALSE(g.active());
  EXPECT_EQ(CHF_OK, g.fault());
  EXPECT_EQ("filter list empty", run(g, "filter channel list").reply);
  Res gf = run(g, "get filter");
  EXPECT_FALSE(contains(gf.reply, "factory list")) << gf.reply;
  EXPECT_TRUE(contains(gf.reply, "0 of 16")) << gf.reply;
  // a #wardriving packet goes through, with and without other entries
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 32);
  EXPECT_FALSE(g.drops(p.data(), p.size(), 0));
  EXPECT_TRUE(run(g, "filter channel add #hansemesh").changed);
  EXPECT_FALSE(g.drops(p.data(), p.size(), 0));

  Filter h;   // a node without a file: the factory list again
  startFactory(h);
  expectFactoryEntries(h);
  EXPECT_TRUE(h.drops(p.data(), p.size(), 0));
}

TEST_F(ChannelFilterTest, AddingToTheFactoryListKeepsTheFactoryEntry) {
  Filter f;
  startFactory(f);
  Res r = run(f, "filter channel add #hansemesh");
  EXPECT_TRUE(r.changed);
  ASSERT_EQ(7, f.count());
  EXPECT_STREQ("#wardriving", f.entry(0).name);
  EXPECT_STREQ("#hansemesh", f.entry(6).name);
  expectRefused(f, "filter channel add #wardriving", "already in the list");
  expectRefused(f, "filter channel add #test", "already in the list");
  expectRefused(f, "filter channel add #ping hops 5", "already in the list");
  expectRefused(f, "filter channel del #nothere", "not in the list");
  expectRefused(f, "filter channel del", "not in the list");
  expectRefused(f, "filter channel del #wardrivin", "not in the list");
  expectRefused(f, "filter channel del #wardriving2", "not in the list");
  expectRefused(f, "filter channel del #WARDRIVING", "not in the list");
  EXPECT_EQ(7, f.count());
}

// ------------------------------------------------------------------------------------------------------------------
// 8. the switch

TEST_F(ChannelFilterTest, SwitchOnOffAndGetFilter) {
  Filter f;
  startFactory(f);
  std::vector<uint8_t> p = chanPayload(keyOf("#wardriving"), 32);
  EXPECT_EQ("filter on, 6 of 16 entries, factory list", run(f, "get filter").reply);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));

  Res off = run(f, "set filter off");
  EXPECT_TRUE(off.handled);
  EXPECT_TRUE(off.changed);
  EXPECT_EQ("OK filter off", off.reply);
  EXPECT_FALSE(f.on());
  EXPECT_FALSE(f.drops(p.data(), p.size(), 0)) << "off: no drop even with a hit";
  EXPECT_EQ("filter off, 6 of 16 entries", run(f, "get filter").reply) << "the caller saved the file: no longer the factory list";

  Res on = run(f, "set filter on");
  EXPECT_TRUE(on.changed);
  EXPECT_EQ("OK filter on", on.reply);
  EXPECT_TRUE(f.drops(p.data(), p.size(), 0));

  const char* bad[] = {"set filter maybe", "set filter", "set filter ON", "set filter 1", "set filter  ", "set filter onn"};
  for (const char* b : bad) expectRefused(f, b, "set filter on|off");
  EXPECT_TRUE(f.on()) << "refused commands leave the switch";
  EXPECT_TRUE(run(f, "filter channel add #hansemesh").changed);
  EXPECT_TRUE(contains(run(f, "get filter").reply, "filter on, 7 of 16 entries")) << run(f, "get filter").reply;
  // the switch also switches an empty list: on with 0 entries filters nothing
  for (const char* n : {"#wardriving", "#bots", "#bot", "#wetter", "#test", "#ping", "#hansemesh"})
    ASSERT_TRUE(run(f, std::string("filter channel del ") + n).changed) << n;
  EXPECT_TRUE(f.on());
  EXPECT_FALSE(f.active());
  EXPECT_TRUE(contains(run(f, "get filter").reply, "filter on, 0 of 16 entries")) << run(f, "get filter").reply;
}

// ------------------------------------------------------------------------------------------------------------------
// 9. dropsPacket

TEST_F(ChannelFilterTest, DropsPacketLooksAtFloodsOfTheTwoChannelTypes) {
  Filter f;
  startEmpty(f);
  ASSERT_TRUE(run(f, "filter channel add #wardriving hops 2").changed);
  std::vector<uint8_t> pl = chanPayload(keyOf("#wardriving"), 32);
  const uint8_t floods[] = {ROUTE_TYPE_FLOOD, ROUTE_TYPE_TRANSPORT_FLOOD};
  const uint8_t types[] = {PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA};
  ASSERT_EQ(0x05, PAYLOAD_TYPE_GRP_TXT);
  ASSERT_EQ(0x06, PAYLOAD_TYPE_GRP_DATA);
  for (uint8_t route : floods) {
    for (uint8_t type : types) {
      SCOPED_TRACE(std::string("route ") + std::to_string(route) + " type " + std::to_string(type));
      mesh::Packet h0 = makePacket(route, type, pl, 0);
      mesh::Packet h1 = makePacket(route, type, pl, 1);
      mesh::Packet h2 = makePacket(route, type, pl, 2);
      mesh::Packet h9 = makePacket(route, type, pl, 9);
      EXPECT_FALSE(f.dropsPacket(&h0));
      EXPECT_FALSE(f.dropsPacket(&h1));
      EXPECT_TRUE(f.dropsPacket(&h2));
      EXPECT_TRUE(f.dropsPacket(&h9));
    }
  }
  // the hop count is the number of hashes in the path, not the bytes: 2 and 3 byte hashes
  for (uint8_t hs = 1; hs <= 3; hs++) {
    mesh::Packet one = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT, pl, 1, hs);
    mesh::Packet two = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT, pl, 2, hs);
    EXPECT_FALSE(f.dropsPacket(&one)) << (int)hs;
    EXPECT_TRUE(f.dropsPacket(&two)) << (int)hs;
  }
}

TEST_F(ChannelFilterTest, DropsPacketIgnoresDirectRoutesAndOtherTypes) {
  Filter f;
  startWardriving(f);   // #wardriving, dropped: a hit would drop at any hop
  std::vector<uint8_t> pl = chanPayload(keyOf("#wardriving"), 32);
  mesh::Packet base = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT, pl, 0);
  ASSERT_TRUE(f.dropsPacket(&base)) << "the same payload does drop as a flood GRP_TXT";
  f.resetCounters();
  TestCrypto::reset();
  for (uint8_t route : {ROUTE_TYPE_DIRECT, ROUTE_TYPE_TRANSPORT_DIRECT}) {
    for (uint8_t type : {PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA}) {
      mesh::Packet p = makePacket(route, type, pl, 3);
      EXPECT_FALSE(f.dropsPacket(&p)) << "route " << (int)route << " type " << (int)type;
    }
  }
  // every other payload type, as flood and transport flood, with the very same payload (ADVERT included)
  for (uint8_t type = 0; type < 16; type++) {
    if (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA) continue;
    for (uint8_t route : {ROUTE_TYPE_FLOOD, ROUTE_TYPE_TRANSPORT_FLOOD}) {
      mesh::Packet p = makePacket(route, type, pl, 0);
      EXPECT_FALSE(f.dropsPacket(&p)) << "route " << (int)route << " type " << (int)type;
    }
  }
  EXPECT_EQ(0, TestCrypto::mac_calls) << "packets that are not group packets are not even looked at";
  EXPECT_EQ(0u, f.hits(0));
  EXPECT_EQ(0u, f.dropped(0));
}

// a hop limit of 64 never fires on a packet: the path holds at most 63 hashes (6 bit count). Documents the reach of the rule.
TEST_F(ChannelFilterTest, HopLimit64NeverFiresOnAPacket) {
  Filter f;
  startEmpty(f);
  ASSERT_TRUE(run(f, "filter channel add #wardriving hops 64").changed);
  std::vector<uint8_t> pl = chanPayload(keyOf("#wardriving"), 32);
  mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT, pl, 63);
  EXPECT_EQ(63, p.getPathHashCount());
  EXPECT_FALSE(f.dropsPacket(&p));
  EXPECT_EQ(1u, f.hits(0));
  EXPECT_TRUE(f.drops(pl.data(), pl.size(), 64));   // the core itself compares as documented
}

// shape of the payload: 16 to 176 ciphertext bytes in blocks of 16 behind 3 bytes, else the packet is not looked at
static std::vector<uint8_t> rawPayload(const std::vector<uint8_t>& key, size_t total_len) {
  std::vector<uint8_t> p(total_len, 0x81);
  if (total_len < 3) return p;
  std::vector<uint8_t> c = cipherBytes(total_len - 3, (uint32_t)total_len);
  uint8_t m[2];
  ref::mac16(key.data(), c.data(), c.size(), m);   // a valid MAC for whatever length the ciphertext has
  p[0] = hashOfKey(key.data());
  p[1] = m[0];
  p[2] = m[1];
  if (!c.empty()) memcpy(p.data() + 3, c.data(), c.size());
  return p;
}

static bool validShape(size_t len) { return len >= 19 && len <= 179 && (len - 3) % 16 == 0; }

TEST_F(ChannelFilterTest, PayloadShapeDecidesWhetherAPacketIsChecked) {
  Filter f;
  startWardriving(f);
  std::vector<uint8_t> key = keyOf("#wardriving");
  for (size_t len = 0; len <= MAX_PACKET_PAYLOAD; len++) {
    std::vector<uint8_t> pl = rawPayload(key, len);
    mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT, pl, 0);
    ASSERT_EQ(len, p.payload_len);
    TestCrypto::reset();
    EXPECT_EQ(validShape(len), f.dropsPacket(&p)) << "len " << len;
    EXPECT_EQ(validShape(len) ? 1 : 0, TestCrypto::mac_calls) << "len " << len;
  }
  // the lengths the task names, and the core called directly on exact size heap buffers (ASan sees a read behind them)
  for (size_t len = 0; len <= 300; len++) {
    std::vector<uint8_t> pl = rawPayload(key, len);
    uint8_t* exact = (uint8_t*)malloc(len ? len : 1);
    if (len) memcpy(exact, pl.data(), len);
    TestCrypto::reset();
    EXPECT_EQ(validShape(len), f.drops(exact, len, 0)) << "len " << len;
    EXPECT_EQ(validShape(len) ? 1 : 0, TestCrypto::mac_calls) << "len " << len;
    free(exact);
  }
  const size_t named[] = {2, 18, 19 + 15, 3 + 192};
  for (size_t len : named) EXPECT_FALSE(validShape(len)) << len;
  EXPECT_TRUE(validShape(19));
  EXPECT_TRUE(validShape(179));
  EXPECT_FALSE(validShape(195));
}

// ------------------------------------------------------------------------------------------------------------------
// 10. list

static std::vector<std::string> splitLines(const std::string& s) {
  std::vector<std::string> out;
  size_t start = 0;
  for (;;) {
    size_t nl = s.find('\n', start);
    if (nl == std::string::npos) { out.push_back(s.substr(start)); break; }
    out.push_back(s.substr(start, nl - start));
    start = nl + 1;
  }
  return out;
}

// name of the i-th test entry, `len` characters long (2..31): "#", filler, one distinguishing letter
static std::string listName(int i, size_t len) { return "#" + std::string(len - 2, 'n') + (char)('a' + i); }

// fills the filter with n entries (all with `hops`) and the counters; returns the line each entry must show
static std::vector<std::string> fillList(Filter& f, int n, size_t name_len, int hops, uint32_t hits, uint32_t dropped) {
  startEmpty(f);
  std::vector<std::string> lines;
  for (int i = 0; i < n; i++) {
    std::string name = listName(i, name_len);
    std::string cmd = "filter channel add " + name;
    if (hops) cmd += " hops " + std::to_string(hops);
    Res r = run(f, cmd);
    EXPECT_TRUE(r.changed) << cmd << " -> " << r.reply;
    f._hits[i] = hits;
    f._dropped[i] = dropped;
    char line[200];
    snprintf(line, sizeof(line), "%d %s %02x %s%s %u/%u", i + 1, name.c_str(), hashOfKey(keyOf(name).data()),
             hops ? "hops" : "drop", hops ? std::to_string(hops).c_str() : "", hits, dropped);
    lines.push_back(line);
  }
  return lines;
}

// all pages in order give every line exactly once, whole, each page has its own "p/n" header, errors name the page count
static void checkPaging(Filter& f, const std::vector<std::string>& expected, unsigned expect_pages = 0) {
  Res first = run(f, "filter channel list");
  ASSERT_TRUE(first.handled);
  unsigned pg = 0, total = 0;
  ASSERT_EQ(2, sscanf(splitLines(first.reply)[0].c_str(), "%u/%u", &pg, &total)) << first.reply;
  EXPECT_EQ(1u, pg);
  EXPECT_GE(total, 1u);
  EXPECT_LE(total, (unsigned)CHF_MAX_ENTRIES);
  if (expect_pages) EXPECT_EQ(expect_pages, total);
  EXPECT_EQ(first.reply, run(f, "filter channel list 1").reply) << "list = list 1";
  std::vector<std::string> all;
  for (unsigned p = 1; p <= total; p++) {
    Res r = run(f, "filter channel list " + std::to_string(p));
    EXPECT_FALSE(r.changed);
    std::vector<std::string> lines = splitLines(r.reply);
    ASSERT_GE(lines.size(), 2u) << "a page has its header and at least one line: " << r.reply;
    EXPECT_EQ(std::to_string(p) + "/" + std::to_string(total), lines[0]);
    EXPECT_LE(r.reply.size(), 150u);
    for (size_t i = 1; i < lines.size(); i++) all.push_back(lines[i]);
  }
  EXPECT_EQ(expected, all) << "pages together give each entry once, whole, in order";
  std::string err = "Err - page 1 to " + std::to_string(total);
  for (std::string bad : {"0", "x", "99", "99999999999", "-1", "1x", "12345678", "00000000", "+1"}) {
    EXPECT_EQ(err, run(f, "filter channel list " + bad).reply) << bad;
  }
  EXPECT_EQ(err, run(f, "filter channel list " + std::to_string(total + 1)).reply);
  EXPECT_EQ(err, run(f, "filter channel list 256").reply);
}

TEST_F(ChannelFilterTest, ListWorstCaseEightPagesOfWholeLines) {
  Filter f;
  // 16 entries, 31 character names, hops 64, both counters at the 32 bit maximum
  std::vector<std::string> expected = fillList(f, 16, 31, 64, 4294967295u, 4294967295u);
  ASSERT_EQ(16u, expected.size());
  EXPECT_EQ(65u, expected[0].size()) << expected[0];
  EXPECT_EQ(66u, expected[9].size()) << expected[9];   // two digits of the entry number from the tenth on
  checkPaging(f, expected, 8);
  // page 2 is the third and fourth entry, as text; every page stays within CHF_REPLY_MAX (run() checks it, too)
  Res p2 = run(f, "filter channel list 2");
  EXPECT_EQ("2/8\n" + expected[2] + "\n" + expected[3], p2.reply);
  EXPECT_EQ("1/8\n" + expected[0] + "\n" + expected[1], run(f, "filter channel list 1").reply);
  EXPECT_LE(run(f, "filter channel list 8").reply.size(), (size_t)CHF_REPLY_MAX);
}

TEST_F(ChannelFilterTest, ListPagingAcrossSizesAndNames) {
  const size_t name_lens[] = {2, 8, 20, 31};
  const int hopses[] = {0, 3, 64};
  const uint32_t counters[] = {0, 99999, 4294967295u};
  for (size_t nl : name_lens) {
    for (int n = 1; n <= CHF_MAX_ENTRIES; n++) {
      for (int hops : hopses) {
        for (uint32_t c : counters) {
          SCOPED_TRACE("name_len " + std::to_string(nl) + " n " + std::to_string(n) + " hops " + std::to_string(hops) +
                       " counter " + std::to_string(c));
          Filter f;
          std::vector<std::string> expected = fillList(f, n, nl, hops, c, c / 2);
          checkPaging(f, expected);
        }
      }
    }
  }
}

TEST_F(ChannelFilterTest, ListShortCases) {
  Filter f;
  startWardriving(f);
  EXPECT_EQ("1/1\n1 #wardriving 81 drop 0/0", run(f, "filter channel list").reply);
  EXPECT_EQ("Err - page 1 to 1", run(f, "filter channel list 2").reply);
  ASSERT_TRUE(run(f, "filter channel del #wardriving").changed);
  EXPECT_EQ("filter list empty", run(f, "filter channel list").reply);
  EXPECT_EQ("filter list empty", run(f, "filter channel list 7").reply);
}

// ------------------------------------------------------------------------------------------------------------------
// 11. command fuzz

struct Rng {
  uint32_t s;
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
};

static bool startsWithWord(const std::string& s, const char* w) {
  size_t n = strlen(w);
  return s.compare(0, n, w) == 0 && (s.size() == n || s[n] == ' ');
}

static bool isFilterCommand(const std::string& s) {
  return startsWithWord(s, "filter") || startsWithWord(s, "set filter") || startsWithWord(s, "get filter");
}

static std::string fuzzString(Rng& r) {
  static const char* const W[] = {"filter", "channel", "add", "del", "list", "set", "get", "on", "off", "hops", "#", "#a",
                                  "#wardriving", "#test", "#hansemesh", "public", "x", "0", "1", "2", "64", "65", "-1",
                                  "99999999999", "channelX", "filterx", "#fosdem", "hash", "fp"};
  static const char* const PRE[] = {"filter channel add ", "filter channel del ", "filter channel list ", "set filter ",
                                    "get filter", "filter ", "filter channel ", "set filter on", "set filter off"};
  static const unsigned char SPECIAL[] = {1, 9, 10, 13, 0x1f, 0x7f, 0x80, 0xc3, 0xa4, 0xff, '"', '\\', '%', '\''};
  std::string alphabet = " #0123456789abcdefghijklmnopqrstuvwxyz!$&()*+,-./:;<=>?@[]^_`{|}~";
  for (unsigned char c : SPECIAL) alphabet += (char)c;
  size_t maxlen = r.next() % 301;   // 0..300
  int mode = r.next() % 5;
  std::string s;
  if (mode == 0) {
    while (s.size() < maxlen) s += alphabet[r.next() % alphabet.size()];
  } else if (mode == 4) {
    s = PRE[r.next() % (sizeof(PRE) / sizeof(PRE[0]))];
    s += "#";
    while (s.size() < maxlen) s += (char)('a' + r.next() % 26);
  } else {
    if (mode >= 2) s = PRE[r.next() % (sizeof(PRE) / sizeof(PRE[0]))];
    while (s.size() < maxlen && (r.next() % 8)) {
      s += W[r.next() % (sizeof(W) / sizeof(W[0]))];
      if (r.next() % 4) s += ' ';
      if (mode == 3 && r.next() % 4 == 0) s += alphabet[r.next() % alphabet.size()];
    }
  }
  if (s.size() > 300) s.resize(300);
  return s;
}

// after any command the list is in a state the file can hold and the file loads back
static void expectConsistent(const Filter& f, const std::string& cmd) {
  ASSERT_LE(f.count(), CHF_MAX_ENTRIES) << cmd;
  if (f.fault() != CHF_OK) return;
  for (int i = 0; i < f.count(); i++) {
    const ChFilterEntry& e = f.entry(i);
    ASSERT_EQ('#', e.name[0]) << cmd;
    size_t n = strnlen(e.name, CHF_NAME_SIZE);
    ASSERT_GE(n, 2u) << cmd;
    ASSERT_LE(n, (size_t)CHF_NAME_MAX) << cmd;
    ASSERT_LE(e.hops, CHF_HOPS_MAX) << cmd;
    ASSERT_EQ(0, e.flags) << cmd;
    ASSERT_EQ(hashOfKey(e.key), e.hash) << cmd;
    ASSERT_NE(0, memcmp(e.key, CHF_PUBLIC_KEY, 16)) << cmd;
    for (int j = 0; j < i; j++) ASSERT_NE(0, memcmp(e.key, f.entry(j).key, 16)) << cmd;
  }
  std::vector<uint8_t> file = saveOf(f);
  Filter g;
  startWardriving(g);
  ASSERT_EQ(CHF_OK, g.load(file.data(), file.size())) << "the saved file does not load back after: " << cmd;
  ASSERT_EQ(file, saveOf(g)) << cmd;
}

TEST_F(ChannelFilterTest, CommandFuzzNeverCrashesAndKeepsItsPromises) {
  Rng rng = {0xC0FFEE11u};
  Filter f;
  startWardriving(f);
  int handled = 0, changed = 0, refused = 0, not_ours = 0;
  for (int i = 0; i < 2000; i++) {
    if (i % 40 == 0) {   // now and then a fresh list, every fourth time a damaged one
      startWardriving(f);
      if ((i / 40) % 4 == 3) { uint8_t junk[5] = {9, 9, 9, 9, 9}; f.load(junk, 5); }
    }
    std::string cmd = fuzzString(rng);
    ASSERT_LE(cmd.size(), 300u);
    ASSERT_EQ(std::string::npos, cmd.find('\0'));
    Res r = run(f, cmd);
    EXPECT_EQ(isFilterCommand(cmd), r.handled) << "[" << cmd << "]";
    if (r.handled) {
      handled++;
      if (r.changed) changed++;
      else if (startsWith(r.reply, "Err")) refused++;
      if (r.changed) expectConsistent(f, cmd);
      EXPECT_TRUE(startsWith(r.reply, "OK") || startsWith(r.reply, "Err") || startsWith(r.reply, "filter") ||
                  (!r.reply.empty() && isdigit((unsigned char)r.reply[0])))
          << "[" << cmd << "] -> [" << r.reply << "]";
    } else {
      not_ours++;
    }
    if (::testing::Test::HasFatalFailure()) return;
  }
  // the fuzz is not vacuous: it reaches the commands, changes the list, and is refused a lot
  EXPECT_GT(handled, 300);
  EXPECT_GT(changed, 20);
  EXPECT_GT(refused, 100);
  EXPECT_GT(not_ours, 300);
}

// a command that is no filter command leaves the filter alone, and starts with the wrong word or spacing
TEST_F(ChannelFilterTest, OnlyWholeWordsAreFilterCommands) {
  Filter f;
  startWardriving(f);
  const char* not_ours[] = {"", " ", "filterx", "filter2", "filte", "Filter channel list", "set  filter on", " filter channel list",
                            "set filterx on", "get filters", "get", "set", "setfilter on", "getfilter", "ver", "region list",
                            "set filter" "x", "\tfilter", "channel list"};
  for (const char* c : not_ours) {
    std::vector<uint8_t> before = snap(f);
    Res r = run(f, c);
    EXPECT_FALSE(r.handled) << "[" << c << "]";
    EXPECT_EQ(before, snap(f));
  }
  const char* ours[] = {"filter", "filter ", "filter x", "filter channel", "filter channel list", "set filter on", "get filter",
                        "get filter x", "set filter off", "filter channel add #x"};
  for (const char* c : ours) EXPECT_TRUE(run(f, c).handled) << "[" << c << "]";
  EXPECT_TRUE(startsWith(run(f, "filter").reply, "Err - filter channel add"));
  EXPECT_TRUE(startsWith(run(f, "filter channel").reply, "Err"));
  EXPECT_TRUE(startsWith(run(f, "filter channel frob").reply, "Err"));
}

// A word that is cut to the length of its buffer must not match. "channelX" is cut to "channel" by token().
TEST_F(ChannelFilterTest, TruncatedSubcommandIsNotTakenForTheShortOne) {
  Filter f;
  startEmpty(f);
  std::vector<uint8_t> before = snap(f);
  Res r = run(f, "filter channelX add #qq");
  EXPECT_TRUE(r.handled);
  EXPECT_FALSE(r.changed) << "'channelX' was taken for 'channel': " << r.reply;
  EXPECT_TRUE(startsWith(r.reply, "Err")) << r.reply;
  EXPECT_EQ(before, snap(f));
  r = run(f, "filter channelzzzzzzzzzz list");
  EXPECT_TRUE(startsWith(r.reply, "Err")) << r.reply;
}

// A file entry the commands could not have written: a blank in the name. parse() only checks the first character.
TEST_F(ChannelFilterTest, FileNameWithBlankIsAFault) {
  ChFilterEntry e = goodEntry("#a b", 0);
  std::vector<ChFilterEntry> es = baseEntries();
  es.push_back(e);
  std::vector<uint8_t> file = buildFile(es);
  Filter f;
  startWardriving(f);
  EXPECT_EQ(CHF_FAULT_ENTRY, f.load(file.data(), file.size())) << "addEntry refuses blanks and control characters, parse() does not";
}

// After the first add/del/set the file exists (the caller saves it), so the list is no longer "the factory list" that
// `get filter` names: _from_file is only set by load(), not by an edit.
TEST_F(ChannelFilterTest, GetFilterDropsTheFactoryListNoteAfterAnEdit) {
  Filter f;
  startFactory(f);
  ASSERT_TRUE(contains(run(f, "get filter").reply, "factory list"));
  ASSERT_TRUE(run(f, "filter channel add #hansemesh").changed);
  EXPECT_FALSE(contains(run(f, "get filter").reply, "factory list")) << run(f, "get filter").reply;
}

// ------------------------------------------------------------------------------------------------------------------
// 12. a foreign channel with the same hash byte

TEST_F(ChannelFilterTest, ForeignChannelIsNeverDroppedEvenWithAnEntryOfTheSameHashByte) {
  std::string name;
  bool found = false;
  for (int n = 0; n < 200000 && !found; n++) {
    name = "#t" + std::to_string(n);
    found = hashOfKey(keyOf(name).data()) == 0x7c;
  }
  ASSERT_TRUE(found);
  Filter f;
  startWardriving(f);
  Res add = run(f, "filter channel add " + name);
  ASSERT_TRUE(add.changed) << add.reply;
  ASSERT_EQ(2, f.count());
  ASSERT_EQ(0x7c, f.entry(1).hash);
  std::vector<uint8_t> fk = otherKey();
  std::vector<uint8_t> ek = keyOf(name);
  ASSERT_NE(fk, ek);
  for (size_t cl = 16; cl <= 176; cl += 16) {
    std::vector<uint8_t> offer = chanPayload(fk, cl, (uint32_t)cl);   // any ciphertext, valid MAC for the foreign key
    ASSERT_EQ(0x7c, offer[0]);
    for (uint8_t hops : {0, 7}) {
      TestCrypto::reset();
      EXPECT_FALSE(f.drops(offer.data(), offer.size(), hops)) << cl;
      EXPECT_EQ(1, TestCrypto::mac_calls) << "one MAC check per packet: only the entry with hash 0x7c, #wardriving has 0x81";
      EXPECT_EQ(ek, TestCrypto::last_key) << "the MAC is computed with the key of the entry, not of the foreign channel";
    }
    EXPECT_EQ((uint32_t)(cl / 16 - 1), f.hits(1)) << "packets of the foreign channel are no hits, only the entry's own packets so far are";
    mesh::Packet p = makePacket(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_DATA, offer, 0);
    EXPECT_FALSE(f.dropsPacket(&p));

    std::vector<uint8_t> own = chanPayload(ek, cl, (uint32_t)cl + 1000);
    TestCrypto::reset();
    EXPECT_TRUE(f.drops(own.data(), own.size(), 0)) << cl;
    EXPECT_EQ(1, TestCrypto::mac_calls);
  }
  EXPECT_EQ(0u, f.hits(0));
  EXPECT_EQ(11u, f.hits(1)) << "the 11 packets of the entry's own channel, one per ciphertext length";
  EXPECT_EQ(11u, f.dropped(1));
}

// ------------------------------------------------------------------------------------------------------------------
// 13. several hits

TEST_F(ChannelFilterTest, SameHashByteDifferentKeysHitOnlyTheirOwnEntry) {
  std::vector<uint8_t> kw = keyOf("#wardriving"), kf = keyOf("#fosdem");
  ASSERT_EQ(0x81, hashOfKey(kw.data()));
  ASSERT_EQ(0x81, hashOfKey(kf.data()));
  ASSERT_EQ("e9737d9ed4eddb7d2c80c0f712a846a9", toHex(kf.data(), 16));   // python3 -I: sha256(b"#fosdem")[:16]
  for (int order = 0; order < 2; order++) {
    SCOPED_TRACE(order ? "fosdem first" : "wardriving first");
    Filter f;
    startEmpty(f);
    const std::string cmd_wd = "filter channel add #wardriving";          // drop
    const std::string cmd_fo = "filter channel add #fosdem hops 3";       // forward below 3 hops
    ASSERT_TRUE(run(f, order ? cmd_fo : cmd_wd).changed);
    ASSERT_TRUE(run(f, order ? cmd_wd : cmd_fo).changed);
    const int wd = order ? 1 : 0, fo = order ? 0 : 1;
    std::vector<uint8_t> pw = chanPayload(kw, 48, 11), pf = chanPayload(kf, 48, 12);

    TestCrypto::reset();
    EXPECT_FALSE(f.drops(pf.data(), pf.size(), 2)) << "fosdem below its limit of 3";
    EXPECT_EQ(2, TestCrypto::mac_calls) << "both entries share the hash byte: both are checked";
    EXPECT_EQ(1u, f.hits(fo));
    EXPECT_EQ(0u, f.hits(wd)) << "no foreign hit";
    EXPECT_TRUE(f.drops(pf.data(), pf.size(), 3)) << "fosdem at its limit";
    EXPECT_EQ(2u, f.hits(fo));
    EXPECT_EQ(1u, f.dropped(fo));
    EXPECT_EQ(0u, f.hits(wd));
    EXPECT_EQ(0u, f.dropped(wd));

    EXPECT_TRUE(f.drops(pw.data(), pw.size(), 0)) << "wardriving: drop rule, any hop";
    EXPECT_TRUE(f.drops(pw.data(), pw.size(), 9));
    EXPECT_EQ(2u, f.hits(wd));
    EXPECT_EQ(2u, f.dropped(wd));
    EXPECT_EQ(2u, f.hits(fo)) << "wardriving packets are no hits of fosdem";
    EXPECT_EQ(1u, f.dropped(fo));
  }
}

// Two entries match the same packet (same hash byte, same 16 bit MAC: 1 in 65536): the stricter rule counts, both count a hit
TEST_F(ChannelFilterTest, WhenTwoEntriesMatchTheStricterRuleCounts) {
  std::vector<uint8_t> kw = keyOf("#wardriving"), kf = keyOf("#fosdem");
  // search a ciphertext whose MAC is the same under both keys (about 65536 tries)
  std::vector<uint8_t> payload;
  for (uint32_t i = 1; i < 20000000u && payload.empty(); i++) {
    std::vector<uint8_t> c = cipherBytes(16, i);
    uint8_t m1[2], m2[2];
    ref::mac16(kw.data(), c.data(), c.size(), m1);
    ref::mac16(kf.data(), c.data(), c.size(), m2);
    if (m1[0] == m2[0] && m1[1] == m2[1]) {
      payload = {0x81, m1[0], m1[1]};
      payload.insert(payload.end(), c.begin(), c.end());
    }
  }
  ASSERT_FALSE(payload.empty()) << "no ciphertext found with the same MAC under both keys";

  struct Cfg { const char* a; const char* b; int a_hops; int b_hops; };   // a is added first
  const Cfg cfgs[] = {
    {"#wardriving", "#fosdem", 4, 2},   // the later entry is stricter
    {"#wardriving", "#fosdem", 2, 4},   // the earlier entry is stricter
    {"#fosdem", "#wardriving", 3, 0},   // drop (0) beats a limit, the later one
    {"#fosdem", "#wardriving", 0, 3},   // and the earlier one
    {"#wardriving", "#fosdem", 5, 5},   // equal: the earlier counts
  };
  for (const Cfg& c : cfgs) {
    SCOPED_TRACE(std::string(c.a) + " " + std::to_string(c.a_hops) + " / " + c.b + " " + std::to_string(c.b_hops));
    Filter f;
    startEmpty(f);
    ASSERT_TRUE(run(f, std::string("filter channel add ") + c.a + (c.a_hops ? " hops " + std::to_string(c.a_hops) : "")).changed);
    ASSERT_TRUE(run(f, std::string("filter channel add ") + c.b + (c.b_hops ? " hops " + std::to_string(c.b_hops) : "")).changed);
    int strict = c.b_hops < c.a_hops ? 1 : 0;   // equal: first
    int limit = std::min(c.a_hops, c.b_hops);
    for (int hops = 0; hops <= 6; hops++) {
      bool want = hops >= limit;
      EXPECT_EQ(want, f.drops(payload.data(), payload.size(), (uint8_t)hops)) << "hops " << hops;
    }
    EXPECT_EQ(7u, f.hits(0));
    EXPECT_EQ(7u, f.hits(1)) << "both entries match: both count the hit";
    uint32_t n_drop = 7 - limit;
    EXPECT_EQ(strict == 0 ? n_drop : 0u, f.dropped(0)) << "the drop is counted on the stricter entry only";
    EXPECT_EQ(strict == 1 ? n_drop : 0u, f.dropped(1));
  }
}

// ------------------------------------------------------------------------------------------------------------------

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
