# BareMetalHAL

A shared hardware abstraction layer for libraries in this family (TestTool,
and eventually StreamableDTO, SDStorage, ...) when they're built without
Arduino. One library covers every non-Arduino target - which backend is
active is resolved entirely inside this library, so a consuming library's
own facade never needs to know AVR from ESP32 from ARM, and adding a new
target never means touching a consuming library's code.

## Who needs this installed

Only projects building a consuming library with `-DNO_ARDUINO`. Building
for Arduino needs nothing from this library at all - every consuming
library's own facade falls back to the Arduino API in that case, and this
library is never even included.

## Build flags

A non-Arduino build passes two flags together:

- `-DNO_ARDUINO` - every consuming library's own facade checks this one
  flag directly to decide "Arduino or not." It never enumerates specific
  non-Arduino targets.
- `-DHAL_AVR` (only supported target today; `-DHAL_ESP32`/`-DHAL_ARM`
  later) - tells *this* library which backend to compile in. This is the
  only flag name this library's own code checks by name - no consuming
  library ever does.

Example: `-DNO_ARDUINO -DHAL_AVR`.

## Folder layout

```
src/
  BareMetalHAL.h   - dispatcher: picks a platform folder based on -DHAL_xxx
  avr/             - the HAL_AVR backend
    FlashHAL.h
    UartHAL.h
    MemoryHAL.h
    MemoryHAL.cpp
    GpioHAL.h
    TimingHAL.h
    TimingHAL.cpp
    SpiHAL.h
    EepromHAL.h
```

Each platform gets its own folder implementing the contract below - most
entries are headers, but a category may also contribute a `.cpp` file
where one is needed (see `TimingHAL.cpp` and `MemoryHAL.cpp` below). The
folder *is* the implementation; `BareMetalHAL.h` only ever routes to one
of them.

## The contract: what every platform folder must provide

This is the complete interface `avr/` implements. A new platform folder
needs to provide the same names with the same signatures and semantics.

**`FlashHAL.h`**
- `namespace BareMetalHAL { class FlashStr; }` - an opaque type-tag for
  "this pointer is to a flash-resident string." Never defined or
  instantiated, only ever seen as `const FlashStr*` - it exists purely so
  overload resolution can tell a flash string apart from a RAM one. On a
  platform where flash and RAM are the same address space (no distinct
  read path needed), this can still exist as an unused tag type - see
  `readByte()` below.
- `#define F(string_literal) (...)` - a macro that marks a string literal
  as flash-resident, expanding to a `const BareMetalHAL::FlashStr*`.
  Mirrors Arduino's own `F()`/`__FlashStringHelper` trick. On a platform
  where flash and RAM are the same address space, this can simply expand
  to `string_literal` unchanged (no cast needed).
- `char readByte(const char* flashPtr)` - reads one byte from a
  flash-resident string. This is the one genuinely target-specific piece:
  AVR needs a dedicated instruction (`pgm_read_byte`) because flash and
  RAM are separate address spaces; a platform with flash memory-mapped
  into the normal address space (verified for ARM via the Renesas Uno
  R4's own pgmspace compatibility shim - likely true for ESP32 too, but
  unverified) can just implement this as `return *flashPtr;`.

