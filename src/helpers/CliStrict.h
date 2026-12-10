#pragma once

// Strict reading of what an operator types behind "set ...".
//
// Stock reads these with atoi/atof and a prefix compare: "set flood.max abc" stores 0 and answers OK, "set flood.max 320"
// stores 64 (320 mod 256), "set cad ON" or "set cad xyz" turns the channel check off, "set repeat offxyz" turns repeating off.
// The functions here accept a text only when all of it is understood, and the caller answers an error otherwise and
// stores nothing.
//
// Accepted: leading blanks, then the value, then blanks, CR or LF only. Nothing else may follow ("5 6", "5x", "0x10", "1e1"
// are refused). The header has no platform dependency, so the host tests build it (test/test_cli_strict).

#include <stddef.h>
#include <stdlib.h>

#if defined(__GNUC__)
#define CLI_STRICT_NOINLINE __attribute__((noinline))
#else
#define CLI_STRICT_NOINLINE
#endif

inline bool cliIsBlank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline const char* cliSkipBlanks(const char* s) {
  while (cliIsBlank(*s)) s++;
  return s;
}

/**
 * \brief  The syntax of a whole number: optional sign, digits, optionally a point with zeros only ("20.0", "20.", "5.00").
 *         Stock reads these with atoi, which gives the same number, so they are accepted. "20.5" is not: atoi gave 20 without a word.
 * \returns false for no digit, anything else behind the number, a value of 1,000,000,010 or more (cannot overflow the long).
 */
inline bool cliParseIntRaw(const char* s, long* out) {
  s = cliSkipBlanks(s);
  bool neg = false;
  if (*s == '-' || *s == '+') { neg = (*s == '-'); s++; }
  if (*s < '0' || *s > '9') return false;
  long v = 0;
  while (*s >= '0' && *s <= '9') {
    if (v > 100000000L) return false;   // the next step would pass 1,000,000,009: far outside every limit, and no overflow
    v = v * 10 + (*s - '0');
    s++;
  }
  if (*s == '.') {
    s++;
    while (*s == '0') s++;
  }
  if (*cliSkipBlanks(s)) return false;
  *out = neg ? -v : v;
  return true;
}

/**
 * \brief  A whole number (see cliParseIntRaw), in lo..hi.
 * \returns false for what cliParseIntRaw refuses and for a value outside lo..hi ("-1" against 0..64). The old atoi took the
 *          digits as far as they went and wrapped around in a uint8_t ("320" became 64). \param out set only when true is returned
 */
inline bool cliParseInt(const char* s, long lo, long hi, long* out) {
  long v;
  if (!cliParseIntRaw(s, &v) || v < lo || v > hi) return false;
  *out = v;
  return true;
}

/** Like cliParseInt, but a value above hi becomes hi (what Stock does with constrain(): agc.reset.interval 5000 is 1020). Below lo is refused. */
inline bool cliParseIntClampHigh(const char* s, long lo, long hi, long* out) {
  long v;
  if (!cliParseIntRaw(s, &v) || v < lo) return false;
  *out = v > hi ? hi : v;
  return true;
}

/**
 * \brief  A decimal number "[+|-]digits[.digits]" with the point as the separator, in lo..hi (latitude, longitude).
 * \returns false for no digit, a comma ("52,01": atof read 52 and dropped the rest), hex, inf or nan, a broken exponent,
 *          anything behind the number, a value outside lo..hi. The text is checked first and strtod only reads a text that has this form.
 */
CLI_STRICT_NOINLINE inline bool cliParseDecimal(const char* s, double lo, double hi, double* out) {
  s = cliSkipBlanks(s);
  const char* p = s;
  if (*p == '-' || *p == '+') p++;
  int digits = 0;
  while (*p >= '0' && *p <= '9') { p++; digits++; }
  if (*p == '.') {
    p++;
    while (*p >= '0' && *p <= '9') { p++; digits++; }
  }
  if (digits == 0) return false;
  if (*p == 'e' || *p == 'E') {   // atof reads 5.35e1 as 53.5: same number
    p++;
    if (*p == '-' || *p == '+') p++;
    int exp_digits = 0;
    while (*p >= '0' && *p <= '9') { p++; exp_digits++; }
    if (exp_digits == 0 || exp_digits > 3) return false;
  }
  if (*cliSkipBlanks(p)) return false;
  double v = strtod(s, nullptr);
  if (!(v >= lo && v <= hi)) return false;
  *out = v;
  return true;
}

