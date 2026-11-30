Sturmovik - a reimplementation of the DOS flight sim "Su-25 Stormovik" (EA, 1990)
=================================================================================

This project was built almost entirely by an AI (Anthropic's Claude), directed
and briefly play-tested by the repository owner. It has NOT yet been
thoroughly play-tested by humans, so expect bugs; README-project.md has the
details, and bug reports are welcome on the project page.

This package contains only the program. You need the original game's files.

1. Copy the files of your original Su-25 Stormovik installation (SU25.EXE and
   SU25.0 .. SU25.6) into the su25/ folder next to the program.
   (Or put them anywhere and start with:  ./sturmovik --data /path/to/su25)
   The AppImage is the same program as one file: put the su25 folder with the
   game files next to the .AppImage file instead.

2. Run it:   ./sturmovik
   Add --modern for higher resolution, widescreen, a longer view distance and
   smoother frames (README-project.md, "Modern display", lists every option).
   Steam Deck: README-project.md, "Steam Deck", has the steps.

In flight, F12 shows the keys. Alt+Enter switches between a window and
fullscreen. Gamepads and flight sticks work; controls can be
changed in ~/.config/sturmovik/settings.ini, which is written on the first run.
Saves are kept in ~/.config/sturmovik/su25.cfg.

Steam Deck: add the program to Steam with "Add a Non-Steam Game" and the
launch option --fullscreen (README-project.md, "Steam Deck", has the steps).

Requirements: Linux x86_64 with glibc 2.35 or newer (Ubuntu 22.04, Debian 12,
Fedora 36 or later), X11 or Wayland, and ALSA/PulseAudio/PipeWire for sound.
SDL3 is built in.

Sturmovik is free software under the GNU GPL, version 3 or later
(licenses/LICENSE). Bundled libraries: licenses/.
Project page: https://github.com/paran01d/sturmovik
