# Optional compact USB console

The default build and the existing text-console tools are unchanged. The compact
console is a separate firmware build, not a runtime switch. It keeps the
autonomous ADC/learning/VM/EEPROM loop and exposes only basic online-learning
commands. It is not a binary equivalent of every text command: it does not expose
benchmarks, EEPROM changes, exports/imports, VM debug commands, or HID commands.
The normal text build still supports those commands.

Build with the normal AVR compiler tools:

```sh
make
make CONSOLE=binary
make compare-console
python3 tools/test_console.py
```

The binary firmware is built under `build/binary/`; `build/` still contains the
text firmware. The comparison also links a no-console variant for measurement
only (do not flash it to use the normal CLI). Compare flash (.text + .data) and
static SRAM (.data + .bss + .noinit), with the same compiler and options.
Text-minus-no-console is the **whole** linked text console's cost, including
commands, format strings, formatting code, and any other linked code that is
reachable only from the console. It is not the cost of token parsing alone.
Text-minus-binary compares feature sets rather than equivalent implementations.
The two budgets do not measure actual stack use.

## Protocol v1

Request: `A5 opcode length data[length] crc_lo crc_hi` (length 0 through 10).
Reply: `5A opcode status length data[length] crc_lo crc_hi`.

CRC-16 starts at 0xFFFF and uses reflected polynomial 0xA001. It includes every
field after the sync byte and before the CRC bytes. CRC detects ordinary serial
corruption; it does not provide authenticity. Multibyte values are little-endian.
A signed sample or predicted value is two's complement. Partial requests are
discarded when the next byte arrives after a gap of at least 250 ms. A complete
bad checksum returns status 4 without executing a command. Oversize requests are
discarded. After a timeout, wait at least 250 ms before sending another
request. Transmit one frame and wait for its reply before sending another.

- `01`, version: no data. Reply: protocol version (one byte, currently 1).
- `02`, status: no data. Reply: automatic mode (u8), active neurons (u8),
  online steps (u32), model EMA error ×16 (u16), last-value EMA error ×16 (u16).
- `03`, automatic mode: a single byte (0 off, 1 on). Empty success reply.
- `04`, predict: six signed sample bytes. Reply: four signed predicted values.
  Does not train.
- `05`, feed: six signed input bytes then four signed target bytes. Requires
  automatic mode off. Reply: sum of absolute prediction errors across the four
  outputs (u16), model EMA error ×16 (u16), last-value EMA error ×16 (u16).
  Predicts before training, as with the text console's `feed` command.

Status: 0 success; 1 incorrect argument count or values; 2 automatic mode is
still on; 3 unknown opcode; 4 bad checksum. Error replies have no data.
