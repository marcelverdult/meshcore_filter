// Host test of RadioLibWrapper (the real RadioLibWrappers.cpp) against a recording fake radio:
//  - RXPS off makes exactly the radio calls the wrapper made before RXPS existed
//  - RXPS on arms the duty cycle, stops it before everything that needs standby, reads packets on RX_DONE only
//  - the TCXO start-up delay is the fast one only while RXPS is on
#include <gtest/gtest.h>
#include <initializer_list>
#include <string>
#include <vector>
#include "helpers/radiolib/RadioLibWrappers.h"

namespace {

typedef std::vector<std::string> Calls;

class TestBoard : public mesh::MainBoard {
public:
  uint16_t getBattMilliVolts() override { return 4000; }
  const char* getManufacturerName() const override { return "test"; }
  void reboot() override { }
  uint8_t getStartupReason() const override { return BD_STARTUP_NORMAL; }
};

class TestWrapper : public RadioLibWrapper {
public:
  PhysicalLayer* fake;
  bool receiving = false;       // what isReceivingPacket() reports
  bool busy = false;            // BUSY pin while the chip sleeps in the duty cycle
  int16_t arm_err = RADIOLIB_ERR_NONE;
  int rssi_probes = 0;
  std::vector<bool> tcxo_calls; // applyTcxoDelay(fast) arguments

  TestWrapper(PhysicalLayer& r, mesh::MainBoard& b) : RadioLibWrapper(r, b), fake(&r) { }

  bool supportsRxPowerSaving() const override { return true; }
  bool isReceivingPacket() override { return _rx_ps_armed && busy ? false : receiving; }
  bool isChipBusy() override { return busy; }
  void setParams(float, float, uint8_t, uint8_t) override { prepareForRadioConfig(); }
  float getCurrentRSSI() override { rssi_probes++; return -110; }

  int16_t armDutyCycle(RadioLibIrqFlags_t, RadioLibIrqFlags_t, uint32_t* rx, uint32_t* sl) override {
    fake->log.push_back("arm");
    *rx = _rx_ps_rx_us;
    *sl = _rx_ps_sleep_us;
    return arm_err;
  }
  int16_t stopDutyCycleHardware() override { fake->log.push_back("stopDutyCycle"); return RADIOLIB_ERR_NONE; }
  int16_t applyTcxoDelay(bool fast) override { tcxo_calls.push_back(fast); return RADIOLIB_ERR_NONE; }

  bool armed() const { return _rx_ps_armed; }
  void doIdle() { idle(); }
};

struct Fixture : public ::testing::Test {
  PhysicalLayer radio;
  TestBoard board;
  TestWrapper w{radio, board};
  uint8_t buf[256];

  void SetUp() override {
    g_mock_millis = 100000;
    w.begin();
  }
  // a DIO1 interrupt: packet received (or any duty-cycle IRQ)
  void irq() { ASSERT_NE(radio.isr, nullptr); radio.isr(); }
  void expect(std::initializer_list<const char*> want) {
    Calls w2(want.begin(), want.end());
    EXPECT_EQ(radio.log, w2);
    radio.clear();
  }
  void enable() {
    ASSERT_TRUE(w.setRxPowerSaving(true, 65625, 60000));
    w.recvRaw(buf, sizeof(buf));   // restarts the receiver in the new mode
    radio.clear();
  }
};

// ---- RXPS off: the radio sees what it saw before RXPS ----

TEST_F(Fixture, OffReceiveSequenceIsStock) {
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 0);
  expect({"startReceive"});
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 0);   // already in RX
  expect({});
  EXPECT_TRUE(w.isInRecvMode());

  irq();
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 8);
  expect({"getPacketLength", "readData", "startReceive"});   // no checkIrq, no metrics cache, no standby
  EXPECT_EQ(w.getPacketsRecv(), 1u);

  w.getLastRSSI();
  w.getLastSNR();
  expect({"getRSSI", "getSNR"});   // read from the radio as before
}

TEST_F(Fixture, OffIdleSendAndAgcAreStock) {
  w.recvRaw(buf, sizeof(buf));
  radio.clear();

  EXPECT_TRUE(w.startSendRaw(buf, 4));
  expect({"startTransmit"});
  EXPECT_FALSE(w.isInRecvMode());
  w.onSendFinished();
  expect({"finishTransmit"});
  w.recvRaw(buf, sizeof(buf));
  expect({"startReceive"});

  w.resetAGC();
  expect({"sleep"});             // doResetAGC(), no startReceive until recvRaw()
  w.recvRaw(buf, sizeof(buf));
  expect({"startReceive"});

  w.setTxPower(1);
  expect({"setOutputPower"});
  w.powerOff();
  expect({"sleep"});
}

TEST_F(Fixture, OffNoiseFloorSamplingIsStock) {
  w.recvRaw(buf, sizeof(buf));
  radio.clear();
  w.loop();
  EXPECT_EQ(w.rssi_probes, 1);   // one sample per loop(), as before
  for (int i = 0; i < 70; i++) w.loop();
  EXPECT_EQ(w.getNoiseFloor(), -110);
  expect({});                    // sampling never touches the radio through the wrapper
}

