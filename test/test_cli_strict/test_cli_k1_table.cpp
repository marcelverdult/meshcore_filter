// K1 of the review: the strict setters take what Stock takes with the same meaning. Table of every case:
// input, what Stock does (modelled here from the Stock code: atoi, atof, prefix compare, constrain), what the setter does now.
// Printed with --verbose and checked line by line. Where Stock does something other than what the operator meant
// (atoi cuts "20.5" to 20, atof reads "53,5" as 53, "ON" was OFF for cad, "0" was ON for repeat), the setter refuses or says what it did.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "helpers/CliStrict.h"

namespace {

struct Row {
  const char* setter;
  const char* input;
  const char* stock;     // result of the Stock code
  const char* now;       // expected result of the new code
};

std::string numberOrError(bool ok, long v) { return ok ? "stored " + std::to_string(v) : "refused"; }
std::string boolOrError(bool ok, bool on) { return ok ? (on ? "ON" : "OFF") : "refused"; }

// what the setter does now (the same calls as CommonRadioPrefs.cpp and CommonCLI.cpp)
// parse first, then read v: the order of function arguments is unspecified (GCC reads v before the parse)
std::string nowTx(const char* a) { long v = 0; bool ok = cliParseInt(a, CLI_TX_MIN_DBM, CLI_TX_MAX_DBM, &v); return numberOrError(ok, v); }
std::string nowAgc(const char* a) { long v = 0; bool ok = cliParseIntClampHigh(a, 0, 255 * 4, &v); return numberOrError(ok, v); }
std::string nowMultiAcks(const char* a) { long v = 0; bool ok = cliParseInt(a, 0, 1, &v); return numberOrError(ok, v); }
std::string nowRepeat(const char* a) { bool on = false; bool ok = cliParseRepeat(a, &on); return boolOrError(ok, on); }
std::string nowCad(const char* a) { bool on = false; bool ok = cliParseOnOff(a, &on); return boolOrError(ok, on); }
std::string nowLat(const char* a) {
  double v = 0; bool ok = cliParseDecimal(a, CLI_LAT_MIN_DEG, CLI_LAT_MAX_DEG, &v);
  char b[40]; snprintf(b, sizeof b, "stored %g", v);
  return ok ? b : "refused";
}
std::string nowPower(const char* a) {   // "powersaving <a>" as CommonCLI.cpp reads it: on / off / status / error
  std::string cmd = std::string("powersaving ") + a;
  if (cliCmdIs(cmd.c_str(), "powersaving", "on")) return "set on";
  if (cliCmdIs(cmd.c_str(), "powersaving", "off")) return "set off";
  if (cliCmdHasArg(cmd.c_str(), "powersaving") && !cliCmdIsStatus(cmd.c_str(), "powersaving")) return "refused";
  return "shows state";
}

const Row kRows[] = {
  // setter,  input,  Stock,  now
  {"tx", "20", "stored 20", "stored 20"},
  {"tx", "20.0", "stored 20", "stored 20"},
  {"tx", "20.5", "stored 20 (half cut off)", "refused"},
  {"tx", "22", "stored 22", "stored 22"},
  {"tx", "30", "stored 30", "stored 30"},
  {"tx", "31", "stored 31, clamped to 30 at next boot", "refused"},
  {"tx", "-9", "stored -9", "stored -9"},
  {"tx", "-10", "stored -10, clamped to -9 at next boot", "refused"},
  {"tx", "abc", "stored 0", "refused"},
  {"tx", "", "stored 0", "refused"},
  {"tx", "5 6", "stored 5", "refused"},
  {"repeat", "on", "ON", "ON"},
  {"repeat", "ON", "ON", "ON"},
  {"repeat", "On", "ON", "ON"},
  {"repeat", "1", "ON", "ON"},
  {"repeat", "true", "ON", "ON"},
  {"repeat", "off", "OFF", "OFF"},
  {"repeat", "OFF", "ON (not what was typed)", "OFF"},
  {"repeat", "0", "ON (not what was typed)", "OFF"},
  {"repeat", "false", "ON (not what was typed)", "OFF"},
  {"repeat", "offxyz", "OFF", "refused"},
  {"repeat", "maybe", "ON", "refused"},
  {"repeat", "", "ON", "refused"},
  {"cad", "on", "ON", "ON"},
  {"cad", "off", "OFF", "OFF"},
  {"cad", "ON", "OFF (not what was typed)", "refused"},
  {"cad", "1", "OFF (not what was typed)", "refused"},
  {"lat", "53.5", "stored 53.5", "stored 53.5"},
  {"lat", "+53.5", "stored 53.5", "stored 53.5"},
  {"lat", ".5", "stored 0.5", "stored 0.5"},
  {"lat", "5.35e1", "stored 53.5", "stored 53.5"},
  {"lat", "53,5", "stored 53 (rest cut off)", "refused"},
  {"lat", "53.5abc", "stored 53.5", "refused"},
  {"lat", "abc", "stored 0", "refused"},
  {"lat", "91", "stored 91", "refused"},
  {"lat", "-90", "stored -90", "stored -90"},
  {"agc.reset.interval", "0", "stored 0", "stored 0"},
  {"agc.reset.interval", "17", "stored 17 (reply shows 16)", "stored 17"},
  {"agc.reset.interval", "1020", "stored 1020", "stored 1020"},
  {"agc.reset.interval", "5000", "stored 1020 (reply shows it)", "stored 1020"},
  {"agc.reset.interval", "-5", "stored 0 (off)", "refused"},
  {"agc.reset.interval", "abc", "stored 0 (off)", "refused"},
  {"agc.reset.interval", "5000000000", "stored 1020", "refused"},
  {"multi.acks", "0", "stored 0", "stored 0"},
  {"multi.acks", "1", "stored 1", "stored 1"},
  {"multi.acks", "2", "stored 2 (runs with 2, clamped to 1 at next boot)", "refused"},
  {"powersaving", "status", "shows state", "shows state"},
  {"powersaving", "on", "set on", "set on"},
  {"powersaving", "off", "set off", "set off"},
  {"powersaving", "onx", "set on", "refused"},
  {"powersaving", "ON", "shows state", "refused"},
  {"powersaving", "foo", "shows state", "refused"},
};

std::string runNow(const Row& r) {
  const std::string s = r.setter;
  if (s == "tx") return nowTx(r.input);
  if (s == "repeat") return nowRepeat(r.input);
  if (s == "cad") return nowCad(r.input);
  if (s == "lat") return nowLat(r.input);
  if (s == "agc.reset.interval") return nowAgc(r.input);
  if (s == "multi.acks") return nowMultiAcks(r.input);
  return nowPower(r.input);
}

}  // namespace

// "powersaving" with no argument shows the state, as in Stock
TEST(CliK1Table, PowersavingWithoutArgumentShowsTheState) {
  EXPECT_FALSE(cliCmdHasArg("powersaving", "powersaving"));
  EXPECT_TRUE(cliCmdIsStatus("powersaving status", "powersaving"));
  EXPECT_TRUE(cliCmdIsStatus("powersaving status\r", "powersaving"));
  EXPECT_FALSE(cliCmdIsStatus("powersaving statusx", "powersaving"));
}

TEST(CliK1Table, EveryCaseDoesWhatTheTableSays) {
  printf("\n%-20s %-12s %-46s %s\n", "setter", "input", "Stock", "now");
  for (const Row& r : kRows) {
    const std::string got = runNow(r);
    printf("%-20s %-12s %-46s %s\n", r.setter, r.input[0] ? r.input : "(empty)", r.stock, got.c_str());
    EXPECT_EQ(std::string(r.now), got) << r.setter << " " << r.input;
  }
}
