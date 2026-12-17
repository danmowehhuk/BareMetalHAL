// Checks BareMetalHAL's EEPROM category: updating a byte returns while
// the write is still in progress, an update to the value already there
// starts no write, bytes read back as written, and addresses past the
// end are refused. Each test first writes a value other than the one it
// checks, so it also passes when the EEPROM holds an earlier run's values.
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
  // A byte takes about 3.3 ms; this allows for the RC oscillator's
  // tolerance and the simulator's timing.
  const uint32_t WRITE_TIMEOUT_MS = 10;
  const uint8_t BLOCK_LENGTH = 16;

  bool allPassed = true;

  void report(const FlashStr* name, bool passed) {
    Uart0::print(F("  "));
    Uart0::print(name);
    Uart0::println(passed ? F(" PASSED") : F(" FAILED"));
    allPassed = allPassed && passed;
  }

  // Returns true if the write in progress ends within WRITE_TIMEOUT_MS.
  bool waitUntilReady() {
    uint32_t start = millis();
    while (!eepromIsReady() && millis() - start <= WRITE_TIMEOUT_MS) {
    }
    return eepromIsReady();
  }

  uint8_t blockByte(uint8_t i) {
    return static_cast<uint8_t>(0x10 + i * 7);
  }

  void testUpdateDoesNotWait() {
    bool passed = waitUntilReady() && eepromUpdate(BASE, 0x00) && waitUntilReady();
    passed = passed && eepromUpdate(BASE, 0xA5);
    // Still writing: the update returned without waiting for it.
    passed = passed && !eepromIsReady();
    passed = passed && waitUntilReady() && eepromRead(BASE) == 0xA5;
    report(F("Update returns while the byte is written"), passed);
  }

  void testUpdateSameValueWritesNothing() {
    bool passed = eepromUpdate(BASE, 0x3C) && waitUntilReady() && eepromRead(BASE) == 0x3C;
    passed = passed && eepromUpdate(BASE, 0x3C) && eepromIsReady();
    report(F("Updating to the same value starts no write"), passed);
  }

  void testReadBlock() {
    bool passed = true;
    // Each update waits for the one before it.
    for (uint8_t i = 0; i < BLOCK_LENGTH; i++) {
      passed = passed && eepromUpdate(BASE + 1 + i, static_cast<uint8_t>(~blockByte(i)));
    }
    passed = passed && waitUntilReady();
    for (uint8_t i = 0; i < BLOCK_LENGTH; i++) {
      passed = passed && eepromUpdate(BASE + 1 + i, blockByte(i));
    }
    // The last byte is still being written, and reading waits for it.
    passed = passed && !eepromIsReady();
    uint8_t block[BLOCK_LENGTH];
    passed = passed && eepromReadBlock(BASE + 1, block, BLOCK_LENGTH);
    for (uint8_t i = 0; i < BLOCK_LENGTH; i++) {
      passed = passed && block[i] == blockByte(i);
    }
    report(F("A block reads back as written"), passed);
  }

  void testLastByte() {
    bool passed = eepromUpdate(EEPROM_SIZE - 1, 0x00) && waitUntilReady();
    passed = passed && eepromUpdate(EEPROM_SIZE - 1, 0x5A) && waitUntilReady();
    passed = passed && eepromRead(EEPROM_SIZE - 1) == 0x5A;
    uint8_t block[2] = {};
    passed = passed && eepromReadBlock(EEPROM_SIZE - 2, block, 2) && block[1] == 0x5A;
    report(F("The last byte is writable"), passed);
  }

  void testPastTheEndRefused() {
    // The hardware ignores the top address bits, so EEPROM_SIZE + BASE
    // would land on BASE, which testUpdateSameValueWritesNothing left
    // holding a byte that isn't EEPROM_ERASED.
    uint8_t known = eepromRead(BASE);
    bool passed = known != EEPROM_ERASED;
    passed = passed && !eepromUpdate(EEPROM_SIZE + BASE, static_cast<uint8_t>(known + 1));
    passed = passed && eepromIsReady() && eepromRead(BASE) == known;
    passed = passed && eepromRead(EEPROM_SIZE + BASE) == EEPROM_ERASED;
    uint8_t block[4] = { 1, 2, 3, 4 };
    passed = passed && !eepromReadBlock(EEPROM_SIZE - 2, block, 4) && block[0] == 1;
    // address + length wraps past 0xFFFF to a small number.
    passed = passed && !eepromReadBlock(0xFFF0, block, 0x20) && block[0] == 1;
    passed = passed && !eepromReadBlock(0, nullptr, 1);
    report(F("Addresses past the end are refused"), passed);
  }

}

int main() {
  Uart0::begin(9600);
  timingInit();
  Uart0::println(F("Running test suite..."));
  testUpdateDoesNotWait();
  testUpdateSameValueWritesNothing();
  testReadBlock();
  testLastByte();
  testPastTheEndRefused();
  Uart0::println(allPassed ? F("All tests passed!") : F("Test suite failed!"));
  while (true) {
  }
}
