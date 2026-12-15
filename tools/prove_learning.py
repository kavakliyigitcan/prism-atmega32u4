#!/usr/bin/env python3
"""On-silicon proof of two claims:
1. Prequential learning beats the "repeat last value" (persist16) baseline on unseen dynamical steps.
2. Neural-to-VM crystallization (`cryst`) extracts a verified bytecode rule directly from the trained INT4 network.
"""
import argparse
import math
import re
import sys
import time

import serial
import serial.tools.list_ports as list_ports

PROMPT = b"leonardo>\r\n"


def find_port():
    for p in list_ports.comports():
        if (p.vid, p.pid) == (0x2341, 0x8036):
            return p.device
    sys.exit("No Arduino Leonardo (2341:8036) found; pass --port.")


def cmd(s, c):
    s.write((c + "\n").encode())
    raw = s.read_until(PROMPT)
    if not raw.endswith(PROMPT):
        sys.exit(f"Timeout on {c!r}: {raw!r}")
    return raw[: -len(PROMPT)].decode("ascii", "replace").replace("\r", "").strip()


def clamp(v, lo=-64, hi=64):
    return max(lo, min(hi, int(round(v))))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port")
    ap.add_argument("--steps", type=int, default=140)
    a = ap.parse_args()
    if a.steps < 1:
        sys.exit("--steps must be >= 1")

    with serial.Serial(a.port or find_port(), 115200, timeout=3) as s:
        time.sleep(0.3)
        s.reset_input_buffer()
        cmd(s, "auto 0")
        try:
            # --- Proof 1: Coupled oscillating wave (prequential: predict BEFORE train on every unseen step) ---
            cmd(s, "nn_reset 16")
            w = 0.42  # rad/step (~15 steps/cycle -> significant velocity so persistence lags)
            prev = [0, 0, 0, 0]
            ema_hist = []
            for t in range(a.steps):
                cur = [
                    clamp(48 * math.sin(w * t)),
                    clamp(48 * math.cos(w * t)),
                    clamp(40 * math.sin(w * t + 0.8)),
                    clamp(40 * math.cos(w * t + 0.8)),
                ]
                nxt = [
                    clamp(48 * math.sin(w * (t + 1))),
                    clamp(48 * math.cos(w * (t + 1))),
                    clamp(40 * math.sin(w * (t + 1) + 0.8)),
                    clamp(40 * math.cos(w * (t + 1) + 0.8)),
                ]
                x = [cur[0], cur[1], cur[2], cur[3], clamp(cur[0] - prev[0]), clamp(cur[1] - prev[1])]
                prev = cur
                out = cmd(s, "feed " + " ".join(map(str, x + nxt)))
                m = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", out)}
                if t in (0, 20, 40, 60, 80, 100, 120, a.steps - 1):
                    print(f"wave step={t:3d}  ema16={m['ema16']:3d}  persist16={m['persist16']:3d}")
                ema_hist.append((t, m["ema16"], m["persist16"]))

            st = cmd(s, "status")
            print(f"> status (after wave)\n{st}")
            final_ema, final_persist = ema_hist[-1][1], ema_hist[-1][2]
            if final_ema >= final_persist:
                sys.exit(f"FAIL: ema16 ({final_ema}) did not beat persist16 ({final_persist})")
            gain_pct = 100.0 * (final_persist - final_ema) / final_persist
            print(f"PASS Proof 1: INT4 ema16={final_ema} beat persist16={final_persist} by {gain_pct:.1f}% on unseen wave steps!")

            # --- Proof 2: Live NN -> Micro-VM Crystallization on NON-DEFAULT channels (2, 3) + Physical Reboot ---
            cmd(s, "nn_reset 16")
            pairs = [
                (8, 4), (-8, 6), (12, -4), (10, 8), (-10, -4), (14, -6),
                (-6, 12), (6, 10), (-12, 8), (4, -10), (16, -4), (-8, -6),
                (10, 6), (-14, 6), (6, -12), (12, -8),
            ]
            for ep in range(10):
                for a0, b0 in pairs:
                    y0 = clamp(a0 + b0)
                    # Put signal on channels 2 and 3 (NOT default 0 and 1!)
                    cmd(s, f"feed 0 0 {a0} {b0} 0 0 {y0} 0 0 0")
            cmd(s, "nn_step 25")
            cryst_out = cmd(s, "cryst")
            print(f"> cryst\n{cryst_out}")
            if not cryst_out.startswith("CRYST slot=") or not ("ch0=2 ch1=3" in cryst_out or "ch0=3 ch1=2" in cryst_out):
                sys.exit(f"FAIL Proof 2: expected crystallized rule on channels (2,3), got: {cryst_out}")
            m_sl = re.search(r"slot=(\d+)", cryst_out)
            m_ch = re.search(r"ch0=(\d+) ch1=(\d+)", cryst_out)
            slot_num = int(m_sl.group(1))
            exp_tok = f"s{slot_num}=01@{m_ch.group(1)},{m_ch.group(2)}"
            # Take 2 real ADC readings so chMin/chMax auto-scaling is populated from live sensors before saving
            cmd(s, "auto 1")
            time.sleep(0.25)
            cmd(s, "auto 0")
            scale_before = cmd(s, "scale_info")
            print(f"> scale_info (before reboot)\n{scale_before}")
            save_out = cmd(s, "save")
            print(f"> save\n{save_out}")
            if not save_out.startswith("OK saved"):
                sys.exit(f"FAIL: save failed: {save_out}")
            print(f"> reboot (physical WDT reset to prove EEPROM active={slot_num}, {exp_tok}, and sensor scale persistence)")
            s.write(b"reboot\n")
            s.flush()
        finally:
            pass

    # Wait for physical ATmega32U4 WDT reboot and USB re-enumeration
    time.sleep(2.5)
    port_name = a.port or find_port()
    deadline = time.time() + 10.0
    while time.time() < deadline:
        try:
            with serial.Serial(port_name, 115200, timeout=3) as s2:
                time.sleep(0.4)
                s2.reset_input_buffer()
                vm_after = cmd(s2, "vm_info")
                sc_after = cmd(s2, "scale_info")
                nn_after = cmd(s2, "nn_info")
                print(f"> vm_info (after physical reboot)\n{vm_after}")
                print(f"> scale_info (after physical reboot)\n{sc_after}")
                print(f"> nn_info (after physical reboot)\n{nn_after}")
                if f"active={slot_num}" not in vm_after or exp_tok not in vm_after:
                    sys.exit(f"FAIL Proof 2 reboot: active VM slot/channels lost: {vm_after}")
                if "SCALE valid=1" not in sc_after:
                    sys.exit(f"FAIL Proof 2 reboot: sensor scaling lost: {sc_after}")
                # Test the crystallized VM program on BRAND-NEW unseen pairs never shown during training!
                for ua, ub in ((17, 25), (-19, 7), (0, 33), (-11, -13)):
                    vres = cmd(s2, f"vmrun {slot_num} {ua} {ub}")
                    if f"VM r0={ua + ub} fault=0" not in vres:
                        sys.exit(f"FAIL Proof 2 unseen vmrun ({ua},{ub}): {vres}")
                print(f"PASS Proof 2: active VM ({exp_tok}), unseen vmrun pairs, AND sensor scaling survived physical WDT reboot!")
                return
        except Exception:
            time.sleep(0.3)
    sys.exit("FAIL: board did not come back after physical reboot")


if __name__ == "__main__":
    main()
