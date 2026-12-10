#include <gtest/gtest.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "helpers/Ed25519PubkeyCheck.h"

#define ED25519_NO_SEED 1
#include <ed_25519.h>

static void hex32(uint8_t out[32], const char* h) {
  ASSERT_EQ(strlen(h), 64u);
  for (int i = 0; i < 32; i++) {
    unsigned v;
    sscanf(h + 2 * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
}

static bool acceptable_hex(const char* h) {
  uint8_t pub[32];
  hex32(pub, h);
  return ed25519_pubkey_acceptable(pub);
}

// 'ff' filler helper: byte0 + 30 x ff + byte31
static void fill(uint8_t pub[32], uint8_t b0, uint8_t mid, uint8_t b31) {
  memset(pub, mid, 32);
  pub[0] = b0;
  pub[31] = b31;
}

TEST(Ed25519PubkeyCheck, RejectsAllZero) {
  uint8_t pub[32] = {0};
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
}

TEST(Ed25519PubkeyCheck, RejectsSmallOrderPoints) {
  uint8_t pub[32];
  memset(pub, 0, 32); pub[0] = 0x01;                       // y=1, order 1 (neutral)
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  fill(pub, 0xec, 0xff, 0x7f);                             // y=-1, order 2
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  memset(pub, 0, 32); pub[31] = 0x80;                      // y=0, sign 1, order 4
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  // the order 8 points (two of the four, each with and without sign bit)
  EXPECT_FALSE(acceptable_hex("c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac037a"));
  EXPECT_FALSE(acceptable_hex("c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac03fa"));
  EXPECT_FALSE(acceptable_hex("26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05"));
  EXPECT_FALSE(acceptable_hex("26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc85"));
}

TEST(Ed25519PubkeyCheck, RejectsNonCanonicalY) {
  uint8_t pub[32];
  fill(pub, 0xed, 0xff, 0x7f);   // y = p
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  fill(pub, 0xee, 0xff, 0x7f);   // y = p+1
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  fill(pub, 0xed, 0xff, 0xff);   // y = p with sign bit
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
  fill(pub, 0xff, 0xff, 0x7f);   // y = 2^255-1
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
}

TEST(Ed25519PubkeyCheck, RejectsNotOnCurve) {
  // y=2 is below p and (y^2-1)/(d*y^2+1) is a non square mod p (found with Python, checked by the decoder here)
  uint8_t pub[32] = {0};
  pub[0] = 0x02;
  EXPECT_FALSE(ed25519_pubkey_acceptable(pub));
}

TEST(Ed25519PubkeyCheck, RealKeysAcceptedAndVerifyUnchanged) {
  const char* seeds[] = {
    "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",   // RFC 8032 test 1
    "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",   // RFC 8032 test 2
    "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20",
    "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100",
    "a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5",
  };
  for (const char* s : seeds) {
    uint8_t seed[32], pub[32], prv[64], sig[64];
    hex32(seed, s);
    ed25519_create_keypair(pub, prv, seed);
    const uint8_t msg[] = {'a', 'd', 'v', 'e', 'r', 't', 1, 2, 3};
    ed25519_sign(sig, msg, sizeof(msg), pub, prv);
    EXPECT_TRUE(ed25519_pubkey_acceptable(pub)) << s;
    EXPECT_EQ(1, ed25519_verify(sig, msg, sizeof(msg), pub)) << s;
    sig[5] ^= 1;
    EXPECT_EQ(0, ed25519_verify(sig, msg, sizeof(msg), pub)) << s;
  }
  uint8_t seed[32], pub[32], prv[64];
  hex32(seed, seeds[0]);
  ed25519_create_keypair(pub, prv, seed);
  uint8_t exp[32];
  hex32(exp, "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
  EXPECT_EQ(0, memcmp(pub, exp, 32));
}

// Reports the verdict for the A3 key of the earlier work (y=0, sign bit 1); the value is observed, not assumed.
TEST(Ed25519PubkeyCheck, ReportA3) {
  uint8_t pub[32] = {0};
  pub[31] = 0x80;
  printf("A3 (00..80) acceptable=%d\n", (int)ed25519_pubkey_acceptable(pub));
  SUCCEED();
}

// Many random keys: every key made by the library is accepted.
TEST(Ed25519PubkeyCheck, RandomKeysAllAccepted) {
  uint32_t x = 12345;
  int bad = 0;
  for (int n = 0; n < 2000; n++) {
    uint8_t seed[32], pub[32], prv[64];
    for (int i = 0; i < 32; i++) { x = x * 1664525u + 1013904223u; seed[i] = (uint8_t)(x >> 24); }
    ed25519_create_keypair(pub, prv, seed);
    if (!ed25519_pubkey_acceptable(pub)) bad++;
  }
  EXPECT_EQ(0, bad);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// S < L check used before the CC310 verifier (src/Identity.cpp)
TEST(Ed25519SigCheck, SBoundary) {
  static const uint8_t L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
  uint8_t sig[64] = {0};
  EXPECT_TRUE(ed25519_sig_s_canonical(sig));            // S = 0
  memcpy(&sig[32], L, 32);
  EXPECT_FALSE(ed25519_sig_s_canonical(sig));           // S = L
  sig[32] = 0xec;
  EXPECT_TRUE(ed25519_sig_s_canonical(sig));            // S = L - 1
  memcpy(&sig[32], L, 32); sig[32] = 0xee;
  EXPECT_FALSE(ed25519_sig_s_canonical(sig));           // S = L + 1
  memset(&sig[32], 0xff, 32);
  EXPECT_FALSE(ed25519_sig_s_canonical(sig));           // S = 2^256 - 1
}

TEST(Ed25519SigCheck, RealSignaturesCanonical) {
  for (int k = 0; k < 2000; k++) {
    uint8_t seed[32], pub[32], prv[64], sig[64], msg[40];
    for (int i = 0; i < 32; i++) seed[i] = (uint8_t)(k * 131 + i * 7 + 3);
    for (int i = 0; i < 40; i++) msg[i] = (uint8_t)(k + i);
    ed25519_create_keypair(pub, prv, seed);
    ed25519_sign(sig, msg, sizeof(msg), pub, prv);
    ASSERT_TRUE(ed25519_sig_s_canonical(sig)) << "k=" << k;
    ASSERT_TRUE(ed25519_pubkey_acceptable(pub)) << "k=" << k;
  }
}
