// Host test of the strict setter parsers (src/helpers/CliStrict.h).
//
// The failing inputs are abc, 320, -1, 256, ON, onx, offxyz for the whole numbers and the on/off words, and 52.01, -33.9,
// 520.1, 91, -181, abc, 52,01 for latitude and longitude. Each one is checked against the limits of the setter that uses
// it (the limits are the ones written in CommonCLI.cpp and CommonRadioPrefs.cpp). The setters themselves are not in the native build (they reach the
// platform), so the firmware builds and the diff cover their wiring; here the decision "accept or answer an error" is proven.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "helpers/CliStrict.h"

static bool okInt(const char* text, long lo, long hi, long expect) {
  long v = 12345;   // a value no limit allows: shows whether out was set
  bool ok = cliParseInt(text, lo, hi, &v);
  return ok && v == expect;
}

static bool badInt(const char* text, long lo, long hi) {
  long v = 12345;
  bool ok = cliParseInt(text, lo, hi, &v);
  return !ok && v == 12345;   // refused and out untouched
}

// flood.max, flood.max.unscoped, flood.max.advert: 0..64
TEST(CliStrictInt, FloodMaxZeroTo64) {
  EXPECT_TRUE(okInt("0", 0, 64, 0));
  EXPECT_TRUE(okInt("5", 0, 64, 5));
  EXPECT_TRUE(okInt("64", 0, 64, 64));
  EXPECT_TRUE(badInt("abc", 0, 64));    // atoi gave 0: the node forwarded nothing any more, and answered OK
  EXPECT_TRUE(badInt("320", 0, 64));    // 320 mod 256 = 64 in the uint8_t
  EXPECT_TRUE(badInt("-1", 0, 64));     // 255 in the uint8_t, then refused as "max 64"
  EXPECT_TRUE(badInt("256", 0, 64));    // 0 in the uint8_t
  EXPECT_TRUE(badInt("65", 0, 64));
}

TEST(CliStrictInt, BlanksAndSign) {
  EXPECT_TRUE(okInt(" 7", 0, 64, 7));
  EXPECT_TRUE(okInt("7 ", 0, 64, 7));
  EXPECT_TRUE(okInt("  7  ", 0, 64, 7));
  EXPECT_TRUE(okInt("7\r", 0, 64, 7));
  EXPECT_TRUE(okInt("7\r\n", 0, 64, 7));
  EXPECT_TRUE(okInt("\t7", 0, 64, 7));
  EXPECT_TRUE(okInt("+3", 0, 64, 3));
  EXPECT_TRUE(okInt("007", 0, 64, 7));
  EXPECT_TRUE(okInt("-0", 0, 64, 0));
}

TEST(CliStrictInt, NothingElseMayFollowOrPrecede) {
  EXPECT_TRUE(badInt("", 0, 64));
  EXPECT_TRUE(badInt("   ", 0, 64));
  EXPECT_TRUE(badInt("-", 0, 64));
  EXPECT_TRUE(badInt("+", 0, 64));
  EXPECT_TRUE(badInt("--5", 0, 64));
  EXPECT_TRUE(badInt("+-5", 0, 64));
  EXPECT_TRUE(badInt("5x", 0, 64));
  EXPECT_TRUE(badInt("x5", 0, 64));
  EXPECT_TRUE(badInt("5 6", 0, 64));
  EXPECT_TRUE(badInt("5.5", 0, 64));       // atoi gave 5 and dropped the half
  EXPECT_TRUE(badInt("5.01", 0, 64));
  EXPECT_TRUE(badInt("5.0x", 0, 64));
  EXPECT_TRUE(badInt(".0", 0, 64));
  EXPECT_TRUE(okInt("5.0", 0, 64, 5));      // the same number as atoi read
  EXPECT_TRUE(okInt("5.", 0, 64, 5));
  EXPECT_TRUE(okInt("20.00", 0, 64, 20));
  EXPECT_TRUE(badInt("5,0", 0, 64));
  EXPECT_TRUE(badInt("0x10", 0, 64));
  EXPECT_TRUE(badInt("1e1", 0, 64));
  EXPECT_TRUE(badInt("5\n6", 0, 64));
}