/** The text is the whole word (lower case), then blanks, CR or LF only: "on" is not "onx", "only" or "ON". */
inline bool cliWordIs(const char* s, const char* word) {
  s = cliSkipBlanks(s);
  while (*word) {
    if (*s != *word) return false;
    s++;
    word++;
  }
  return *cliSkipBlanks(s) == 0;
}

/** "on" or "off" as a whole word. Sets *on and returns true, or returns false (the caller answers CLI_ERR_ON_OFF). */
inline bool cliParseOnOff(const char* s, bool* on) {
  if (cliWordIs(s, "on")) { *on = true; return true; }
  if (cliWordIs(s, "off")) { *on = false; return true; }
  return false;
}

/** The word without regard to the case of the letters (the word itself is given in lower case). */
inline bool cliWordIsNoCase(const char* s, const char* word) {
  s = cliSkipBlanks(s);
  while (*word) {
    char c = *s;
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != *word) return false;
    s++;
    word++;
  }
  return *cliSkipBlanks(s) == 0;
}

/**
 * \brief  "set repeat": on, off, 1, 0, true, false in any case. Stock took everything that does not start with "off" for ON,
 *         so "ON", "On", "1" and "true" were ON there and are accepted with that meaning. "OFF", "0" and "false" were ON in Stock
 *         too, against what was typed; they are accepted as OFF here (the reply says which one). Everything else is refused.
 *         The other on/off setters stay with cliParseOnOff (Stock took only a lower case "on" for on there, everything else for off).
 */
inline bool cliParseRepeat(const char* s, bool* on) {
  if (cliWordIsNoCase(s, "on") || cliWordIsNoCase(s, "1") || cliWordIsNoCase(s, "true")) { *on = true; return true; }
  if (cliWordIsNoCase(s, "off") || cliWordIsNoCase(s, "0") || cliWordIsNoCase(s, "false")) { *on = false; return true; }
  return false;
}

#define CLI_ERR_ON_OFF "Error, on or off"
#define CLI_ERR_HOPS   "Error, must be 0-64"   // flood.max, flood.max.unscoped, flood.max.advert

// Limits and texts of the setters that have a range. The same numbers as the legacy loader (CommonCLI::loadPrefsInt) clamps to.
#define CLI_TX_MIN_DBM    -9      // set tx
#define CLI_TX_MAX_DBM    30
#define CLI_TX_ERROR      "Error, tx -9..30"
#define CLI_LAT_MIN_DEG   -90     // set lat, set lon (point as the separator)
#define CLI_LAT_MAX_DEG   90
#define CLI_LON_MIN_DEG   -180
#define CLI_LON_MAX_DEG   180
#define CLI_LAT_ERROR     "Error, lat -90..90, decimal point"
#define CLI_LON_ERROR     "Error, lon -180..180, decimal point"

/** A command with an argument ("powersaving on"): the name, a blank, then the whole word. "powersavingon" and "powersaving onx" do not match. */
inline bool cliCmdIs(const char* command, const char* name, const char* word) {
  size_t n = 0;
  while (name[n]) {
    if (command[n] != name[n]) return false;
    n++;
  }
  return cliIsBlank(command[n]) && cliWordIs(command + n, word);
}

/** "powersaving status": the query word Stock answered like every other text behind the name. */
inline bool cliCmdIsStatus(const char* command, const char* name) { return cliCmdIs(command, name, "status"); }

/** The name, a blank, then something that is not blank: the command was given an argument ("powersaving", "powersaving " have none). */
inline bool cliCmdHasArg(const char* command, const char* name) {
  size_t n = 0;
  while (name[n]) {
    if (command[n] != name[n]) return false;
    n++;
  }
  return cliIsBlank(command[n]) && *cliSkipBlanks(command + n) != 0;
}
