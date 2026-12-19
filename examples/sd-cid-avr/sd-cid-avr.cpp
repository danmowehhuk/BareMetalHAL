// examples/sd-cid-avr/sd-cid-avr.cpp
//
// Real-hardware verification only - SimulIDE cannot simulate an SD
// card. Reads the card's CID register through disk_ioctl(MMC_GET_CID)
// and reports each check over UART in TestTool's format, then prints
// the CID so two cards can be compared.
//
// Needs a FAT-formatted card.
#include <stdlib.h>
#include <string.h>
#include <BareMetalHAL.h>
#include "avr/fatfs/diskio.h"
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

constexpr uint8_t CID_SIZE = 16;
// Where the CID's fields start (SD spec, CID register).
constexpr uint8_t CID_MID = 0;
constexpr uint8_t CID_PSN = 9;

bool allPassed = true;

void report(const char* name, bool passed) {
  Uart0::print("  ");
  Uart0::print(name);
  Uart0::println(passed ? " PASSED" : " FAILED");
  allPassed = allPassed && passed;
}

bool isAll(const uint8_t* bytes, uint8_t value) {
  bool all = true;
  for (uint8_t i = 0; i < CID_SIZE; i++) {
    all = all && bytes[i] == value;
  }
  return all;
}

void printHexByte(uint8_t b) {
  const char digits[] = "0123456789ABCDEF";
  Uart0::print(digits[b >> 4]);
  Uart0::print(digits[b & 0x0F]);
}

void printCid(const uint8_t* cid) {
  Uart0::print("CID: ");
  for (uint8_t i = 0; i < CID_SIZE; i++) {
    printHexByte(cid[i]);
  }
  Uart0::println("");
  Uart0::print("MID: ");
  printHexByte(cid[CID_MID]);
  Uart0::println("");
  uint32_t psn = 0;
  for (uint8_t i = 0; i < 4; i++) {
    psn = (psn << 8) | cid[CID_PSN + i];
  }
  char text[11];
  ultoa(psn, text, 10);
  Uart0::print("PSN: ");
  Uart0::println(text);
}

}  // namespace

int main() {
  Uart0::begin(9600);
  timingInit();
  // SS must be an output before spiBegin() makes the SPI peripheral
  // master, or it can drop back to slave.
  pinMode(SPI_SS, OUTPUT);
  spiBegin(SPI_SCK, SPI_MOSI, SPI_MISO);
  sdDiskSetCsPin(SD_CS);

  Uart0::println("Running test suite...");
  uint8_t first[CID_SIZE] = {};
  uint8_t second[CID_SIZE] = {};
  report("cid before mount", disk_ioctl(0, MMC_GET_CID, first) == RES_NOTRDY);

  FATFS fs;
  FRESULT res = f_mount(&fs, "", 1);
  if (res != FR_OK) {
    Uart0::print("f_mount: ");
    Uart0::println((int)res);
  }
  bool mounted = res == FR_OK;
  report("cid null buffer", mounted && disk_ioctl(0, MMC_GET_CID, nullptr) == RES_PARERR);
  bool read = mounted && disk_ioctl(0, MMC_GET_CID, first) == RES_OK;
  report("cid reads", read);
  report("cid not blank", read && !isAll(first, 0x00) && !isAll(first, 0xFF));
  report("cid same twice", read && disk_ioctl(0, MMC_GET_CID, second) == RES_OK
                               && memcmp(first, second, CID_SIZE) == 0);

  // Before the result line, which ends a test runner's capture.
  printCid(first);
  Uart0::println(allPassed ? "All tests passed!" : "Test suite failed!");
  while (true) {}
  return 0;
}
