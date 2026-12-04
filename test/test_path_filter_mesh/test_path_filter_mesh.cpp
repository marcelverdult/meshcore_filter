// Host tests of where the path1 filter acts (docs/path1_filter.md): it only stops the
// forwarding of a flood with 1 byte path hashes, the node still processes the packet itself. The tests run the real
// Mesh::onRecvPacket (src/Mesh.cpp) with a test node whose allowPacketForward and filterRecvFloodPacket do what
// examples/simple_repeater/MyMesh.cpp does with the filters, built on the real PathFilter and HopFilter classes.
//
// What this proves and what it does not: Mesh's own order (local handling, then the forwarding question, direct packets
// asked as well) and the filter rule are real code here. The two lines in MyMesh.cpp that call the filter (allowPacketForward,
// filterRecvFloodPacket) are copied into this test node by hand; MyMesh itself does not build on the host.
#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <vector>

#include "Dispatcher.cpp"
#include "Mesh.cpp"

#include "helpers/pathfilter/PathFilter.h"
#include "helpers/hopfilter/HopFilter.h"

namespace mesh {

Identity::Identity() { memset(pub_key, 0, sizeof(pub_key)); }
bool Identity::verify(const uint8_t*, const uint8_t*, int) const { return true; }   // the advert's signature is no subject here
LocalIdentity::LocalIdentity() : Identity() { memset(prv_key, 0, sizeof(prv_key)); }
void LocalIdentity::sign(uint8_t* sig, const uint8_t*, int) const { memset(sig, 0, SIGNATURE_SIZE); }
void LocalIdentity::calcSharedSecret(uint8_t* secret, const uint8_t*) const { memset(secret, 0, PUB_KEY_SIZE); }

}  // namespace mesh

namespace {

class DummyRadio : public mesh::Radio {
public:
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 10; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class DummyMillisecondClock : public mesh::MillisecondClock {
public:
  unsigned long getMillis() override { return 1000; }
};

class DummyRNG : public mesh::RNG {
public:
  void random(uint8_t* dest, size_t len) override { memset(dest, 0x42, len); }
};

class DummyRTCClock : public mesh::RTCClock {
  uint32_t _now = 1700000000;
public:
  uint32_t getCurrentTime() override { return _now; }
  void setCurrentTime(uint32_t time) override { _now = time; }
};

class DummyPacketManager : public mesh::PacketManager {
public:
  mesh::Packet* allocNew() override { return nullptr; }
  void free(mesh::Packet*) override {}
  void queueOutbound(mesh::Packet*, uint8_t, uint32_t) override {}
  mesh::Packet* getNextOutbound(uint32_t) override { return nullptr; }
  int getOutboundCount(uint32_t) const override { return 0; }
  int getOutboundTotal() const override { return 0; }
  int getFreeCount() const override { return 16; }
  mesh::Packet* getOutboundByIdx(int) override { return nullptr; }
  mesh::Packet* removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(mesh::Packet*, uint32_t) override {}
  mesh::Packet* getNextInbound(uint32_t) override { return nullptr; }
};

class CountingTables : public mesh::MeshTables {
public:
  int marked = 0;
  bool wasSeen(const mesh::Packet*) override { return false; }
  void markSeen(const mesh::Packet*) override { marked++; }
  void clear(const mesh::Packet*) override {}
};

const uint8_t SELF_HASH = 0x42;

// The repeater as MyMesh.cpp wires the filters: the hop filter in filterRecvFloodPacket (a hit drops the packet whole), the
// path1 filter in allowPacketForward (a hit only stops the repeat).
class TestNode : public mesh::Mesh {
public:
  int adverts = 0;
  int acks = 0;
  int traces = 0;
  bool main_on = true;
  PathFilter path1;
  HopFilter hop;
  int forward_asked = 0;      // allowPacketForward calls, flood or direct

  TestNode(mesh::Radio& r, mesh::MillisecondClock& m, mesh::RNG& g, mesh::RTCClock& c, mesh::PacketManager& p, mesh::MeshTables& t)
      : Mesh(r, m, g, c, p, t) {
    self_id.pub_key[0] = SELF_HASH;
    path1.begin();
    hop.begin();
  }

  void filterOn() {
    bool changed;
    char reply[CHF_REPLY_MAX + 1];
    ASSERT_TRUE(path1.command("filter path1 on", main_on, reply, &changed));
  }

  void onAdvertRecv(mesh::Packet*, const mesh::Identity&, uint32_t, const uint8_t*, size_t) override { adverts++; }
  void onAckRecv(mesh::Packet*, uint32_t) override { acks++; }
  void onTraceRecv(mesh::Packet*, uint32_t, uint32_t, uint8_t, const uint8_t*, const uint8_t*, uint8_t) override { traces++; }

