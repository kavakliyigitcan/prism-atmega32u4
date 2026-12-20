#!/usr/bin/env python3
"""Offline end-to-end comparison of text and binary firmware with stubbed hardware."""
from pathlib import Path
import random
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def crc(data):
    c = 0xFFFF
    for x in data:
        c ^= x
        for _ in range(8):
            c = (c >> 1) ^ (0xA001 if c & 1 else 0)
    return c.to_bytes(2, "little")


def frame(op, payload=b""):
    data = bytes((op, len(payload))) + payload
    return b"\xa5" + data + crc(data)


def replies(raw):
    out = []
    while raw:
        assert len(raw) >= 6 and raw[0] == 0x5A
        op, result, size = raw[1:4]
        assert len(raw) >= size + 6
        end = 4 + size
        assert crc(raw[1:end]) == raw[end:end+2]
        out.append((op, result, raw[4:end]))
        raw = raw[end + 2:]
    return out


def main():
    with tempfile.TemporaryDirectory() as td:
        text, binary = (str(Path(td) / x) for x in ("text", "binary"))
        common = ["c++", "-std=c++11", "-Os", "-Wall", "-Wextra", "-Werror",
                  "-fsanitize=undefined", "-fno-sanitize-recover=all",
                  "-Itools/console_test/include", "-Ihal", "tools/console_test/hal.cpp",
                  "src/main.cpp", "src/nn_int4.cpp", "src/eeprom_ab.cpp", "src/micro_vm.cpp"]
        for path, flags in ((text, []), (binary, ["-DPRISM_BINARY_CONSOLE"])):
            subprocess.run(common + flags + ["-o", path], cwd=ROOT, check=True)

        def run(path, data):
            return subprocess.run([path], input=data, capture_output=True, check=True).stdout

        bad = frame(3, b"\x00")
        bad = bad[:-1] + bytes([bad[-1] ^ 1])
        packet = b"\x00\xfa" + bad + frame(3, b"\x02") + frame(99) + frame(5, bytes(10))
        packet += frame(1) + frame(3, b"\x00") + frame(2)
        responses = replies(run(binary, packet))
        assert responses == [(3, 4, b""), (3, 1, b""), (99, 3, b""), (5, 2, b""),
                             (1, 0, b"\x01"), (3, 0, b""), (2, 0, b"\x00\x10" + bytes(8))], responses

        def encode(vals):
            return bytes(v & 255 for v in vals)

        g = random.Random(2799)
        txt = ["auto 0"]
        binary_requests = [frame(3, b"\x00")]
        for i in range(96):
            # Include the signed lower boundary and the sync byte as payload values.
            seq = [g.randint(-128, 127) for _ in range(10)]
            txt.append("nn_pred " + " ".join(map(str, seq[:6])))
            binary_requests.append(frame(4, encode(seq[:6])))
            txt.append("feed " + " ".join(map(str, seq)))
            binary_requests.append(frame(5, encode(seq)))
        txt.append("status")
        binary_requests.append(frame(2))
        ra = run(text, ("\n".join(txt)+"\n").encode()).decode().split("leonardo>\r\n")[:-1]
        rb = replies(run(binary, b"".join(binary_requests)))
        assert len(ra) == len(rb) == len(txt)
        for string, (op, result, data) in zip(ra, rb):
            assert result == 0
            if op == 4:
                assert list(map(int, string.split()[1:5])) == [v if v < 128 else v-256 for v in data]
            elif op == 5:
                want = tuple(map(int, re.findall(r"=(\d+)", string)))
                assert want == tuple(int.from_bytes(data[i:i+2], "little") for i in (0, 2, 4))
            elif op == 2:
                assert "steps=96 " in string and int.from_bytes(data[2:6], "little") == 96
        print("PASS: 96 text/binary prediction and training pairs; invalid frame cannot change mode")


if __name__ == "__main__":
    main()
