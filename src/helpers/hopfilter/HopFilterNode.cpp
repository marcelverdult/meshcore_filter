#include "HopFilterNode.h"
#include <Arduino.h>

#define HPF_PATH "/hopfilter"
#define HPF_TMP  "/hopfilter.tmp"

namespace {

HopFilter filter;

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
// A temporary file next to the old one, checked, then renamed over it. A leftover temporary file is an unfinished save
// and is removed at boot. FILE_O_WRITE appends, so the temporary file starts empty.
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
  fs->remove(HPF_TMP);
  if (fs->exists(HPF_TMP)) return false;
  File file = fs->open(HPF_TMP, FILE_O_WRITE);
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  if (ok) {
    File chk = fs->open(HPF_TMP);
    ok = chk && (size_t)chk.size() == n;
    if (chk) chk.close();
  }
  if (ok) ok = fs->rename(HPF_TMP, HPF_PATH);
  if (!ok) fs->remove(HPF_TMP);
  return ok;
}
#else
// ESP32 and RP2040 open the file for writing the way CommonCLI::savePrefs does (the file is replaced).
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
#if defined(RP2040_PLATFORM)
  File file = fs->open(HPF_PATH, "w");
#else
  File file = fs->open(HPF_PATH, "w", true);
#endif
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  return ok;
}
#endif

bool saveFile(FILESYSTEM* fs) {
  uint8_t buf[HPF_FILE_MAX];
  size_t n = filter.save(buf);
  return writeFile(fs, buf, n);
}

const char* faultName(uint8_t f) {
  switch (f) {
    case HPF_FAULT_SHORT: return "length";
    case HPF_FAULT_MAGIC: return "magic";
    case HPF_FAULT_VERSION: return "version";
    case HPF_FAULT_COUNT: return "count";
    case HPF_FAULT_CRC: return "crc";
    default: return "entry";
  }
}

}  // namespace

namespace hopfilter_node {

void begin(FILESYSTEM* fs) {
  filter.begin();
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(HPF_TMP);   // an unfinished save: never read
#endif
  if (!fs->exists(HPF_PATH)) return;
  uint8_t buf[HPF_FILE_MAX + 1];
  size_t n = 0;
#if defined(RP2040_PLATFORM)
  File file = fs->open(HPF_PATH, "r");
#else
  File file = fs->open(HPF_PATH);
#endif
  if (file) {
    int r = file.read(buf, sizeof(buf));   // one byte more than a file can hold: a longer file fails the length check
    n = r > 0 ? (size_t)r : 0;             // a read error is an empty file, not a huge length
    file.close();
  }
  uint8_t fault = filter.load(buf, n);
  if (fault != HPF_OK) { Serial.print("hopfilter: file damaged ("); Serial.print(faultName(fault)); Serial.println("), hop filter off"); }
}

bool dropsPacket(const mesh::Packet* packet) {
  return filter.dropsPacket(packet);
}

bool command(FILESYSTEM* fs, const char* cmd, char* reply, const uint8_t* self_key, HpNeighbourFn next, void* ctx) {
  bool changed;
  if (filter.command(cmd, reply, &changed, self_key, next, ctx)) {
    if (changed && !saveFile(fs))
      snprintf(reply, HPF_REPLY_MAX + 1, "Err - not saved (flash write failed), the change holds until reboot");
    return true;
  }
  if (strncmp(cmd, "set filter ", 11) == 0) {   // the switch is shared; the channel filter validates the value and answers
    const char* v = cmd + 11;
    while (*v == ' ') v++;
    size_t w = 0;   // the first word, as the channel filter reads it
    while (v[w] && v[w] != ' ') w++;
    bool on = w == 2 && strncmp(v, "on", 2) == 0;
    if ((on || (w == 3 && strncmp(v, "off", 3) == 0)) && filter.setSwitch(on)) {
      if (!saveFile(fs)) Serial.println("hopfilter: not saved (flash write failed)");
    }
  }
  return false;
}

void appendSummary(char* reply, size_t reply_size) {
  size_t n = strlen(reply);
  if (n + 2 >= reply_size) return;
  reply[n++] = ';';
  reply[n++] = ' ';
  filter.summary(reply + n, reply_size - n);
}

void clearStats() {
  filter.resetCounters();
}

}
