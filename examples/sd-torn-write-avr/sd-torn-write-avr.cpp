// examples/sd-torn-write-avr/sd-torn-write-avr.cpp
//
// Real-hardware verification only - SimulIDE cannot simulate an SD
// card. Checks that a block write cut short by an MCU reset leaves the
// sector as it was.
//
// An MCU reset doesn't reset the card, which stays powered and keeps
// waiting for the rest of the 512-byte block. When the driver starts
// again, the bytes it clocks out (CMD0 packets, then 0xFF filler) can
// complete that block, and without CRC checking the card writes them.
//
// The check runs across two boots, keeping its state in EEPROM:
//   1. Writes TORN.DAT, 512 bytes of ORIGINAL, then starts a raw CMD24
//      to the file's sector, sends part of the block, and lets the
//      watchdog reset the MCU.
//   2. Mounts the card again and reads TORN.DAT back. PASS if the
//      sector still holds only ORIGINAL.
//
// Needs a FAT-formatted card it may write TORN.DAT to, and uses EEPROM
// bytes 0-5. Flash it and watch UART0: the result is printed about 2
// seconds after the reset.
#include <stdlib.h>
#include <string.h>
#include <avr/eeprom.h>
#include <avr/io.h>
#include <avr/wdt.h>
#include <BareMetalHAL.h>
#include "avr/fatfs/ff.h"
#include "avr/fatfs/sdcard.h"

using namespace BareMetalHAL;

