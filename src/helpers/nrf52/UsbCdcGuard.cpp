// USB serial output must never stop the main loop (and with it the 30 s watchdog feed).
//
// Two ways a host that keeps the port open and does not read (a script, a hung terminal) stops loop():
//  1. Adafruit_USBD_CDC::write() spins in yield() while DTR is set and the 256 B TX FIFO is full, with no time limit.
//  2. The USB task ("usbd", priority above loop) never sleeps: the nRF5x port queues the same DMA start again and
//     again (usbd_defer_func) while its DMA flag stays set. Measured: 2.7 million calls in 30 s, loop() preempted
//     inside dcd_edpt_xfer() (OUT endpoint 0x01) and never scheduled again.
// In both cases no radio, no board.loop(), no watchdog feed: the node resets after 30 s.
//
// Both are replaced at link time (-Wl,--wrap=..., platformio.ini, nrf52_base), the core stays as it is:
// tud_cdc_n_write(): every Serial output ends here, called from the write loop. The Print::write overloads are
// virtual (the vtable of Adafruit_USBD_CDC points at them directly), so wrapping those would miss most callers.
//   - FIFO full: wait at most MC_USB_STALL_MS without progress (the caller yields between retries). A host
//     that drains the FIFO in time loses nothing.
//   - no progress in that time: state "stalled", the rest is dropped and the full length is returned, so the write
//     loop ends. While stalled every write is dropped at once, until the FIFO is empty again or the line state
//     (DTR) changes.
//   - DTR not set: the write loop never calls us, output is dropped there as before.
// usbd_defer_func(): calls from the USB task are limited to MC_USB_DEFER_PER_MS per tick, then that task sleeps
// one tick, so loop() runs and finishes what it started. Calls from interrupts and from loop() pass unchanged.
// The watchdog is not fed here: a node that stops for another reason must still reset.

#include <Arduino.h>
#include "tusb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "../MillisElapsed.h"

#ifndef MC_USB_DEFER_PER_MS
#define MC_USB_DEFER_PER_MS 8u
#endif

#ifndef MC_USB_STALL_MS
#define MC_USB_STALL_MS 5u
#endif

extern "C" {

uint32_t __real_tud_cdc_n_write(uint8_t itf, const void* buffer, uint32_t bufsize);
void __real_tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts);
void __real_usbd_defer_func(void (*func)(void*), void* param, bool in_isr);

static volatile bool usb_stalled;   // the host keeps the port open and does not drain the FIFO
static bool usb_waiting;            // the last write found the FIFO full
static uint32_t usb_wait_since;     // millis() of the last progress or of the first full FIFO

uint32_t __wrap_tud_cdc_n_write(uint8_t itf, const void* buffer, uint32_t bufsize) {
  if (usb_stalled) {
    if (tud_cdc_n_write_available(itf) < CFG_TUD_CDC_TX_BUFSIZE) return bufsize;   // still not drained: drop
    usb_stalled = false;
  }
  uint32_t n = __real_tud_cdc_n_write(itf, buffer, bufsize);
  if (n >= bufsize) { usb_waiting = false; return n; }
  uint32_t now = millis();
  if (n > 0 || !usb_waiting) {   // progress, or the FIFO just ran full: start the wait
    usb_waiting = true;
    usb_wait_since = now;
    return n;
  }
  if (millisElapsed(now, usb_wait_since) < MC_USB_STALL_MS) return n;   // also across the millis() wrap of nRF52
  usb_stalled = true;
  usb_waiting = false;
  return bufsize;   // drop the rest, the caller sees a complete write
}

// TinyUSB nRF5x port: while its DMA flag is set, the USB task queues the same DMA start again and again (usbd_defer_func).
// If the flag never clears (measured: 2.7 million calls in 30 s), that task, which runs above loop(), never sleeps, loop()
// starves and the watchdog resets the node. Calls from the USB task are limited to MC_USB_DEFER_PER_MS per tick, then it
// sleeps one tick; a stuck flag costs USB, not the node. Calls from interrupts and from loop() pass unchanged.
void __wrap_usbd_defer_func(void (*func)(void*), void* param, bool in_isr) {
  if (!in_isr && strcmp(pcTaskGetName(NULL), "usbd") == 0) {
    static uint32_t tick;
    static uint32_t n;
    uint32_t now = xTaskGetTickCount();
    if (now != tick) { tick = now; n = 0; }
    else if (++n > MC_USB_DEFER_PER_MS) vTaskDelay(1);
  }
  __real_usbd_defer_func(func, param, in_isr);
}

void __wrap_tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
  usb_stalled = false;   // DTR changed: the host is a new one
  usb_waiting = false;
  __real_tud_cdc_line_state_cb(itf, dtr, rts);
}

}
