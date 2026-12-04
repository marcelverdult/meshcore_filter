#pragma once

// Hop filter of the repeater.
//
// A repeater keeps up to 8 rules about other repeaters (the first 3 bytes of their public key) whose floods it does not
// take in: a flood packet that a rule hits is dropped before Mesh looks at it (filterRecvFloodPacket), so it is neither
// processed, nor forwarded, nor marked as seen, and the same packet arriving over another path is still accepted.
// A rule is a gapless run of 1 or 2 prefixes (A, or A then B, A nearer to the sender) and an anchor that says where in
// the path the run stands:
//   end    the run is the end of the path. One prefix: the LAST path entry is A (the default, and the only rule the first
//          version of this filter knew). That entry is the repeater this node heard the packet from: it writes its own
//          hash behind the path when it forwards (Mesh::routeRecvPacket), so the sender cannot choose it. Two prefixes:
//          the one before the last is A, the last is B.
//   start  the run is the start of the path: path[0] is A (and path[1] is B). A sender can send a packet with a preset
//          path, so it can choose these entries (forgeable).
//   path   anywhere: A and B stand directly behind each other, at any place of the path. Two prefixes only. Forgeable
//          like start, except that a run at the very end ends in the unforgeable last entry.
// A path shorter than the run is never hit. A packet that carries no path entry (0 hops) and every direct routed packet
// is never filtered.
//
// The path holds 1, 2 or 3 bytes per entry, the sender decides: only getPathHashSize() bytes of an entry are compared.
// Only blocking or not, no hop limit.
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
#define HPF_ENTRY_SIZE      8      // prefix 3, mode 1, second prefix 3 (two prefixes only), reserve 1 (0)
// The mode byte of an entry: anchor in bits 0 to 1, bit 2 = two prefixes. 0 is "end, one prefix": a file of the first
// version (5 reserve bytes, all 0) loads unchanged. Valid: 0, 1, 4, 5, 6; "path" with one prefix (2) and every other
// value is a damaged file.
#define HPF_ANCHOR_END      0      // the run ends the path
#define HPF_ANCHOR_START    1      // the run starts the path
#define HPF_ANCHOR_PATH     2      // the run stands anywhere (two prefixes only)
#define HPF_ANCHOR_MASK     3
#define HPF_TWO             4      // two prefixes: prefix, then prefix2
#define HPF_FILE_MAX        (HPF_FILE_HEAD + HPF_MAX_ENTRIES * HPF_ENTRY_SIZE + 4)   // 76 bytes with the CRC-32
#define HPF_REPLY_MAX       150    // a CLI reply holds 157 characters over LoRa behind the "xx|" prefix: stay below
#define HPF_HEX_MIN         6      // 3 bytes (add)
#define HPF_HEX_MIN_DEL     2
#define HPF_HEX_MAX         64     // a whole public key
#define HPF_PUBKEY_BYTES    32

struct HpFilterEntry {
  uint8_t prefix[HPF_PREFIX_SIZE];
  uint8_t mode;                           // HPF_ANCHOR_* | HPF_TWO
  uint8_t prefix2[HPF_PREFIX_SIZE];       // two prefixes: the repeater behind prefix; one prefix: 0
  uint8_t reserve;                        // 0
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
  HPF_FAULT_ENTRY,    // reserve not 0, an unknown mode, a duplicate, or a switch byte that is not 0 or 1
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
   * Flood packets only, with at least one path entry. The first rule (in list order) that hits counts the packet,
   * under the path hash size of the packet.
   */
  bool dropsPacket(const mesh::Packet* packet) {
    if (!active() || !packet->isRouteFlood()) return false;
    uint8_t count = packet->getPathHashCount();
    uint8_t size = packet->getPathHashSize();
    if (count < 1 || size > HPF_PREFIX_SIZE || (size_t)count * size > MAX_PATH_SIZE) return false;   // 4 is not a size a packet can carry
    for (uint8_t i = 0; i < _count; i++) {
      if (!hits(_e[i], packet->path, count, size)) continue;
      _dropped[i][size - 1]++;
      return true;
    }
    return false;
  }

  /**
   * \brief  A hop filter command: "filter hop add|del [start|end|path] <hexA>[,<hexB>]", "filter hop list [page]".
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
    else snprintf(reply, HPF_REPLY_MAX + 1, "Err - filter hop add|del [start|end|path] <hexA>[,<hexB>] | list [page]");
    return true;
  }

  /** The part of "get filter" for the hop filter, at most 40 characters. */
  void summary(char* out, size_t out_size) const {
    if (_fault != HPF_OK) snprintf(out, out_size, "hop filter off, file damaged (%s)", faultText(_fault));
    else snprintf(out, out_size, "hop filter %s, %u of %u entries", _on ? "on" : "off", (unsigned)_count,
                  (unsigned)HPF_MAX_ENTRIES);
  }

