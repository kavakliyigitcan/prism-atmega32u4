# Measurements and how to reproduce them

The physical measurements here were recorded for the original v1.0.0 release, not rerun for later source changes. The toolchain was reported as AVR GCC 7.3.0 with `-Os -flto`. Run `make` and inspect the size report for your build. Flash figures below include the whole firmware, not an isolated parser.

| Original v1.0.0 measurement | Result |
| --- | ---: |
| Application Flash | 22,696 of 28,672 B (79.2%) |
| Static SRAM | 1,293 of 2,560 B (50.5%) |
| Remaining stack watermark after the recorded benchmark | 363 B |
| A/B EEPROM | Two 512 B slots, 361 B payload per record |

[Original footprint and speed chart](footprint_and_speed.svg)

## On-board learning and restart

`python tools/prove_learning.py --port COM3` runs a periodic input stream through the board. The firmware predicts each next sample before updating its weights from that sample. `ema16` is a scaled smoothed absolute error, not an accuracy percentage. In the original run, INT4 fell from 452 to 79 after 139 steps; the last-value baseline was 179 at that point. The script also reports a zero baseline. This is one signal, not a general benchmark.

The script separately exercises a VM addition rule on non-default input channels, a watchdog reboot and four new example pairs. This checks configuration and trained predictor persistence. It is not a physical mid-write power-cut test and does not show exact resumption of training across reboots.

[Original learning curve](autonomous_learning_curve.svg)

## Firmware timings reported for the original release

At 16 MHz, with four active neurons in the reported setup:

- Packed INT4 dot product: 7.70 µs in AVR assembly vs 12.64 µs for the reference C on the same inputs.
- Network prediction: 1.61 ms; prediction plus training and two replay updates: 9.00 ms.
- A five-byte arithmetic VM rule: 39.1 µs. This is **rule execution**, not the time to find a rule.
- The tuner took about 536 ms on that setup. The advertised 10 Hz sampling rate is a target, not a hard deadline.

The current `bench` command restores the live learning state and skips timing the tuner; it prints `autotune_us=0 autotune_skipped=1`. Run the separate learning and persistence scripts on a test board or a saved test checkpoint.

## Rule search limits

`vmForge` considers programs from a fixed grammar, including arithmetic opcodes and `ADD_IMM` patterns, not arbitrary bytecode. The original exhaustive path contains at most 12,816 candidates. A final `ADD_IMM` now has at most one possible operand per prefix: subtract the prefix output from the first exact validation target, with 16-bit wrapping. Every surviving candidate is still checked against the full training and validation sets. Search can block sampling; no hardware timing claim is made for the change.

## Host regression tests

Run `bash tests/check_learning.sh` and `bash tests/check_forge.sh` with a native C++ compiler. The search test needs Git history containing the original release commit. It compares candidate order and output with the old search: 640 cases produced the same answers, with 2,856,747 → 1,733,541 fully evaluated candidates (39.3% fewer) on this dataset. These are candidate counts, not AVR execution times.
