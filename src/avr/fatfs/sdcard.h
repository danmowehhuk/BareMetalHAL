#ifndef BAREMETALHAL_AVR_FATFS_SDCARD_H
#define BAREMETALHAL_AVR_FATFS_SDCARD_H

#include <stdint.h>

// Sets which pin this driver treats as the SD card's chip-select.
// Call once, before f_mount() - FatFs's own interface has no notion of
// "which pin is chip-select", so something has to supply it before
// disk_initialize() can run.
//
// This driver does not configure the SPI bus itself (SCK/MOSI/MISO) -
// call BareMetalHAL::spiBegin() for that, once, before f_mount(). The
// bus is shared by every SPI device an application uses, not owned by
// this SD driver alone. Its timeouts use millis(), so call
// BareMetalHAL::timingInit() before f_mount() too.
//
// Besides FatFs's own requests, disk_ioctl(0, MMC_GET_CID, buff) reads the
// card's 16-byte CID register into buff, in the card's byte order, and
// checks its CRC. It returns RES_NOTRDY before the card is mounted,
// RES_PARERR for a null buff, and RES_ERROR if the card doesn't answer or
// the CRC doesn't match.
void sdDiskSetCsPin(uint8_t csPin);

#endif
