# PRISM ATmega32U4 (`v1.0.0`)

**Zero-Arduino bare-metal firmware for the Arduino Leonardo (`ATmega32U4`, 16 MHz, 2.5 KB SRAM).**  
Runs an AVR `muls`-accelerated `6 → 32 → 4` packed-INT4 neural network with on-chip prequential learning, disjoint held-out validation & full `r1/r2` rollback, a bounded zero-UB bytecode VM with neural-to-VM rule crystallization & live takeover, power-loss-safe A/B EEPROM persistence (including sensor scaling and VM channel maps), and a **composite USB CDC + HID Keyboard** stack.

> [Türkçe Dokümantasyon için aşağı kaydırın / Scroll down for full Turkish documentation](#türkçe-dokümantasyon)

![Footprint & On-Silicon Speed](docs/footprint_and_speed.svg)

## Architecture

```mermaid
flowchart LR
  ADC["ATmega32U4 10-bit ADC (10 Hz)<br/>Die Temp | 1.1V Bandgap | A0 | A1"] --> Scale["Auto-Ranging Normalizer<br/>(EEPROM-persisted Min/Max -> [-64, 64])"]
  Scale --> Online["nnOnlineStep() [Prequential]<br/>1. Predict BEFORE training (256x EMA)<br/>2. AVR MULS ASM INT4 + carry-over residue<br/>3. Train live + 2x hybrid replay"]
  Online --> PWM["Timer4 Fast PWM (OC4A / D13)<br/>Driven by NN or active VM (&gt;=75% match)"]
  Online --> Tune["Self-Triggered AutoTuner<br/>(Disjoint train/val split, full r1/r2 rollback)<br/>Grow / Prune / Sparsify / Quota Arbitration"]
  Tune --> Cryst["Dynamic-Channel NN -&gt; Micro-VM<br/>(Active slot + ch0/ch1 persisted)"]
  Tune --> EEP["A/B EEPROM (2 x 512 B, CRC-16)<br/>Fallback to older valid slot + 600 s wear guard"]
  Tune --> HID["Composite USB CDC + HID (EP4)<br/>F15 alert on drift when armed"]
```

## On-Silicon Proofs (`tools/prove_learning.py`)

![On-Silicon Prequential Proof](docs/autonomous_learning_curve.svg)

1. **Beating the "Repeat Last Value" (`persist16`) Baseline on Unseen Steps:**  
   Starting from a clean cold reset (`nn_reset 16`), streaming a coupled oscillating wave (`feed`, strictly prequential: predict *before* training on every unseen step), the on-chip INT4 network drops from `ema16=452` to **`ema16=79`** (`best16=74`) vs **`persist16=179`** (**−55.9%** lower error; `zero16=441`).
2. **Live NN-to-VM Crystallization + Physical WDT Reboot Persistence:**  
   After on-chip INT4 training on non-default channels (`ch0=2, ch1=3`), `cryst` extracts `CRYST slot=0 code=01 ch0=2 ch1=3` (`ADD`, verified 0-error on held-out targets), saves to A/B EEPROM, triggers a **physical Watchdog reboot**, and verifies after USB re-enumeration that:
   - `vm_info` restores `active=0` and `s0=01@2,3`,
   - `scale_info` restores `SCALE valid=1` with persisted sensor `min/max`,
   - `vmrun 0` passes 4/4 brand-new unseen test pairs (`17+25=42`, `-19+7=-12`, `0+33=33`, `-11+-13=-24`).

| Step | `ema16` (INT4) | `persist16` (Repeat-Last) | Advantage vs Persistence |
|---:|---:|---:|---:|
| `0` | 452 | 188 | −140% (random init) |
| `40` | **169** | 179 | **+5.6% better** |
| `80` | **116** | 180 | **+35.6% better** |
| `139` | **79** (`best16=74`) | 179 | **+55.9% better** |

## Footprint & On-Silicon Benchmarks (`avr-gcc 7.3.0 -Os -flto`)

| Resource | Measured (`v1.0.0`) | Budget / Ceiling |
|---|---:|---|
| **Program (Flash)** | **22,696 B (69.3%)** | 28,672 B Caterina bootloader limit (5,976 B headroom; build-gated) |
| **Data (SRAM static)** | **1,293 B (50.5%)** | 2,560 B total SRAM (zero `malloc`; build-gated at 2,048 B) |
| **Free stack (live, post-`bench`)** | **363 B** | `0xA5` watermark starting at `__heap_start` (preserves `.noinit` `MCUSR`) |
| **A/B EEPROM** | **2 × 512 B** | `361 B` payload + CRC-16 + automatic fallback to older valid slot |

Apples-to-apples timings measured directly on 16 MHz silicon via `bench` (`act=4`, `replay=20`):

| Operation | Measured Batch | Per-Op Latency | Notes |
|---|---:|---:|---|
| `metalDot6I4Cpp` (Reference C) | 3,236 µs / 256 | 12.64 µs | Identical weights & input |
| `metalDot6I4Asm` (**AVR `muls` ASM**) | **1,972 µs / 256** | **7.70 µs** | **1.64× faster (−39.1%)**, `dot_eq=1` |
| `nnForward` (`6 → 32 → 4` INT4) | 103,256 µs / 64 | **1,613.4 µs** | 620 inferences/s (`act=4`) |
| `nnOnlineStep` (predict + train + 2× replay) | 144,068 µs / 16 | **9,004.3 µs** | 111 updates/s |
| `vmExec` (5-byte rule, zero-UB) | 2,500 µs / 64 | **39.1 µs** | 25,600 execs/s |
| `readSensors` (4× ADC, dummy-discarded) | 900 µs / 1 | **900.0 µs** | 1,111 sweeps/s |
| `nnAutoTune` (live replay, disjoint split) | 535,852 µs / 1 | **535.9 ms** | Measured before synthetic `online16` |

## Build, Flash & Verification

```powershell
.\build.ps1        # Windows (prints avr-gcc version & enforces Flash/SRAM size gates)
make               # POSIX (auto header dependency tracking via -MMD -MP)
```

```bash
pip install pyserial
python tools/verify_hardware.py --port COM3   # Autonomy, bench, 32/32 bit-exact PRISM_NN8, VM, USB HID F15
python tools/prove_learning.py --port COM3    # Cold-start wave proof + ch0/ch1 WDT reboot persistence (resets RAM state!)
```

## Repository Layout

- `hal/`: `usb_cdc.c/.h` (Composite IAD CDC + HID Keyboard with `SET_CONFIGURATION 0` deconfig & PLL lock timeout), `native_adc_pwm.c/.h` (10-bit ADC + Timer4 PWM), `native_timer.c/.h` (Timer1 4 µs), `native_eeprom.c/.h`, `runtime.c/.h` (`PRR0`/`PRR1`, WDT, `.noinit` `MCUSR`, `__heap_start` stack watermark), `avr_metal.c/.h` (`metalDot6I4Asm`, `metalDot6I4Cpp`, CRC-16).
- `src/`: `nn_int4.cpp/.h`, `micro_vm.cpp/.h`, `eeprom_ab.cpp/.h`, `main.cpp`.
- `docs/`: Vector SVG footprint, apples-to-apples speed, and prequential proof charts.
- `tools/`: `verify_hardware.py`, `prove_learning.py`.

## Honest Limitations

- **Hardware ceiling**: 2.5 KB SRAM bounds the network to `6 → 32 → 4` (320 packed INT4 weights, `160 B` weights + `160 B` carry-over residue) and replay buffer to `8..20` samples. Runtime quota arbitration (`hidCap + replayCap <= 40`) shifts operational quotas inside static arrays; it does not dynamically allocate SRAM.
- **Weight sparsification**: Zeroing weak weights (`sparse`) is in-place regularization, not memory compression (INT4 packing is the memory compression).
- **Signal dynamics**: On slow-varying or floating-pin signals, a repeat-last baseline (`persist16`) is hard to beat; the prequential wave proof uses a faster coupled signal (`0.42 rad/step`) where velocity matters. Note that `prove_learning.py` intentionally resets RAM state to run clean cold-start tests.
- **Timing**: `10 Hz` is a best-effort target; synchronous `nnAutoTune` (~536 ms) temporarily delays the next sample.
- **Symbolic synthesizer**: `vmForge` exhaustively searches a bounded grammar (1–3 opcodes + `ADD_IMM` forms), not the full VM instruction set.
- **Power-cut testing**: Dual-slot CRC-16 A/B persistence with older-slot fallback is verified across physical WDT reboots, though physical mid-write power-cut fuzzing is not automated in `verify_hardware.py`.

## Contributors

- **Yiğitcan Kavaklı** ([@kavakliyigitcan](https://github.com/kavakliyigitcan)) — Author, bare-metal ATmega32U4 architecture, INT4 on-chip learning, Micro-VM & hardware integration
- **ChatGPT (OpenAI)** — Deep static code audits (65 findings), design brainstorming & methodology review
- **Gemini (Google DeepMind)** — Modular implementation, composite USB CDC+HID driver, AVR `muls` packed-INT4 assembly, bug fixes & physical silicon verification

## License

[PolyForm Noncommercial 1.0.0](LICENSE): free to inspect, build, run, modify, and benchmark for noncommercial purposes. Commercial licensing requires separate written permission from the author.

---

# Türkçe Dokümantasyon

**Arduino Leonardo (`ATmega32U4`, 16 MHz, 2,5 KB SRAM) için sıfır-Arduino bare-metal firmware (`v1.0.0`).**  
AVR `muls` assembly ile hızlandırılmış `6 → 32 → 4` paketli INT4 sinir ağıyla çip üzerinde prequential (önce tahmin, sonra eğitim) öğrenme, ayrık doğrulamalı tam `r1/r2` rollback, sınırlı zero-UB bytecode sanal makinesi (sinir ağından kural çıkarma + %75 uyumda canlı devralma), elektrik kesintisine dayanıklı A/B EEPROM kalıcılığı (sensör `min/max` ölçekleri ve VM kanal eşlemeleri dahil) ve **bileşik USB CDC + HID Klavye** sürücüsü içerir.

## Mimari Özet

- **Özel HAL (`hal/`):** Arduino çekirdeği ve `malloc` olmadan register seviyesinde sürücüler:
  - `usb_cdc.c/.h`: Bileşik IAD USB CDC ACM (`115200` baud) + USB HID Klavye (`EP4`, `SET_CONFIGURATION 0` kapatma, PLL kilit zaman aşımı ve tuş bırakma tekrar denemesi).
  - `native_adc_pwm.c/.h`: 10-bit ADC (çip sıcaklığı, `1.1V` bandgap, `A0`, `A1`) ve Timer4 Fast PWM (`OC4A` / D13 LED).
  - `native_timer.c/.h`: Timer1 `/64` (`4 µs` çözünürlük) zamanlayıcı.
  - `runtime.c/.h`: Çevre birimi güç kapıları (`PRR0`/`PRR1`), 8 sn Watchdog, `.noinit` içinde korunan `MCUSR` reset nedeni ve `__heap_start` tabanlı `0xA5` stack rezervi ölçümü.
  - `avr_metal.c/.h`: `metalDot6I4Asm` (doğrudan register içinde 4-bit açma + `muls`), referans `metalDot6I4Cpp` ve CRC-16.
- **Çekirdek (`src/`):**
  - `nn_int4.cpp/.h`: `6 → 32 → 4` paketli INT4 ağ (`160 B` ağırlık + `160 B` taşmalı 4-bit gradyan kalıntısı), 256× ölü-bölgesiz EMA hata takibi, taşmasız hibrit replay (4 son örnek + %25 üstel yenileme), ayrık eğitim/doğrulama bölmeli `nnAutoTune()`, tam `r1/r2` rollback ve çalışma zamanı kota dengeleme (`hidCap + replayCap <= 40`).
  - `micro_vm.cpp/.h`: 48 adım bütçeli, 8 kelimelik bellekli, 32-bit taşmasız fark kontrollü zero-UB VM ve 1–3 opcode kural sentezleyici.
  - `eeprom_ab.cpp/.h`: `2 × 512 B` CRC-16 A/B EEPROM (`361 B` veri: `PRISM_NN8` ağı, `hidCap/replayCap`, sensör `min/max`, `activeVmSlot` ve her VM modülünün `ch0/ch1` kanalları). Yeni yuva yapısal kontrolden kalırsa sağlam eski yuvaya otomatik geri döner; rejim değişiminde (`drift`) otomatik kayıt eşiği yenilenir.
  - `main.cpp`: 10 Hz kendi kendine çalışan sensör-PWM döngüsü, dinamik kanallı NN→VM kristalleştirme (`cryst`) ve %75 uyumda canlı PWM devralma, yan etkisiz `bench` ve konsol.

## Fiziksel Çip Kanıtları (`tools/prove_learning.py`)

1. **Görmediği Adımlarda "Son Değeri Tekrar Et" (`persist16`) Tahminini Yenme:**  
   Temiz soğuk başlangıçtan (`nn_reset 16`) sonra bağlı salınım dalgasında (her adımda önce tahmin, sonra eğitim): INT4 ağı `ema16 = 452`'den **`ema16 = 79`** (`best16 = 74`) seviyesine düşerek **`persist16 = 179`** temelini **%55,9** farkla yener (`zero16 = 441`).
2. **Canlı NN → VM Kristalleştirme + Fiziksel WDT Yeniden Başlatma Kalıcılığı:**  
   Varsayılan olmayan kanallarda (`ch0 = 2, ch1 = 3`) eğitilen sinir ağından `cryst` ile `CRYST slot=0 code=01 ch0=2 ch1=3` (`ADD`) kuralı çıkarılır, A/B EEPROM'a kaydedilir ve **fiziksel Watchdog reset** atılır. Kart yeniden açıldığında:
   - `vm_info` → `active=0` ve `s0=01@2,3` korunmuştur,
   - `scale_info` → `SCALE valid=1` ve sensör `min/max` aralıkları korunmuştur,
   - `vmrun 0` eğitimde hiç gösterilmemiş 4 yeni çiftte (`17+25=42`, `-19+7=-12`, `0+33=33`, `-11+-13=-24`) **4/4** doğru sonuç verir.

## Bellek & Fiziksel Çip Hız Ölçümleri (`avr-gcc 7.3.0 -Os -flto`)

- **Flash (Program):** `22.696 / 32.768 B` (**%69,3** — `28.672 B` bootloader tavanına `5.976 B` pay; derleme kapılı)
- **Statik SRAM:** `1.293 / 2.560 B` (**%50,5** — sıfır `malloc`, canlı boş stack **`363 B`**)
- **Aynı Veri Üzerinde C vs AVR `muls` Assembly (`256` çağrı):**
  - Referans C (`metalDot6I4Cpp`): `3.236 µs` (`12,64 µs`/çağrı)
  - AVR `muls` ASM (`metalDot6I4Asm`): **`1.972 µs`** (`7,70 µs`/çağrı) → **`1,64×` daha hızlı (−%39,1)**, `dot_eq = 1`
- **Diğer Gerçek Çip Süreleri (`act=4`, `replay=20`):** `nnForward`: `1.613,4 µs` (`620 /sn`), `nnOnlineStep`: `9.004,3 µs` (`111 /sn`), `vmExec`: `39,1 µs` (`25.600 /sn`), `4 kanal ADC`: `900 µs`, canlı replay üzerinde `nnAutoTune`: `535,9 ms`.

## Derleme ve Doğrulama

```powershell
.\build.ps1        # Windows (avr-gcc sürümünü basar ve Flash/SRAM sınırlarını denetler)
make               # Linux/macOS (-MMD -MP ile otomatik başlık bağımlılığı)
```

```bash
pip install pyserial
python tools/verify_hardware.py --port COM3   # Otonomi, bench, 32/32 bit-exact PRISM_NN8, VM, USB HID F15
python tools/prove_learning.py --port COM3    # Dalga kanıtı + fiziksel WDT reboot testi (RAM durumunu sıfırlar!)
```

## Dürüst Sınırlar

- **Donanım tavanı:** `2,5 KB` SRAM ağı `6 → 32 → 4` (`320` INT4 ağırlık) ve replay tamponunu `8..20` örnekle sınırlar. Çalışma zamanı kota dengeleme (`hidCap + replayCap <= 40`) sabit diziler içindeki kullanım sınırlarını kaydırır; dinamik RAM ayırmaz.
- **Ağırlık seyrekleştirme (`sparse`):** Küçük ağırlıkları sıfırlamak bellek sıkıştırması değil yerinde düzenlileştirmedir (bellek kazancını INT4 paketleme sağlar).
- **Sinyal dinamikleri:** Yavaş değişen veya boşta duran pinlerde son değeri tekrar etmek (`persist16`) güçlü bir rakiptir; dalga kanıtı hız bilgisinin önemli olduğu dinamik bir akışta (`0,42 rad/adım`) yapılmıştır. `prove_learning.py` temiz başlangıç için RAM'deki modeli sıfırlar.
- **Zamanlama:** `10 Hz` döngü hedefi sabit gerçek-zamanlı garanti değildir; senkron `nnAutoTune` (~536 ms) sonraki örneği geçici olarak geciktirir.
- **Sembolik sentezleyici:** `vmForge` tüm VM dilini değil, sınırlı bir 1–3 opcode gramerini tarar.
- **Elektrik kesintisi testi:** Çift yuvalı A/B EEPROM + eski yuvaya geri dönüş fiziksel WDT resetleriyle doğrulanmıştır; yazma ortasında fiziksel güç kesme testi doğrulama betiğinde otomatik değildir.

## Katkıda Bulunanlar

- **Yiğitcan Kavaklı** ([@kavakliyigitcan](https://github.com/kavakliyigitcan)) — Yazar, bare-metal ATmega32U4 mimarisi, INT4 çip içi öğrenme, Micro-VM ve donanım entegrasyonu
- **ChatGPT (OpenAI)** — Derin statik kod incelemeleri (65 bulgu), tasarım ve metodoloji değerlendirmesi
- **Gemini (Google DeepMind)** — Modüler uygulama, bileşik USB CDC+HID sürücüsü, AVR `muls` paketli INT4 assembly, hata düzeltmeleri ve fiziksel donanım doğrulaması

## Lisans

[PolyForm Noncommercial 1.0.0](LICENSE): Ticari olmayan amaçlarla incelemek, derlemek, çalıştırmak, değiştirmek ve test etmek serbesttir. Ticari kullanım için yazarın ayrı yazılı izni gerekir.
