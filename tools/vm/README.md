# Headless Win98 SE / XP SP3 test VMs

These scripts run QEMU with no window and no sound (`-display none`, and the `none` audio backend for the SB16, the AdLib and the PC speaker). The monitor listens on a unix socket. VM state lives in `build/vm/`, which git ignores; the product key is kept in `build/vm/product.key`.

| script | purpose |
|---|---|
| `vm-run.sh --os win98\|xp [opts] <dir> [timeout]` | Shared runner. `win98-run.sh` and `xp-run.sh` are wrappers for it with the same options. |
| `win98-run.sh [opts] <dir> [timeout]` | Boots a throwaway overlay of `build/vm/win98.qcow2` with `<dir>` attached as D:. It runs `D:\RUN.BAT` and copies D: back to `<dir>/out/drive/`. Screenshots go to `<dir>/out/shots/`, and COM1 output goes to `<dir>/out/serial.log`. |
| `win98-sendkey.sh keys...` | Sends keys to the running VM, for example `ret`, `down`, `alt-f4`, `text:abc` or `wait:2`. `--cmd "<hmp>"` sends a raw monitor command. |
| `win98-shot.sh [out.png] [--stage]` | Takes a screenshot of the running VM now. |
| `win98-install.sh [prepare\|provision\|boot\|finalize\|all]` | Builds the base image from the SE CD, unattended. It takes about 45 minutes. |
| `xp-install.sh [prepare\|boot\|finalize\|all]` | Builds `build/vm/xp/xp.qcow2` from the retail SP3 CD plus a WINNT.SIF floppy (key from `build/vm/xp/keys.txt`, KEY_INDEX picks the line). About 5 minutes under KVM. `all` then runs `xp-add-sb16.sh`. |
| `xp-add-sb16.sh` | Installs XP's in-box SB16 WDM driver into the XP base by driving the Add Hardware wizard (XP Setup doesn't detect the ISA sb16). |
| `win98-exports.sh` | Writes the DLL export lists to `build/vm/exports/{win98se,xpsp3}/`. |
| `qmon.py`, `pe_exports.py` | Helpers: a monitor client and a PE export lister. |
| `guest/` | Sources for `C:\STURM` (AUTORUN.BAT, findrun/w98shut) and for the test exes hello98 and ddtest. These are `-nostdlib` builds with kernel32, user32, gdi32, ddraw, dsound and winmm imports only. |

## Writing RUN.BAT

The test drive is D: on Win98 and E: on XP (the CD-ROM took D:). The working directory is the test drive root, so use relative paths.

- COMMAND.COM does not wait for GUI programs, so start them with `START /W prog.exe`.
- `echo x > COM1` or `type log.txt > COM1` sends text live to `out/serial.log`.
- When RUN.BAT ends, Windows powers off. To keep the VM up instead, create `D:\NOSHUT.TXT`.
- Write-behind caching is disabled in the base image, so files reach D: right away and survive a timeout kill.

## Changing the base image

Run `win98-run.sh --commit <dir>` with a RUN.BAT that installs or configures something. When the run status is `ok`, the system disk changes are merged into `win98.qcow2`.

## Why TCG and `pentium3,-apic`

- **No KVM.** Under KVM on this Zen 3 host, Win98 hits the known 9x TLB bug: Explorer crashes and you get errors like "SHELL32.DLL linked to missing export". Use TCG.
- **No local APIC.** With an APIC, one Setup boot stage hangs because PIC interrupts never reach the CPU, so the BIOS tick never advances.

## XP specifics

- KVM, `-cpu qemu32`, 512 MB, Cirrus (800x600x16 desktop). Autologon as Administrator with no password.
- The RTC is pinned to the install time (`build/vm/xp/rtc-base`), so the 30-day activation grace period never runs out. The guest clock always starts at that date.
- `C:\STURM\AUTORUN.CMD` waits up to 40 s for the test drive to appear, then runs `RUN.BAT > RUNBAT.LOG 2>&1` and calls `shutdown -s -f -t 0`.
- A GUI program started with `START /W` from a batch attaches to the console, so its messages don't reach any file. Run it without START and redirect instead (`prog.exe > LOG.TXT 2>&1`); CMD waits for it.
- Write caching is not disabled on XP. A timeout kill may lose the last few seconds of writes.