TEST_F(Fixture, OffRxpsCallsChangeNothing) {
  w.recvRaw(buf, sizeof(buf));
  radio.clear();

  EXPECT_TRUE(w.setRxPowerSaving(false, 65625, 60000));   // still off
  EXPECT_TRUE(w.isInRecvMode());                          // no restart requested
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 0);
  expect({});
  EXPECT_TRUE(w.tcxo_calls.empty());                      // TCXO untouched
  EXPECT_FALSE(w.armed());
}

// ---- RXPS on ----

TEST_F(Fixture, EnableArmsDutyCycleAndSetsFastTcxo) {
  w.recvRaw(buf, sizeof(buf));
  radio.clear();
  ASSERT_TRUE(w.setRxPowerSaving(true, 65625, 60000));
  ASSERT_EQ(w.tcxo_calls.size(), 1u);
  EXPECT_TRUE(w.tcxo_calls[0]);
  EXPECT_FALSE(w.isInRecvMode());   // restart requested
  w.recvRaw(buf, sizeof(buf));
  expect({"arm"});                  // duty cycle, not startReceive
  EXPECT_TRUE(w.armed());
  EXPECT_TRUE(w.isInRecvMode());
}

TEST_F(Fixture, RxpsRejectsBadPeriodsAndStaysOff) {
  w.recvRaw(buf, sizeof(buf));
  radio.clear();
  EXPECT_FALSE(w.setRxPowerSaving(true, 10, 60000));
  EXPECT_TRUE(w.tcxo_calls.empty());
  EXPECT_TRUE(w.isInRecvMode());    // no restart, still the stock receiver
  w.recvRaw(buf, sizeof(buf));
  expect({});
  EXPECT_EQ(w.getRxPowerSavingStatus().last_error, RX_POWERSAVING_ERR_TIMING);
}

TEST_F(Fixture, ArmedPacketReadOnRxDoneOnly) {
  enable();
  EXPECT_TRUE(w.armed());

  // duty cycle IRQ without a packet (RX timeout, false preamble): nothing read, duty cycle re-armed
  radio.rx_done = false;
  irq();
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 0);
  expect({"checkIrq", "stopDutyCycle", "arm"});
  EXPECT_EQ(w.getPacketsRecv(), 0u);

  // real packet: stop, metrics taken from standby, read, re-arm
  radio.rx_done = true;
  irq();
  EXPECT_EQ(w.recvRaw(buf, sizeof(buf)), 8);
  expect({"checkIrq", "stopDutyCycle", "getPacketLength", "getSNR", "getRSSI", "readData", "arm"});
  EXPECT_EQ(w.getPacketsRecv(), 1u);

  // the radio is already back in the duty cycle: RSSI/SNR come from the copy, the radio is not asked
  radio.rssi = -1; radio.snr = -1;
  EXPECT_EQ(w.getLastRSSI(), -90);
  EXPECT_EQ(w.getLastSNR(), 5);
  expect({});
}

TEST_F(Fixture, ArmedStopsDutyCycleBeforeStandbyOnlyWork) {
  enable();
  w.recvRaw(buf, sizeof(buf));
  radio.clear();

  w.setParams(869.4625f, 62.5f, 7, 5);
  expect({"stopDutyCycle"});
  EXPECT_FALSE(w.armed());
  w.recvRaw(buf, sizeof(buf));
  expect({"arm"});

  EXPECT_TRUE(w.startSendRaw(buf, 4));
  expect({"stopDutyCycle", "startTransmit"});
  w.onSendFinished();
  radio.clear();
  w.recvRaw(buf, sizeof(buf));
  expect({"arm"});

  w.setTxPower(1);
  expect({"stopDutyCycle", "setOutputPower"});
  w.recvRaw(buf, sizeof(buf));
  radio.clear();

  w.powerOff();
  expect({"stopDutyCycle", "sleep"});
}

// resetAGC while the duty cycle runs: no radio call at all (no leaving the duty cycle, no sleep/calibrate sequence with
// its BUSY waits), the receiver stays armed and in RX, the noise floor and its calibration clock stay as they are.
TEST_F(Fixture, ArmedResetAgcTouchesNothing) {
  enable();
  w.recvRaw(buf, sizeof(buf));
  radio.clear();
  ASSERT_TRUE(w.armed());

  w.busy = true;                 // chip asleep in the duty cycle
  w.receiving = true;            // even a "receiving" probe must not matter: nothing is probed
  w.resetAGC();
  expect({});                    // neither stopDutyCycle nor sleep nor arm
  EXPECT_TRUE(w.armed());
  EXPECT_TRUE(w.isInRecvMode());
  w.busy = false;
  w.receiving = false;
  w.recvRaw(buf, sizeof(buf));
  expect({});                    // no restart pending: the duty cycle just goes on
}