  bool filterRecvFloodPacket(mesh::Packet* packet) override {
    return hop.dropsPacket(packet);
  }

  bool allowPacketForward(const mesh::Packet* packet) override {
    forward_asked++;
    if (packet->isRouteFlood() && path1.blocksForward(packet, main_on)) return false;
    return true;
  }

  mesh::DispatcherAction recv(mesh::Packet* p) { return onRecvPacket(p); }
};

// The wrong place, as the first version had it: the path1 filter in filterRecvFloodPacket.
class MisplacedNode : public TestNode {
public:
  using TestNode::TestNode;
  bool filterRecvFloodPacket(mesh::Packet* packet) override {
    if (TestNode::filterRecvFloodPacket(packet)) return true;
    return path1.blocksForward(packet, main_on);
  }
  bool allowPacketForward(const mesh::Packet*) override { return true; }
};

template <class N>
struct Fixture {
  DummyRadio radio;
  DummyMillisecondClock ms;
  DummyRNG rng;
  DummyRTCClock rtc;
  DummyPacketManager mgr;
  CountingTables tables;
  N node{radio, ms, rng, rtc, mgr, tables};
};

mesh::Packet flood(uint8_t type, uint8_t size, uint8_t count) {
  mesh::Packet p;
  p.header = ROUTE_TYPE_FLOOD | (type << PH_TYPE_SHIFT);
  p.setPathHashSizeAndCount(size, count);
  for (int i = 0; i < count * size; i++) p.path[i] = (uint8_t)(0x10 + i);
  return p;
}

// a flood advert of another node, to be processed by this one
mesh::Packet advert(uint8_t size, uint8_t count) {
  mesh::Packet p = flood(PAYLOAD_TYPE_ADVERT, size, count);
  memset(p.payload, 0, sizeof(p.payload));
  p.payload[0] = 0x77;   // the other node's key: not ours
  p.payload_len = PUB_KEY_SIZE + 4 + SIGNATURE_SIZE;
  return p;
}

mesh::Packet ack(uint8_t size, uint8_t count) {
  mesh::Packet p = flood(PAYLOAD_TYPE_ACK, size, count);
  memset(p.payload, 0x5a, 4);
  p.payload_len = 4;
  return p;
}

const mesh::DispatcherAction RELEASE = ACTION_RELEASE;

bool forwarded(mesh::DispatcherAction a) { return a != RELEASE; }

}  // namespace

// ------------------------------------------------------------------------------------------------------------------
// the new effect: not forwarded, but processed

TEST(PathFilterMesh, AdvertWithOneByteHashesIsProcessedAndMarkedSeenButNotForwarded) {
  Fixture<TestNode> fx;
  fx.node.filterOn();
  mesh::Packet p = advert(1, 2);
  EXPECT_FALSE(forwarded(fx.node.recv(&p)));
  EXPECT_EQ(fx.node.adverts, 1);       // the node took the advert in
  EXPECT_EQ(fx.tables.marked, 1);      // and knows it as seen
  EXPECT_EQ(fx.node.path1.blocked(), 1u);
  EXPECT_EQ(fx.node.forward_asked, 1);
}

TEST(PathFilterMesh, FloodAckWithOneByteHashesIsProcessedButNotForwarded) {
  Fixture<TestNode> fx;
  fx.node.filterOn();
  mesh::Packet p = ack(1, 0);   // heard straight from the sender: zero hops, still a flood with size 1
  EXPECT_FALSE(forwarded(fx.node.recv(&p)));
  EXPECT_EQ(fx.node.acks, 1);
  EXPECT_EQ(fx.node.path1.blocked(), 1u);
}

TEST(PathFilterMesh, TheSamePacketsAreForwardedWhenTheFilterIsOffOrTheMainSwitchIsOff) {
  {
    Fixture<TestNode> fx;   // own switch off (factory)
    mesh::Packet p = advert(1, 2);
    EXPECT_TRUE(forwarded(fx.node.recv(&p)));
    EXPECT_EQ(fx.node.adverts, 1);
    EXPECT_EQ(fx.node.path1.blocked(), 0u);
  }
  {
    Fixture<TestNode> fx;
    fx.node.filterOn();
    fx.node.main_on = false;
    mesh::Packet p = advert(1, 2);
    EXPECT_TRUE(forwarded(fx.node.recv(&p)));
    EXPECT_EQ(fx.node.path1.blocked(), 0u);
  }
}

TEST(PathFilterMesh, TwoAndThreeByteHashesAreForwardedAsBefore) {
  for (uint8_t size = 2; size <= 3; size++) {
    Fixture<TestNode> fx;
    fx.node.filterOn();
    mesh::Packet p = advert(size, 2);
    EXPECT_TRUE(forwarded(fx.node.recv(&p))) << (int)size;
    EXPECT_EQ(fx.node.adverts, 1);
    EXPECT_EQ(fx.node.path1.blocked(), 0u);
  }
}

// ------------------------------------------------------------------------------------------------------------------
// direct packets: asked by Mesh as well, never touched

TEST(PathFilterMesh, DirectPacketsAreAskedAndNeverBlocked) {
  Fixture<TestNode> fx;
  fx.node.filterOn();
  // a direct text message whose next hop is this node (Mesh.cpp, direct branch)
  auto direct = [](uint8_t route) {   // Mesh takes this node off the path of a packet it forwards: a new packet each time
    mesh::Packet d;
    d.header = route | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
    d.setPathHashSizeAndCount(1, 1);
    d.path[0] = SELF_HASH;
    d.payload_len = 20;
    return d;
  };
  mesh::Packet d = direct(ROUTE_TYPE_DIRECT);
  EXPECT_TRUE(forwarded(fx.node.recv(&d)));
  EXPECT_EQ(fx.node.forward_asked, 1);   // allowPacketForward is asked for a direct packet, so the filter has to look at the route itself
  // the same as a transport direct packet
  mesh::Packet t = direct(ROUTE_TYPE_TRANSPORT_DIRECT);
  EXPECT_TRUE(forwarded(fx.node.recv(&t)));
  // a direct trace with one byte hashes on its way (Mesh.cpp, trace branch)
  mesh::Packet tr;
  tr.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);
  tr.setPathHashSizeAndCount(1, 0);
  memset(tr.payload, 0, 9);          // tag 4, auth 4, flags 0 = one byte hashes
  tr.payload[9] = SELF_HASH;
  tr.payload_len = 10;
  EXPECT_TRUE(forwarded(fx.node.recv(&tr)));
  EXPECT_EQ(fx.node.traces, 0);          // not at the end of its path yet
  EXPECT_EQ(fx.node.forward_asked, 3);
  EXPECT_EQ(fx.node.path1.blocked(), 0u);
}