TEST(CliStrictInt, HugeNumbersDoNotWrapAround) {
  EXPECT_TRUE(badInt("99999999999999999999", 0, 64));
  EXPECT_TRUE(badInt("4294967296", 0, 64));    // 2^32: 0 after a 32 bit wrap
  EXPECT_TRUE(badInt("18446744073709551616", 0, 64));   // 2^64
  EXPECT_TRUE(badInt("-99999999999999999999", -9, 30));
  EXPECT_TRUE(badInt("1000000010", 0, 2000000000L));   // 1,000,000,010 and more: refused on purpose, nothing set here takes one
  EXPECT_TRUE(okInt("000000000000000000000005", 0, 64, 5));   // leading zeros do not count as digits of the value
}

// set tx: -9..30
TEST(CliStrictInt, TxMinus9To30) {
  EXPECT_TRUE(okInt("-9", -9, 30, -9));
  EXPECT_TRUE(okInt("0", -9, 30, 0));
  EXPECT_TRUE(okInt("1", -9, 30, 1));
  EXPECT_TRUE(okInt("22", -9, 30, 22));
  EXPECT_TRUE(okInt("30", -9, 30, 30));
  EXPECT_TRUE(badInt("-10", -9, 30));
  EXPECT_TRUE(badInt("31", -9, 30));
  EXPECT_TRUE(badInt("300", -9, 30));    // 44 in the uint8_t parameter of setTxPower
  EXPECT_TRUE(badInt("abc", -9, 30));    // 0 dBm
  EXPECT_TRUE(badInt("", -9, 30));
}

// set tx with the limits the setter really uses (CliStrict.h) and the text it answers
TEST(CliStrictInt, TxLimitsOfTheSetter) {
  const long lo = CLI_TX_MIN_DBM, hi = CLI_TX_MAX_DBM;
  EXPECT_EQ(lo, -9);
  EXPECT_EQ(hi, 30);
  EXPECT_TRUE(okInt("-9", lo, hi, -9));
  EXPECT_TRUE(okInt("30", lo, hi, 30));
  EXPECT_TRUE(okInt("22", lo, hi, 22));
  EXPECT_TRUE(badInt("-10", lo, hi));
  EXPECT_TRUE(badInt("31", lo, hi));
  EXPECT_TRUE(badInt("300", lo, hi));
  EXPECT_TRUE(badInt("abc", lo, hi));
  EXPECT_STREQ(CLI_TX_ERROR, "Error, tx -9..30");
}

// agc.reset.interval: 0..1020, int.thresh: 0..255, multi.acks: 0..1, path.hash.mode: 0..2
TEST(CliStrictInt, OtherNumberSetters) {
  EXPECT_TRUE(okInt("0", 0, 1020, 0));
  EXPECT_TRUE(okInt("1020", 0, 1020, 1020));
  EXPECT_TRUE(badInt("1021", 0, 1020));    // stock clamped it to 1020 and answered OK
  EXPECT_TRUE(badInt("-4", 0, 1020));
  EXPECT_TRUE(badInt("abc", 0, 1020));

  EXPECT_TRUE(okInt("0", 0, 255, 0));
  EXPECT_TRUE(okInt("255", 0, 255, 255));
  EXPECT_TRUE(badInt("256", 0, 255));      // 0 in the uint8_t
  EXPECT_TRUE(badInt("300", 0, 255));      // 44
  EXPECT_TRUE(badInt("-5", 0, 255));       // 251
  EXPECT_TRUE(badInt("abc", 0, 255));

  EXPECT_TRUE(okInt("0", 0, 1, 0));
  EXPECT_TRUE(okInt("1", 0, 1, 1));
  EXPECT_TRUE(badInt("2", 0, 1));
  EXPECT_TRUE(badInt("abc", 0, 1));

  EXPECT_TRUE(okInt("0", 0, 2, 0));
  EXPECT_TRUE(okInt("2", 0, 2, 2));
  EXPECT_TRUE(badInt("3", 0, 2));
  EXPECT_TRUE(badInt("256", 0, 2));        // 0 in the uint8_t
  EXPECT_TRUE(badInt("abc", 0, 2));
}

static bool onOff(const char* text, bool expect) {
  bool on = !expect;   // the other value: shows whether *on was set
  return cliParseOnOff(text, &on) && on == expect;
}

static bool notOnOff(const char* text) {
  bool on = true;
  bool before = on;
  return !cliParseOnOff(text, &on) && on == before;
}

