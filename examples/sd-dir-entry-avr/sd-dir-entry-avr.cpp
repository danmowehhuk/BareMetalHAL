// examples/sd-dir-entry-avr/sd-dir-entry-avr.cpp
//
// Real-hardware verification only - SimulIDE cannot simulate an SD
// card. Checks f_getclust() and f_unlink_entry() from ffext.h, using
// f_link() to make two entries share one cluster chain, as a rename cut
// short between its two directory writes leaves them.
//
// Needs a FAT-formatted card it may write the folder /DIRENT to. Prints
// each check's result over UART0 at 9600 baud.
#include <string.h>
#include <BareMetalHAL.h>
#include "avr/fatfs/ff.h"
#include "avr/fatfs/ffext.h"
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

// More than one cluster on most cards' small cluster sizes, and more than
// one sector on any.
constexpr uint16_t FILE_SIZE = 1500;

const char DIR_NAME[] = "/DIRENT";
const char FILE_A[] = "/DIRENT/A.DAT";
const char FILE_B[] = "/DIRENT/B.DAT";
const char SUBDIR_D[] = "/DIRENT/D";
const char SUBDIR_E[] = "/DIRENT/E";
const char FILE_DX[] = "/DIRENT/D/X.DAT";
const char EMPTY_1[] = "/DIRENT/EMPTY1.DAT";
const char EMPTY_2[] = "/DIRENT/EMPTY2.DAT";
const char MISSING[] = "/DIRENT/NOPE.DAT";

uint8_t failures = 0;

uint8_t patternByte(uint16_t i) {
  return static_cast<uint8_t>(i * 7 + 1);
}

// Writes size bytes: the pattern, or every byte set to fill if usePattern
// is false.
bool writeFile(const char* path, uint16_t size, bool usePattern, uint8_t fill) {
  FIL file;
  bool ok = f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK;
  for (uint16_t i = 0; ok && i < size; i++) {
    uint8_t b = usePattern ? patternByte(i) : fill;
    UINT written = 0;
    ok = f_write(&file, &b, 1, &written) == FR_OK && written == 1;
  }
  return f_close(&file) == FR_OK && ok;
}

bool fileHasPattern(const char* path, uint16_t size) {
  FIL file;
  bool ok = f_open(&file, path, FA_READ) == FR_OK && f_size(&file) == size;
  for (uint16_t i = 0; ok && i < size; i++) {
    uint8_t b = 0;
    UINT read = 0;
    ok = f_read(&file, &b, 1, &read) == FR_OK && read == 1 && b == patternByte(i);
  }
  f_close(&file);
  return ok;
}

bool freeClusters(DWORD* count) {
  FATFS* fs;
  return f_getfree("", count, &fs) == FR_OK;
}

bool exists(const char* path) {
  FILINFO info;
  return f_stat(path, &info) == FR_OK;
}

void report(const char* name, bool passed, const char* why) {
  Uart0::print("  ");
  Uart0::print(name);
  if (passed) {
    Uart0::println(" PASSED");
  } else {
    Uart0::println(" FAILED");
    Uart0::print("    ");
    Uart0::println(why);
    failures++;
  }
}

// Clears what an earlier, interrupted run left. Errors are ignored: most
// of these won't exist.
void removeLeftovers() {
  f_unlink_entry(FILE_B);
  f_unlink_entry(SUBDIR_E);
  const char* paths[] = { FILE_A, FILE_DX, SUBDIR_D, EMPTY_1, EMPTY_2, DIR_NAME };
  for (const char* path : paths) {
    f_unlink(path);
  }
}

void checkLinkSharesChain() {
  DWORD a = 0;
  DWORD b = 0;
  bool written = writeFile(FILE_A, FILE_SIZE, true, 0);
  bool linked = written && f_link(FILE_A, FILE_B) == FR_OK;
  bool read = linked && f_getclust(FILE_A, &a) == FR_OK && f_getclust(FILE_B, &b) == FR_OK;
  report("f_link() makes an entry sharing the chain", read && a != 0 && a == b,
         !written ? "couldn't write A.DAT" : !linked ? "f_link() failed"
         : !read ? "f_getclust() failed" : "start clusters differ or are 0");
}

