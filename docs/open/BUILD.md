# Sestavení ATS Mini Open

Otevřete složku `ATS-Mini-Open` ve VS Code. V nabídce **Terminal → Run Build Task** zvolte cíl podle skutečného modulu, který je na desce. Výchozí úloha **Build universal receiver** se zeptá na typ paměti. Zvolený obraz obslouží obě zapojení ADC. Zapojení přepnete v **Settings → HW wiring** a firmware volbu použije po restartu. Pro výběr měřicího buildu použijte **Build ADC1 probe**. Výstupy jsou v `build/<target>/`. Rozšíření C/C++ čte databázi z buildu `stock-n8r2`. Po sestavení jiného cíle lze cestu v `.vscode/settings.json` přepnout.

| Cíl | Zapojení | Flash / PSRAM | Sketch a Arduino profil |
| --- | --- | --- | --- |
| `stock-n8r2` | původní přijímač | 8 MiB / 2 MiB QSPI | `ats-mini`, `esp32s3-qspi` |
| `stock-n16r8` | původní přijímač | 16 MiB / 8 MiB OPI | `ats-mini`, `open-n16r8` |
| `universal-n8r2` | V4/V4B, STOCK nebo ADC1_MOD z menu | 8 MiB / 2 MiB QSPI | `ats-mini`, `adc1-n8r2` s `ATS_ADC1_MOD` a `ATS_UNIVERSAL` |
| `universal-n16r8` | V4/V4B, STOCK nebo ADC1_MOD z menu | 16 MiB / 8 MiB OPI | `ats-mini`, `adc1-n16r8` s `ATS_ADC1_MOD` a `ATS_UNIVERSAL` |
| `adc1-n8r2` | přijímač V4/V4B s ADC1_MOD | 8 MiB / 2 MiB QSPI | `ats-mini`, `adc1-n8r2` s `ATS_ADC1_MOD` |
| `adc1-n16r8` | přijímač V4/V4B s ADC1_MOD | 16 MiB / 8 MiB OPI | `ats-mini`, `adc1-n16r8` s `ATS_ADC1_MOD` |
| `probe-n8r2` | ověřený bench ADC1_MOD | 8 MiB / 2 MiB QSPI | `hardware/adc1_probe`, `probe-n8r2` |
| `probe-n16r8` | ověřený bench ADC1_MOD | 16 MiB / 8 MiB OPI | `hardware/adc1_probe`, `probe-n16r8` |

Upstream nabízí také `esp32s3-ospi`, který používá 8MiB flash nastavení s OPI PSRAM. Varianta `open-n16r8` má hlavičku pro 16 MiB a záměrně používá stejnou tabulku oddílů v prvních 8 MiB. Oba app sloty mají 3 MiB. Skript po kompilaci porovná skutečnou délku app binárky s kapacitou každého slotu. Před zápisem ověřte stávající oddíly a postup [obnovy](RECOVERY.md). Revize V4/V4B sama o sobě velikost ani typ paměti nezaručuje. [Upstream build](https://esp32-si4732.github.io/ats-mini/development.html) · [Tabulka modulů Espressif](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf)

## PlatformIO

Použijte PlatformIO Core 6.2 nebo novější. Otevřete v editoru složku s `platformio.ini` a z kořene projektu sestavte variantu podle modulu. Příkaz `pio run` sestaví obě varianty. Ve Windows úloha VS Code **Build universal receiver (PlatformIO)** používá projektovou cache `build/platformio-core`.

```sh
pio run -e universal-n8r2
pio run -e universal-n16r8
```

PlatformIO používá stejný Arduino ESP32 3.3.13, knihovny a tabulku oddílů jako profily výše. Výstupní `firmware.bin` a sloučený `firmware.factory.bin` jsou v `build/platformio/build/<environment>/`. Pro ruční zápis zvolte konkrétní paměťový modul podle [postupu obnovy](RECOVERY.md). Oba obrazy univerzálního firmwaru startují ve STOCK při prvním spuštění a zapojení se volí v **Settings → HW wiring**. [Vydání pioarduino](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.313)

## Příkazy Arduino CLI

Použijte Arduino CLI 1.6.0. Na Windows skript nejprve hledá přenosné `build/arduino-cli/arduino-cli.exe`, potom `arduino-cli` v `PATH`. Při prvním spuštění Arduino CLI podle `sketch.yaml` stáhne platformu a přesné verze knihoven. Skript ukládá závislosti a cache do projektu. Přenosný ZIP ověřte proti souboru kontrolních součtů stejné verze. [Arduino CLI 1.6.0](https://github.com/arduino/arduino-cli/releases/tag/v1.6.0)

```powershell
./scripts/firmware.ps1 universal-n8r2
./scripts/firmware.ps1 universal-n16r8
./scripts/firmware.ps1 stock-n8r2
./scripts/firmware.ps1 stock-n16r8
./scripts/firmware.ps1 adc1-n8r2
./scripts/firmware.ps1 adc1-n16r8
./scripts/firmware.ps1 probe-n8r2
./scripts/firmware.ps1 probe-n16r8
./scripts/host-tests.ps1
py -3 -m unittest discover -s tests/host
```

Stejné sestavení a testy z prostředí s Arduino CLI, GNU Make, G++ a Pythonem 3:

```sh
arduino-cli compile --jobs 8 --warnings all --profile adc1-n8r2 --build-property 'compiler.cpp.extra_flags=-DATS_ADC1_MOD -DATS_UNIVERSAL' --build-path build/universal-n8r2 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile adc1-n16r8 --build-property 'compiler.cpp.extra_flags=-DATS_ADC1_MOD -DATS_UNIVERSAL' --build-path build/universal-n16r8 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile esp32s3-qspi --build-path build/stock-n8r2 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile open-n16r8 --build-path build/stock-n16r8 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile adc1-n8r2 --build-property compiler.cpp.extra_flags=-DATS_ADC1_MOD --build-path build/adc1-n8r2 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile adc1-n16r8 --build-property compiler.cpp.extra_flags=-DATS_ADC1_MOD --build-path build/adc1-n16r8 ats-mini
arduino-cli compile --jobs 8 --warnings all --profile probe-n8r2 --build-path build/probe-n8r2 hardware/adc1_probe
arduino-cli compile --jobs 8 --warnings all --profile probe-n16r8 --build-path build/probe-n16r8 hardware/adc1_probe
make -C ats-mini test
python3 -m unittest discover -s tests/host
```

Ve VS Code sestaví úloha **Build universal receiver** firmware s [volbou zapojení v menu](HARDWARE.md#volba-zapojení-ve-firmwaru). Úloha **Build ADC1_MOD receiver** sestaví pevný profil pro upravený přijímač. Skript pro Windows před případným ručním uploadem ověří variantu paměti a generaci OTA. Generace `1` patří pevnému STOCK, `129` pevnému ADC1_MOD a `130` univerzálnímu firmwaru. První přechod mezi těmito generacemi použije [postup přes USB](RECOVERY.md). V univerzálním firmwaru stačí po fyzické změně zapojení vybrat odpovídající volbu v menu. [Profily a lokální knihovny Arduino CLI](https://arduino.github.io/arduino-cli/1.6/sketch-project-file/)

Připnuté závislosti a jejich revize jsou v [auditu](LICENSE_AUDIT.md). Arduino CLI byl zvolen kvůli shodě s upstreamem a ověřené kombinaci parallel LCD, Si4732 ovladače, USB a SSB patche. GitHub workflow jsou ruční a pro publikování mají samostatný vstup.
