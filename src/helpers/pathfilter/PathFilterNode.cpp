#include "PathFilterNode.h"
#include "PathFilter.h"
#include <helpers/chfilter/ChannelFilterNode.h>
#include <Arduino.h>

#define PTF_PATH "/pathfilter"
#define PTF_TMP  "/pathfilter.tmp"

namespace {

PathFilter filter;

const char* faultName(uint8_t f) {
  switch (f) {
    case CHF_FAULT_SHORT: return "length";
    case CHF_FAULT_MAGIC: return "magic";
    case CHF_FAULT_VERSION: return "version";
    case CHF_FAULT_CRC: return "crc";
    default: return "entry";
  }
}

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
// As the hop filter: a temporary file next to the old one, checked, then renamed over it. A leftover temporary file
// is an unfinished save and is removed at boot. FILE_O_WRITE appends, so the temporary file starts empty.
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
  fs->remove(PTF_TMP);
  if (fs->exists(PTF_TMP)) return false;
  File file = fs->open(PTF_TMP, FILE_O_WRITE);
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  if (ok) {
    File chk = fs->open(PTF_TMP);
    ok = chk && (size_t)chk.size() == n;
    if (chk) chk.close();
  }
  if (ok) ok = fs->rename(PTF_TMP, PTF_PATH);
  if (!ok) fs->remove(PTF_TMP);
  return ok;
}
#else
// ESP32 and RP2040 open the file for writing the way CommonCLI::savePrefs does (the file is replaced).
bool writeFile(FILESYSTEM* fs, const uint8_t* buf, size_t n) {
#if defined(RP2040_PLATFORM)
  File file = fs->open(PTF_PATH, "w");
#else
  File file = fs->open(PTF_PATH, "w", true);
#endif
  if (!file) return false;
  bool ok = file.write(buf, n) == n;
  file.close();
  return ok;
}
#endif

bool saveFile(FILESYSTEM* fs) {
  uint8_t buf[PTF_FILE_SIZE];
  size_t n = filter.save(buf);
  return writeFile(fs, buf, n);
}

}  // namespace

namespace pathfilter_node {

void begin(FILESYSTEM* fs) {
  filter.begin();
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(PTF_TMP);   // an unfinished save: never read
#endif
  if (!fs->exists(PTF_PATH)) return;
  uint8_t buf[PTF_FILE_SIZE + 1];
  size_t n = 0;
#if defined(RP2040_PLATFORM)
  File file = fs->open(PTF_PATH, "r");
#else
  File file = fs->open(PTF_PATH);
#endif
  if (file) {
    int r = file.read(buf, sizeof(buf));   // one byte more than the file holds: a longer file fails the length check
    n = r > 0 ? (size_t)r : 0;             // a read error is an empty file, not a huge length
    file.close();
  }
  uint8_t fault = filter.load(buf, n);
  if (fault != CHF_OK) { Serial.print("pathfilter: file damaged ("); Serial.print(faultName(fault)); Serial.println("), path1 filter off"); }
}

bool blocksForward(const mesh::Packet* packet) {
  return filter.blocksForward(packet, chfilter_node::mainOn());
}

bool command(FILESYSTEM* fs, const char* cmd, char* reply) {
  bool changed;
  if (!filter.command(cmd, chfilter_node::mainOn(), reply, &changed)) return false;
  if (changed && !saveFile(fs))
    snprintf(reply, CHF_REPLY_MAX + 1, "Err - not saved (flash write failed), the change holds until reboot");
  return true;
}

void appendState(const char* cmd, char* reply) {
  if (strcmp(cmd, "get filter") != 0) return;
  filter.appendState(reply, CHF_REPLY_MAX + 1);
}

void clearStats() {
  filter.resetCounters();
}

}