// ------------------------------------------------------------------------------------------------------------------
// a channel flood is no exception, hop filter unchanged

TEST(PathFilterMesh, AChannelFloodWithOneByteHashesIsNotForwardedEither) {
  Fixture<TestNode> fx;
  fx.node.filterOn();
  mesh::Packet p = flood(PAYLOAD_TYPE_GRP_DATA, 1, 1);
  p.payload_len = 20;
  EXPECT_FALSE(forwarded(fx.node.recv(&p)));
  EXPECT_EQ(fx.node.path1.blocked(), 1u);
}

TEST(PathFilterMesh, TheHopFilterStillDropsWholeNothingIsProcessedNothingMarked) {
  Fixture<TestNode> fx;
  bool changed;
  char reply[CHF_REPLY_MAX + 1];
  ASSERT_TRUE(fx.node.hop.command("filter hop add 101010", reply, &changed, nullptr, nullptr, nullptr));
  ASSERT_TRUE(changed) << reply;
  fx.node.filterOn();
  mesh::Packet p = advert(1, 3);   // a rule of 3 bytes hits three one-byte hops 10 10 10 at the end
  p.path[0] = 0x10; p.path[1] = 0x10; p.path[2] = 0x10;
  EXPECT_FALSE(forwarded(fx.node.recv(&p)));
  EXPECT_EQ(fx.node.adverts, 0);        // dropped whole: not processed
  EXPECT_EQ(fx.tables.marked, 0);       // not seen
  EXPECT_EQ(fx.node.forward_asked, 0);  // Mesh never asked
  EXPECT_EQ(fx.node.path1.blocked(), 0u);
}

// ------------------------------------------------------------------------------------------------------------------
// the contrast: the filter in the wrong place loses the local processing, these tests see it

TEST(PathFilterMesh, TheFilterInFilterRecvFloodPacketWouldLoseTheLocalProcessing) {
  Fixture<MisplacedNode> fx;
  fx.node.filterOn();
  mesh::Packet p = advert(1, 2);
  EXPECT_FALSE(forwarded(fx.node.recv(&p)));
  EXPECT_EQ(fx.node.adverts, 0);   // the first version: the advert is gone for the node itself
  EXPECT_EQ(fx.tables.marked, 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  if (RUN_ALL_TESTS()) return 1;
  return 0;
}
