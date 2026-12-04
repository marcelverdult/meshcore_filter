#pragma once

// The channel filter on the node: the one filter object, its file /chfilter and the crypto. The rules and commands are
// in ChannelFilter.h. MyMesh.cpp calls these four functions and nothing else.

#include <stdint.h>
#include <Packet.h>
#include <helpers/CommonCLI.h>   // FILESYSTEM

namespace chfilter_node {

/** At boot: read /chfilter. No file: the factory list. A damaged file: filter off, repeater starts, file stays. */
void begin(FILESYSTEM* fs);

/** allowPacketForward: true if this flood of a channel on the list is not forwarded. Costs a MAC only for a hash match. */
bool dropsPacket(const mesh::Packet* packet);

/** The CLI: true if cmd is a filter command (filter ..., set filter ..., get filter) and reply holds the answer. */
bool command(FILESYSTEM* fs, const char* cmd, char* reply);

/** The main switch ("set filter on|off") as the channel filter holds it; the other filters ask it. A damaged file reads as off. */
bool mainOn();

/** clear stats: the counters per entry. */
void clearStats();

}
