# Audit licencí a původ závislostí

Upstream ATS Mini v2.50 je revize `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54` z 5. 12. 2026. Projekt zachovává MIT licenci, copyright a původní historii. [Upstream LICENSE](https://github.com/esp32-si4732/ats-mini/blob/8c33ad47d71a1fa05ae7cdacd26bd2438440aa54/LICENSE)

## Závislosti současného sestavení

| Komponenta | Verze a upstream commit | Licence, podklady |
| --- | --- | --- |
| Arduino CLI | 1.6.0, verze nástroje uvádí `50a0e80da` | GPL‑3.0 pro samostatný host nástroj. [Vydání](https://github.com/arduino/arduino-cli/releases/tag/v1.6.0) |
| Arduino ESP32 | 3.3.13, `d5dda5840f16908e937f74377931f1f04e7cc346` | Smíšené licence. ADC HAL a BLE mají Apache‑2.0 hlavičky, audit dalších součástí po souborech. [Připnutý strom](https://github.com/espressif/arduino-esp32/tree/d5dda5840f16908e937f74377931f1f04e7cc346) |
| Binární SDK S3 | balíček `esp32s3-libs` 3.3.13, ESP‑IDF `a45de8ccca1`, lib-builder `c26041d`, TinyUSB `ad7c83db8` dle `versions.txt` | ESP‑IDF převážně Apache‑2.0. Wi‑Fi/PHY a další předkompilované části mají vlastní podmínky. `versions.txt` je výchozí podklad pro úplný SBOM. [ESP‑IDF](https://github.com/espressif/esp-idf) |
| PU2CLR SI4735 | 2.1.8, `a3d64b1878e994bca550f042eb4da5a8e388fa13` | MIT podle `license.txt`, patch má samostatný původ. [Připnutý strom](https://github.com/pu2clr/SI4735/tree/a3d64b1878e994bca550f042eb4da5a8e388fa13) |
| LovyanGFX | 1.3.0, `dd228d15a03900ce658fd62e120dc7cc489915dd` | `license.txt` obsahuje vlastní dvouklauzulovou BSD licenci, atribuce Adafruit ILI9341/GFX a TFT_eSPI. Použité fonty prověřit podle souboru. [Připnutá licence](https://github.com/lovyan03/LovyanGFX/blob/dd228d15a03900ce658fd62e120dc7cc489915dd/license.txt) |
| Async TCP | 3.6.1, `0f1813729c8839547c6885575b4a3d636db4834c` | LGPL‑3.0 dle distribuovaného `LICENSE`. [Připnutý strom](https://github.com/ESP32Async/AsyncTCP/tree/0f1813729c8839547c6885575b4a3d636db4834c) |
| ESP Async WebServer | 3.12.1, `c47917dcaba2acefb04277cd679f58a60b4fab30` | LGPL‑3.0 dle distribuovaného `LICENSE`, v projektu se používá s Async TCP. [Připnutý strom](https://github.com/ESP32Async/ESPAsyncWebServer/tree/c47917dcaba2acefb04277cd679f58a60b4fab30) |
| FT dekodéry na PC a ADC1_MOD | `ft8_lib` `9fec6ca39886edbf96f4f5e71edc76da5074e871` | MIT a přiložené Kiss FFT s BSD‑3‑Clause. Zahrnuty zdroje potřebné pro příjem a jejich licence. [Původ a lokální změny](../../third_party/ft8_lib/README.md) |
| USB záznam na PC | pySerial 3.5 | BSD‑3‑Clause. Host závislost se instaluje zvlášť, zdroje se nepřidávají do projektu. [Licence pySerial](https://github.com/pyserial/pyserial/blob/v3.5/LICENSE.txt) |

SHA‑256 archivů knihoven z Arduino indexu:

```text
cc4f77b9695f6ad9ed5fcb11990ccf7d262b50bb14661c742a9b99d80a5456af  PU2CLR_SI4735-2.1.8.zip
6917e810b5b7cdbc629dfd061b02578417e5249612a8f4b8294fa842569eafd8  LovyanGFX-1.3.0.zip
590bba93a3725f40a17fb74a298e5f7b864b373e980398b214401b435e8e1551  Async_TCP-3.6.1.zip
ff41fcf62fc0a848f1743bec88fbf95fb0915c10b265185481fb3ed0f379989e  ESP_Async_WebServer-3.12.1.zip
```

## Položky před veřejnou distribucí

- `patch_init.h` uvádí původ binárního SSB patche u Vadima Afonkina a odděluje jej od licence knihovny. Podmínky redistribuce blobu zůstávají otevřené. Do rádia lze nahrávat i uživatelský AM patch. Každý takový blob vyžaduje kontrolu původu a práv samostatně.
- `EIBI.cpp` stahuje databázi z EiBi za běhu. Redistribuce snapshotu a zabezpečení aktualizace vyžadují ověření. Vlastní mapy, callbooky ani stažené referenční WAV projekt nepřidává.
- Releasovat lze až po inventáři skutečně linkovaných objektů a dat, licencí fontů a SDK a splnění podmínek LGPL pro binární distribuci. Současné host buildy jsou pro místní vývoj.
- Diamond Build 13 výslovně povoluje šíření nezměněných binárek jako freeware. Vlastní aplikační doplňky a vizuální identita mají zvláštní podmínky. Extended Edition 1.18 je funkční reference z veřejného README. Do Open se jejich binárky ani grafika nezařadily. [Diamond Freeware Notice](https://github.com/khanfar/diamond-radio-ats-mini/blob/31451d1ee8e0b538d394546a7b778e237636719c/DIAMOND_FREEWARE_NOTICE.txt) · [Veřejný strom Extended](https://github.com/eldontyrellcorp/ats-mini-extended-edition/tree/31fa29c152b23fe9e4369e49bafe2964c0076d2b)

## Kandidáti pro pozdější etapy

| Zdroj | Zjištěný účel nebo licence |
| --- | --- |
| [guido57/ESP32_ft8_lib](https://github.com/guido57/ESP32_ft8_lib) | MIT. Kandidát pro porovnání výkonu dekódování po integraci na ESP32‑S3. |
| [jl1nie/mfsk-core](https://github.com/jl1nie/mfsk-core) | GPL‑3.0 a Rust. Popis uvádí WSJT rodinu a nikoli souhrn všech plánovaných MFSK režimů. |
| [espressif/esp-dsp](https://github.com/espressif/esp-dsp), [KissFFT](https://github.com/mborgerding/kissfft) | ESP‑DSP Apache‑2.0. KissFFT má samostatné licenční soubory dle komponent. Vybrat podle benchmarku a licence přesné revize. |
| [ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S), [ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio) | GitHub metadata GPL‑3.0. Ověřit kodeky, skutečné add-on licence a paměť před případným propojením. |
| [WSJT‑X](https://wsjt.sourceforge.io/), [Fldigi/Flrig](https://www.w1hkj.org/), [Radio Browser](https://api.radio-browser.info/) | Referenční porovnání a zdroj metadat. Licence a podmínky testovacích dat připnout před přebíráním. |
