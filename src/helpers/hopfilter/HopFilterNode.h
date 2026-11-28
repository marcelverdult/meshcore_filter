#pragma once

// The hop filter on the node: the one filter object and its file /hopfilter. The rules and commands are in
// HopFilter.h. MyMesh.cpp calls these functions and nothing else.

#include <stdint.h>
#include <Packet.h>
#include <helpers/CommonCLI.h>   // FILESYSTEM
#include "HopFilter.h"

namespace hopfilter_node {

/** At boot: read /hopfilter. No file: filter on, list empty. A damaged file: filter off, repeater starts, file stays. */
void begin(FILESYSTEM* fs);

/** filterRecvFloodPacket: true if this flood was heard from a repeater on the list and is not taken in. */
bool dropsPacket(const mesh::Packet* packet);

/**
 * The CLI. "filter hop add|del|list": true, reply holds the answer. "set filter on|off": the hop filter takes the
 * switch (and saves it), the return value is false so that the channel filter answers. Everything else: false.
 */
bool command(FILESYSTEM* fs, const char* cmd, char* reply, const uint8_t* self_key, HpNeighbourFn next, void* ctx);

/** "get filter": append the hop filter's state to the channel filter's reply (size: the reply buffer's size). */
void appendSummary(char* reply, size_t reply_size);

/** clear stats: the counters per entry. */
void clearStats();

}