// FatFs allocates past the last cluster it allocated, so a freed chain
// isn't overwritten soon: the free count is what shows it was freed.
void checkUnlinkEntryKeepsChain() {
  DWORD before = 0;
  DWORD after = 0;
  bool counted = freeClusters(&before);
  bool removed = counted && f_unlink_entry(FILE_B) == FR_OK;
  bool gone = removed && !exists(FILE_B);
  bool kept = gone && freeClusters(&after) && after == before;
  bool intact = kept && fileHasPattern(FILE_A, FILE_SIZE);
  report("f_unlink_entry() keeps the shared chain", intact,
         !counted ? "f_getfree() failed" : !removed ? "f_unlink_entry() failed"
         : !gone ? "B.DAT still exists" : !kept ? "the chain was freed" : "A.DAT's data changed");
}

void checkDirectory() {
  DWORD d = 0;
  DWORD e = 0;
  bool made = f_mkdir(SUBDIR_D) == FR_OK && writeFile(FILE_DX, 100, true, 0);
  bool linked = made && f_link(SUBDIR_D, SUBDIR_E) == FR_OK;
  bool shared = linked && f_getclust(SUBDIR_D, &d) == FR_OK && f_getclust(SUBDIR_E, &e) == FR_OK
      && d != 0 && d == e;
  DWORD before = 0;
  DWORD after = 0;
  bool removed = shared && freeClusters(&before) && f_unlink_entry(SUBDIR_E) == FR_OK
      && !exists(SUBDIR_E);
  bool kept = removed && freeClusters(&after) && after == before;
  bool intact = kept && fileHasPattern(FILE_DX, 100);
  report("A directory's entry can be linked and removed alone", intact,
         !made ? "couldn't make D/X.DAT" : !linked ? "f_link() failed"
         : !shared ? "start clusters differ or are 0" : !removed ? "f_unlink_entry() failed"
         : !kept ? "the chain was freed" : "D/X.DAT's data changed");
}

void checkEmptyFiles() {
  DWORD one = 1;
  DWORD two = 1;
  bool made = writeFile(EMPTY_1, 0, false, 0) && writeFile(EMPTY_2, 0, false, 0);
  bool read = made && f_getclust(EMPTY_1, &one) == FR_OK && f_getclust(EMPTY_2, &two) == FR_OK;
  report("An empty file's start cluster is 0", read && one == 0 && two == 0,
         !made ? "couldn't make the empty files" : !read ? "f_getclust() failed"
         : "a start cluster isn't 0");
}

void checkMissingPath() {
  report("f_unlink_entry() on a missing path is FR_NO_FILE",
         f_unlink_entry(MISSING) == FR_NO_FILE, "wrong result");
}

void checkLinkOntoItself() {
  bool written = writeFile(FILE_A, FILE_SIZE, true, 0);
  report("f_link() onto its own path is FR_EXIST", written && f_link(FILE_A, FILE_A) == FR_EXIST,
         !written ? "couldn't write A.DAT" : "wrong result");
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

  Uart0::println("Running sd-dir-entry test suite...");
  FATFS fs;
  if (f_mount(&fs, "", 1) != FR_OK) {
    Uart0::println("Couldn't mount the card");
    Uart0::println("Test suite failed!");
  } else {
    removeLeftovers();
    if (f_mkdir(DIR_NAME) != FR_OK) {
      Uart0::println("Couldn't make /DIRENT");
      Uart0::println("Test suite failed!");
    } else {
      checkLinkSharesChain();
      checkUnlinkEntryKeepsChain();
      checkDirectory();
      checkEmptyFiles();
      checkMissingPath();
      checkLinkOntoItself();
      removeLeftovers();
      Uart0::println(failures == 0 ? "All tests passed!" : "Test suite failed!");
    }
  }
  while (true) {}
  return 0;
}
