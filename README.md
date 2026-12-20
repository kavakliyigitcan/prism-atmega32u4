# PRISM for Arduino Leonardo

PRISM is a small neural network that **learns on the ATmega32U4**, not just a model trained elsewhere and copied to the board. It predicts the next sensor reading, checks that prediction against the real reading, then updates its 4-bit weights. The firmware runs without the Arduino core or a computer attached.

[English](#what-runs-on-the-board) · [Türkçe](#türkçe) · [Measurements and reproduction](docs/benchmarks.md)

## What runs on the board

- **Network:** 6 inputs, up to 32 hidden neurons, 4 outputs. The two layers have **320 weight slots**, not 32 weights. Packed weights occupy 160 B; another 160 B holds fractional updates that would otherwise round away.
- **Learning:** The board updates weights from new readings and a short replay buffer. The tuner tests proposed changes on a separate slice of its replay buffer (not an independent test set). Rejection can restore the model’s weights, biases, active-neuron mask and accumulated updates in RAM.
- **Persistence:** EEPROM keeps weights, biases, selected counters, sensor calibration and VM modules across restart. It does **not** keep the replay buffer or fractional updates. Restart recovers the trained predictor, not the exact training session.
- **Rule search:** An optional tiny bytecode VM runs arithmetic rules. The firmware searches a bounded set of short programs and checks examples; it does not invent arbitrary algorithms. Search and tuning can delay readings.

## What the experiment showed

In one periodic-wave test recorded on a physical Leonardo, PRISM’s error score was **79 vs 179** for repeating the last value (lower is better). This shows on-board learning can help on that signal. It does not establish an advantage on arbitrary sensor streams, or against a simple linear predictor. The [benchmark notes](docs/benchmarks.md) link to the test and describe the limits.

## Build and reproduce

Use **AVR GCC / AVR Libc / AVR Binutils** (the Arduino board library is not used).

```sh
make
```

The default is the text console. An optional [binary console profile](docs/binary-console.md) supports the core training commands without replacing the existing tools.

On Windows: `.\build.ps1`. With a Leonardo already running PRISM and `pyserial` installed:

```sh
python tools/prove_learning.py --port COM3
```

Replace `COM3` with your device’s serial port. **The test resets the learning state, writes a test checkpoint to EEPROM, and reboots the board.** Use a test board or save your own model first.

[Source](src/) · [Hardware layer](hal/) · [Verification scripts](tools/)

## Türkçe

PRISM, Arduino Leonardo’nun üzerinde **kendi 4 bit ağırlıklarını güncelleyen** küçük bir sinir ağı. Bir sonraki sensör değerini tahmin ediyor, gerçek değer gelince hatasından öğreniyor. 32, gizli nöron kapasitesi; iki katmanda toplam 320 ağırlık yuvası var.

Kötü sonuç veren ayarlar RAM’de geri alınabiliyor. Elektrik kesilip açıldığında EEPROM’dan ağırlıklar geri geliyor, ama son eğitim örnekleri ve henüz ağırlığa dönüşmemiş küçük güncellemeler gelmiyor. Yani tahmin korunuyor, eğitim birebir kaldığı yerden devam etmiyor.

Fiziksel Leonardo’da yapılan bir dalga testinde hata skoru **79’a karşı 179**: o akışta son değeri tekrarlamaktan daha iyi. Her sinyalde ya da basit doğrusal tahminden daha iyi olduğu gösterilmiş değil. [Ölçümler ve tekrar adımları](docs/benchmarks.md).

## Credits and license

Created by [Yiğitcan Kavaklı](https://github.com/kavakliyigitcan), with implementation and review assistance from Gemini and ChatGPT. [PolyForm Noncommercial 1.0.0](LICENSE); commercial use requires separate permission from the author.
