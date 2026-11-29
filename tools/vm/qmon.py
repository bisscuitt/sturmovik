#!/usr/bin/env python3
"""Tiny QEMU HMP monitor client over a unix socket.

Usage:
  qmon.py SOCK cmd "<hmp command>"        run one HMP command, print output
  qmon.py SOCK shot OUT.png               screendump -> PNG
  qmon.py SOCK keys KEY [KEY ...]         sendkey each (e.g. ret, up, alt-f4,
                                          'text:hello world' types a string)
  qmon.py SOCK quit                       quit QEMU

Never touches any X display; everything goes through the monitor socket.
"""
import os
import socket
import sys
import tempfile
import time

PROMPT = b"(qemu) "


def _recv_until_prompt(s, timeout=10.0):
    s.settimeout(timeout)
    buf = b""
    while not buf.endswith(PROMPT):
        try:
            chunk = s.recv(65536)
        except socket.timeout:
            break
        if not chunk:
            break
        buf += chunk
    return buf


def hmp(sock_path, commands, timeout=10.0):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(sock_path)
    _recv_until_prompt(s, timeout)  # banner
    outs = []
    for c in commands:
        s.sendall(c.encode() + b"\n")
        if c.strip() == "quit":
            # wait for QEMU to close the socket so the quit really happened
            s.settimeout(timeout)
            try:
                while s.recv(4096):
                    pass
            except OSError:
                pass
            outs.append("")
            break
        raw = _recv_until_prompt(s, timeout)
        txt = raw.decode(errors="replace").replace("\r", "")
        # strip echoed command (with terminal escape noise) and prompt
        lines = [l for l in txt.split("\n") if not l.startswith("(qemu)")]
        lines = [l for l in lines if c not in l and "\x1b" not in l]
        outs.append("\n".join(lines).strip())
    s.close()
    return outs


CHARMAP = {
    " ": "spc", "\n": "ret", "\t": "tab", "-": "minus", "=": "equal",
    "[": "bracket_left", "]": "bracket_right", ";": "semicolon",
    "'": "apostrophe", "`": "grave_accent", "\\": "backslash", ",": "comma",
    ".": "dot", "/": "slash", "*": "asterisk",
    "_": "shift-minus", "+": "shift-equal", "{": "shift-bracket_left",
    "}": "shift-bracket_right", ":": "shift-semicolon", '"': "shift-apostrophe",
    "~": "shift-grave_accent", "|": "shift-backslash", "<": "shift-comma",
    ">": "shift-dot", "?": "shift-slash", "!": "shift-1", "@": "shift-2",
    "#": "shift-3", "$": "shift-4", "%": "shift-5", "^": "shift-6",
    "&": "shift-7", "(": "shift-9", ")": "shift-0",
}


def text_to_keys(t):
    keys = []
    for ch in t:
        if ch.isalpha() and ch.isupper():
            keys.append("shift-" + ch.lower())
        elif ch.isalnum():
            keys.append(ch.lower())
        elif ch in CHARMAP:
            keys.append(CHARMAP[ch])
        else:
            raise SystemExit(f"qmon: cannot type {ch!r}")
    return keys


def ppm_to_png(ppm, png):
    try:
        from PIL import Image
        Image.open(ppm).save(png)
    except ImportError:
        os.system(f"convert '{ppm}' '{png}'")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    sock, op, args = sys.argv[1], sys.argv[2], sys.argv[3:]
    if op == "cmd":
        for o in hmp(sock, [" ".join(args)]):
            if o:
                print(o)
    elif op == "shot":
        out = os.path.abspath(args[0])
        fd, ppm = tempfile.mkstemp(suffix=".ppm", dir=os.path.dirname(out))
        os.close(fd)
        try:
            hmp(sock, [f"screendump {ppm}"])
            for _ in range(50):
                if os.path.getsize(ppm) > 0:
                    break
                time.sleep(0.05)
            ppm_to_png(ppm, out)
        finally:
            os.unlink(ppm)
        print(out)
    elif op == "keys":
        cmds = []
        for k in args:
            if k.startswith("text:"):
                cmds += [f"sendkey {x}" for x in text_to_keys(k[5:])]
            elif k.startswith("sleep:"):
                cmds.append(("sleep", float(k[6:])))
            else:
                cmds.append(f"sendkey {k}")
        # send in chunks so sleeps are honoured
        batch = []
        for c in cmds + [None]:
            if c is None or isinstance(c, tuple):
                if batch:
                    for o in hmp(sock, batch):
                        if o:
                            print(o)
                    batch = []
                if c is not None:
                    time.sleep(c[1])
            else:
                batch.append(c)
    elif op == "quit":
        hmp(sock, ["quit"])
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == "__main__":
    main()
