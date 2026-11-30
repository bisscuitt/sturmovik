> [!WARNING]
> **Not yet tested on real hardware.** Sturmovik was built almost entirely by an AI (Anthropic's Claude) and has not yet been thoroughly play-tested by humans.
> - The **Windows x64** build has only been tested under Wine and in a Windows 10 virtual machine.
> - The **classic Windows (98 SE / XP)** build has only been tested under Wine and in Windows 98 SE and XP virtual machines (QEMU, with an emulated Sound Blaster 16 and AdLib). It has not run on a real Windows 98 or XP PC, a real AdLib or Sound Blaster card, or with a joystick.
>
> Expect bugs; reports are welcome in the issues.

**Packages** (none contains game data: copy your original `SU25.EXE` and `SU25.0`–`SU25.6` into the `su25/` folder):
- `sturmovik-<ver>-linux-x86_64.tar.gz`: Linux x86_64 (and Steam Deck), glibc 2.35+
- `sturmovik-<ver>-linux-x86_64.AppImage`: the same as one file; put an `su25` folder with the game files next to it
- `sturmovik-<ver>-windows-x86_64.zip`: Windows 10/11 x64
- `sturmovik-<ver>-windows-classic-x86.zip`: Windows 98 SE / XP, 32-bit, Pentium Pro / Pentium II or newer; on Windows 98 a real AdLib-compatible FM chip is used when present
