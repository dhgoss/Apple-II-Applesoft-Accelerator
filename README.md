# Apple-II-Applesoft-Accelerator
RP2350 Applesoft BASIC accelerator firmware for the Apple II and any A2Pico2(Lite), with native mode and ProDOS support.  Write high speed graphics games and apps in BASIC with the power of the Raspberry Pi RP2350 dual Arm Cortex‑M33 core microcontroller on your      Apple ][!
What is it?
The Applesoft Accelerator is firmware for the A2Pico2(Lite) Apple II peripheral card that was designed by Oliver Schmidt and Ralle Palaveev https://github.com/oliverschmidt/a2pico.git. It runs an Applesoft-compatible interpreter on the RP2350 while using the Apple II's keyboard, display, speaker and supported disk services. It is a BASIC accelerator, not a general-purpose 6502 CPU accelerator or a complete Apple II emulator.  Write high speed games and programs in Applesoft BASIC with speeds that were only possible before with 6502 assembly. 

Enter accelerator mode with PR#n (where n is the card's slot). Enter NATIVE to return to the original Apple II Applesoft BASIC. A distinctive inverse > cursor indicates accelerated mode. No changes to the Apple II motherboard or its Applesoft ROM are required when using the supported card.
Features:
- Accelerated BASIC expressions, variables, arrays, strings and program control flow.
- Real Apple II text, low-resolution and high-resolution graphics, with optimized screen transfers.
- Native keyboard and speaker support, including the BASIC error bell.
- ProDOS BASIC program loading, saving, cataloging and selected file-management commands.
- Support for menu-driven programs using PRINT CHR$(4);"RUN filename" under ProDOS.
- Program synchronization between native Applesoft and the accelerator, including relocated BASIC programs.
- Automatic preservation of the current program in Pico flash; disk saves provide separate backups.
- Built-in HELP, BENCH and VERSION commands.
  
Hardware and requirements

- A slot-equipped Apple II-family computer (Apple II/II+, IIe or IIgs are intended targets)
- Any A2Pico2(Lite) card. Can be purchased here: https://jcm-1.com/product/a2pico2lite-multi-function-card/ or https://apple2.co.uk/Products#a2pico2lite-smd
- You can also purchase a preprogrammed and tested card from me here: https://www.ebay.com/itm/900200028227
- A USB data cable and a computer for installing firmware.
- ProDOS with BASIC.SYSTEM for the supported disk commands; a working disk controller or equivalent storage device, such as Floppy Emu connected to a compatible controller.

Quick start
1. Back up BASIC programs and any existing firmware before changing the card. Power off the Apple II and remove the card before USB flashing.
2. Download https://github.com/dhgoss/Apple-II-Applesoft-Accelerator/releases/tag/RP2350_R24.43.8.UF2
3. Hold the A2Pico2 BOOTSEL button while connecting USB to the computer. Release it when the removable boot drive appears. Copy the UF2 onto that drive. It should eject/restart automatically.
4. Disconnect USB. With the Apple II powered off, install the card in an available supported slot. Slots 1, 2, 4, 5 and 7 are good starting choices; avoid slot 3 on IIe/IIgs, and leave slot 6 free if it contains your disk controller. On IIgs, configure the corresponding slot for the external card where applicable.
5. Power on the Apple II, boot ProDOS if disk access is needed, and enter PR#n at the native Applesoft prompt, substituting your card's actual slot number. For example, for slot 7:
   PR#7
6. Enter a few BASIC statements to check operation.  For example, write a short program with a For Next loop with Print to see how fast the accelerator speeds up execution.  For example, a For Next loop counting to 1000 takes several seconds in native Applesoft but is almost instantaneous in accelerated mode. Look at the demo disk in Releases for examples of games and demos that demonstrate examples of what is possible when using the accelerator.   
7. Use BENCH to explore accelerator performance and NATIVE to return to the native command prompt.
The accelerator autosaves edits to flash. NEW, LOAD, IMPORT and EXPORT can replace program contents. Save important work to a separate disk file before switching or experimenting.

     All AppleSoft commands should be supported.  In addition, while in accelerator mode you can type HELP / HELP BASIC / HELP DISK / HELP MODE	On-screen command guides.  VERSION will tell you the current version you are using and BENCH will show you the built in speed tests.  Switching back to native AppleSoft is NATIVE and starting the accelerator again is booting PR#n.  How does it work?

The RP2350 serves the slot ROM and mailbox on the Apple II bus while its interpreter evaluates BASIC. The Apple II remains responsible for its original hardware and native disk routines. The firmware uses both RP2350 cores and a configured 200 MHz system clock so it's BASIC interpreter is much faster than the 1MHz 6502. Here is a video of it in action: https://youtu.be/gAHZIg0Qcnk?si=LrwIVSv4_ctpGlKX

Feedback and contributions:
Please report issues through this repository's Issues tab. Include firmware version (VERSION), Apple II model, card and slot, disk operating system, storage device, exact commands or minimal BASIC program, expected native behavior, and actual accelerator behavior. Screenshots of errors and comparative BENCH results are welcome.
