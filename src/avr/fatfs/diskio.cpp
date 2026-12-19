// diskio.cpp
//
// Low-level SD-over-SPI block driver, implementing the 5-function
// interface FatFs's ff.c expects (diskio.h). Speaks the standard SD
// card SPI-mode protocol directly: CMD0/CMD8/ACMD41 initialization,
// CMD58 to detect block- vs byte-addressing cards, CMD17/CMD24 for
// single-block read/write, CMD10 for the CID register (MMC_GET_CID). MMC
// (non-SD) cards are not supported.
//
// CRC checking is on (CMD59): every command carries its CRC7 and every
// block written its CRC16. An MCU reset doesn't reset the card, so a block
// write cut short by one leaves the card waiting for the rest of the
// block, and the bytes the restarted driver clocks out complete it.
// With CRC on, the card rejects that block instead of writing it.
//
// The card stays in CRC mode until it loses power, even through CMD0, so
// firmware flashed afterwards that sends dummy CRCs (as this driver's
// earlier versions did) can't start it until the card is power-cycled.
#include "diskio.h"
#include "ff.h"
#include "sdcard.h"
#include <BareMetalHAL.h>
#include <util/crc16.h>

using namespace BareMetalHAL;

namespace {

constexpr uint8_t CMD0   = 0;
constexpr uint8_t CMD8   = 8;
constexpr uint8_t CMD10  = 10;
constexpr uint8_t CMD16  = 16;
constexpr uint8_t CMD17  = 17;
constexpr uint8_t CMD24  = 24;
constexpr uint8_t CMD55  = 55;
constexpr uint8_t CMD58  = 58;
constexpr uint8_t CMD59  = 59;
constexpr uint8_t ACMD41 = 41;

constexpr uint16_t CMD0_TIMEOUT_MS = 2000;

constexpr uint8_t CID_SIZE = 16;

constexpr uint8_t CT_SD1   = 0x01;
constexpr uint8_t CT_SD2   = 0x02;
constexpr uint8_t CT_BLOCK = 0x04;

// SD's own spec requires <=400kHz during CMD0-ACMD41 identification;
// DIV128 (F_CPU/128) satisfies that at every F_CPU this family targets.
// Once a card is identified, block I/O runs at the same DIV4 rate this
// driver always used.
constexpr SpiClockDiv kInitClockDiv = SpiClockDiv::DIV128;
constexpr SpiClockDiv kDataClockDiv = SpiClockDiv::DIV4;

uint8_t g_csPin;
DSTATUS g_status = STA_NOINIT;
uint8_t g_cardType = 0;

// Reclaims the SPI bus at this driver's own required clock/mode - cheap
// (two register writes), and correct even if something else
// reconfigured the shared bus since this driver last used it. Does not
// touch SCK/MOSI/MISO - the application configures those once via its
// own BareMetalHAL::spiBegin() call before f_mount().
void reclaimBus() { spiConfigure(kDataClockDiv, SpiMode::MODE0); }

void select()   { digitalWrite(g_csPin, LOW); }
void deselect() {
  digitalWrite(g_csPin, HIGH);
  spiTransfer(0xFF);
}

uint8_t waitReady(uint16_t timeoutMs) {
  uint8_t res;
  uint32_t start = millis();
  do {
    res = spiTransfer(0xFF);
  } while (res != 0xFF && (millis() - start) < timeoutMs);
  return res;
}

// The CRC7 of a command's first count bytes, shifted left with the end
// bit set, ready to send as its last byte.
uint8_t commandCrc(const uint8_t* bytes, uint8_t count) {
  uint8_t crc = 0;
  for (uint8_t i = 0; i < count; i++) {
    uint8_t b = bytes[i];
    for (uint8_t bit = 0; bit < 8; bit++) {
      crc <<= 1;
      if ((b ^ crc) & 0x80) crc ^= 0x09;  // x^7 + x^3 + 1
      b <<= 1;
    }
  }
  return (crc << 1) | 1;
}

uint8_t sendCommand(uint8_t cmd, uint32_t arg) {
  if (cmd == ACMD41) {
    uint8_t r = sendCommand(CMD55, 0);
    if (r > 1) return r;
  }

  deselect();
  select();
  // A card may not drive MISO before CMD0 puts it in SPI mode, so don't
  // wait for it; disk_initialize() retries CMD0 instead.
  if (cmd != CMD0 && waitReady(500) != 0xFF) return 0xFF;

  uint8_t packet[6] = { (uint8_t)(0x40 | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16),
                        (uint8_t)(arg >> 8), (uint8_t)arg, 0 };
  packet[5] = commandCrc(packet, 5);
  for (uint8_t b : packet) spiTransfer(b);

  uint8_t res;
  uint8_t retries = 10;
  do {
    res = spiTransfer(0xFF);
  } while ((res & 0x80) && --retries);
  return res;
}

bool waitDataToken() {
  uint32_t start = millis();
  uint8_t token;
  do {
    token = spiTransfer(0xFF);
  } while (token == 0xFF && (millis() - start) < 200);
  return token == 0xFE;
}

// Reads the CID register into cid's CID_SIZE bytes. Unlike a block read,
// it checks the CRC16: the CID is read rarely, and a garbled one can't be
// told apart from another card's.
DRESULT readCid(uint8_t* cid) {
  reclaimBus();
  DRESULT result = RES_ERROR;
  if (sendCommand(CMD10, 0) == 0) {
    select();
    if (waitDataToken()) {
      uint16_t crc = 0;
      for (uint8_t i = 0; i < CID_SIZE; i++) {
        cid[i] = spiTransfer(0xFF);
        crc = _crc_xmodem_update(crc, cid[i]);
      }
      uint16_t sentCrc = (uint16_t)spiTransfer(0xFF) << 8;
      sentCrc |= spiTransfer(0xFF);
      if (sentCrc == crc) {
        result = RES_OK;
      }
    }
  }
  deselect();
  return result;
}

}  // namespace

