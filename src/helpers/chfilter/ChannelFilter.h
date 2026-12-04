#pragma once

// Channel filter of the repeater.
//
// A repeater keeps up to 16 hashtag channels ("#name") it does not forward, or forwards only up to a hop limit. A
// channel packet is recognised by the one byte channel hash and then by its 2 byte MAC, computed with the key the name
// gives (key = SHA256("#name")[:16], as the apps derive it): the hash byte alone is shared by about one channel in 256.
// Nothing is decrypted. The filter only decides about forwarding; the packet is received and marked as seen as before.
//
// This header has no platform dependency, the host tests build it. The platform brings its crypto as the template
// parameter (struct with two static functions):
//   static void sha256(uint8_t out[32], const uint8_t* data, size_t len);
//   static void mac(const uint8_t key[16], const uint8_t* cipher, size_t len, uint8_t out[2]);   // HMAC-SHA256, key
//     padded with zeros to 32 bytes as Utils::MACThenDecrypt does, the first 2 bytes of the result
// The file is read and written by ChannelFilterNode.cpp from the buffers load() and save() take and give.

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <Packet.h>

#define CHF_MAX_ENTRIES     16     // 1.18.0 had 8: such a file loads here, a file with more than 8 faults an older build (count)
#define CHF_NAME_SIZE       32     // "#" and up to 30 characters, with the terminating zero
#define CHF_NAME_MAX        31
#define CHF_KEY_SIZE        16
#define CHF_HOPS_MAX        64
#define CHF_FILE_MAGIC      "CHF1"
#define CHF_FILE_VERSION    1
#define CHF_FILE_HEAD       8      // magic 4, version 1, count 1, switch 1, reserve 1
#define CHF_ENTRY_SIZE      51
#define CHF_FILE_MAX        (CHF_FILE_HEAD + CHF_MAX_ENTRIES * CHF_ENTRY_SIZE + 4)   // 828 bytes with the CRC-32
#define CHF_REPLY_MAX       150    // a CLI reply holds 157 characters over LoRa behind the "xx|" prefix: stay below

// the list of a node without a filter file: name and hops (0: dropped), in this order. "#wardriving" is dropped, the
// others are forwarded while the packet has made fewer than 3 hops (the same rule "filter channel add #name hops 3" gives)
struct ChFactoryItem { const char* name; uint8_t hops; };
static const ChFactoryItem CHF_FACTORY_LIST[] = {
  { "#wardriving", 0 }, { "#bots", 3 }, { "#bot", 3 }, { "#wetter", 3 }, { "#test", 3 }, { "#ping", 3 },
};
#define CHF_FACTORY_COUNT   (sizeof(CHF_FACTORY_LIST) / sizeof(CHF_FACTORY_LIST[0]))
static_assert(CHF_FACTORY_COUNT <= CHF_MAX_ENTRIES, "the factory list must fit the filter list");

// one entry, as the file holds it (51 bytes, no padding)
struct ChFilterEntry {
  char name[CHF_NAME_SIZE];
  uint8_t key[CHF_KEY_SIZE];
  uint8_t hash;     // SHA256(key)[0], the byte a channel packet carries in front of its MAC
  uint8_t hops;     // 0: never forward, 1..64: forward while the packet has made fewer hops than this
  uint8_t flags;    // reserved, 0
};
static_assert(sizeof(ChFilterEntry) == CHF_ENTRY_SIZE, "the file format holds 51 bytes per entry");

// why a file was not taken (the filter is off then, the file stays as it is)
enum {
  CHF_OK = 0,
  CHF_FAULT_SHORT,    // shorter than head and CRC, or not the length its count gives
  CHF_FAULT_MAGIC,
  CHF_FAULT_VERSION,  // written by another version of the format: not guessed at
  CHF_FAULT_COUNT,    // more than CHF_MAX_ENTRIES entries
  CHF_FAULT_CRC,
  CHF_FAULT_ENTRY,    // an entry that is not valid, or one for the public channel
};

// the key of the public channel ("izOH6cXN6mrJ5e26oRXNcg=="), hash 0x11: never filterable
static const uint8_t CHF_PUBLIC_KEY[CHF_KEY_SIZE] = {
  0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72 };