**`UartHAL.h`**
- `namespace BareMetalHAL::Uart<n> { void begin(uint32_t baud); void
  write(uint8_t b); }` - one namespace per physical UART, not a
  runtime-selected index (which UART you're wired to is a compile-time
  fact on real hardware, never a runtime choice). The `avr/` backend
  implements `Uart0`-`Uart3` (the ATmega2560's 4 physical UARTs), each
  gated on its data register actually existing for the chip actually
  being targeted (`#ifdef UDR1` etc., checked via `-mmcu`) - smaller AVR
  chips only define `UDR0`, so trying to use a UART that doesn't
  physically exist fails clearly at compile time ("`Uart1` has not been
  declared") rather than either compiling wrong or failing to compile
  at all just from including the header.
- `void enableRx()`, `uint8_t available()`, `int read()` - RX is
  opt-in, per instance: a consumer that only ever calls `begin()`/
  `write()` references nothing RX-related, so nothing about RX links in
  for that instance at all - no ring buffer, no ISR, no `RXCIE0` bit set,
  no `sei()` call. Call `enableRx()` once per instance, after that
  instance's own `begin()`, to turn RX on: it sets that instance's
  `RXCIE0` bit (without disturbing the `RXEN0`/`TXEN0` bits `begin()`
  already set), resets `head`/`tail` back to 0 (discarding any bytes left
  over from a hypothetical earlier session), and calls `sei()` (see
  below). `available()`/`read()` are then non-blocking - `read()` returns
  `-1` immediately if no byte is buffered, matching Arduino's own
  `Serial.available()`/`Serial.read()` semantics (not an exact contract
  match: `available()` returns `uint8_t` here, not Arduino's `int`).
  Backed by a 64-byte interrupt-driven ring buffer per UART instance
  (matching Arduino's own `HardwareSerial` default buffer size) - a byte
  arriving while the buffer is full is dropped, existing buffered data is
  kept, again matching `HardwareSerial`'s own behavior rather than
  inventing a new policy.
- All of these are **caller-owned**: nothing in this file may
  self-initialize on first use. A lazily-self-initializing UART is a
  real collision hazard the moment more than one library shares it in
  the same program - the consuming project's own `main()`/`setup()`
  calls `begin()` exactly once (and `enableRx()` once, for any instance
  that needs RX), the same job `Serial.begin()` does on Arduino.
  `enableRx()` calls `sei()` (enabling global interrupts, needed for its
  own RX ISR to ever fire) - harmless to call more than once, whether
  from another instance's `enableRx()` or a consumer's own
  `timingInit()`.

**`MemoryHAL.h`**
- `int freeMemory()` - returns free heap/stack headroom in bytes, or `-1`
  if there's no meaningful equivalent on this platform (e.g. a platform
  with virtual memory).
- `void* operator new(size_t size)`, `void* operator new[](size_t size)`,
  `void operator delete(void* ptr) noexcept`, `void operator
  delete[](void* ptr) noexcept` - global (not namespaced) allocation
  overloads, so any HAL_AVR consumer's plain `new`/`delete[]`
  expressions link. `new`/`new[]` are **not** `noexcept` (matching the
  standard signatures), while `delete`/`delete[]` **are** `noexcept`
  (deallocation must never throw). On allocation failure, both `new`
  overloads return null - never throw, never terminate - because this
  toolchain has no exception support to throw from; matches Arduino's
  own default (`cores/arduino/new.cpp` only terminates if
  `NEW_TERMINATES_ON_FAILURE` is explicitly defined, which it isn't by
  default). Scope is deliberately narrow: only what's verified needed
  (plain `new T[n]`/`delete[]`, verified via grep across every currently
  migrated library) - no placement new/delete, no `nothrow` overloads,
  no C++14 sized delete. Add one of those if a future consumer actually
  needs it.
- `extern "C" void __cxa_pure_virtual(void)`, `extern "C" void
  __cxa_deleted_virtual(void)` - Itanium C++ ABI runtime-support symbols
  a class with a pure virtual (or C++11 `= delete`d virtual) method needs
  at link time, regardless of whether any subclass actually overrides it.
  Mirrors Arduino's own `cores/arduino/abi.cpp` exactly: both call
  `std::terminate()` (a local `[[gnu::weak, noreturn]]` definition
  calling `abort()`, since there's no hosted `libstdc++` to supply
  `std::terminate` itself), both `noreturn`.
- **This category also has a `.cpp` file, and its usage model is
  different from every other category in this library** - see "Using
  dynamic memory on HAL_AVR" below. The four operators and two ABI
  stubs above live in `MemoryHAL.cpp`, not `MemoryHAL.h`: at `-Os`, GCC
  fully inlines an
  `inline`-qualified operator new/delete at every call site and emits
  no out-of-line definition anywhere, so a translation unit that uses
  `new`/`delete[]` but doesn't itself include `MemoryHAL.h` (e.g. a
  consumer whose own facade header never pulls in `BareMetalHAL.h`
  directly) would have nothing to link against - confirmed empirically.
  So `MemoryHAL`'s contract spans two files: `MemoryHAL.h` for
  `freeMemory()`, `MemoryHAL.cpp` for the operators, and a consuming
  build must compile and link `src/<platform>/MemoryHAL.cpp` itself.

**`GpioHAL.h`**
- `namespace BareMetalHAL { enum class Port : uint8_t { ... }; }` - one
  enumerator per physical port any chip in this platform's family can
  have (the `avr/` backend lists `A`-`L`; AVR skips `I` entirely - no
  chip defines `PORTI`). Unlike `UartHAL`'s per-UART namespaces, a
  single `Port` enum covers every chip in the family - which ports a
  specific chip actually has is handled inside the facade functions
  below, not by which names are declared, so this works the same way
  across the whole AVR family, not just the chip with the most ports.
- `constexpr uint8_t pin(Port port, uint8_t bit)` - packs a port and bit
  index into one `uint8_t`, so a pin identity can pass through consuming
  libraries' existing runtime callback function pointers (e.g.
  Eventuino's `pinSetupCallback_t = void(*)(uint8_t)`) unchanged. The
  packed value is opaque to callers - only `pin()` produces it and only
  the facade functions below consume it.
- `INPUT`, `OUTPUT`, `INPUT_PULLUP`, `HIGH`, `LOW` - mode and level
  constants. Values match Arduino's own, so a literal passed instead of
  one of these names still behaves the same.
- `void pinMode(uint8_t packedPin, uint8_t mode)`, `void
  digitalWrite(uint8_t packedPin, uint8_t value)`, `uint8_t
  digitalRead(uint8_t packedPin)` - the pin-level facade, taking a
  packed pin from `pin()` above. `pinMode`/`digitalWrite` wrap their
  register read-modify-write in `cli()`/`SREG` save-restore, matching
  the shape of Arduino's own `pinMode`/`digitalWrite` protection against
  an ISR touching the same port mid-instruction - implemented and
  syntax/link verified, but not yet exercised under live interrupt
  pressure (this PR's example never calls `sei()`, and the current
  consumer has no ISR usage), so treat it as implemented-but-unproven
  rather than a settled guarantee. `digitalRead` is a single register
  read, already atomic on AVR, so it's deliberately left unprotected.

  **Caveat - this is not the same guarantee `UartHAL` makes.** A packed
  pin identifying a port this specific chip doesn't have (e.g. `Port::L`
  packed on a smaller AVR chip that never defines `PORTL`) is a silent
  no-op in `pinMode`/`digitalWrite`, and `digitalRead` returns `LOW`.
  This is the opposite of `UartHAL`'s documented behavior, where naming a
  UART that doesn't exist "fails clearly at compile time." The
  difference is deliberate, not an oversight: a UART is selected by name
  at the call site (`BareMetalHAL::Uart1::begin(...)`), so a
  nonexistent one can simply not be declared and let the compiler catch
  it. A GPIO pin identity, by contrast, is a runtime `uint8_t` value that
  typically arrives through a consuming library's own runtime callback
  function pointer - there's no name at the call site for the compiler
  to reject, and so no compile-time hook available the way there is for
  UART. Don't assume UART's fail-fast guarantee carries over to GPIO.

**`TimingHAL.h`**
- `void timingInit()` - configures the platform's millisecond-tick
  hardware and enables interrupts. Caller-owned, same as `UartHAL`'s
  `begin()`: nothing in this file self-initializes, the consuming
  project's own `main()` calls this exactly once before `millis()` is
  used anywhere.
- `uint32_t millis()` - milliseconds elapsed since
  `timingInit()` was called, matching Arduino's own `millis()`
  semantics (same tick granularity, same `uint32_t` overflow
  behavior).
- `void delay(uint32_t ms)` - busy-waits until at least `ms` milliseconds
  have elapsed, matching Arduino's own `delay()` semantics. Built
  entirely on `millis()` - no additional hardware dependency, so every
  platform folder gets this "for free" as soon as it implements
  `millis()` correctly. Same caller-owned precondition as `millis()`:
  `timingInit()` must already have been called.
- **This category claims a hardware timer exclusively.** The `avr/`
  backend uses Timer0 - on the ATmega2560 this means a `HAL_AVR`
  consumer using `TimingHAL` cannot also use hardware PWM on pins 4
  and 13 (`TIMER0B`/`TIMER0A`). This is a verifiable consequence of the
  code claiming that timer's control registers, not an empirical
  runtime claim - stated as settled fact, the same way `UartHAL`'s
  caller-owned `begin()` requirement is stated as fact rather than
  hedged.
- **This is the only category with a `.cpp` file.** Every other category
  in this library is header-only; `TimingHAL` needs external linkage for
  the millisecond counter and its ISR, so a consuming build must compile
  and link `src/<platform>/TimingHAL.cpp` itself - adding it to the
  include path is not enough, since nothing in the header emits its
  code. See `examples/timing-basic-avr/build.sh` for a worked example of
  what that looks like in practice.

  **Caveat - `timingInit()` requires `F_CPU` to be evenly divisible by
  64000.** `avr/TimingHAL.h`'s `timingInit()` is a template on `Cpu`
  (default `F_CPU`) guarded by `static_assert(Cpu % 64000UL == 0, ...)`
  - a `static_assert` inside the template rejects anything else at the
  call site. This rules out several real `F_CPU` values, including
  20MHz, 12MHz, and a fresh ATmega328P's 1MHz factory-default fuse
  setting; verified compiling at 16MHz and 8MHz, rejected at
  20MHz/12MHz/1MHz.

**`SpiHAL.h`**
- `enum class SpiMode : uint8_t { MODE0, MODE1, MODE2, MODE3 }`,
  `enum class SpiClockDiv : uint8_t { DIV2, DIV4, DIV8, DIV16, DIV32,
  DIV64, DIV128, DIV64X2 }` - clock phase/polarity and clock-divider
  selection. `DIV64X2` exists only because the hardware's own
  `SPI2X`/`SPR1`/`SPR0` encoding has two bit patterns that both mean
  `/64` - prefer `DIV64`.
- `void spiBegin(uint8_t sckPin, uint8_t mosiPin, uint8_t misoPin,
  SpiClockDiv div = DIV4, SpiMode mode = MODE0)` - one-time whole-bus
  setup: configures SCK/MOSI as `OUTPUT` and MISO as `INPUT_PULLUP`
  (via `GpioHAL::pinMode`), then enables the SPI peripheral as Master,
  MSB-first. The pull-up holds MISO high once no device drives it,
  rather than leaving it floating. It pulls up to VCC; a caller that
  doesn't want it calls `pinMode(misoPin, INPUT)` after `spiBegin()`.
  Caller-owned: nothing self-initializes. Call once, not per device -
  every SPI device on a bus shares these same 3 pins. Which
  physical pins these are is chip-specific; consult the target chip's
  own datasheet, this file makes no assumption and states no example
  mapping.
- `void spiConfigure(SpiClockDiv div = DIV4, SpiMode mode = MODE0)` -
  sets clock/mode without touching pins. Call this before talking to a
  particular device: different devices on the same bus commonly need
  different settings, and this HAL has no transaction/locking concept,
  so a caller sharing the bus with another device's driver is
  responsible for reclaiming its own settings before each use (the
  `avr/fatfs/diskio.cpp` driver does exactly this).
- `uint8_t spiTransfer(uint8_t out)` - full-duplex single-byte
  transfer: shifts `out` onto MOSI while reading whatever comes in on
  MISO during the same 8 clocks, and returns it.
- **`spiBegin()` does not configure the chip's dedicated hardware SS
  pin**, which is not necessarily the same physical pin as any device's
  own chip-select. On this peripheral, Master mode silently reverts to
  Slave mode if SS floats or is driven low while configured as an
  input (per the datasheet's SPI section) - if a device's own
  chip-select happens to be wired to that same pin, that device's own
  chip-select setup already covers it; otherwise the caller configures
  it `OUTPUT` directly.
- Gated on `SPCR` existing for the chip actually being targeted
  (`#ifdef SPCR`, checked via `-mmcu`) - mirrors `UartHAL`'s `#ifdef
  UDR1`/`UDR2`/`UDR3` guards: a chip with no hardware SPI peripheral
  simply doesn't get this category's functions declared, so using them
  fails clearly at compile time rather than compiling wrong.

**`EepromHAL.h`**
- `constexpr uint16_t EEPROM_SIZE` - the EEPROM's size in bytes.
- `constexpr uint8_t EEPROM_ERASED` - an erased byte's value (`0xFF`).
- `bool eepromIsReady()` - true if no write is in progress.
- `uint8_t eepromRead(uint16_t address)` - reads a byte;
  `EEPROM_ERASED` past the end.
- `bool eepromReadBlock(uint16_t address, void* dest, uint16_t length)` -
  reads `length` bytes; `false`, reading nothing, for a null `dest` or a
  range that runs past the end.
- `bool eepromUpdate(uint16_t address, uint8_t value)` - starts writing a
  byte, unless it already holds `value`, and returns without waiting for
  the write to finish (about 3.3 ms on the ATmega2560, timed by its RC
  oscillator). `false`, writing nothing,
  past the end: the hardware ignores the address's top bits, so such a
  write would land on another byte.
- Every function that reads or writes a byte waits for a write in
  progress first, since the hardware can't read or start a write during
  one. A caller that mustn't wait
  checks `eepromIsReady()` first.
- Not for use from both an ISR and the main program: the functions share
  the EEPROM's registers.
- Gated on `E2END > 0` (avr-libc defines `E2END` as 0 on a chip without
  EEPROM), as `SpiHAL` is on `SPCR`: such a chip doesn't get these
  functions.

## Using dynamic memory on HAL_AVR

Every other category in this library works the way you'd expect:
`#include <BareMetalHAL.h>`, call a function through the
`BareMetalHAL::` namespace. Dynamic memory doesn't work that way.

**`operator new`/`operator delete` need no `#include` and no function
call at all.** They're global C++ language operators, not something you
call through a facade - your code's own `new T[n]`/`delete[]`
expressions use them automatically, the same way they'd use Arduino's
own allocator if you were building for Arduino instead. The only thing
your build needs to do is compile and link `src/avr/MemoryHAL.cpp`
alongside your own source files:

```bash
avr-g++ ... -I path/to/BareMetalHAL/src \
  your_program.cpp \
  path/to/BareMetalHAL/src/avr/MemoryHAL.cpp \
  -o your_program.elf
```

If you forget this step, your build still compiles cleanly and only
fails at the *link* step, with `undefined reference to
'operator new(...)'` - the exact error this category exists to
eliminate. There's no compile-time signal that anything is missing.

See `examples/dynamic-memory-basic-avr/README.md` for why that example
has three source files instead of the one or two every other category's
example needs.

## Adding a new platform

1. Create `src/<platform>/` with `FlashHAL.h`, `UartHAL.h`, `MemoryHAL.h`,
   `GpioHAL.h`, `TimingHAL.h`, etc., implementing the contract above -
   most entries are headers, but a platform may contribute source files
   as well where a category needs one (e.g. `TimingHAL.cpp`,
   `MemoryHAL.cpp`).
2. Add one `#elif defined(HAL_<PLATFORM>)` branch to `BareMetalHAL.h`
   including these new files. That's the only other file this
   touches - no consuming library's code changes.
