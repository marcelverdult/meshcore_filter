#pragma once

// The path1 filter on the node: the one filter object and its file /pathfilter. The rule and the command are in
// PathFilter.h (docs/path1_filter.md). MyMesh.cpp calls these functions and nothing else.

#include <stdint.h>
#include <Packet.h>
#include <helpers/CommonCLI.h>   // FILESYSTEM

namespace pathfilter_node {

/** At boot: read /pathfilter. No file: off. A damaged file: off, repeater starts, file stays. */
void begin(FILESYSTEM* fs);

/** allowPacketForward: true if this flood carries 1 byte path hashes and the filter is on, so the node does not repeat it
 *  (it processes it itself as before). Direct packets: never. */
bool blocksForward(const mesh::Packet* packet);

/** The CLI: true if cmd is "filter path1 [on|off]" and reply holds the answer. */
bool command(FILESYSTEM* fs, const char* cmd, char* reply);

/** After the channel filter answered "get filter": the state of this filter is appended to reply (160 bytes buffer). */
void appendState(const char* cmd, char* reply);

/** clear stats: the counter. */
void clearStats();

}
