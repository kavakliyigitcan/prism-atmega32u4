#!/usr/bin/env python3
"""Hardware check for the ATmega32U4 firmware (needs pyserial).

1. Autonomy: with no commands sent, the on-chip online-learning step counter must keep advancing.
2. Bit-exactness: the 109-byte network export is CRC-checked, then random inputs are run through a Python
   reference forward pass and `nn_pred` on the chip; the export must be unchanged afterwards.
3. Micro-VM synthesis: verifies `forge` + `vmrun` on a small held-out rule.
4. USB HID (Windows): triggers `hid_tap` (F15, 0x6A) and checks `GetAsyncKeyState(VK_F15)` when available.
5. Prints on-silicon timings from `bench` (the learned state is restored afterwards).
"""
import argparse
import ctypes
import random
import re
import sys
import time

import serial
import serial.tools.list_ports as list_ports

PROMPT = b"leonardo>\r\n"


def crc16_update(crc, data):  # avr-libc _crc16_update (poly 0xA001 reflected)
    crc ^= data
    for _ in range(8):
        crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF


def find_port():
    for p in list_ports.comports():
        if (p.vid, p.pid) == (0x2341, 0x8036):
            return p.device
    sys.exit("No Arduino Leonardo (2341:8036) found; pass --port.")


class Board:
    def __init__(self, port, baud):
        self.s = serial.Serial(port, baud, timeout=2)
        time.sleep(0.3)
        self.s.reset_input_buffer()

    def cmd(self, c):
        self.s.write((c + "\n").encode())
        raw = self.s.read_until(PROMPT)
        if not raw.endswith(PROMPT):
            sys.exit(f"Timeout/garbled reply to {c!r}: {raw!r}")
        return raw[: -len(PROMPT)].decode("ascii", "replace").replace("\r", "").strip()


def parse_export(line):
    parts = line.split()
    if len(parts) != 3 or parts[0] not in ("PRISM_NN7", "PRISM_NN8"):
        sys.exit(f"Unexpected export: {line!r}")
    data, crc = bytes.fromhex(parts[1]), int(parts[2], 16)
    expected = 109 if parts[0] == "PRISM_NN7" else 205
    if len(data) != expected:
        sys.exit(f"Export length {len(data)} != {expected} for {parts[0]}")
    c = 0xFFFF
    for b in data:
        c = crc16_update(c, b)
    if c != crc:
        sys.exit(f"Export CRC mismatch: computed {c:04X}, reported {crc:04X}")
    return data


def reference(data, x):
    hid = 16 if len(data) == 109 else 32
    w_bytes = (6 * hid) // 2 + (hid * 4) // 2
    b_off = 4 + w_bytes
    mask = int.from_bytes(data[:4], "little")
    w = lambda i: ((data[4 + i // 2] >> (4 * (i % 2)) & 15) ^ 8) - 8
    bias = lambda i: (data[b_off + i] ^ 128) - 128
    h = [
        max(0, min(64, (4 * bias(j) + sum(x[i] * w(6 * j + i) for i in range(6))) // 8))
        if mask >> j & 1 else 0
        for j in range(hid)
    ]
    w2_off = 6 * hid
    return [
        max(-127, min(127, (4 * bias(hid + i) + sum(h[j] * w(w2_off + 4 * j + i) for j in range(hid))) // 8))
        for i in range(4)
    ]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--samples", type=int, default=32)
    ap.add_argument("--seed", type=int, default=610)
    a = ap.parse_args()
    if a.samples < 1:
        sys.exit("--samples must be >= 1")

    b = Board(a.port or find_port(), a.baud)
    steps = lambda s: int(re.search(r"steps=(\d+)", s).group(1))
    for c in ("version", "fw_id"):
        print(f"> {c}\n{b.cmd(c)}")
    s1 = b.cmd("status")
    time.sleep(1.5)
    s2 = b.cmd("status")
    print(f"> status\n{s2}")
    gained = steps(s2) - steps(s1)
    print(f"autonomy: online steps advanced by {gained} in 1.5 s with no host commands")
    if gained < 4:
        sys.exit("FAIL: standalone loop is not running")

    b.cmd("auto 0")
    try:
        print(f"> bench\n{b.cmd('bench')}")
        print(f"> nn_info\n{b.cmd('nn_info')}")
        before = b.cmd("exp_nn")
        data = parse_export(before)
        print(f"export OK: {len(data)} bytes, CRC valid, active_mask=0x{int.from_bytes(data[:4], 'little'):08X}")
        rng = random.Random(a.seed)
        ok = 0
        for _ in range(a.samples):
            x = [rng.randint(-64, 64) for _ in range(6)]
            got = list(map(int, b.cmd("nn_pred " + " ".join(map(str, x))).split()[1:5]))
            ok += got == reference(data, x)
        if b.cmd("exp_nn") != before:
            sys.exit("FAIL: network state changed during read-only check")
        print(f"bit-exact matches: {ok}/{a.samples}")

        # Verify micro-VM synthesis + execution
        b.cmd("fclear")
        for x0, x1, y in ((2, 3, 5), (4, 7, 11), (10, -3, 7)):
            b.cmd(f"fadd {x0} {x1} {y}")
        b.cmd("fval 9 8 17")
        forged = b.cmd("forge")
        print(f"> forge\n{forged}")
        if not forged.startswith("FORGED slot="):
            sys.exit(f"FAIL: forge failed: {forged}")
        slot = int(re.search(r"slot=(\d+)", forged).group(1))
        vm_res = b.cmd(f"vmrun {slot} 21 21")
        print(f"> vmrun {slot} 21 21\n{vm_res}")
        if "VM r0=42 fault=0" not in vm_res:
            sys.exit(f"FAIL: unexpected vmrun result: {vm_res}")

        # Verify USB HID keystroke on Windows
        if sys.platform == "win32":
            u32 = ctypes.windll.user32
            u32.GetAsyncKeyState(0x7E)
            hid_res = b.cmd("hid_tap")
            time.sleep(0.05)
            f15 = u32.GetAsyncKeyState(0x7E) & 0xFFFF
            print(f"> hid_tap\n{hid_res} (Windows VK_F15=0x{f15:04X})")
            if "ok=1" not in hid_res or f15 == 0:
                sys.exit("FAIL: USB HID F15 keystroke not observed on host")
    finally:
        b.cmd("auto 1")
    sys.exit(0 if ok == a.samples else 1)


if __name__ == "__main__":
    main()