TEST_F(Fixture, ArmedDoesNotSampleNoiseFloorOrProbeBusyChip) {
  enable();
  w.recvRaw(buf, sizeof(buf));
  radio.clear();
  w.busy = true;
  w.loop();
  EXPECT_EQ(w.rssi_probes, 0);      // no RSSI sample while the radio sleeps
  EXPECT_FALSE(w.isReceivingPacket());
}

// ---- disable ----

TEST_F(Fixture, DisableStopsDutyCycleAndRestoresTcxo) {
  enable();
  w.recvRaw(buf, sizeof(buf));
  radio.clear();

  EXPECT_TRUE(w.setRxPowerSaving(false, 65625, 60000));
  expect({"stopDutyCycle"});
  ASSERT_EQ(w.tcxo_calls.size(), 2u);
  EXPECT_TRUE(w.tcxo_calls[0]);
  EXPECT_FALSE(w.tcxo_calls[1]);                  // stock delay again
  w.recvRaw(buf, sizeof(buf));
  expect({"startReceive"});                       // plain stock RX
  w.getLastRSSI();
  expect({"getRSSI"});
}

TEST_F(Fixture, ArmFailureFallsBackToContinuousRx) {
  enable();
  w.arm_err = RADIOLIB_ERR_INVALID_SLEEP_PERIOD;
  w.setRxPowerSaving(true, 65625, 60000);
  w.recvRaw(buf, sizeof(buf));
  expect({"stopDutyCycle", "arm", "stopDutyCycle", "startReceive"});   // stop the old cycle, arm fails, fall back
  EXPECT_FALSE(w.armed());
  EXPECT_EQ(w.getRxPowerSavingStatus().arm_failures, 1u);
  EXPECT_EQ(w.getRxPowerSavingStatus().last_error, RADIOLIB_ERR_INVALID_SLEEP_PERIOD);
}

}  // namespace

// ---- a TCXO change while the chip transmits: S1 of the review. setTCXO() is standby + calibrate + 50 ms delay ----

TEST_F(Fixture, EnablingRxpsWhileTransmittingMustNotTouchTheTcxoOfTheTransmittingChip) {
  w.recvRaw(buf, sizeof(buf));
  ASSERT_TRUE(w.startSendRaw(buf, 4));                   // STATE_TX_WAIT
  radio.clear();
  EXPECT_TRUE(w.setRxPowerSaving(true, 65625, 60000));   // e.g. "set radio.rxps balanced" from the remote admin
  EXPECT_TRUE(w.tcxo_calls.empty()) << "applyTcxoDelay ran while STATE_TX_WAIT";
  w.loop();                                              // still transmitting: nothing happens
  EXPECT_TRUE(w.tcxo_calls.empty());
  expect({});
}

TEST_F(Fixture, EnablingRxpsWhileTransmittingIsDoneRightAfterTheSendIsOver) {
  w.recvRaw(buf, sizeof(buf));
  ASSERT_TRUE(w.startSendRaw(buf, 4));
  EXPECT_TRUE(w.setRxPowerSaving(true, 65625, 60000));
  w.onSendFinished();
  radio.clear();
  w.loop();                                              // the deferred step runs now
  ASSERT_EQ(1u, w.tcxo_calls.size());
  EXPECT_TRUE(w.tcxo_calls[0]);
  w.recvRaw(buf, sizeof(buf));
  expect({"arm"});                                       // and RXPS is armed, as if it had been set while idle
  EXPECT_TRUE(w.armed());
}

TEST_F(Fixture, DisablingRxpsWhileTransmittingKeepsTheFastTcxoUntilTheSendIsOver) {
  enable();
  ASSERT_EQ(1u, w.tcxo_calls.size());
  ASSERT_TRUE(w.startSendRaw(buf, 4));
  EXPECT_TRUE(w.setRxPowerSaving(false, 65625, 60000));
  EXPECT_EQ(1u, w.tcxo_calls.size()) << "stock TCXO delay set while STATE_TX_WAIT";
  w.onSendFinished();
  w.loop();
  ASSERT_EQ(2u, w.tcxo_calls.size());
  EXPECT_FALSE(w.tcxo_calls[1]);
  w.recvRaw(buf, sizeof(buf));
  EXPECT_FALSE(w.armed());
}

TEST_F(Fixture, TheLastCallWhileTransmittingWins) {
  w.recvRaw(buf, sizeof(buf));
  ASSERT_TRUE(w.startSendRaw(buf, 4));
  EXPECT_TRUE(w.setRxPowerSaving(true, 65625, 60000));
  EXPECT_TRUE(w.setRxPowerSaving(false, 65625, 60000));  // back to off before the send is over
  w.onSendFinished();
  w.loop();
  w.recvRaw(buf, sizeof(buf));
  EXPECT_TRUE(w.tcxo_calls.empty());                     // nothing to change
  EXPECT_FALSE(w.armed());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