inline uint32_t chfCrc32(const uint8_t* p, size_t n) {   // CRC-32 (IEEE 802.3), as zlib
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

template <class Crypto>
class ChannelFilter {
public:
  /** Start with the factory list. */
  void begin() {
    factory();
  }

  /** The list of a node without a filter file: CHF_FACTORY_LIST ("#wardriving" dropped, five more up to 3 hops). The filter is on. */
  void factory() {
    memset(_e, 0, sizeof(_e));
    resetCounters();
    _count = 0;
    _on = true;
    _fault = CHF_OK;
    _from_file = false;
    uint8_t unused[2];
    for (size_t i = 0; i < CHF_FACTORY_COUNT; i++) addEntry(CHF_FACTORY_LIST[i].name, CHF_FACTORY_LIST[i].hops, unused);
  }

  /**
   * \brief  Take the content of the filter file.
   * \param  buf, len  the file as read
   * \returns  CHF_OK, or the fault. After a fault the filter is off and the list empty; the file is not touched here
   */
  uint8_t load(const uint8_t* buf, size_t len) {
    uint8_t fault = parse(buf, len);
    if (fault != CHF_OK) {
      memset(_e, 0, sizeof(_e));
      resetCounters();
      _count = 0;
      _on = false;
      _fault = fault;
      _from_file = true;
    }
    return fault;
  }

  /** The file for the current list, at most CHF_FILE_MAX bytes. */
  size_t save(uint8_t* buf) const {
    memcpy(buf, CHF_FILE_MAGIC, 4);
    buf[4] = CHF_FILE_VERSION;
    buf[5] = _count;
    buf[6] = _on ? 1 : 0;
    buf[7] = 0;
    size_t n = CHF_FILE_HEAD;
    for (uint8_t i = 0; i < _count; i++, n += CHF_ENTRY_SIZE) memcpy(buf + n, &_e[i], CHF_ENTRY_SIZE);
    uint32_t crc = chfCrc32(buf, n);
    for (int k = 0; k < 4; k++) buf[n++] = (uint8_t)(crc >> (8 * k));
    return n;
  }

  bool active() const { return _fault == CHF_OK && _on && _count > 0; }
  uint8_t fault() const { return _fault; }
  uint8_t count() const { return _count; }
  bool on() const { return _on; }
  const ChFilterEntry& entry(uint8_t i) const { return _e[i]; }
  uint32_t hits(uint8_t i) const { return _hits[i]; }
  uint32_t dropped(uint8_t i) const { return _dropped[i]; }

  void resetCounters() {
    memset(_hits, 0, sizeof(_hits));
    memset(_dropped, 0, sizeof(_dropped));
  }

  /**
   * \brief  Should this repeater not forward the packet?
   * \param  payload, len  the payload of a channel packet: hash, MAC, ciphertext
   * \param  hops  hops the packet has made (path length)
   *
   * The packet is checked only if its shape is that of a channel packet (ciphertext of 16 to 176 bytes in blocks of
   * 16), as Utils::MACThenDecrypt: anything else goes on as it does without the filter. Two entries with the same hash
   * and the same MAC (1 in 65536 packets of such a channel): the stricter rule counts.
   */
  bool drops(const uint8_t* payload, size_t len, uint8_t hops) {
    if (!active()) return false;
    if (len < 3 + 16 || len > 3 + 176 || (len - 3) % 16 != 0) return false;
    int strict = -1;
    for (uint8_t i = 0; i < _count; i++) {
      if (_e[i].hash != payload[0]) continue;
      uint8_t m[2];
      Crypto::mac(_e[i].key, payload + 3, len - 3, m);
      if (m[0] != payload[1] || m[1] != payload[2]) continue;
      _hits[i]++;
      if (strict < 0 || _e[i].hops < _e[strict].hops) strict = i;
    }
    if (strict < 0 || hops < _e[strict].hops) return false;
    _dropped[strict]++;
    return true;
  }

  /** The filter's part of allowPacketForward: floods of the two channel types. */
  bool dropsPacket(const mesh::Packet* packet) {
    uint8_t type = packet->getPayloadType();
    if (!packet->isRouteFlood() || (type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_GRP_DATA)) return false;
    return drops(packet->payload, packet->payload_len, packet->getPathHashCount());
  }

  /**
   * \brief  A filter command: "filter channel add|del|list", "set filter on|off", "get filter".
   * \param  cmd  the command as the CLI hands it on (no prefix, no leading spaces)
   * \param  reply  at least CHF_REPLY_MAX + 1 bytes
   * \param  changed  set when the list or the switch changed: the caller saves the file
   * \returns  false if the command is not one of the filter, the reply is untouched then
   */
  bool command(const char* cmd, char* reply, bool* changed) {
    *changed = false;
    const char* p;
    if (isWord(cmd, "filter", &p)) {
      // token() cuts a longer word to fit: the buffers are longer than every word compared, so a cut word never equals one
      char sub[16];
      p = token(p, sub, sizeof(sub), NULL);
      if (strcmp(sub, "channel") != 0) return usage(reply);
      char verb[16];
      p = token(p, verb, sizeof(verb), NULL);
      if (strcmp(verb, "add") == 0) channelAdd(p, reply, changed);
      else if (strcmp(verb, "del") == 0) channelDel(p, reply, changed);
      else if (strcmp(verb, "list") == 0) channelList(p, reply);
      else usage(reply);
      if (*changed) _from_file = true;   // the caller saves the file: no longer the factory list
      return true;
    }
    if (isWord(cmd, "set filter", &p)) {
      char val[16];
      token(p, val, sizeof(val), NULL);
      if (strcmp(val, "on") == 0) setSwitch(true, reply, changed);
      else if (strcmp(val, "off") == 0) setSwitch(false, reply, changed);
      else snprintf(reply, CHF_REPLY_MAX + 1, "Err - set filter on|off");
      if (*changed) _from_file = true;
      return true;
    }
    if (isWord(cmd, "get filter", &p)) {
      getFilter(reply);
      return true;
    }
    return false;
  }

  /**
   * \brief  Add a channel by its key (the command derives it from the name).
   * \returns  0 added; otherwise the reason as a text for the reply
   */
  const char* addEntry(const char* name, uint8_t hops, uint8_t* hash_and_fp /* out: hash, fingerprint byte */,
                       const uint8_t* given_key = NULL) {
    size_t n = strlen(name);
    if (n < 2 || name[0] != '#') return "Err - name must start with # and have 1 to 30 more characters";
    if (n > CHF_NAME_MAX) return "Err - name too long (31 characters at most)";
    for (size_t i = 1; i < n; i++)
      if ((uint8_t)name[i] <= 0x20 || (uint8_t)name[i] == 0x7F) return "Err - name has a space or control character";
    if (hops > CHF_HOPS_MAX) return "Err - hops 1 to 64";
    if (_count >= CHF_MAX_ENTRIES) return "Err - list full (16 entries)";
    ChFilterEntry e;
    memset(&e, 0, sizeof(e));
    memcpy(e.name, name, n);
    uint8_t full[32];
    if (given_key) {
      memcpy(e.key, given_key, CHF_KEY_SIZE);
    } else {
      Crypto::sha256(full, (const uint8_t*)name, n);
      memcpy(e.key, full, CHF_KEY_SIZE);
    }
    Crypto::sha256(full, e.key, CHF_KEY_SIZE);
    e.hash = full[0];
    e.hops = hops;
    hash_and_fp[0] = e.hash;
    hash_and_fp[1] = full[1];
    if (reservedKey(e.key)) return "Err - the public channel cannot be filtered";
    for (uint8_t i = 0; i < _count; i++)
      if (memcmp(_e[i].key, e.key, CHF_KEY_SIZE) == 0 || strcmp(_e[i].name, e.name) == 0) return "Err - already in the list";
    _e[_count] = e;
    _hits[_count] = 0;
    _dropped[_count] = 0;
    _count++;
    return NULL;
  }

private:
  ChFilterEntry _e[CHF_MAX_ENTRIES];
  uint32_t _hits[CHF_MAX_ENTRIES];
  uint32_t _dropped[CHF_MAX_ENTRIES];
  uint8_t _count = 0;
  bool _on = true;
  uint8_t _fault = CHF_OK;
  bool _from_file = false;

  bool reservedKey(const uint8_t* key) const {
    return memcmp(key, CHF_PUBLIC_KEY, CHF_KEY_SIZE) == 0;
  }

  uint8_t parse(const uint8_t* buf, size_t len) {
    if (len < CHF_FILE_HEAD + 4) return CHF_FAULT_SHORT;
    if (memcmp(buf, CHF_FILE_MAGIC, 4) != 0) return CHF_FAULT_MAGIC;
    if (buf[4] != CHF_FILE_VERSION) return CHF_FAULT_VERSION;
    uint8_t count = buf[5];
    if (count > CHF_MAX_ENTRIES) return CHF_FAULT_COUNT;
    size_t body = CHF_FILE_HEAD + (size_t)count * CHF_ENTRY_SIZE;
    if (len != body + 4) return CHF_FAULT_SHORT;
    uint32_t crc = (uint32_t)buf[body] | (uint32_t)buf[body + 1] << 8 | (uint32_t)buf[body + 2] << 16 | (uint32_t)buf[body + 3] << 24;
    if (crc != chfCrc32(buf, body)) return CHF_FAULT_CRC;
    if (buf[6] > 1 || buf[7] != 0) return CHF_FAULT_ENTRY;
    for (uint8_t i = 0; i < count; i++) {   // checked in the buffer: no second copy of up to 16 entries on the stack
      ChFilterEntry e;
      memcpy(&e, buf + CHF_FILE_HEAD + (size_t)i * CHF_ENTRY_SIZE, CHF_ENTRY_SIZE);
      size_t n = strnlen(e.name, CHF_NAME_SIZE);
      uint8_t full[32];
      Crypto::sha256(full, e.key, CHF_KEY_SIZE);
      if (n < 2 || n > CHF_NAME_MAX || e.name[0] != '#' || e.hops > CHF_HOPS_MAX || e.flags != 0 || e.hash != full[0] ||
          reservedKey(e.key)) return CHF_FAULT_ENTRY;
      for (size_t k = 1; k < n; k++)   // the same characters addEntry accepts: a name the CLI could never type is a fault
        if ((uint8_t)e.name[k] <= 0x20 || (uint8_t)e.name[k] == 0x7F) return CHF_FAULT_ENTRY;
      Crypto::sha256(full, (const uint8_t*)e.name, n);   // the key of a hashtag channel is derived from its name
      if (memcmp(full, e.key, CHF_KEY_SIZE) != 0) return CHF_FAULT_ENTRY;
      for (uint8_t j = 0; j < i; j++)   // the key is the first member after the name: offset CHF_NAME_SIZE of an entry
        if (memcmp(buf + CHF_FILE_HEAD + (size_t)j * CHF_ENTRY_SIZE + CHF_NAME_SIZE, e.key, CHF_KEY_SIZE) == 0)
          return CHF_FAULT_ENTRY;
    }
    memset(_e, 0, sizeof(_e));
    memcpy(_e, buf + CHF_FILE_HEAD, (size_t)count * CHF_ENTRY_SIZE);
    resetCounters();
    _count = count;
    _on = buf[6] == 1;
    _fault = CHF_OK;
    _from_file = true;
    return CHF_OK;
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

  static bool usage(char* reply) {
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - filter channel add #name [hops N] | del #name | list [page]; filter hop add|del|list; filter path1 [on|off]");
    return true;
  }

  bool faulted(char* reply) const {
    if (_fault == CHF_OK) return false;
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - filter file damaged (%s), filter off. set filter on restores the factory list",
             faultText(_fault));
    return true;
  }

  static const char* faultText(uint8_t f) {
    switch (f) {
      case CHF_FAULT_SHORT: return "length";
      case CHF_FAULT_MAGIC: return "magic";
      case CHF_FAULT_VERSION: return "version";
      case CHF_FAULT_COUNT: return "count";
      case CHF_FAULT_CRC: return "crc";
      default: return "entry";
    }
  }

  void channelAdd(const char* p, char* reply, bool* changed) {
    if (faulted(reply)) return;
    char name[CHF_NAME_SIZE + 8];
    size_t name_len;
    p = token(p, name, sizeof(name), &name_len);
    if (name_len > CHF_NAME_MAX) { snprintf(reply, CHF_REPLY_MAX + 1, "Err - name too long (31 characters at most)"); return; }
    uint8_t hops = 0;
    if (*p) {
      char word[8], num[8];
      size_t num_len;
      p = token(p, word, sizeof(word), NULL);
      p = token(p, num, sizeof(num), &num_len);
      long v = 0;
      bool digits = num_len > 0 && num_len < sizeof(num);
      for (size_t i = 0; digits && num[i]; i++) {
        if (num[i] < '0' || num[i] > '9') digits = false;
        else v = v * 10 + (num[i] - '0');
      }
      if (strcmp(word, "hops") != 0 || !digits || v < 1 || v > CHF_HOPS_MAX || *p) {
        snprintf(reply, CHF_REPLY_MAX + 1, "Err - hops 1 to 64: filter channel add #name hops N");
        return;
      }
      hops = (uint8_t)v;
    }
    uint8_t info[2];
    const char* err = addEntry(name, hops, info);
    if (err) { snprintf(reply, CHF_REPLY_MAX + 1, "%s", err); return; }
    *changed = true;
    char rule[12];
    ruleText(hops, rule);
    snprintf(reply, CHF_REPLY_MAX + 1, "OK %s hash %02x fp %02x %s", name, info[0], info[1], rule);
  }

  void channelDel(const char* p, char* reply, bool* changed) {
    if (faulted(reply)) return;
    char name[CHF_NAME_SIZE + 8];
    token(p, name, sizeof(name), NULL);
    for (uint8_t i = 0; i < _count; i++) {
      if (strcmp(_e[i].name, name) != 0) continue;
      for (uint8_t j = i; j + 1 < _count; j++) {
        _e[j] = _e[j + 1];
        _hits[j] = _hits[j + 1];
        _dropped[j] = _dropped[j + 1];
      }
      _count--;
      memset(&_e[_count], 0, sizeof(_e[_count]));
      _hits[_count] = _dropped[_count] = 0;
      *changed = true;
      snprintf(reply, CHF_REPLY_MAX + 1, "OK deleted %s", name);
      return;
    }
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - not in the list");
  }

  static void ruleText(uint8_t hops, char* out) {   // out: 12 bytes
    if (hops == 0) strcpy(out, "drop");
    else snprintf(out, 12, "hops%u", (unsigned)hops);
  }

  // one line: number, name, hash, rule, hits/dropped; 66 characters at most
  size_t line(uint8_t i, char* out) const {
    char rule[12];
    ruleText(_e[i].hops, rule);
    return (size_t)snprintf(out, 80, "%u %s %02x %s %lu/%lu", (unsigned)i + 1, _e[i].name, _e[i].hash, rule,
                            (unsigned long)_hits[i], (unsigned long)_dropped[i]);
  }

  // pages hold lines up to CHF_REPLY_MAX characters with the "page/pages" line in front; returns the number of
  // pages and sets first[] to the first entry of each page (one more for the end)
  uint8_t pages(uint8_t* first) const {
    uint8_t pages = 0;
    size_t used = 0;
    char tmp[80];
    for (uint8_t i = 0; i < _count; i++) {
      size_t n = line(i, tmp) + 1;
      if (i == 0 || used + n > (size_t)CHF_REPLY_MAX - 4) {
        first[pages++] = i;
        used = 0;
      }
      used += n;
    }
    first[pages] = _count;
    return pages;
  }

  void channelList(const char* p, char* reply) const {
    if (_fault != CHF_OK) {
      snprintf(reply, CHF_REPLY_MAX + 1, "filter off, file damaged (%s)", faultText(_fault));
      return;
    }
    if (_count == 0) { snprintf(reply, CHF_REPLY_MAX + 1, "filter list empty"); return; }
    uint8_t first[CHF_MAX_ENTRIES + 1];
    uint8_t total = pages(first);
    char arg[8];
    size_t arg_len = 0;
    token(p, arg, sizeof(arg), &arg_len);
    long page = 1;
    if (arg_len > 0) {   // digits only, at most 7 of them, else page 0 (refused below)
      page = arg_len < sizeof(arg) ? 0 : -1;
      for (size_t i = 0; page >= 0 && arg[i]; i++) {
        if (arg[i] < '0' || arg[i] > '9') page = -1;
        else page = page * 10 + (arg[i] - '0');
      }
    }
    if (page < 1 || page > total) {
      snprintf(reply, CHF_REPLY_MAX + 1, "Err - page 1 to %u", (unsigned)total);
      return;
    }
    size_t n = (size_t)snprintf(reply, CHF_REPLY_MAX + 1, "%ld/%u", page, (unsigned)total);
    char tmp[80];
    for (uint8_t i = first[page - 1]; i < first[page]; i++) {
      line(i, tmp);
      n += (size_t)snprintf(reply + n, CHF_REPLY_MAX + 1 - n, "\n%s", tmp);
    }
  }

  void setSwitch(bool on, char* reply, bool* changed) {
    if (_fault != CHF_OK) {
      if (!on) { faulted(reply); return; }
      factory();   // an explicit "on": the damaged file is replaced by the factory list when the caller saves
      *changed = true;
      snprintf(reply, CHF_REPLY_MAX + 1, "OK filter on, factory list restored");
      return;
    }
    _on = on;
    *changed = true;
    snprintf(reply, CHF_REPLY_MAX + 1, "OK filter %s", on ? "on" : "off");
  }

  void getFilter(char* reply) const {
    if (_fault != CHF_OK)
      snprintf(reply, CHF_REPLY_MAX + 1, "filter off, file damaged (%s)", faultText(_fault));
    else
      snprintf(reply, CHF_REPLY_MAX + 1, "filter %s, %u of %u entries%s", _on ? "on" : "off", (unsigned)_count,
               (unsigned)CHF_MAX_ENTRIES, _from_file ? "" : ", factory list");
  }
};
