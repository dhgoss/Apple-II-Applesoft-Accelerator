# Apple-II-Applesoft-Accelerator
RP2350 Applesoft BASIC accelerator firmware for the Apple II and A2Pico2Lite, with native mode and ProDOS support.  Write high speed graphics games and apps in BASIC with the power of the Raspberry Pi RP2350 dual Arm Cortex‑M33 core microcontroller on your      Apple ][!
What is it?
The Applesoft Accelerator is replacement firmware for the A2Pico2Lite Apple II peripheral card with a Raspberry Pi Pico 2 (RP2350). It runs an Applesoft-compatible interpreter on the RP2350 while using the Apple II's keyboard, display, speaker and supported disk services. It is a BASIC accelerator, not a general-purpose 6502 CPU accelerator or a complete Apple II emulator.

Enter accelerator mode with PR#n (where n is the card's slot). Enter NATIVE to return to the original Apple II Applesoft BASIC. A distinctive inverse > cursor indicates accelerated mode. No changes to the Apple II motherboard or its Applesoft ROM are required when using the supported card.
Features
- Accelerated BASIC expressions, variables, arrays, strings and program control flow.
- Real Apple II text, low-resolution and high-resolution graphics, with optimized screen transfers.
- Native keyboard and speaker support, including the BASIC error bell.
- ProDOS BASIC program loading, saving, cataloging and selected file-management commands.
- Support for menu-driven programs using PRINT CHR$(4);"RUN filename" under ProDOS.
- Program synchronization between native Applesoft and the accelerator, including relocated BASIC programs.
- Automatic preservation of the current program in Pico flash; disk saves provide separate backups.
- Built-in HELP, BENCH and VERSION commands.
Hardware and requirements
- A slot-equipped Apple II-family computer (Apple II/II+, IIe or IIgs are intended targets; see [compatibility notes](docs/COMPATIBILITY.md)).
- An A2Pico2Lite card with Raspberry Pi Pico 2 / RP2350. This firmware is built for PICO_BOARD=pico2; it is not for the original RP2040 Pico or an arbitrary RP2350 board.
- A USB data cable and a computer for installing firmware.
- ProDOS with BASIC.SYSTEM for the supported disk commands; a working disk controller or equivalent storage device, such as Floppy Emu connected to a compatible controller.
Hardware design and interface library: Oliver Schmidt's A2Pico project. Follow the hardware project's assembly and electrical instructions. A bare Pico 2 must not be connected directly to the Apple II bus.
Quick start
1. Back up BASIC programs and any existing firmware before changing the card. Power off the Apple II and remove the card before USB flashing.
2. Download [RP2350_R24.43.8.UF2](downloads/RP2350_R24.43.8.UF2?raw=true).
3. Hold the Pico 2 BOOTSEL button while connecting USB to the computer. Release it when the removable boot drive appears. Copy the UF2 onto that drive. It should eject/restart automatically.
4. Disconnect USB. With the Apple II powered off, install the card in an available supported slot. Slots 1, 2, 4, 5 and 7 are good starting choices; avoid slot 3 on IIe/IIgs, and leave slot 6 free if it contains your disk controller. On IIgs, configure the corresponding slot for the external card where applicable.
5. Power on the Apple II, boot ProDOS if disk access is needed, and enter PR#n at the native Applesoft prompt, substituting your card's actual slot number. For example, for slot 7:
   PR#7
6. Enter a few BASIC statements to check operation:
   VERSION
   HELP
   10 FOR I=1 TO 5
   20 PRINT I,I*I
   30 NEXT I
   RUN
   This prints the numbers 1 through 5 and their squares. Back up your existing program before entering these example lines; they replace lines with the same numbers.
7. Use BENCH to explore accelerator performance and NATIVE to return to the native command prompt.
The accelerator autosaves edits to flash. NEW, LOAD, IMPORT and EXPORT can replace program contents. Save important work to a separate disk file before switching or experimenting.

Everyday commands
Command	Action
HELP / HELP BASIC / HELP DISK / HELP MODE	On-screen command guides
VERSION	Firmware version
BENCH	Built-in speed tests
LIST / RUN / CONT	List, run and continue BASIC programs
CATALOG / CAT	ProDOS directory listing
LOAD GAME / SAVE GAME / RUN GAME	ProDOS BASIC program files
IMPORT / EXPORT	Copy native program to accelerator / accelerator program to native memory
NATIVE	Return to native Applesoft
PR#6	Boot a disk controller in slot 6, when it is not the accelerator
MONITOR	Enter the Apple II machine-language monitor
See the [full command reference](docs/COMMANDS.md) for syntax, examples and limitations. The firmware's current HELP MODE uses slot 7 as its example; replace it with your actual slot number.
How it works
```mermaid
flowchart LR
    A[Apple II 6502 / bus] <-->|Slot ROM and mailbox| B[A2Pico2Lite / RP2350]
    B --> C[Applesoft interpreter]
    C --> D[Program and variables]
    C --> E[Pico flash autosave]
    B <-->|Native memory and services| F[Apple II keyboard / video / speaker / disk]
```
The Pico 2 serves the slot ROM and mailbox on the Apple II bus while its interpreter evaluates BASIC. The Apple II remains responsible for its original hardware and native disk routines. The firmware uses both RP2350 cores and a configured 200 MHz system clock; this is above the Pico 2's nominal 150 MHz clock, so stability should be checked on each board. See [compatibility notes](docs/COMPATIBILITY.md).
Release status: R24.43.8
This is a hardware-tested development release. The developer reports that the test-suite program launch issue and repeated CATALOG operation now work. The earlier revisions passed the numeric, string and ONERR tests and corrected STOP diagnostics and slot-6 disk boot. The complete test suite should be rerun on each supported machine and card configuration; full ROM-token and all-slot compatibility is not yet independently certified.
- [Release notes](docs/RELEASE_R24.43.8.md)
- [Recorded host regression results](docs/R24.43.8_test_results.txt)
- [Build instructions](docs/BUILD.md)
- [Browse source code](source/)
Feedback and contributions
Please report issues through this repository's Issues tab. Include firmware version (VERSION), Apple II model, card and slot, disk operating system, storage device, exact commands or minimal BASIC program, expected native behavior, and actual accelerator behavior. Screenshots of errors and comparative BENCH results are welcome.