// cad, repeat, powersaving, allow.read.only, radio.rxgain, cli auto (on), cli relay
TEST(CliStrictOnOff, WholeWordsOnly) {
  EXPECT_TRUE(onOff("on", true));
  EXPECT_TRUE(onOff("off", false));
  EXPECT_TRUE(onOff(" on", true));
  EXPECT_TRUE(onOff("off ", false));
  EXPECT_TRUE(onOff("on\r\n", true));
  EXPECT_TRUE(onOff("off\r", false));
  EXPECT_TRUE(notOnOff("ON"));        // stock: set cad ON turned the channel check off
  EXPECT_TRUE(notOnOff("Off"));
  EXPECT_TRUE(notOnOff("onx"));       // stock: on
  EXPECT_TRUE(notOnOff("offxyz"));    // stock: off
  EXPECT_TRUE(notOnOff("only"));      // stock: on (cli auto: now)
  EXPECT_TRUE(notOnOff("xon"));
  EXPECT_TRUE(notOnOff("o"));
  EXPECT_TRUE(notOnOff("of"));
  EXPECT_TRUE(notOnOff(""));
  EXPECT_TRUE(notOnOff("   "));
  EXPECT_TRUE(notOnOff("on off"));
  EXPECT_TRUE(notOnOff("on 1"));
  EXPECT_TRUE(notOnOff("1"));
  EXPECT_TRUE(notOnOff("true"));
  EXPECT_TRUE(notOnOff("xyz"));
}

// whole words other than on and off (cliWordIs)
TEST(CliStrictOnOff, OtherWholeWords) {
  EXPECT_TRUE(cliWordIs("now", "now"));
  EXPECT_TRUE(cliWordIs("delay", "delay"));
  EXPECT_TRUE(cliWordIs(" delay ", "delay"));
  EXPECT_FALSE(cliWordIs("nowx", "now"));
  EXPECT_FALSE(cliWordIs("no", "now"));
  EXPECT_FALSE(cliWordIs("delayed", "delay"));
  EXPECT_FALSE(cliWordIs("delay 3600", "delay"));
  EXPECT_FALSE(cliWordIs("Delay", "delay"));
  EXPECT_FALSE(cliWordIs("", "delay"));
}

static bool okDec(const char* text, double lo, double hi, double expect) {
  double v = 1e9;
  bool ok = cliParseDecimal(text, lo, hi, &v);
  double d = v - expect;
  return ok && d > -1e-9 && d < 1e-9;
}

static bool badDec(const char* text, double lo, double hi) {
  double v = 1e9;
  bool ok = cliParseDecimal(text, lo, hi, &v);
  return !ok && v == 1e9;
}

// set lat: -90..90
TEST(CliStrictDecimal, Latitude) {
  EXPECT_TRUE(okDec("52.01", -90, 90, 52.01));
  EXPECT_TRUE(okDec("-33.9", -90, 90, -33.9));
  EXPECT_TRUE(okDec("0", -90, 90, 0));
  EXPECT_TRUE(okDec("0.0", -90, 90, 0));
  EXPECT_TRUE(okDec("90", -90, 90, 90));
  EXPECT_TRUE(okDec("-90", -90, 90, -90));
  EXPECT_TRUE(okDec("90.0", -90, 90, 90));
  EXPECT_TRUE(okDec("53.551086", -90, 90, 53.551086));
  EXPECT_TRUE(okDec("+7.25", -90, 90, 7.25));
  EXPECT_TRUE(okDec(".5", -90, 90, 0.5));
  EXPECT_TRUE(okDec("5.", -90, 90, 5));
  EXPECT_TRUE(okDec(" 52.5 ", -90, 90, 52.5));
  EXPECT_TRUE(okDec("52.5\r\n", -90, 90, 52.5));
  EXPECT_TRUE(badDec("520.1", -90, 90));      // stock stored it; the advert then overflows its int32 degrees * 1e6
  EXPECT_TRUE(badDec("91", -90, 90));
  EXPECT_TRUE(badDec("-91", -90, 90));
  EXPECT_TRUE(badDec("90.000001", -90, 90));
  EXPECT_TRUE(badDec("-181", -90, 90));
  EXPECT_TRUE(badDec("abc", -90, 90));        // stock: 0.0, answered OK
  EXPECT_TRUE(badDec("52,01", -90, 90));      // stock: 52.0, answered OK
}

