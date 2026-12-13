# Sestavení ATS Mini Open

V běžném VS Code sestavte přijímač pomocí rozšíření **PlatformIO IDE**. Pro samostatný měřicí sketch použijte níže uvedený profil Arduino CLI. Paměťový profil vyberte podle modulu osazeného v přijímači.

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

1. Ve VS Code otevřete kořen projektu s `platformio.ini` a použijte rozšíření **PlatformIO IDE** (`platformio.platformio-ide`) s vestavěným PlatformIO Core 6.2 nebo novějším.
2. V postranním panelu **PlatformIO → Project Tasks** rozbalte prostředí pro svůj modul. Pro 8 MiB flash a 2 MiB QSPI PSRAM zvolte `universal-n8r2`, pro 16 MiB flash a 8 MiB OPI PSRAM zvolte `universal-n16r8`.
3. V části **General** vyberte **Build**. Při prvním sestavení PlatformIO potřebuje přístup k síti, aby stáhlo platformu, překladač a knihovny.

Balík pioarduino si při instalaci spravuje také vlastní pomocné prostředí Pythonu. V logu se může objevit `uv`, který ten balík používá k instalaci svých nástrojů.

Stejné cíle lze sestavit z terminálu PlatformIO v kořeni projektu. Samotné `pio run` sestaví obě varianty.

Ve stejném projektu jsou v **Project Tasks** také `local-fm-lab-n8r2` a `local-fm-lab-n16r8` pro schválenou laboratorní zkoušku Local FM. [Laboratorní režim](LOCAL_FM.md#laboratorní-profil)

```sh
pio run -e universal-n8r2
pio run -e universal-n16r8
```

Balík platformy pioarduino dodává Arduino ESP32 3.3.13. Oba profily používají stejné verze knihoven a stejnou tabulku oddílů jako odpovídající profily Arduino CLI. Aplikační `firmware.bin` a sloučený `firmware.factory.bin` najdete v `.pio/build/<environment>/`. Před použitím úlohy **Upload** u daného profilu ověřte paměť a rozložení flash podle [postupu obnovy](RECOVERY.md). Oba univerzální obrazy při prvním spuštění použijí STOCK. Zapojení změníte v **Settings → HW wiring** a volba se použije po restartu. [Vydání pioarduino](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.313)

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

Skript pro Arduino CLI před případným ručním uploadem ověří variantu paměti a generaci OTA. Generace `1` patří pevnému STOCK, `129` pevnému ADC1_MOD a `130` univerzálnímu firmwaru. První přechod mezi těmito generacemi použije [postup přes USB](RECOVERY.md). V univerzálním firmwaru stačí po fyzické změně zapojení vybrat odpovídající volbu v menu. [Profily a lokální knihovny Arduino CLI](https://arduino.github.io/arduino-cli/1.6/sketch-project-file/)

Připnuté závislosti a jejich revize jsou v [auditu](LICENSE_AUDIT.md).