  /**
   * \brief  Add a rule.
   * \returns  NULL if added; otherwise the reason as a text for the reply
   */
  const char* addEntry(const HpFilterEntry& ne, const uint8_t* self_key) {
    bool two = (ne.mode & HPF_TWO) != 0;
    if (self_key && (memcmp(self_key, ne.prefix, HPF_PREFIX_SIZE) == 0 || (two && memcmp(self_key, ne.prefix2, HPF_PREFIX_SIZE) == 0)))
      return "Err - that is this repeater's own key";
    if (two && memcmp(ne.prefix, ne.prefix2, HPF_PREFIX_SIZE) == 0) return "Err - both hops are the same repeater";
    for (uint8_t i = 0; i < _count; i++)
      if (memcmp(&_e[i], &ne, sizeof(ne)) == 0) return "Err - already in the list";
    if (_count >= HPF_MAX_ENTRIES) return "Err - list full (8 entries)";
    _e[_count] = ne;
    memset(_dropped[_count], 0, sizeof(_dropped[_count]));
    _count++;
    return NULL;
  }

  /** Add the rule "end, one prefix": the last path entry is the prefix (3 bytes). */
  const char* addEntry(const uint8_t* prefix, const uint8_t* self_key) {
    HpFilterEntry ne;
    memset(&ne, 0, sizeof(ne));
    memcpy(ne.prefix, prefix, HPF_PREFIX_SIZE);
    return addEntry(ne, self_key);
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
    for (uint8_t i = 0; i < count; i++) {   // checked in the buffer
      const uint8_t* e = buf + HPF_FILE_HEAD + (size_t)i * HPF_ENTRY_SIZE;
      if (!validMode(e[3]) || e[7] != 0) return HPF_FAULT_ENTRY;   // unknown mode or a path rule of one prefix, reserve
      if (e[3] & HPF_TWO) {
        if (memcmp(e, e + 4, HPF_PREFIX_SIZE) == 0) return HPF_FAULT_ENTRY;   // a run of one repeater twice
      } else {
        for (size_t k = 4; k < 7; k++)
          if (e[k] != 0) return HPF_FAULT_ENTRY;   // a second prefix without a second prefix in the mode
      }
      for (uint8_t j = 0; j < i; j++)
        if (memcmp(buf + HPF_FILE_HEAD + (size_t)j * HPF_ENTRY_SIZE, e, HPF_ENTRY_SIZE) == 0) return HPF_FAULT_ENTRY;   // the same rule twice
    }
    memset(_e, 0, sizeof(_e));
    memcpy(_e, buf + HPF_FILE_HEAD, (size_t)count * HPF_ENTRY_SIZE);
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

  static bool validMode(uint8_t m) {
    return m == HPF_ANCHOR_END || m == HPF_ANCHOR_START || m == (HPF_TWO | HPF_ANCHOR_END) || m == (HPF_TWO | HPF_ANCHOR_START) ||
           m == (HPF_TWO | HPF_ANCHOR_PATH);
  }

  // What "add" and "del" take: an optional anchor word and a hex value of the public key or its first bytes (only the first
  // 3 bytes count), or two of them joined by a comma
  struct Spec {
    uint8_t mode;
    uint8_t a[HPF_PUBKEY_BYTES];
    size_t na;
    uint8_t b[HPF_PUBKEY_BYTES];   // two prefixes only
    size_t nb;
  };

  // One hex word: bytes into out (up to 32), their number in *nbytes; null if fine, else the reason
  static const char* hexWord(const char* word, size_t n, size_t min_chars, uint8_t* out, size_t* nbytes) {
    if (n == 0) return "Err - hex of a public key or its first bytes needed";
    if (n > HPF_HEX_MAX) return "Err - at most 64 hex characters";
    if (n % 2 != 0) return "Err - an even number of hex characters";
    for (size_t i = 0; i < n; i++)
      if (hexVal(word[i]) < 0) return "Err - hex characters only";
    if (n < min_chars) return min_chars >= HPF_HEX_MIN ? "Err - at least 6 hex characters (3 bytes)" : "Err - at least 2 hex characters";
    for (size_t i = 0; i < n / 2; i++) out[i] = (uint8_t)(hexVal(word[2 * i]) << 4 | hexVal(word[2 * i + 1]));
    *nbytes = n / 2;
    return NULL;
  }

  // The arguments of add and del into s; null if fine, else the reason
  static const char* parseSpec(const char* p, size_t min_chars, Spec* s) {
    char w[2 * HPF_HEX_MAX + 4];   // the anchor word, or one hex value, or two joined by a comma
    size_t n = 0;
    memset(s, 0, sizeof(*s));
    uint8_t anchor = HPF_ANCHOR_END;
    bool named = true;
    const char* rest = token(p, w, sizeof(w), &n);
    if (n == 3 && strcmp(w, "end") == 0) anchor = HPF_ANCHOR_END;
    else if (n == 5 && strcmp(w, "start") == 0) anchor = HPF_ANCHOR_START;
    else if (n == 4 && strcmp(w, "path") == 0) anchor = HPF_ANCHOR_PATH;
    else named = false;
    if (named) rest = token(rest, w, sizeof(w), &n);
    if (*rest) return "Err - one value only; two hops as hexA,hexB without a blank";
    if (n >= sizeof(w)) return "Err - at most 64 hex characters";
    const char* comma = (const char*)memchr(w, ',', n);
    size_t n1 = comma ? (size_t)(comma - w) : n;
    char first[HPF_HEX_MAX + 2];
    if (n1 > HPF_HEX_MAX) return "Err - at most 64 hex characters";
    memcpy(first, w, n1);
    first[n1] = 0;
    const char* err = hexWord(first, n1, min_chars, s->a, &s->na);
    if (err) return err;
    if (comma) {
      err = hexWord(comma + 1, n - n1 - 1, min_chars, s->b, &s->nb);
      if (err) return err;
    } else if (anchor == HPF_ANCHOR_PATH) {
      return "Err - path needs two hops: hexA,hexB";
    }
    s->mode = (uint8_t)(anchor | (comma ? HPF_TWO : 0));
    return NULL;
  }

  // Does the rule hit this path? count >= 1, size 1 to 3 bytes per entry; a path shorter than the run is never hit
  static bool hits(const HpFilterEntry& e, const uint8_t* path, uint8_t count, uint8_t size) {
    uint8_t run = (e.mode & HPF_TWO) ? 2 : 1;
    if (count < run) return false;
    auto at = [&](uint8_t k, const uint8_t* prefix) { return memcmp(prefix, path + (size_t)k * size, size) == 0; };
    switch (e.mode & HPF_ANCHOR_MASK) {
      case HPF_ANCHOR_START:
        return at(0, e.prefix) && (run == 1 || at(1, e.prefix2));
      case HPF_ANCHOR_END:
        return run == 1 ? at(count - 1, e.prefix) : (at(count - 2, e.prefix) && at(count - 1, e.prefix2));
      case HPF_ANCHOR_PATH:
        for (uint8_t k = 0; k + 1 < count; k++)
          if (at(k, e.prefix) && at(k + 1, e.prefix2)) return true;
        return false;
      default:
        return false;
    }
  }

  // The rule as one word: "aabbcc" (end, one prefix), otherwise "<anchor>:<A>[,<B>]"; 21 characters at most
  static size_t spec(const HpFilterEntry& e, char* out) {
    static const char* const names[] = {"end", "start", "path", "?"};
    const uint8_t* a = e.prefix;
    size_t n = 0;
    if (e.mode != 0) n = (size_t)snprintf(out, 32, "%s:", names[e.mode & HPF_ANCHOR_MASK]);
    n += (size_t)snprintf(out + n, 32 - n, "%02x%02x%02x", a[0], a[1], a[2]);
    if (e.mode & HPF_TWO) n += (size_t)snprintf(out + n, 32 - n, ",%02x%02x%02x", e.prefix2[0], e.prefix2[1], e.prefix2[2]);
    return n;
  }

  // Other known neighbours whose key begins with the same first byte as the prefix but is another repeater (1 byte paths
  // cannot tell them apart): their number, the first of them in *first (3 bytes), NULL without a neighbour list
  static unsigned sharedFirstByte(const uint8_t* prefix, HpNeighbourFn next, void* ctx, uint8_t* first) {
    unsigned others = 0;
    if (!next) return 0;
    const uint8_t* key;
    for (uint16_t i = 0; next(ctx, i, &key); i++) {
      if (key[0] != prefix[0] || memcmp(key, prefix, HPF_PREFIX_SIZE) == 0) continue;
      if (others++ == 0) memcpy(first, key, HPF_PREFIX_SIZE);
    }
    return others;
  }

  void hopAdd(const char* p, char* reply, bool* changed, const uint8_t* self_key, HpNeighbourFn next, void* ctx) {
    if (faulted(reply)) return;
    Spec sp;
    const char* err = parseSpec(p, HPF_HEX_MIN, &sp);
    if (err) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    HpFilterEntry ne;
    memset(&ne, 0, sizeof(ne));
    memcpy(ne.prefix, sp.a, HPF_PREFIX_SIZE);
    ne.mode = sp.mode;
    if (sp.mode & HPF_TWO) memcpy(ne.prefix2, sp.b, HPF_PREFIX_SIZE);
    err = addEntry(ne, self_key);
    if (err) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    *changed = true;
    char word[32];
    spec(ne, word);
    int n = snprintf(reply, HPF_REPLY_MAX + 1, "OK %s blocked, no. %u", word, (unsigned)_count);
    // collision warning: another known neighbour whose key begins with the same first byte, for either prefix
    uint8_t first_a[HPF_PREFIX_SIZE], first_b[HPF_PREFIX_SIZE];
    unsigned oa = sharedFirstByte(ne.prefix, next, ctx, first_a);
    unsigned ob = (ne.mode & HPF_TWO) ? sharedFirstByte(ne.prefix2, next, ctx, first_b) : 0;
    if (oa > 0 && n > 0 && (size_t)n < HPF_REPLY_MAX) {
      n += snprintf(reply + n, HPF_REPLY_MAX + 1 - n, ", Warn - %u other neighbour(s) share the first byte %02x, e.g. %02x%02x%02x",
                    oa, ne.prefix[0], first_a[0], first_a[1], first_a[2]);
      if (n > HPF_REPLY_MAX) n = HPF_REPLY_MAX;
    }
    if (ob > 0 && n > 0 && (size_t)n < HPF_REPLY_MAX) {
      if (oa > 0) snprintf(reply + n, HPF_REPLY_MAX + 1 - n, "; %u for %02x, e.g. %02x%02x%02x", ob, ne.prefix2[0], first_b[0], first_b[1], first_b[2]);
      else snprintf(reply + n, HPF_REPLY_MAX + 1 - n, ", Warn - %u other neighbour(s) share the first byte %02x, e.g. %02x%02x%02x",
                    ob, ne.prefix2[0], first_b[0], first_b[1], first_b[2]);
    }
  }

  void hopDel(const char* p, char* reply, bool* changed) {
    if (faulted(reply)) return;
    Spec sp;
    const char* err = parseSpec(p, HPF_HEX_MIN_DEL, &sp);
    if (err) { snprintf(reply, HPF_REPLY_MAX + 1, "%s", err); return; }
    // a longer value is a public key: its first 3 bytes decide; the rule must have the anchor and the number of prefixes asked for
    size_t ca = sp.na < HPF_PREFIX_SIZE ? sp.na : HPF_PREFIX_SIZE, cb = sp.nb < HPF_PREFIX_SIZE ? sp.nb : HPF_PREFIX_SIZE;
    int found = -1;
    unsigned matches = 0;
    for (uint8_t i = 0; i < _count; i++) {
      if (_e[i].mode != sp.mode || memcmp(_e[i].prefix, sp.a, ca) != 0) continue;
      if ((sp.mode & HPF_TWO) && memcmp(_e[i].prefix2, sp.b, cb) != 0) continue;
      if (found < 0) found = i;
      matches++;
    }
    if (matches == 0) { snprintf(reply, HPF_REPLY_MAX + 1, "Err - not in the list"); return; }
    if (matches > 1) { snprintf(reply, HPF_REPLY_MAX + 1, "Err - more than one entry starts so, give more characters"); return; }
    char word[32];
    spec(_e[found], word);
    for (uint8_t j = found; j + 1 < _count; j++) {
      _e[j] = _e[j + 1];
      memcpy(_dropped[j], _dropped[j + 1], sizeof(_dropped[j]));
    }
    _count--;
    memset(&_e[_count], 0, sizeof(_e[_count]));
    memset(_dropped[_count], 0, sizeof(_dropped[_count]));
    *changed = true;
    snprintf(reply, HPF_REPLY_MAX + 1, "OK deleted %s", word);
  }

  // one line: number, rule, drops by path hash size 1/2/3 bytes; 60 characters at most
  size_t line(uint8_t i, char* out) const {
    char word[32];
    spec(_e[i], word);
    return (size_t)snprintf(out, 80, "%u %s %lu/%lu/%lu", (unsigned)i + 1, word, (unsigned long)_dropped[i][0],
                            (unsigned long)_dropped[i][1], (unsigned long)_dropped[i][2]);
  }

  uint8_t pages(uint8_t* first) const {
    uint8_t pages = 0;
    size_t used = 0;
    char tmp[80];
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
    char tmp[80];
    for (uint8_t i = first[page - 1]; i < first[page]; i++) {
      line(i, tmp);
      n += (size_t)snprintf(reply + n, HPF_REPLY_MAX + 1 - n, "\n%s", tmp);
    }
  }
};