// set lon: -180..180
TEST(CliStrictDecimal, Longitude) {
  EXPECT_TRUE(okDec("52.01", -180, 180, 52.01));
  EXPECT_TRUE(okDec("-33.9", -180, 180, -33.9));
  EXPECT_TRUE(okDec("9.993682", -180, 180, 9.993682));
  EXPECT_TRUE(okDec("91", -180, 180, 91));
  EXPECT_TRUE(okDec("180", -180, 180, 180));
  EXPECT_TRUE(okDec("-180", -180, 180, -180));
  EXPECT_TRUE(badDec("-181", -180, 180));
  EXPECT_TRUE(badDec("181", -180, 180));
  EXPECT_TRUE(badDec("180.000001", -180, 180));
  EXPECT_TRUE(badDec("520.1", -180, 180));
  EXPECT_TRUE(badDec("abc", -180, 180));
  EXPECT_TRUE(badDec("52,01", -180, 180));
}

// the limits and texts the setters use (CliStrict.h)
TEST(CliStrictDecimal, LimitsAndTextsOfTheSetters) {
  EXPECT_TRUE(okDec("52.01", CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG, 52.01));
  EXPECT_TRUE(okDec("-33.9", CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG, -33.9));
  EXPECT_TRUE(badDec("520.1", CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG));
  EXPECT_TRUE(badDec("91", CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG));
  EXPECT_TRUE(badDec("abc", CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG));
  EXPECT_TRUE(okDec("91", CLI_LON_MIN_DEG, CLI_LON_MAX_DEG, 91));
  EXPECT_TRUE(badDec("-181", CLI_LON_MIN_DEG, CLI_LON_MAX_DEG));
  EXPECT_TRUE(badDec("52,01", CLI_LON_MIN_DEG, CLI_LON_MAX_DEG));
  EXPECT_STREQ(CLI_LAT_ERROR, "Error, lat -90..90, decimal point");
  EXPECT_STREQ(CLI_LON_ERROR, "Error, lon -180..180, decimal point");
}

TEST(CliStrictDecimal, OnlyPlainDecimalNumbers) {
  EXPECT_TRUE(badDec("", -90, 90));
  EXPECT_TRUE(badDec("   ", -90, 90));
  EXPECT_TRUE(badDec(".", -90, 90));
  EXPECT_TRUE(badDec("-", -90, 90));
  EXPECT_TRUE(badDec("+.", -90, 90));
  EXPECT_TRUE(badDec("1e", -90, 90));
  EXPECT_TRUE(badDec("1e+", -90, 90));
  EXPECT_TRUE(badDec("1e1x", -90, 90));
  EXPECT_TRUE(badDec("1e9999", -90, 90));
  EXPECT_TRUE(badDec("0x10", -90, 90));       // hex: strtod of the C library would read 16
  EXPECT_TRUE(badDec("inf", -90, 90));
  EXPECT_TRUE(badDec("-inf", -90, 90));
  EXPECT_TRUE(badDec("nan", -90, 90));
  EXPECT_TRUE(badDec("52.01x", -90, 90));
  EXPECT_TRUE(badDec("52.01 3", -90, 90));
  EXPECT_TRUE(badDec("52.0.1", -90, 90));
  EXPECT_TRUE(badDec("--5", -90, 90));
  EXPECT_TRUE(badDec("5-", -90, 90));
  EXPECT_TRUE(badDec("1,5", -90, 90));
  EXPECT_TRUE(badDec("1 5", -90, 90));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// the command forms of powersaving: "powersaving on" and "powersaving off" are whole words, other arguments are refused
TEST(CliStrictCmd, PowersavingForms) {
  EXPECT_TRUE(cliCmdIs("powersaving on", "powersaving", "on"));
  EXPECT_TRUE(cliCmdIs("powersaving off\r", "powersaving", "off"));
  EXPECT_FALSE(cliCmdIs("powersaving onx", "powersaving", "on"));
  EXPECT_FALSE(cliCmdIs("powersavingon", "powersaving", "on"));
  EXPECT_FALSE(cliCmdIs("powersaving", "powersaving", "on"));
  EXPECT_TRUE(cliCmdHasArg("powersaving onx", "powersaving"));
  EXPECT_FALSE(cliCmdHasArg("powersaving", "powersaving"));
  EXPECT_FALSE(cliCmdHasArg("powersaving  ", "powersaving"));
}
