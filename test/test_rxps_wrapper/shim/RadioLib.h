#pragma once
// Host shim of RadioLib: a PhysicalLayer that only records the calls the wrapper makes, in order.
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>
#include "Arduino.h"

#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_UNSUPPORTED (-1001)
#define RADIOLIB_ERR_INVALID_SLEEP_PERIOD (-708)
#define RADIOLIB_ERR_LORA_HEADER_DAMAGED (-1002)
#define RADIOLIB_CHANNEL_FREE (-1003)
#define RADIOLIB_LORA_DETECTED (-1004)

typedef uint32_t RadioLibIrqFlags_t;
typedef uint32_t RadioLibTime_t;
enum RadioLibIrqType_t {
  RADIOLIB_IRQ_RX_DONE = 0, RADIOLIB_IRQ_TIMEOUT, RADIOLIB_IRQ_CRC_ERR, RADIOLIB_IRQ_HEADER_ERR,
  RADIOLIB_IRQ_PREAMBLE_DETECTED
};
#define RADIOLIB_IRQ_RX_DEFAULT_FLAGS ((1UL << RADIOLIB_IRQ_RX_DONE) | (1UL << RADIOLIB_IRQ_CRC_ERR))
#define RADIOLIB_IRQ_RX_DEFAULT_MASK  (1UL << RADIOLIB_IRQ_RX_DONE)

class PhysicalLayer {
public:
  std::vector<std::string> log;
  void (*isr)(void) = nullptr;
  bool rx_done = true;          // what checkIrq(RX_DONE) reports
  size_t pkt_len = 8;
  float rssi = -90, snr = 5;

  void clear() { log.clear(); }
  void setPacketReceivedAction(void (*func)(void)) { isr = func; }
  int16_t setPreambleLength(uint16_t) { return 0; }
  int16_t standby() { log.push_back("standby"); return 0; }
  int16_t sleep() { log.push_back("sleep"); return 0; }
  int16_t startReceive() { log.push_back("startReceive"); return 0; }
  size_t getPacketLength() { log.push_back("getPacketLength"); return pkt_len; }
  int16_t readData(uint8_t* data, size_t len) { log.push_back("readData"); std::memset(data, 0x5a, len); return 0; }
  float getRSSI() { log.push_back("getRSSI"); return rssi; }
  float getSNR() { log.push_back("getSNR"); return snr; }
  int16_t checkIrq(RadioLibIrqType_t) { log.push_back("checkIrq"); return rx_done ? 1 : 0; }
  int16_t startTransmit(uint8_t*, size_t) { log.push_back("startTransmit"); return 0; }
  int16_t finishTransmit() { log.push_back("finishTransmit"); return 0; }
  int16_t scanChannel() { log.push_back("scanChannel"); return RADIOLIB_CHANNEL_FREE; }
  int16_t setOutputPower(int8_t) { log.push_back("setOutputPower"); return 0; }
  RadioLibTime_t getTimeOnAir(size_t len) { return len * 1000; }
  uint8_t randomByte() { return 4; }
  int32_t random(int32_t max) { return max / 2; }
};
