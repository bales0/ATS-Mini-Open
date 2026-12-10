# Stav projektu k 9. 12. 2026

Obnova navazuje na zálohu `main` v commitu `c388f4ea74ebc658996464b300f9ac9c2a63376b`. Dokumentovaný původ firmwaru je upstream v2.50, commit `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54` z 5. 12. 2026. Lokální remote `upstream` odkazuje na `esp32-si4732/ats-mini`. [Upstream vydání v2.50](https://github.com/esp32-si4732/ats-mini/releases/tag/v2.50)

| Oblast | Stav |
| --- | --- |
| STOCK | `implemented-unverified` na zařízení. Původní RF, UI, paměti, boot, CAT a Wi‑Fi zdroje, nové lokální sestavení pro obě paměti. |
| ADC1_MOD | `implemented-unverified` na zařízení. Přijímací profily `adc1-n8r2` a `adc1-n16r8` přidávají průběžný ADC1 DMA na GPIO4, poslechovou politiku a kalibrovaný ADC2 vstup baterie na GPIO12. Samostatná měřicí verze používá FM a Wi‑Fi AP. |
| USB záznam ADC1 do WAV | `verified` převod na PC, dekódování z přeneseného referenčního signálu a plánování FT na PC. Oba obrazy sestaveny. `implemented-unverified` sběr a USB na zařízení. [Postup záznamu](docs/open/AUDIO_ADC.md#záznam-wav-přes-usb) |
| Host testy | `verified`. Čtyři sady upstream parserů a dva testy host FFT. |
| Dekodéry z WAV | `verified` na PC v rozsahu uvedených zkoušek. FT8, FT4, FT2, CW, RTTY, RTTY DWD, PSK31/63/125, NAVTEX, SSTV, WEFAX, DTMF a WSPR přes `wsprd`. |
| Provozní RF a ADC zkoušky | `blocked`. Vyžadují fyzický V4/V4B, ověření měřicích bodů, zátěže, biasu a obou poslechových větví. |
| Univerzální firmware V4/V4B | `implemented-unverified` na zařízení. `universal-n8r2` a `universal-n16r8` mají volbu STOCK / ADC1_MOD v **Settings → HW wiring**. Volba nabývá účinku po restartu. Digitální panel v ADC1_MOD zahrnuje FT2, RTTY DWD, NAVTEX, SSTV a WEFAX. VS Code nabízí univerzální sestavení jako výchozí. [Volba zapojení](docs/open/HARDWARE.md#volba-zapojení-ve-firmwaru) |
| PlatformIO v běžném VS Code | `verified` na úrovni sestavení obou profilů. Rozšíření PlatformIO IDE spouští standardní build z `platformio.ini`. [Postup sestavení](docs/open/BUILD.md#platformio) |
| Digitální příjem v ADC1_MOD | `implemented-unverified`. FT8/4/2 průběžně, volba AUTO/SIGNAL/UTC a FAST/NORMAL/DEEP, PSK63/125, DTMF, záznam WAV+JSON při příjmu a rozšířené SSTV včetně částečného BMP. [Obsluha](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru) |

## Aktuální etapa obnovy dekodérů

- FT8, FT4 a FT2 používají omezenou historii magnitud. Při chybějícím UTC dávají výsledky v režimech AUTO a SIGNAL s monotónním časem signálu. DEEP může zopakovat omezený počet pokusů s odhadem frekvenčního driftu ze synchronizačních symbolů.
- V SSTV lze zvolit automatický nebo ruční příjem bez VIS. Po ztrátě synchronizace se zkouší navázat podle poslední známé periody. Poslední dokončený nebo přerušený snímek je dostupný při příjmu dalšího.
- Z hlavního firmwaru lze uložit až 15 s decimovaného PCM a příslušný JSON. Záznam běží souběžně s dekódováním. Odhady vzorkovací frekvence, výpadky a souběh s Wi-Fi je nutné změřit na obou variantách.
- Z kontrol této etapy prošel `uv run prek run --all-files` v oddělené pracovní kopii a dva existující host testy audio FFT. Nové cesty dekodérů, sestavení aktuálních zdrojů a provoz na přijímači jsou `implemented-unverified`. Starší výsledky níže platí pro předchozí etapy.
- Otevřené části zadání zahrnují nativní WSPR, nový hlavní layout, pokročilé RF skenování, druhý průchod SSTV nad historií a měření citlivosti, latence a paměti. [Matice funkcí](docs/open/FEATURE_MATRIX.md) · [Plán zkoušek](docs/open/TEST_PLAN.md)

## Historické kontroly

- Při obnově se vstupní funkce přesunuly do `ats-mini/Main.cpp`. Arduino CLI nadále otevírá sketch `ats-mini/ats-mini.ino` a PlatformIO překládá vstupní funkce přímo jako C++. Výstupy standardního buildu jsou v `.pio/build/`. Paměťové profily, pinová mapa, závislosti a oddíly zůstaly beze změny.
- `pio run --jobs 8` s PlatformIO Core 6.2.0 a pioarduino 55.03.313 sestavil oba profily. Kontrola ověřila ESP32‑S3, flash v hlavičce aplikace a bootloaderu, interní SHA‑256, generaci OTA 130, variantu PSRAM, dvě 3MiB OTA oblasti, shodu tabulek oddílů a obsah sloučených obrazů. RAM v tabulce je údaj z linkování bez měření dynamických alokací.

  | Profil | `firmware.bin` | Statická RAM | SHA-256 aplikace |
  | --- | ---: | ---: | --- |
  | `universal-n8r2` | 1 914 048 B | 73 380 B | `b91048dba7970b1eba12cd7014ba64f895a26d61f0e58ebaaa37f00a8004a4d3` |
  | `universal-n16r8` | 1 916 288 B | 73 760 B | `328002684adcf166ae7b362f5738b72cb85b8cecdf60fc20bd60c6f146600998` |

- Oba profily prošly také v čerstvých kopiích s oficiálním PlatformIO Core 6.2.0 z PyPI. Ověření začalo s prázdnou cache balíků. PlatformIO stáhlo překladač, framework a knihovny podle `platformio.ini`. Aplikace z této kontroly mají 1 914 224 B a 1 916 464 B a prošly stejnou kontrolou obrazů a oddílů.

- Příkaz `arduino-cli compile --jobs 8 --warnings all ats-mini` prošel s Arduino CLI 1.6.0 a výchozím STOCK profilem `esp32s3-ospi`. Linker vykázal 1 830 131 B programu a 63 120 B statické RAM. Převzatá knihovna PU2CLR SI4735 2.1.8 vydala známá varování. Kontroly `prek` prošly v oddělené pracovní kopii po normalizaci konců řádků.

- Historický build PlatformIO před obnovou měl aplikace N8R2 1 913 984 B a N16R8 1 916 256 B. Zahrnoval kontrolu shody binárních oddílů s Arduino CLI.

- Před přidáním PlatformIO vznikly aktuální univerzální obrazy s NAVTEX, SSTV a WEFAX. Aplikace N8R2 má 1 912 064 B a N16R8 má 1 914 336 B. Při zaseknutí detekce knihoven v Arduino CLI se překlad a linkování dokončily přímo recepty Espressif 3.3.13 se shodnými připnutými objekty ostatních knihoven a core. Esptool ověřil integritu obou obrazů, metadata OTA 130 a shodnou tabulku oddílů. Aplikační i sloučené obrazy jsou v `build/universal-n8r2-wefax/` a `build/universal-n16r8-wefax/`.

- Hostová kompilace sdíleného DSP prošla. Průběžný WEFAX ověřil automatický začátek podle fázování, ruční začátek, obrácenou polaritu i ukončení na 1 200 řádcích. Průběžné SSTV potvrdilo správný režim, počet řádků a referenční barvy všech pěti formátů. Nový průběžný NAVTEX zpracoval přes okna hlavičku, text a ukončovací skupinu, PC režim navíc prošel filtry stanice a typu. Provozní zkoušky na rádiu zůstávají `implemented-unverified`. [Testovací plán](docs/open/TEST_PLAN.md)

- Obrazy před etapou NAVTEX, SSTV a WEFAX měly 1 891 808 B pro N8R2 a 1 894 048 B pro N16R8. Prošly kontrolou hlavičky ESP32‑S3, kontrolního součtu, interního SHA‑256, generace OTA `130`, paměťové varianty a oddílů. Arduino CLI 1.6.0 se při standardním sestavení zdrželo ve fázi detekce knihoven. Lokálně byl proto sketch znovu přeložen a linkován příkazy Espressif 3.3.13 s knihovnami a core ze shodného profilu paměti. Obrazy jsou v `build/universal-n8r2-replay/` a `build/universal-n16r8-replay/`.
- Pro FT2 prošlo 10 referenčních zpráv i po odříznutí 150 ms ze slotu. Syntetické RTTY DWD potvrdilo 50 Bd, obrácenou polaritu, AFC a správný text s přechodem na číslice. Čtyři testy parserů a dva host testy prošly. Kontrola workflow, YAML, konců souborů a mezer prošla. Hook pro smíšené konce řádků na Windows přepsal soubory v celém checkoutu, proto se před opakováním kontroly obnovily původní konce řádků a tento hook se vynechal.

- Arduino CLI 1.6.0 a Arduino ESP32 3.3.13 dříve sestavily oba STOCK profily a nyní i oba probe profily s USB záznamem. Oba nové app obrazy `build/probe-n8r2/adc1_probe.ino.bin` (913 536 B) a `build/probe-n16r8/adc1_probe.ino.bin` (915 776 B) se vejdou do obou OTA slotů. `esptool image-info` potvrdil čip, flash, checksum a interní SHA‑256 u aplikací i bootloaderů. Oba probe mají stejnou binární tabulku oddílů. [Obsazenost paměti](docs/open/MEMORY_BUDGET.md) · [Formát obrazu Espressif](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/firmware-image-format.html)
- Finální přijímací profily `adc1-n8r2` a `adc1-n16r8` byly sestaveny ze zdrojů P0. Obrazy mají 1 888 704 B a 1 890 944 B. Prošly kontrolou ESP32‑S3 hlaviček, integrity, paměťové varianty, generace OTA `129` a shody tabulek oddílů. Provozní zkoušky na přijímači jsou `NOT RUN – hardware required`. [Obsazenost paměti](docs/open/MEMORY_BUDGET.md)
- Kontrolní sestavení STOCK pro oba moduly se v Arduino CLI zastavila při detekci `HTTPClient`. Překlad sketche a core proběhl s cache zahrnutých hlaviček a bez `ATS_ADC1_MOD`. Linkování použilo recepty Espressif a objekty stejných připnutých knihoven z párového sestavení pro daný modul. Aplikace mají 1 828 528 B a 1 830 768 B, generaci OTA `1` a stejné oddíly jako ADC1_MOD. Nástroje pro lokální obnovu sestavení jsou v ignorovaném `build/cli-diagnostics/`.
- Host přijal přes pySerial po lokálním socketu dva referenční bloky po 720 000 vzorcích a uložil je beze změny. Ze zapsaných WAV dekodéry přečetly `CQ SOS 42` a `CQ R7IW LN35`. Zkoušky odmítnutí poškozeného CRC, chyby ADC, neplatné hlavičky a zkráceného přenosu nevytvořily WAV. FT plánovač prošel kontrolou všech tří period a odmítnutí posunu hodin. Skutečné zpoždění mezi PC a ADC se změří na rádiu.
- Host FFT prošla také z příkazové řádky od syntetického WAV po CSV. Změněné soubory prošly kontrolou YAML, JSON, interních odkazů, konců řádků a mezer.
- FT8 na PC zachytil 71 z 87 položek s tolerancí 10 Hz a jeden další neověřený výsledek. Po převodu z 24 a 48 kHz s rušivým tónem 9,5 kHz zachytil stejnou čtveřici textů jako 12kHz vstup. FT2 přečetl 10 potvrzených zpráv z nezávislého vícesignálového WAV. WSPR přečetl devět zpráv přes externí `wsprd`. [Měření a použití](docs/open/DSP_REFERENCE.md#dekódování-na-pc)
- FT4 na 12 slotech z antény zachytil 36 ze 48 zpráv referenčního WSJT‑X 3.0.2. Po přidání 250 ms ticha na začátek zachytil 38 ze 48. [Metoda a zdroje](docs/open/DSP_REFERENCE.md#dekódování-na-pc)
- Hostová zkouška překryvných oken v číselné přesnosti používané na ESP32 přečetla beze změny známý CW, ITA2 a PSK31 text. FT8 a FT4 přečetly referenční zprávy i po odříznutí 150 ms na konci okna. Odhad FT4 SNR při čtyřech úrovních bílého šumu klesl z 20,9 na −5,3 dB. Přesnost proti reálnému přijímači vyžaduje měření.
- Textové a obrazové režimy prošly syntetickými zkouškami. Stávající překladač ESP32‑S3 sestavil statickou knihovnu `ats_ft8` včetně nativních dekodérů a decimátoru. Živý ADC, časování slotů, zásobníky a PSRAM vyžadují zkoušku na přijímači.
- Instalace hooku `actionlint` z Go zdrojů skončila timeoutem na `proxy.golang.org`. Všechna workflow prošla samostatným `actionlint` 1.7.12 z ověřeného distribučního ZIP.
- Připnutá knihovna PU2CLR SI4735 kompiluje s varováními o odsazení v `removeUnwantedChar()` a možné neinicializované hodnotě v `getRdsDateTime()`. Jsou v převzaté verzi 2.1.8.
- Na zařízení se neflashovalo a workflow nebylo spuštěno.

Záznam licencí, testů a měření je v [auditu](docs/open/LICENSE_AUDIT.md), [plánu zkoušek](docs/open/TEST_PLAN.md) a [rozpočtu paměti](docs/open/MEMORY_BUDGET.md). Návod k provedení, ověření a vratnosti úpravy je v [HARDWARE](docs/open/HARDWARE.md).

Přijetí P0 na zařízení závisí na měření GPIO4 a GPIO12, chování jacku při `AMP_EN=LOW`, čerstvosti a přesnosti baterie a souběhu TFT, ADC, Wi‑Fi a DSP. Měření podvybití je podmínkou automatického vypínání. Původní menu přijímače používají jazyk upstreamu, nastavení CZ/EN platí pro digitální panel. [Zkoušky P0](docs/open/TEST_PLAN.md#fyzický-hardware)