namespace {

// This board's wiring: hardware SPI on PB1-PB3, the SD module's CS on
// PE6. Change SD_CS for your board.
constexpr uint8_t SPI_SS = pin(Port::B, 0);
constexpr uint8_t SPI_SCK = pin(Port::B, 1);
constexpr uint8_t SPI_MOSI = pin(Port::B, 2);
constexpr uint8_t SPI_MISO = pin(Port::B, 3);
constexpr uint8_t SD_CS = pin(Port::E, 6);

constexpr uint8_t ORIGINAL = 0x11;
constexpr uint8_t TORN = 0x22;
// How much of the block is sent before the reset.
constexpr uint16_t TORN_BYTES = 200;
constexpr uint16_t BLOCK_SIZE = 512;
// Long enough for a serial monitor that resets the board as it connects
// to do so before any card write starts.
constexpr uint16_t START_DELAY_MS = 2000;

constexpr uint8_t CMD24 = 24;
constexpr uint8_t CMD58 = 58;
constexpr uint8_t OCR_CCS = 0x40;  // in the OCR's first byte: block addressing

constexpr uint16_t MAGIC = 0x7041;

// Survives the reset: whether step 1 armed the check, and the sector.
struct TornState {
  uint16_t magic;
  uint32_t sector;
};
TornState EEMEM storedState;

const char FILENAME[] = "TORN.DAT";

uint8_t block[BLOCK_SIZE];

void printNumber(uint32_t value) {
  char text[11];
  ultoa(value, text, 10);
  Uart0::print(text);
}

// The command's CRC7, shifted left with the end bit set.
uint8_t commandCrc(const uint8_t* bytes, uint8_t count) {
  uint8_t crc = 0;
  for (uint8_t i = 0; i < count; i++) {
    uint8_t b = bytes[i];
    for (uint8_t bit = 0; bit < 8; bit++) {
      crc <<= 1;
      if ((b ^ crc) & 0x80) crc ^= 0x09;
      b <<= 1;
    }
  }
  return (crc << 1) | 1;
}

// Sends cmd with CS already low and returns its R1, or 0xFF.
uint8_t command(uint8_t cmd, uint32_t arg) {
  uint32_t start = millis();
  while (spiTransfer(0xFF) != 0xFF && millis() - start < 500) {}
  uint8_t packet[6] = { static_cast<uint8_t>(0x40 | cmd), static_cast<uint8_t>(arg >> 24),
                        static_cast<uint8_t>(arg >> 16), static_cast<uint8_t>(arg >> 8),
                        static_cast<uint8_t>(arg), 0 };
  packet[5] = commandCrc(packet, 5);
  for (uint8_t b : packet) spiTransfer(b);
  uint8_t r1 = 0xFF;
  for (uint8_t i = 0; i < 10 && (r1 & 0x80); i++) r1 = spiTransfer(0xFF);
  return r1;
}

void select() { digitalWrite(SD_CS, LOW); }

void deselect() {
  digitalWrite(SD_CS, HIGH);
  spiTransfer(0xFF);
}

// Reads whether the card addresses blocks, not bytes (CMD58's CCS bit),
// into blockAddressed. Returns false if CMD58 failed.
bool readAddressing(bool& blockAddressed) {
  select();
  uint8_t r1 = command(CMD58, 0);
  uint8_t ocr0 = spiTransfer(0xFF);
  for (uint8_t i = 0; i < 3; i++) spiTransfer(0xFF);
  deselect();
  blockAddressed = (ocr0 & OCR_CCS) != 0;
  return r1 == 0;
}

void disarm() {
  TornState cleared = { 0, 0 };
  eeprom_update_block(&cleared, &storedState, sizeof(cleared));
}

// Step 1: writes TORN.DAT, then resets partway through rewriting its sector.
void armAndTear() {
  delay(START_DELAY_MS);
  FATFS fs;
  FIL file;
  UINT written = 0;
  memset(block, ORIGINAL, BLOCK_SIZE);
  if (f_mount(&fs, "", 1) != FR_OK
      || f_open(&file, FILENAME, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
    Uart0::println("FAIL: couldn't write TORN.DAT");
    return;
  }
  f_write(&file, block, BLOCK_SIZE, &written);
  f_close(&file);
  if (written != BLOCK_SIZE || file.obj.sclust < 2) {
    Uart0::println("FAIL: couldn't write TORN.DAT");
    return;
  }
  uint32_t sector = fs.database + (file.obj.sclust - 2) * fs.csize;
  bool blockAddressed = false;
  if (!readAddressing(blockAddressed)) {
    Uart0::println("FAIL: CMD58 refused");
    return;
  }
  uint32_t address = blockAddressed ? sector : sector * BLOCK_SIZE;
  TornState state = { MAGIC, sector };
  eeprom_update_block(&state, &storedState, sizeof(state));

  Uart0::print("Tearing a write to sector ");
  printNumber(sector);
  Uart0::print("\r\n");
  select();
  if (command(CMD24, address) != 0) {
    deselect();
    disarm();
    Uart0::println("FAIL: CMD24 refused");
    return;
  }
  spiTransfer(0xFE);  // data start token
  for (uint16_t i = 0; i < TORN_BYTES; i++) spiTransfer(TORN);
  wdt_enable(WDTO_15MS);
  while (true) {}
}

// Step 2: reads TORN.DAT back after the reset.
void checkSector() {
  disarm();
  FATFS fs;
  FIL file;
  UINT read = 0;
  memset(block, 0, BLOCK_SIZE);
  if (f_mount(&fs, "", 1) != FR_OK || f_open(&file, FILENAME, FA_READ) != FR_OK) {
    Uart0::println("FAIL: couldn't read TORN.DAT");
    return;
  }
  f_read(&file, block, BLOCK_SIZE, &read);
  f_close(&file);
  uint16_t original = 0;
  uint16_t torn = 0;
  for (uint16_t i = 0; i < BLOCK_SIZE; i++) {
    if (block[i] == ORIGINAL) original++;
    if (block[i] == TORN) torn++;
  }
  Uart0::print("read=");
  printNumber(read);
  Uart0::print(" original=");
  printNumber(original);
  Uart0::print(" torn=");
  printNumber(torn);
  Uart0::print(" other=");
  printNumber(read - original - torn);
  Uart0::print("\r\n");
  if (read == BLOCK_SIZE && original == BLOCK_SIZE) {
    Uart0::println("PASS: the interrupted write left the sector unchanged");
  } else {
    Uart0::println("FAIL: the interrupted write changed the sector");
  }
}

}  // namespace

int main() {
  // WDRF keeps the watchdog on until it's cleared.
  MCUSR = 0;
  wdt_disable();
  Uart0::begin(9600);
  timingInit();
  // SS must be an output before spiBegin() makes the SPI peripheral
  // master, or it can drop back to slave.
  pinMode(SPI_SS, OUTPUT);
  spiBegin(SPI_SCK, SPI_MOSI, SPI_MISO);
  sdDiskSetCsPin(SD_CS);

  TornState state;
  eeprom_read_block(&state, &storedState, sizeof(state));
  if (state.magic == MAGIC) {
    checkSector();
  } else {
    armAndTear();
  }
  Uart0::println("Done.");
  while (true) {}
  return 0;
}
