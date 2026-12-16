// Checks BareMetalHAL's EEPROM category: updating a byte returns while
// the write is still in progress, an update to the value already there
// starts no write, bytes read back as written, and addresses past the
// end are refused.
//
// Prints its results the way TestTool does, so a TestTool runner can
// read them (9600 baud):
//   Running test suite...
//     <name> PASSED | FAILED
//   All tests passed! | Test suite failed!

#include "BareMetalHAL.h"

using namespace BareMetalHAL;

static_assert(EEPROM_SIZE == 4096, "the ATmega2560 has 4 KB of EEPROM");

namespace {

  // Far from address 0, which other programs are likelier to use.
  const uint16_t BASE = 0x0F00;
  // The longest a byte takes to write is 3.4 ms; this allows for the
  // simulator's timing.
  const uint32_t WRITE_TIMEOUT_MS = 10;

  bool allPassed = true;

  void report(const char* name, bool passed) {
    Uart0::print("  ");
    Uart0::print(name);
    Uart0::println(passed ? " PASSED" : " FAILED");
    allPassed = allPassed && passed;
  }

  // Returns true if the write in progress ends within WRITE_TIMEOUT_MS.
  bool waitUntilReady() {
    uint32_t start = millis();
    while (!eepromIsReady() && millis() - start <= WRITE_TIMEOUT_MS) {
    }
    return eepromIsReady();
  }

  void testUpdateDoesNotWait() {
    bool passed = waitUntilReady() && eepromUpdate(BASE, 0x00) && waitUntilReady();
    passed = passed && eepromUpdate(BASE, 0xA5);
    // Still writing: the update returned without waiting for it.
    passed = passed && !eepromIsReady();
    passed = passed && waitUntilReady() && eepromRead(BASE) == 0xA5;
    report("Update returns while the byte is written", passed);
  }

  void testUpdateSameValueWritesNothing() {
    bool passed = eepromUpdate(BASE, 0x3C) && waitUntilReady();
    passed = passed && eepromUpdate(BASE, 0x3C) && eepromIsReady();
    report("Updating to the same value starts no write", passed);
  }

  void testReadBlock() {
    const uint8_t length = 16;
    bool passed = true;
    // Each update waits for the one before it.
    for (uint8_t i = 0; i < length; i++) {
      passed = passed && eepromUpdate(BASE + 1 + i, static_cast<uint8_t>(0x10 + i * 7));
    }
    uint8_t block[length];
    // Reading waits for the last write too.
    passed = passed && eepromReadBlock(BASE + 1, block, length);
    for (uint8_t i = 0; i < length; i++) {
      passed = passed && block[i] == static_cast<uint8_t>(0x10 + i * 7);
    }
    report("A block reads back as written", passed);
  }

  void testLastByte() {
    bool passed = eepromUpdate(EEPROM_SIZE - 1, 0x00) && waitUntilReady();
    passed = passed && eepromUpdate(EEPROM_SIZE - 1, 0x5A) && waitUntilReady();
    passed = passed && eepromRead(EEPROM_SIZE - 1) == 0x5A;
    uint8_t block[2] = {};
    passed = passed && eepromReadBlock(EEPROM_SIZE - 2, block, 2) && block[1] == 0x5A;
    report("The last byte is writable", passed);
  }

  void testPastTheEndRefused() {
    uint8_t first = eepromRead(0);
    bool passed = !eepromUpdate(EEPROM_SIZE, static_cast<uint8_t>(first + 1));
    // The hardware ignores the top address bits, so a write past the
    // end would land on address 0.
    passed = passed && eepromIsReady() && eepromRead(0) == first;
    passed = passed && eepromRead(EEPROM_SIZE) == 0xFF;
    uint8_t block[4] = { 1, 2, 3, 4 };
    passed = passed && !eepromReadBlock(EEPROM_SIZE - 2, block, 4) && block[0] == 1;
    passed = passed && !eepromReadBlock(0, nullptr, 1);
    report("Addresses past the end are refused", passed);
  }

}

int main() {
  Uart0::begin(9600);
  timingInit();
  Uart0::println("Running test suite...");
  testUpdateDoesNotWait();
  testUpdateSameValueWritesNothing();
  testReadBlock();
  testLastByte();
  testPastTheEndRefused();
  Uart0::println(allPassed ? "All tests passed!" : "Test suite failed!");
  while (true) {
  }
}
