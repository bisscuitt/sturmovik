Sturmovik - a reimplementation of the DOS flight sim "Su-25 Stormovik" (EA, 1990)
=================================================================================

This project was built almost entirely by an AI (Anthropic's Claude), directed
and briefly play-tested by the repository owner. It has NOT yet been
thoroughly play-tested by humans, and this Windows build has NOT yet been
tested on real hardware: only under Wine and in a Windows 10 virtual machine.
Expect bugs; README-project.md has the details, and bug reports are welcome on
the project page.

This package contains only the program. You need the original game's files.

1. Copy the files of your original Su-25 Stormovik installation (SU25.EXE and
   SU25.0 .. SU25.6) into the su25\ folder next to sturmovik.exe.
   (Or put them anywhere and start it from a command prompt with:
       sturmovik.exe --data C:\path\to\su25 )

2. Run sturmovik.exe (double-click it).
   For higher resolution, widescreen, a longer view distance and smoother
   frames start it with --modern, e.g. from a shortcut whose target is
       "C:\Games\sturmovik\sturmovik.exe" --modern
   (README-project.md, "Modern display", lists every option).

In flight, F12 shows the keys. Alt+Enter switches between a window and
fullscreen. Gamepads and flight sticks work; controls can be
changed in %APPDATA%\sturmovik\settings.ini, which is written on the first run
(paste %APPDATA%\sturmovik into the Explorer address bar to open the folder).
Saves are kept in %APPDATA%\sturmovik\su25.cfg.

Messages (and the --help text) appear when sturmovik.exe is started from a
command prompt or PowerShell window.

Requirements: Windows 10 or 11, 64-bit. Nothing to install: SDL3 is built in
and only DLLs that come with Windows are used. Windows SmartScreen may warn
about an unknown publisher because the program is not signed: "More info",
then "Run anyway".

Sturmovik is free software under the GNU GPL, version 3 or later
(licenses\LICENSE.txt). Bundled libraries and runtime notices: licenses\.
Project page: https://github.com/paran01d/sturmovik
