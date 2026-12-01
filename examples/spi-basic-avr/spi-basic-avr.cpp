// Checks that spiBegin() leaves MISO pulled up, so a bus with no device
// driving it reads 0xFF rather than whatever a floating line holds. See
// the SD driver example for real-device verification.
//
// Wiring: nothing on PB3 (MISO). Run it in SimulIDE: on real hardware
// a floating MISO can read high by chance.
//
// Expected serial output (9600 baud):
//   MISO=HIGH read=0xFF
// MISO=LOW, or any other byte, means MISO isn't pulled up.

#include "BareMetalHAL.h"

using namespace BareMetalHAL;

namespace {

void printHex(uint8_t b) {
  const char digits[] = "0123456789ABCDEF";
  Uart0::print("0x");
  Uart0::print(digits[b >> 4]);
  Uart0::print(digits[b & 0x0F]);
}

}

int main() {
  Uart0::begin(9600);

  // This board's SPI pins (verified against pins_arduino.h): SCK=PB1,
  // MOSI=PB2, MISO=PB3, hardware SS=PB0, which must be an output first.
  // SS stays high, so a device using it as chip-select stays deselected.
  const uint8_t miso = pin(Port::B, 3);
  pinMode(pin(Port::B, 0), OUTPUT);
  digitalWrite(pin(Port::B, 0), HIGH);
  spiBegin(pin(Port::B, 1), pin(Port::B, 2), miso);
  uint8_t read = spiTransfer(0xFF);

  Uart0::print(digitalRead(miso) == HIGH ? "MISO=HIGH" : "MISO=LOW");
  Uart0::print(" read=");
  printHex(read);
  Uart0::println("");
  while (true) {}
  return 0;
}
