#pragma once

// Hop filter of the repeater.
//
// A repeater keeps up to 8 neighbour repeaters whose floods it does not take in. A flood packet is dropped when the
// last entry of its path (the repeater the packet was heard from) matches an entry of the list. The list holds the
// first 3 bytes of a repeater's public key; a packet carries 1, 2 or 3 bytes per path entry (the sender of the packet
// chooses), so only the first 1, 2 or 3 bytes of the list entry are compared. A packet that carries no path entry
// (0 hops) and every direct routed packet is never filtered.
//
// The check runs in Mesh::filterRecvFloodPacket, before the packet is marked as seen: a dropped packet is neither
// processed nor remembered, and the same packet arriving over another path is still accepted.
//
// This header has no platform dependency, the host tests build it. The file is read and written by HopFilterNode.cpp
// from the buffers load() and save() take and give.

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <Packet.h>

#define HPF_MAX_ENTRIES     8
#define HPF_PREFIX_SIZE     3
#define HPF_FILE_MAGIC      "HPF1"
#define HPF_FILE_VERSION    1
#define HPF_FILE_HEAD       8      // magic 4, version 1, count 1, switch 1, reserve 1
#define HPF_ENTRY_SIZE      8      // 3 bytes prefix, 5 bytes reserve (0)
#define HPF_FILE_MAX        (HPF_FILE_HEAD + HPF_MAX_ENTRIES * HPF_ENTRY_SIZE + 4)   // 76 bytes with the CRC-32
#define HPF_REPLY_MAX       150    // a CLI reply holds 157 characters over LoRa behind the "xx|" prefix: stay below
#define HPF_HEX_MIN         6      // 3 bytes
#define HPF_HEX_MAX         64     // a whole public key

struct HpFilterEntry {
  uint8_t prefix[HPF_PREFIX_SIZE];
  uint8_t reserve[5];   // 0
};
static_assert(sizeof(HpFilterEntry) == HPF_ENTRY_SIZE, "the file format holds 8 bytes per entry");

// why a file was not taken (the filter is off then, the file stays as it is)
enum {
  HPF_OK = 0,
  HPF_FAULT_SHORT,    // shorter than head and CRC, or not the length its count gives
  HPF_FAULT_MAGIC,
  HPF_FAULT_VERSION,  // written by another version of the format: not guessed at
  HPF_FAULT_COUNT,    // more than 8 entries
  HPF_FAULT_CRC,
  HPF_FAULT_ENTRY,    // reserve not 0, a duplicate, or a switch byte that is not 0 or 1
};

/** The repeater's neighbour list for the collision warning: key of entry i into *key (32 bytes), false at the end. */
typedef bool (*HpNeighbourFn)(void* ctx, uint16_t i, const uint8_t** key);

