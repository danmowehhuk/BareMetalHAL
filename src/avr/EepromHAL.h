#ifndef BAREMETALHAL_AVR_EEPROMHAL_H
#define BAREMETALHAL_AVR_EEPROMHAL_H

#include <stdint.h>
#include <avr/io.h>

// Only chips with EEPROM get these functions, so using them on one
// without fails at compile time. avr-libc defines E2END as 0 on those.
#if defined(E2END) && E2END > 0

#include <avr/eeprom.h>

// Writing a byte takes about 3.3 ms, timed by the RC oscillator.
// eepromUpdate() starts the write and returns, so a caller that polls
// eepromIsReady() first never waits. Every function that reads or writes
// a byte waits for a write in progress first; the hardware requires it. None of them may be called from both an ISR and
// the main program.
namespace BareMetalHAL {

constexpr uint16_t EEPROM_SIZE = E2END + 1;

// An erased byte's value.
constexpr uint8_t EEPROM_ERASED = 0xFF;

// Returns true if no write is in progress.
inline bool eepromIsReady() {
  return eeprom_is_ready();
}

// Reads a byte.
// Params:
//   address - 0 to EEPROM_SIZE - 1
// Returns the byte, or EEPROM_ERASED past the end.
inline uint8_t eepromRead(uint16_t address) {
  uint8_t value = EEPROM_ERASED;
  if (address < EEPROM_SIZE) {
    value = eeprom_read_byte(reinterpret_cast<const uint8_t*>(address));
  }
  return value;
}

// Reads bytes into dest.
// Params:
//   address - the first byte's address
//   dest    - gets length bytes
//   length  - how many bytes to read
// Returns false, reading nothing, for a null dest or a range that runs
// past the end.
inline bool eepromReadBlock(uint16_t address, void* dest, uint16_t length) {
  bool inRange = dest && address <= EEPROM_SIZE && length <= EEPROM_SIZE - address;
  if (inRange) {
    eeprom_read_block(dest, reinterpret_cast<const void*>(address), length);
  }
  return inRange;
}

// Starts writing a byte, unless it already holds value, and returns without
// waiting for the write to finish.
// Params:
//   address - 0 to EEPROM_SIZE - 1
//   value   - the byte
// Returns false, writing nothing, past the end. The hardware ignores the
// address's top bits, so such a write would land on another byte.
inline bool eepromUpdate(uint16_t address, uint8_t value) {
  bool inRange = address < EEPROM_SIZE;
  if (inRange) {
    eeprom_update_byte(reinterpret_cast<uint8_t*>(address), value);
  }
  return inRange;
}

}  // namespace BareMetalHAL

#endif  // E2END > 0

#endif
