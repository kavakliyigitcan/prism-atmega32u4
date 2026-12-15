$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

# Locate AVR toolchain: PATH first, then Arduino15 fallback
$gxx = Get-Command avr-g++ -ErrorAction SilentlyContinue
if ($gxx) { $bin = Split-Path $gxx.Source }
else {
    $cand = Get-ChildItem "$env:LOCALAPPDATA\Arduino15\packages\arduino\tools\avr-gcc\*\bin\avr-g++.exe" -ErrorAction SilentlyContinue | Select-Object -Last 1
    if (-not $cand) { throw "avr-g++ not found. Install avr-gcc or the Arduino AVR core." }
    $bin = Split-Path $cand.FullName
}
$gcc = Join-Path $bin "avr-gcc.exe"; $gpp = Join-Path $bin "avr-g++.exe"
$objcopy = Join-Path $bin "avr-objcopy.exe"; $size = Join-Path $bin "avr-size.exe"
(& $gcc --version | Select-Object -First 1)

New-Item -ItemType Directory -Force build | Out-Null
$common = @("-mmcu=atmega32u4", "-DF_CPU=16000000UL", "-Os", "-flto", "-ffunction-sections", "-fdata-sections", "-Wall", "-Wextra")

foreach ($f in "runtime", "usb_cdc", "native_timer", "native_eeprom", "avr_metal", "native_adc_pwm") {
    & $gcc @common "-mcall-prologues" "-fno-inline-small-functions" -c "hal\$f.c" -o "build\$f.o"
    if ($LASTEXITCODE -ne 0) { throw "Build failed: $f" }
}
foreach ($f in "main", "nn_int4", "micro_vm", "eeprom_ab") {
    & $gpp @common -fno-exceptions -fno-rtti -fno-threadsafe-statics -c "src\$f.cpp" -o "build\$f.o"
    if ($LASTEXITCODE -ne 0) { throw "Build failed: $f.cpp" }
}

& $gpp -mmcu=atmega32u4 -Os -flto "-Wl,--gc-sections" "-Wl,--relax" "-Wl,-Map,build\prism_atmega32u4.map" -o build\prism_atmega32u4.elf build\main.o build\nn_int4.o build\micro_vm.o build\eeprom_ab.o build\runtime.o build\native_timer.o build\usb_cdc.o build\native_eeprom.o build\avr_metal.o build\native_adc_pwm.o
if ($LASTEXITCODE -ne 0) { throw "Link failed" }
& $objcopy -O ihex -R .eeprom build\prism_atmega32u4.elf build\prism_atmega32u4.hex
if ($LASTEXITCODE -ne 0) { throw "objcopy failed" }
$szOut = & $size -C --mcu=atmega32u4 build\prism_atmega32u4.elf
$szOut
$prog = [int]([regex]::Match(($szOut -join "`n"), 'Program:\s+(\d+)').Groups[1].Value)
$data = [int]([regex]::Match(($szOut -join "`n"), 'Data:\s+(\d+)').Groups[1].Value)
if ($prog -gt 28672) { throw "Flash budget exceeded: $prog > 28672 B (Caterina bootloader ceiling)" }
if ($data -gt 2048)  { throw "Static SRAM budget exceeded: $data > 2048 B (need >= 512 B stack margin)" }
