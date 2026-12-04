#include "ChannelFilterNode.h"
#include "ChannelFilter.h"
#include "ChannelFilterMac.h"
#include <Arduino.h>
#include <Utils.h>

#define CHF_PATH "/chfilter"
#define CHF_TMP  "/chfilter.tmp"

namespace {

void macSoft(const uint8_t* key16, const uint8_t* cipher, size_t len, uint8_t out[2]) {
  chfilterMacSoft(key16, cipher, len, out);
}

// The MAC is computed in software (rweather SHA256), not on the CC310: measured on an nRF52 385 us for 16 and
// 561 us for 176 bytes of ciphertext against 190 and 205 us, a cost only at a hash byte match; the software way needs
// no static CC310 context (440 bytes of RAM) and no hardware state shared with other code.
struct NodeCrypto {
  static void sha256(uint8_t out[32], const uint8_t* data, size_t len) { mesh::Utils::sha256(out, 32, data, (int)len); }
  static void mac(const uint8_t* key16, const uint8_t* cipher, size_t len, uint8_t out[2]) {
    macSoft(key16, cipher, len, out);
  }
};

ChannelFilter<NodeCrypto> filter;

const char* faultName(uint8_t f) {
  switch (f) {
    case CHF_FAULT_SHORT: return "length";
    case CHF_FAULT_MAGIC: return "magic";
    case CHF_FAULT_VERSION: return "version";
    case CHF_FAULT_COUNT: return "count";
    case CHF_FAULT_CRC: return "crc";
    default: return "entry";
  }
}

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
// A temporary file next to the old one, checked, then renamed over it. A leftover temporary file is an unfinished save
// and is removed at boot. FILE_O_WRITE appends, so the temporary file starts empty.
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
  fs->remove(CHF_TMP);
  if (fs->exists(CHF_TMP)) return false;
  File file = fs->open(CHF_TMP, FILE_O_WRITE);
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  if (ok) {
    File chk = fs->open(CHF_TMP);
    ok = chk && (size_t)chk.size() == n;
    if (chk) chk.close();
  }
  if (ok) ok = fs->rename(CHF_TMP, CHF_PATH);
  if (!ok) fs->remove(CHF_TMP);
  return ok;
}
#else
// ESP32 and RP2040 open the file for writing the way CommonCLI::savePrefs does (the file is replaced).
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
#if defined(RP2040_PLATFORM)
  File file = fs->open(CHF_PATH, "w");
#else
  File file = fs->open(CHF_PATH, "w", true);
#endif
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  return ok;
}
#endif

bool saveFile(FILESYSTEM* fs) {
  uint8_t buf[CHF_FILE_MAX];
  size_t n = filter.save(buf);
  return writeFile(fs, buf, n);
}


}  // namespace

namespace chfilter_node {

void begin(FILESYSTEM* fs) {
  filter.begin();
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(CHF_TMP);   // an unfinished save: never read
#endif
  if (!fs->exists(CHF_PATH)) return;
  uint8_t buf[CHF_FILE_MAX + 1];
  size_t n = 0;
#if defined(RP2040_PLATFORM)
  File file = fs->open(CHF_PATH, "r");
#else
  File file = fs->open(CHF_PATH);
#endif
  if (file) {
    int r = file.read(buf, sizeof(buf));   // one byte more than a file can hold: a longer file fails the length check
    n = r > 0 ? (size_t)r : 0;             // a read error is an empty file, not a huge length
    file.close();
  }
  uint8_t fault = filter.load(buf, n);
  if (fault != CHF_OK) { Serial.print("chfilter: file damaged ("); Serial.print(faultName(fault)); Serial.println("), channel filter off"); }
}

bool dropsPacket(const mesh::Packet* packet) {
  return filter.dropsPacket(packet);
}

bool command(FILESYSTEM* fs, const char* cmd, char* reply) {
  bool changed;
  if (!filter.command(cmd, reply, &changed)) return false;
  if (changed && !saveFile(fs))
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - not saved (flash write failed), the change holds until reboot");
  return true;
}

bool mainOn() {
  return filter.on();
}

void clearStats() {
  filter.resetCounters();
}

}
