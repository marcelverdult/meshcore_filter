#pragma once

// Path1 filter of the repeater (concept: docs/path1_filter.md).
//
// One switch. On, it stops the forwarding of every flood packet whose path hash size is 1 byte (path_len bits 6 to 7 =
// size minus 1, Packet::getPathHashSize()), whatever the number of hops: also a flood heard straight from its sender
// (0 hops) when the sender chose 1 byte. The node still receives and processes such a packet itself (login, advert, path
// reply, ACK, mark as seen): only the repeat is left out. The filter is asked where the node decides to forward
// (allowPacketForward), not where it receives (filterRecvFloodPacket; that is where the hop filter drops a packet whole).
//
// Not touched: direct packets (their path_len is a route, a zero hop packet has path_len 0 and so "size 1"; Mesh asks
// allowPacketForward for direct packets as well), and everything while the main switch ("set filter on|off", the
// channel filter's) is off. Off at the factory, the file only stores this switch.
//
// No platform dependency, the host tests build this header. The file is read and written by PathFilterNode.cpp from the
// buffers load() and save() take and give.

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <Packet.h>
#include "../chfilter/ChannelFilter.h"   // chfCrc32, CHF_FAULT_*, CHF_REPLY_MAX

#define PTF_FILE_MAGIC    "PSF1"
#define PTF_FILE_VERSION  1
#define PTF_FILE_SIZE     12     // magic 4, version 1, switch 1, reserve 2 (0), CRC-32 4 (little endian) over the first 8

class PathFilter {
public:
  /** The state of a node without a file: off, nothing counted. */
  void begin() { factory(); }

  void factory() {
    _on = false;
    _fault = CHF_OK;
    _blocked = 0;
  }

  /**
   * \brief  Take the content of the filter file.
   * \returns  CHF_OK, or the fault. After a fault the filter is off; the file is not touched here
   */
  uint8_t load(const uint8_t* buf, size_t len) {
    uint8_t fault = parse(buf, len);
    if (fault != CHF_OK) {
      _on = false;
      _fault = fault;
      _blocked = 0;
    }
    return fault;
  }

  /** The file for the current state, PTF_FILE_SIZE bytes. */
  size_t save(uint8_t* buf) const {
    memcpy(buf, PTF_FILE_MAGIC, 4);
    buf[4] = PTF_FILE_VERSION;
    buf[5] = _on ? 1 : 0;
    buf[6] = 0;
    buf[7] = 0;
    uint32_t crc = chfCrc32(buf, 8);
    for (int k = 0; k < 4; k++) buf[8 + k] = (uint8_t)(crc >> (8 * k));
    return PTF_FILE_SIZE;
  }

  bool on() const { return _on; }
  uint8_t fault() const { return _fault; }
  uint32_t blocked() const { return _blocked; }
  void resetCounters() { _blocked = 0; }

  /**
   * \brief  Must this node not forward the packet? Counts what it blocks. Local processing is not decided here.
   * \param  main_on  the main switch ("set filter on|off") as the channel filter holds it
   * Rule: main switch on, own switch on, file intact, flood, path hash size 1 (any number of hops).
   */
  bool blocksForward(const mesh::Packet* packet, bool main_on) {
    if (!main_on || !_on || _fault != CHF_OK) return false;
    if (!packet->isRouteFlood()) return false;
    if (packet->getPathHashSize() != 1) return false;
    if (_blocked != 0xFFFFFFFFu) _blocked++;
    return true;
  }

  /**
   * \brief  "filter path1" (state), "filter path1 on|off".
   * \param  cmd  the command as the CLI hands it on (no prefix, no leading spaces)
   * \param  reply  at least CHF_REPLY_MAX + 1 bytes
   * \param  main_on  the main switch, for the text of the reply
   * \param  changed  set when the switch changed: the caller saves the file
   * \returns  false if the command is not "filter path1 ...", the reply is untouched then
   */
  bool command(const char* cmd, bool main_on, char* reply, bool* changed) {
    *changed = false;
    const char* p;
    if (!isWord(cmd, "filter", &p)) return false;
    char sub[8];
    p = token(p, sub, sizeof(sub), NULL);
    if (strcmp(sub, "path1") != 0) return false;
    char val[8];
    size_t n = 0;
    p = token(p, val, sizeof(val), &n);
    if (*p) {   // a second value
      snprintf(reply, CHF_REPLY_MAX + 1, "Err - filter path1 [on|off]");
      return true;
    }
    if (n == 0) {
      status(reply, main_on);
    } else if (n == 2 && strcmp(val, "on") == 0) {
      if (_fault != CHF_OK) {   // an explicit "on" replaces the damaged file
        factory();
        _on = true;
        *changed = true;
      } else if (!_on) {
        _on = true;
        *changed = true;
      }
      snprintf(reply, CHF_REPLY_MAX + 1, "OK path1 filter on%s", main_on ? "" : ", but the main switch is off (set filter on)");
    } else if (n == 3 && strcmp(val, "off") == 0) {
      if (_fault != CHF_OK) {
        faulted(reply);
        return true;
      }
      if (_on) {
        _on = false;
        *changed = true;
      }
      snprintf(reply, CHF_REPLY_MAX + 1, "OK path1 filter off");
    } else {
      snprintf(reply, CHF_REPLY_MAX + 1, "Err - filter path1 [on|off]");
    }
    return true;
  }

  /** For "get filter": appends "; path1 on|off" to the channel filter's answer if it fits. */
  void appendState(char* reply, size_t reply_size) const {
    size_t n = strlen(reply);
    if (n + 24 >= reply_size) return;
    snprintf(reply + n, reply_size - n, "; path1 %s", _fault != CHF_OK ? "off, file damaged" : (_on ? "on" : "off"));
  }

private:
  bool _on = false;
  uint8_t _fault = CHF_OK;
  uint32_t _blocked = 0;

  uint8_t parse(const uint8_t* buf, size_t len) {
    if (len != PTF_FILE_SIZE) return CHF_FAULT_SHORT;
    if (memcmp(buf, PTF_FILE_MAGIC, 4) != 0) return CHF_FAULT_MAGIC;
    if (buf[4] != PTF_FILE_VERSION) return CHF_FAULT_VERSION;
    uint32_t crc = (uint32_t)buf[8] | (uint32_t)buf[9] << 8 | (uint32_t)buf[10] << 16 | (uint32_t)buf[11] << 24;
    if (crc != chfCrc32(buf, 8)) return CHF_FAULT_CRC;
    if (buf[5] > 1 || buf[6] != 0 || buf[7] != 0) return CHF_FAULT_ENTRY;
    _on = buf[5] == 1;
    _fault = CHF_OK;
    _blocked = 0;
    return CHF_OK;
  }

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
      case CHF_FAULT_SHORT: return "length";
      case CHF_FAULT_MAGIC: return "magic";
      case CHF_FAULT_VERSION: return "version";
      case CHF_FAULT_CRC: return "crc";
      default: return "entry";
    }
  }

  void faulted(char* reply) const {
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - path1 filter file damaged (%s), filter off. filter path1 on restores it", faultText(_fault));
  }

  void status(char* reply, bool main_on) const {
    if (_fault != CHF_OK) {
      snprintf(reply, CHF_REPLY_MAX + 1, "path1 filter off, file damaged (%s)", faultText(_fault));
      return;
    }
    snprintf(reply, CHF_REPLY_MAX + 1, "path1 filter %s%s, %lu not forwarded", _on ? "on" : "off",
             _on && !main_on ? " (main switch off, not active)" : "", (unsigned long)_blocked);
  }
};