inline uint32_t hpfCrc32(const uint8_t* p, size_t n) {   // CRC-32 (IEEE 802.3), as zlib
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

class HopFilter {
public:
  /** Start with the factory state: filter on, list empty. */
  void begin() { factory(); }

  void factory() {
    memset(_e, 0, sizeof(_e));
    resetCounters();
    _count = 0;
    _on = true;
    _fault = HPF_OK;
  }

  /**
   * \brief  Take the content of the filter file.
   * \returns  HPF_OK, or the fault. After a fault the filter is off and the list empty; the file is not touched here
   */
  uint8_t load(const uint8_t* buf, size_t len) {
    uint8_t fault = parse(buf, len);
    if (fault != HPF_OK) {
      memset(_e, 0, sizeof(_e));
      resetCounters();
      _count = 0;
      _on = false;
      _fault = fault;
    }
    return fault;
  }

  /** The file for the current list, at most HPF_FILE_MAX bytes. */
  size_t save(uint8_t* buf) const {
    memcpy(buf, HPF_FILE_MAGIC, 4);
    buf[4] = HPF_FILE_VERSION;
    buf[5] = _count;
    buf[6] = _on ? 1 : 0;
    buf[7] = 0;
    size_t n = HPF_FILE_HEAD;
    for (uint8_t i = 0; i < _count; i++, n += HPF_ENTRY_SIZE) memcpy(buf + n, &_e[i], HPF_ENTRY_SIZE);
    uint32_t crc = hpfCrc32(buf, n);
    for (int k = 0; k < 4; k++) buf[n++] = (uint8_t)(crc >> (8 * k));
    return n;
  }

  bool active() const { return _fault == HPF_OK && _on && _count > 0; }
  uint8_t fault() const { return _fault; }
  uint8_t count() const { return _count; }
  bool on() const { return _on; }
  const HpFilterEntry& entry(uint8_t i) const { return _e[i]; }
  /** packets dropped for entry i whose path entries were size (1..3) bytes wide */
  uint32_t dropped(uint8_t i, uint8_t size) const { return _dropped[i][size - 1]; }

  void resetCounters() { memset(_dropped, 0, sizeof(_dropped)); }

  /** The shared switch of "set filter on|off" (the channel filter has its own copy). Returns true if the value changed. */
  bool setSwitch(bool on) {
    if (_fault != HPF_OK) {
      if (!on) return false;   // stays off, nothing to save
      factory();               // an explicit "on": the damaged file is replaced by the empty list when the caller saves
      return true;
    }
    bool changed = _on != on;
    _on = on;
    return changed;
  }

  /**
   * \brief  Should this repeater not take the packet in?
   *
   * Flood packets only. The last path entry (path_hash_size bytes) is compared with the first bytes of every list
   * entry; the first entry that matches counts the packet.
   */
  bool dropsPacket(const mesh::Packet* packet) {
    if (!active() || !packet->isRouteFlood()) return false;
    uint8_t count = packet->getPathHashCount();
    uint8_t size = packet->getPathHashSize();
    if (count < 1 || size > HPF_PREFIX_SIZE || (size_t)count * size > MAX_PATH_SIZE) return false;   // 4 is not a size a packet can carry
    const uint8_t* last = &packet->path[(size_t)(count - 1) * size];
    for (uint8_t i = 0; i < _count; i++) {
      if (memcmp(_e[i].prefix, last, size) != 0) continue;
      _dropped[i][size - 1]++;
      return true;
    }
    return false;
  }

  /**
   * \brief  A hop filter command: "filter hop add|del|list".
   * \param  cmd  the command as the CLI hands it on (no prefix, no leading spaces)
   * \param  reply  at least HPF_REPLY_MAX + 1 bytes
   * \param  changed  set when the list changed: the caller saves the file
   * \param  self_key  the repeater's own public key (32 bytes): an entry for it is refused
   * \param  next, ctx  the neighbour list for the collision warning, may be NULL
   * \returns  false if the command is not "filter hop ...", the reply is untouched then
   */
  bool command(const char* cmd, char* reply, bool* changed, const uint8_t* self_key, HpNeighbourFn next, void* ctx) {
    *changed = false;
    const char* p;
    if (!isWord(cmd, "filter", &p)) return false;
    char sub[8];
    p = token(p, sub, sizeof(sub), NULL);
    if (strcmp(sub, "hop") != 0) return false;
    char verb[8];
    p = token(p, verb, sizeof(verb), NULL);
    if (strcmp(verb, "add") == 0) hopAdd(p, reply, changed, self_key, next, ctx);
    else if (strcmp(verb, "del") == 0) hopDel(p, reply, changed);
    else if (strcmp(verb, "list") == 0) hopList(p, reply);
    else snprintf(reply, HPF_REPLY_MAX + 1, "Err - filter hop add <hex> | del <hex> | list [page]");
    return true;
  }

  /** The part of "get filter" for the hop filter, at most 40 characters. */
  void summary(char* out, size_t out_size) const {
    if (_fault != HPF_OK) snprintf(out, out_size, "hop filter off, file damaged (%s)", faultText(_fault));
    else snprintf(out, out_size, "hop filter %s, %u of %u entries", _on ? "on" : "off", (unsigned)_count,
                  (unsigned)HPF_MAX_ENTRIES);
  }

  /**
   * \brief  Add an entry by the first 3 bytes of a public key.
   * \returns  NULL if added; otherwise the reason as a text for the reply
   */
  const char* addEntry(const uint8_t* prefix, const uint8_t* self_key) {
    if (self_key && memcmp(self_key, prefix, HPF_PREFIX_SIZE) == 0) return "Err - that is this repeater's own key";
    for (uint8_t i = 0; i < _count; i++)
      if (memcmp(_e[i].prefix, prefix, HPF_PREFIX_SIZE) == 0) return "Err - already in the list";
    if (_count >= HPF_MAX_ENTRIES) return "Err - list full (8 entries)";
    memset(&_e[_count], 0, sizeof(_e[_count]));
    memcpy(_e[_count].prefix, prefix, HPF_PREFIX_SIZE);
    memset(_dropped[_count], 0, sizeof(_dropped[_count]));
    _count++;
    return NULL;
  }

private:
  HpFilterEntry _e[HPF_MAX_ENTRIES];
  uint32_t _dropped[HPF_MAX_ENTRIES][3];
  uint8_t _count = 0;
  bool _on = true;
  uint8_t _fault = HPF_OK;

  uint8_t parse(const uint8_t* buf, size_t len) {
    if (len < HPF_FILE_HEAD + 4) return HPF_FAULT_SHORT;
    if (memcmp(buf, HPF_FILE_MAGIC, 4) != 0) return HPF_FAULT_MAGIC;
    if (buf[4] != HPF_FILE_VERSION) return HPF_FAULT_VERSION;
    uint8_t count = buf[5];
    if (count > HPF_MAX_ENTRIES) return HPF_FAULT_COUNT;
    size_t body = HPF_FILE_HEAD + (size_t)count * HPF_ENTRY_SIZE;
    if (len != body + 4) return HPF_FAULT_SHORT;
    uint32_t crc = (uint32_t)buf[body] | (uint32_t)buf[body + 1] << 8 | (uint32_t)buf[body + 2] << 16 | (uint32_t)buf[body + 3] << 24;
    if (crc != hpfCrc32(buf, body)) return HPF_FAULT_CRC;
    if (buf[6] > 1 || buf[7] != 0) return HPF_FAULT_ENTRY;
    HpFilterEntry list[HPF_MAX_ENTRIES];
    for (uint8_t i = 0; i < count; i++) {
      memcpy(&list[i], buf + HPF_FILE_HEAD + (size_t)i * HPF_ENTRY_SIZE, HPF_ENTRY_SIZE);
      for (int k = 0; k < 5; k++)
        if (list[i].reserve[k] != 0) return HPF_FAULT_ENTRY;
      for (uint8_t j = 0; j < i; j++)
        if (memcmp(list[j].prefix, list[i].prefix, HPF_PREFIX_SIZE) == 0) return HPF_FAULT_ENTRY;
    }
    memset(_e, 0, sizeof(_e));
    memcpy(_e, list, (size_t)count * HPF_ENTRY_SIZE);
    resetCounters();
    _count = count;
    _on = buf[6] == 1;
    _fault = HPF_OK;
    return HPF_OK;
  }

  // "word" or "word rest": p points behind the word and the blanks after it
  static bool isWord(const char* cmd, const char* word, const char** p) {
    size_t n = strlen(word);
    if (strncmp(cmd, word, n) != 0 || (cmd[n] != 0 && cmd[n] != ' ')) return false;
    *p = cmd + n;
    while (**p == ' ') (*p)++;
    return true;
  }

  // the next blank separated word of p into out (cut to fit), its full length in *len; returns the rest behind it
  static const char* token(const char* p, char* out, size_t out_size, size_t* len) {
    size_t n = 0;
    while (*p && *p != ' ') {
      if (n + 1 < out_size) out[n] = *p;
      n++;
      p++;
    }
    out[n < out_size ? n : out_size - 1] = 0;
    if (len) *len = n;
    while (*p == ' ') p++;
    return p;
  }

  static const char* faultText(uint8_t f) {
    switch (f) {
      case HPF_FAULT_SHORT: return "length";
      case HPF_FAULT_MAGIC: return "magic";
      case HPF_FAULT_VERSION: return "version";
      case HPF_FAULT_COUNT: return "count";
      case HPF_FAULT_CRC: return "crc";
      default: return "entry";
    }
  }

  bool faulted(char* reply) const {
    if (_fault == HPF_OK) return false;
    snprintf(reply, HPF_REPLY_MAX + 1, "Err - hop filter file damaged (%s), filter off. set filter on restores the empty list",
             faultText(_fault));
    return true;
  }

  static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  // the hex word of a command: even number of hex digits, min_hex..HPF_HEX_MAX; at most the first 3 bytes go to out.
  // Returns the number of bytes the word has (up to 32), or 0 with the reason in err.
  static size_t parseHex(const char* p, size_t min_hex, uint8_t* out, const char** rest, const char** err) {
    char word[HPF_HEX_MAX + 2];
    size_t n;
    *rest = token(p, word, sizeof(word), &n);
    if (n == 0 || n > HPF_HEX_MAX || (n & 1) || n < min_hex) {
      *err = min_hex >= HPF_HEX_MIN ? "Err - hex of 6 to 64 characters (a public key or its first 3 bytes or more)"
                                    : "Err - hex of 2 to 64 characters";
      return 0;
    }
    for (size_t i = 0; i < n; i++)
      if (hexVal(word[i]) < 0) { *err = "Err - not hex"; return 0; }
    for (size_t i = 0; i < n / 2 && i < HPF_PREFIX_SIZE; i++) out[i] = (uint8_t)(hexVal(word[2 * i]) << 4 | hexVal(word[2 * i + 1]));
    if (**rest) { *err = "Err - one hex value only"; return 0; }
    return n / 2;
  }

  void hopAdd(const char* p, char* reply, bool* changed, const uint8_t* self_key, HpNeighbourFn next, void* ctx) {
    if (faulted(reply)) return;
    uint8_t prefix[HPF_PREFIX_SIZE] = {};
    const char *rest, *err = NULL;
    if (parseHex(p, HPF_HEX_MIN, prefix, &rest, &err) == 0) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    err = addEntry(prefix, self_key);
    if (err) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    *changed = true;
    int n = snprintf(reply, HPF_REPLY_MAX + 1, "OK %02x%02x%02x blocked", prefix[0], prefix[1], prefix[2]);
    // collision warning: another known neighbour whose key begins with the same first byte (1 byte paths cannot tell them apart)
    if (next) {
      const uint8_t* key;
      unsigned others = 0;
      const uint8_t* first = NULL;
      for (uint16_t i = 0; next(ctx, i, &key); i++) {
        if (key[0] != prefix[0] || memcmp(key, prefix, HPF_PREFIX_SIZE) == 0) continue;
        if (!first) first = key;
        others++;
      }
      if (others > 0 && n > 0 && (size_t)n < HPF_REPLY_MAX)
        snprintf(reply + n, HPF_REPLY_MAX + 1 - n, ", Warn - %u other neighbour(s) share the first byte %02x, e.g. %02x%02x%02x",
                 others, prefix[0], first[0], first[1], first[2]);
    }
  }

  void hopDel(const char* p, char* reply, bool* changed) {
    if (faulted(reply)) return;
    uint8_t prefix[HPF_PREFIX_SIZE] = {};
    const char *rest, *err = NULL;
    size_t bytes = parseHex(p, 2, prefix, &rest, &err);
    if (bytes == 0) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    size_t cmp = bytes < HPF_PREFIX_SIZE ? bytes : HPF_PREFIX_SIZE;
    int found = -1;
    unsigned matches = 0;
    for (uint8_t i = 0; i < _count; i++) {
      if (memcmp(_e[i].prefix, prefix, cmp) != 0) continue;
      if (found < 0) found = i;
      matches++;
    }
    if (matches == 0) { snprintf(reply, HPF_REPLY_MAX + 1, "Err - not in the list"); return; }
    if (matches > 1) { snprintf(reply, HPF_REPLY_MAX + 1, "Err - %u entries begin with this, give more bytes", matches); return; }
    uint8_t gone[HPF_PREFIX_SIZE];
    memcpy(gone, _e[found].prefix, HPF_PREFIX_SIZE);
    for (uint8_t j = found; j + 1 < _count; j++) {
      _e[j] = _e[j + 1];
      memcpy(_dropped[j], _dropped[j + 1], sizeof(_dropped[j]));
    }
    _count--;
    memset(&_e[_count], 0, sizeof(_e[_count]));
    memset(_dropped[_count], 0, sizeof(_dropped[_count]));
    *changed = true;
    snprintf(reply, HPF_REPLY_MAX + 1, "OK deleted %02x%02x%02x", gone[0], gone[1], gone[2]);
  }

  // one line: number, prefix, drops by path hash size 1/2/3 bytes; 50 characters at most
  size_t line(uint8_t i, char* out) const {
    return (size_t)snprintf(out, 64, "%u %02x%02x%02x %lu/%lu/%lu", (unsigned)i + 1, _e[i].prefix[0], _e[i].prefix[1],
                            _e[i].prefix[2], (unsigned long)_dropped[i][0], (unsigned long)_dropped[i][1],
                            (unsigned long)_dropped[i][2]);
  }

  uint8_t pages(uint8_t* first) const {
    uint8_t pages = 0;
    size_t used = 0;
    char tmp[64];
    for (uint8_t i = 0; i < _count; i++) {
      size_t n = line(i, tmp) + 1;
      if (i == 0 || used + n > (size_t)HPF_REPLY_MAX - 4) {
        first[pages++] = i;
        used = 0;
      }
      used += n;
    }
    first[pages] = _count;
    return pages;
  }

  void hopList(const char* p, char* reply) const {
    if (_fault != HPF_OK) {
      snprintf(reply, HPF_REPLY_MAX + 1, "hop filter off, file damaged (%s)", faultText(_fault));
      return;
    }
    if (_count == 0) { snprintf(reply, HPF_REPLY_MAX + 1, "hop list empty"); return; }
    uint8_t first[HPF_MAX_ENTRIES + 1];
    uint8_t total = pages(first);
    char arg[8];
    size_t arg_len = 0;
    token(p, arg, sizeof(arg), &arg_len);
    long page = 1;
    if (arg_len > 0) {   // digits only, at most 7 of them, else refused below
      page = arg_len < sizeof(arg) ? 0 : -1;
      for (size_t i = 0; page >= 0 && arg[i]; i++) {
        if (arg[i] < '0' || arg[i] > '9') page = -1;
        else page = page * 10 + (arg[i] - '0');
      }
    }
    if (page < 1 || page > total) {
      snprintf(reply, HPF_REPLY_MAX + 1, "Err - page 1 to %u", (unsigned)total);
      return;
    }
    size_t n = (size_t)snprintf(reply, HPF_REPLY_MAX + 1, "%ld/%u", page, (unsigned)total);
    char tmp[64];
    for (uint8_t i = first[page - 1]; i < first[page]; i++) {
      line(i, tmp);
      n += (size_t)snprintf(reply + n, HPF_REPLY_MAX + 1 - n, "\n%s", tmp);
    }
  }
};
