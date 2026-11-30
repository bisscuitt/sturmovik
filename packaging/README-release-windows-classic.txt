Sturmovik - a reimplementation of the DOS flight sim "Su-25 Stormovik" (EA, 1990)
Classic Windows build: Windows 98 SE, ME, 2000, XP (and later), 32-bit
=================================================================================

This project was built almost entirely by an AI (Anthropic's Claude), directed
and briefly play-tested by the repository owner. It has NOT yet been
thoroughly play-tested by humans, and this classic build has NOT yet been
tested on real hardware: only under Wine and in Windows 98 SE and XP virtual
machines (QEMU, with an emulated Sound Blaster 16 and AdLib), not on a real
Windows 98 or XP PC or a real sound card, so expect bugs; README-project.md
has the details, and bug reports are welcome on the project page.

This package contains only the program. You need the original game's files.

1. Copy the files of your original Su-25 Stormovik installation (SU25.EXE and
   SU25.0 .. SU25.6) into the su25\ folder next to sturmovik.exe.
   (Or put them anywhere and start it with
       sturmovik.exe --data C:\path\to\su25 )

2. Run sturmovik.exe (double-click it).

In flight, F12 shows the keys. Alt+Enter switches between a window and
fullscreen (DirectDraw 640x480 in 256 colours; without DirectX a window
covering the screen). A joystick set up in the Control Panel works (the
[joystick] section of the settings). --modern (higher resolution, longer
view distance) works too but needs a fast PC.

Settings and saves: settings.ini and su25.cfg in the "sturmovik" folder of
the Application Data folder (Windows XP: %APPDATA%\sturmovik; Windows 98:
C:\WINDOWS\Application Data\sturmovik, or a "config" folder next to
sturmovik.exe when Windows has no Application Data folder). settings.ini is
written on the first run. Messages go to sturmovik.log next to the program
(on XP they appear in the command prompt when started from one).

Sound: the music and effects play through DirectSound (DirectX 5 or later),
else through the normal wave output. With "AdLib" chosen in the game:
  - Windows 98 / ME: a real OPL2/OPL3 FM chip at port 388h (AdLib, Sound
    Blaster and compatible cards with FM) is detected and plays the music
    itself, as under DOS; otherwise the chip is emulated.
  - Windows 2000 / XP: user programs may not touch I/O ports, so the chip is
    emulated, unless inpout32.dll (a third-party port I/O driver, not
    included) is next to sturmovik.exe and settings.ini says
        [sound]
        hardware = on
    hardware = on also sends the "PC speaker" choice to the real speaker;
    hardware = off always uses the emulation.
sturmovik.log says which way was taken.

Requirements: a Pentium II or later (no SSE needed), Windows 98 SE or later,
DirectX 5 or later recommended (fullscreen and sound; DirectX 6.1 comes with
98 SE). Only DLLs that come with Windows are used.

Sturmovik is free software under the GNU GPL, version 3 or later
(licenses\LICENSE.txt). Bundled libraries and runtime notices: licenses\.
Project page: https://github.com/paran01d/sturmovik