void sdDiskSetCsPin(uint8_t csPin) {
  g_csPin = csPin;
}

extern "C" {

DSTATUS disk_status(BYTE) {
  return g_status;
}

DSTATUS disk_initialize(BYTE) {
  pinMode(g_csPin, OUTPUT);
  digitalWrite(g_csPin, HIGH);
  spiConfigure(kInitClockDiv, SpiMode::MODE0);

  delay(10);
  for (uint8_t i = 0; i < 10; i++) spiTransfer(0xFF);

  g_cardType = 0;
  // A card that stayed powered through an MCU reset may still be busy with
  // the previous program's transfer, so it can miss the first CMD0.
  uint8_t idle = 0;
  uint32_t cmd0Start = millis();
  do {
    idle = sendCommand(CMD0, 0);
  } while (idle != 1 && (millis() - cmd0Start) < CMD0_TIMEOUT_MS);
  // Turns CRC checking on (CMD59, argument 1). A card that refuses it
  // isn't used: its writes would have no protection from a reset.
  if (idle == 1 && sendCommand(CMD59, 1) == 1) {
    uint32_t start = millis();
    if (sendCommand(CMD8, 0x1AA) == 1) {
      uint8_t r7[4];
      for (uint8_t i = 0; i < 4; i++) r7[i] = spiTransfer(0xFF);
      if (r7[2] == 0x01 && r7[3] == 0xAA) {
        while (sendCommand(ACMD41, 1UL << 30) != 0 && (millis() - start) < 1000) { }
        if ((millis() - start) < 1000 && sendCommand(CMD58, 0) == 0) {
          uint8_t ocr[4];
          for (uint8_t i = 0; i < 4; i++) ocr[i] = spiTransfer(0xFF);
          g_cardType = (ocr[0] & 0x40) ? (CT_SD2 | CT_BLOCK) : CT_SD2;
        }
      }
    } else if (sendCommand(ACMD41, 0) <= 1) {
      g_cardType = CT_SD1;
      while (sendCommand(ACMD41, 0) != 0 && (millis() - start) < 1000) { }
      if ((millis() - start) < 1000) sendCommand(CMD16, 512);
      else g_cardType = 0;
    }
    // else: MMC or unrecognized card - not supported, g_cardType stays 0
  }
  deselect();

  g_status = g_cardType ? 0 : STA_NOINIT;
  if (g_status == 0) reclaimBus();  // switch from init-phase clock to data-phase clock
  return g_status;
}

DRESULT disk_read(BYTE, BYTE* buff, LBA_t sector, UINT count) {
  if (g_status & STA_NOINIT) return RES_NOTRDY;
  reclaimBus();
  uint32_t addr = (g_cardType & CT_BLOCK) ? sector : sector * 512;

  for (UINT block = 0; block < count; block++) {
    if (sendCommand(CMD17, addr + ((g_cardType & CT_BLOCK) ? block : block * 512)) != 0) {
      deselect();
      return RES_ERROR;
    }
    select();
    if (!waitDataToken()) {
      deselect();
      return RES_ERROR;
    }
    for (UINT i = 0; i < 512; i++) buff[block * 512 + i] = spiTransfer(0xFF);
    spiTransfer(0xFF);
    // Not checked: that would slow every read, and a torn write is what
    // CRC is on for.
    spiTransfer(0xFF); // discard CRC
    deselect();
  }
  return RES_OK;
}

DRESULT disk_write(BYTE, const BYTE* buff, LBA_t sector, UINT count) {
  if (g_status & STA_NOINIT) return RES_NOTRDY;
  reclaimBus();
  uint32_t addr = (g_cardType & CT_BLOCK) ? sector : sector * 512;

  for (UINT block = 0; block < count; block++) {
    if (sendCommand(CMD24, addr + ((g_cardType & CT_BLOCK) ? block : block * 512)) != 0) {
      deselect();
      return RES_ERROR;
    }
    select();
    spiTransfer(0xFE); // data start token
    uint16_t crc = 0;
    for (UINT i = 0; i < 512; i++) {
      uint8_t b = buff[block * 512 + i];
      spiTransfer(b);
      crc = _crc_xmodem_update(crc, b);
    }
    spiTransfer((uint8_t)(crc >> 8));
    spiTransfer((uint8_t)crc);

    uint8_t resp = spiTransfer(0xFF);
    // Data response token: 0bxxx00101 = accepted, 0bxxx01011 = CRC error.
    if ((resp & 0x1F) != 0x05) {
      deselect();
      return RES_ERROR;
    }
    if (waitReady(500) != 0xFF) {
      deselect();
      return RES_ERROR;
    }
    deselect();
  }
  return RES_OK;
}

DRESULT disk_ioctl(BYTE, BYTE cmd, void* buff) {
  if (g_status & STA_NOINIT) return RES_NOTRDY;
  switch (cmd) {
    case CTRL_SYNC:
      reclaimBus();
      select();
      if (waitReady(500) == 0xFF) { deselect(); return RES_OK; }
      deselect();
      return RES_ERROR;
    case GET_SECTOR_SIZE:
      *(WORD*)buff = 512;
      return RES_OK;
    case MMC_GET_CID:
      return buff ? readCid((uint8_t*)buff) : RES_PARERR;
    default:
      return RES_PARERR;
  }
}

DWORD get_fattime() {
  // FF_FS_NORTC=1 handles the no-RTC case inside ff.c itself - this
  // function only exists to satisfy the linker if ff.c is built without
  // that config path; not expected to actually be called.
  return 0;
}

}  // extern "C"
