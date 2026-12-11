# Stav projektu k 10. 12. 2026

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

## Etapa A zadání AUTO DEEP

Výchozí revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16`. Rozšířený host CLI používá stejné DSP jako firmware a umí zadat délku PCM bloku i hranici epochy. Běh na PC neověřuje FreeRTOS, ADC ani chování při souběhu s Wi-Fi. V korpusu `tests/fixtures/radio` bylo 789 WAV. Všech 724 rozbalených WAV ze sad FT souhlasilo s archivy. Vlastní ADC záznam měl 178 200 vzorků při 12 kHz a CRC32 `4f166fd6`. [Přehrání na PC](docs/open/DSP_REFERENCE.md#průběžné-přehrání)

- Oba profily jsou `verified` na úrovni sestavení. `pio run --jobs 8` v čisté kopii revize výše prošel s PlatformIO Core 6.2.0 a pioarduino 55.03.313. Aplikace N8R2 má 1 928 976 B a 73 796 B statické RAM. Aplikace N16R8 má 1 931 216 B a 74 176 B statické RAM. Ověřeny hlavičky ESP32‑S3 pro 8/16 MiB, interní SHA‑256, generace OTA 130, varianty PSRAM a shodné oddíly se dvěma 3MiB OTA sloty. Prošly také `prek` a dva existující host testy audio FFT. Ověření nevyžadovalo zápis do rádia.

| Sada | Jedno okno | Průběžný NORMAL | Interpretace |
| --- | ---: | ---: | --- |
| FT8, 240 period | 1 907 | 1 882 | Počty výsledků. Pro celou sadu chybí nezávislý výpis zpráv. |
| FT4, 240 period | 776 | 757 | Průběžný běh doplněn 2 s koncového ticha. Původní klipy mají 6,048 s a samy nedosáhnou prvního hledání za 7,488 s. |
| FT2, 240 odvozených period | 680 / 982 | 649 / 982 | Shoda textu a frekvence ±25 Hz s referenční tabulkou v pásmu 200–3000 Hz. |

- V přeplněných ukázkách odpovídalo referenci ve volbě NORMAL 20/98 zpráv u FT8, 10/27 u FT2 a po přidání koncového ticha 33/118 u FT4. DEEP na těchto ukázkách nepřidal potvrzenou zprávu. Vlastní ADC WAV vydal nula zpráv i s koncovým tichem. Dvě delší 48kHz nahrávky vydaly čtyři a pět zpráv na kanál po přidání koncového ticha. Tyto výsledky nemají novou nezávislou referenci.
- V 108 kontrolách FT byly výsledky shodné pro různé délky bloků. Jedna 60s šumová zkouška bez vysílání dala nula výsledků pro NORMAL i DEEP u FT8/4/2. DTMF obou ukázek dal sekvence `0123456789` a `01234456789`. PSK125 vrátil celý text referenční věty po prodloužení konce vstupu o 2 s ticha. U CW, RTTY/DWD a NAVTEX byly porovnány zvolené výřezy. Přesná chybovost textu zůstává otevřená.
- Průběžné SSTV dalo obraz u všech pěti podporovaných formátů. Na čistých předlohách Robot 36 a Scottie byly některé řádky označené jako chybějící. U tří formátů se podařil příjem uprostřed po oříznutí VIS a částečný export po vloženém tichu nebo resetu. WEFAX testovací karta dala 331 řádků. U celé meteorologické mapy se při zvoleném nastavení nepodařilo najít fázování.
- Host měření je `verified` v rozsahu uvedených dat a metrik. Runtime dekodérů včetně výpadků, času zpracování ESP32, taktu CPU a paměťových rezerv zůstává `implemented-unverified`. Samostatné nové ověření proti WSJT-X/JTDX zůstává otevřené. WSPR ve firmwaru, společný AUTO DEEP a nové SSTV formáty jsou `planned`.

Lokální protokoly a reprodukční příkazy jsou v ignorované složce `build/auto-deep-a-9f2cb2d/`.

## AUTO DEEP, etapa B

Základ je revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16`. Digitální příjem ADC1_MOD na V4/V4B používá společný index PCM a epochu pro dekodér, spektrum a WAV. Mezery ADC, změny příjmu a bloky vynechané dekodérem mají samostatné čítače. UTC mapování se udržuje odděleně od PCM. Filtr, poměr 48 → 12 kHz, piny, rozměry PCM bufferů a profily sestavení zůstaly stejné. [Diagnostika a exporty](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)

- `verified` sestavení. `pio run --jobs 8` prošel z kořene projektu v PlatformIO Core 6.2.0 s pioarduino 55.03.313. N8R2 má 1 932 992 B v `firmware.bin` a 73 892 B statické RAM. N16R8 má 1 935 232 B a 74 272 B statické RAM. Oba obrazy přidaly 4 016 B flash a 96 B statické RAM oproti etapě A. Ověření zahrnulo checksum a SHA‑256 ESP32‑S3, flash 8/16 MiB, metadata PSRAM a OTA 130, dva 3MiB OTA sloty a obsah sloučeného obrazu. Prošly čtyři stávající testy parserů a kontroly `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` kontrolní sestavení STOCK. `arduino-cli compile --jobs 8 --warnings all ats-mini` prošel pro výchozí profil `esp32s3-ospi`. Linker vykázal 1 830 319 B programu a 63 120 B statické RAM. Varování vydala převzatá knihovna PU2CLR SI4735 2.1.8.
- `verified` na PC. Opakované přehrání referenční sady zachovalo výsledky FT8, FT4 s koncovým tichem, FT2, vybraných textových a obrazových režimů a DTMF. U FT8 v kontrolním vstupu s vloženou hranicí epochy vyšly nezávisle 7 a 7 výsledků. Prošlo všech 108 porovnání délek bloků a dva existující host testy audio FFT.
- `verified` na PC. Impulsní odezva decimátoru při 48 kHz potvrdila zpoždění 48 vzorků (1 ms). Zvlnění 0–3 kHz bylo přibližně 0,032 dB, nejnižší zisk do 4 kHz −0,71 dB a nejvyšší zisk od 6 do 24 kHz −59,1 dB vůči DC. Tón 9,5 kHz klesl o přibližně 67 dB. U obou polarit dosáhl výstup hranice PCM16 bez přetečení.
- `verified` na PC v šesti vybraných WAV pro každý režim. S konstantní odchylkou ±100, ±500, ±1600 a ±3000 ppm přetrvalo 42–45 z 46 původních textů FT8, 17–19 z 19 FT4 a 12–13 z 13 FT2. Lineární změna mezi ±1600 ppm zachovala 42, 18 a 13 textů. Jedna sinusová změna ±3000 ppm v délce klipu zachovala 6, 15 a 12 textů. Počty srovnávají text s přehráním stejného WAV bez časové deformace.
- `implemented-unverified` na přijímači. Do zkoušek patří skutečný takt ADC, latence, reálné přeladění, zaplnění fronty, souběžný WAV a obraz, změna UTC během příjmu, zátěž při 80/160/240 MHz a paměťové rezervy. Na desku se nezapisovalo.

Lokální měření, protokoly a diff před i po úpravách jsou v ignorované složce `build/auto-deep-b-9f2cb2d/`. Podrobnosti host přehrání jsou v [referenci DSP](docs/open/DSP_REFERENCE.md#průběžné-přehrání). Společná historie PCM a plánovač AUTO DEEP patří do další etapy.

## AUTO DEEP, etapa C

Základ je revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16` s lokálními změnami etapy B z `start.diff`. FT8, FT4 a FT2 používají v AUTO DEEP živý průchod NORMAL a omezenou frontu se dvěma připravenými pokusy. Vlastní LDPC běží v existující úloze dekodéru při prázdné živé frontě. Pokus používá přepočtenou frekvenci a kontrolu CRC. Mezi iteracemi LDPC kontroluje limit 24 ms, přeladění, ztrátu vstupu a nový živý blok. Kandidát vyprší 600 ms po konci živého okna. Historie PCM zabírá nejvýše 192 000 B PSRAM a ověřuje dostupnost původního úseku. Připravené pokusy přidávají přibližně 1,5 KiB do stávajícího zásobníku dekodéru. Rekordér může při nedostatku paměti uvolnit historii. Přijímač pak používá NORMAL. [Nastavení a export](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)

- `verified` sestavení a obrazy. Profily prošly standardním `pio run -e universal-n8r2` a `pio run -e universal-n16r8` s PlatformIO Core 6.2.0 a pioarduino 55.03.313. N8R2 má 1 936 272 B v obrazu a 73 972 B statické RAM, o 3 280 B flash a 80 B RAM více než v etapě B. N16R8 má 1 938 640 B v obrazu a 74 368 B statické RAM, o 3 408 B flash a 96 B RAM více. Ověření potvrdilo integritu, typ PSRAM a rozložení obou 3MiB OTA slotů. První souběžné použití stejné pracovní kopie narazilo na dočasný `.ino.cpp` a adresář `.pio`. Výsledné běhy prošly odděleně bez změny konfigurace.
- `verified` kontrolní STOCK přes `arduino-cli compile --jobs 8 --warnings all ats-mini`. Velikost programu je 1 830 319 B a statická RAM 63 120 B. Prošly čtyři stávající testy parserů, dva host testy audio FFT a `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` hostitelský DSP. Referenční scénáře etapy B pro původní režimy daly shodné výsledky včetně 108 kontrol délek bloků a přerušení. Při shodných 2 s koncového ticha na 240 WAV každého FT režimu daly NORMAL a AUTO DEEP postupně 1 901 a 1 903 výsledků FT8, 757 a 760 FT4 a 650 a 650 FT2. U FT8 a FT4 bez úplné reference jde o počty výstupů. U FT2 odpovídalo referenci 650 z 982 položek v obou režimech. Přeplněné ukázky vyšly shodně.
- `verified` hostitelský DSP. Ve 24 testech pro každý režim se nosná měnila lineárně celkem o 4 až 14 Hz v obou směrech. AUTO DEEP oproti NORMAL obnovil referenční text ve 13 případech u FT8 a ve dvou u FT4. FT2 v téže zkoušce nic nepřidal. Tři šedesátisekundové průchody šumem daly nula výsledků. Zkouška s připraveným kandidátem z FT2 WAV potvrdila zrušení LDPC a platný výsledek po povoleném dokončení.
- `implemented-unverified` na rádiu. Provozní ověření zahrnuje reálnou dobu pokusu, zásobník, dostupnost PSRAM při 15s WAV, chování v přetížení a návrat po přepnutí režimu nebo přeladění. Přesná velikost dodatečné pracovní sady na fyzickém ESP32 vyžaduje měření. [Plán zkoušek](docs/open/TEST_PLAN.md#fyzický-hardware)

Lokální protokoly, ověřené obrazy, měření a diff jsou v ignorované složce `build/auto-deep-c-9f2cb2d/`.

## Indikace příjmu, SSTV PD a fázování WEFAX

Základ je `c5b13ceebdfd5532c24777c9e433f5f6fdfce9b5`. Digitální panel rozsvítí zelenou indikaci při synchronizaci FT, platné hlavičce SSTV, opakovaném fázování WEFAX nebo nových datech. U CW, PSK a FSK odlišuje žlutý tónový indikátor od dekódovaných dat. Stav zaniká po ztrátě důkazu o signálu nebo při přeladění. Piny, ADC 48 kHz, poměr decimace a konfigurace PlatformIO zůstaly stejné.

- `verified` sestavení a obrazy. Standardní `pio run --jobs 8` prošel z kořene projektu. N8R2 má 1 942 016 B v obrazu a 73 988 B statické RAM, N16R8 má 1 944 240 B a 74 384 B. Ověření zahrnulo checksum, SHA‑256, variantu PSRAM, flash 8/16 MiB a dva 3MiB OTA sloty. Prošel výchozí STOCK přes `arduino-cli compile --jobs 8 --warnings all ats-mini`, dva host testy audio FFT a kontroly `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` hostitelský DSP. Na šesti referenčních WAV pro každý režim se indikace objevila před první zprávou u 6/6 FT8, 6/6 FT4 a 5/6 FT2. První detekce přišla za 1,60–1,92 s u FT8, 2,30–5,57 s u FT4 a 1,06–1,95 s u FT2. Bílý šum a stejný souvislý tón za šest minut souhrnného testu indikaci nevyvolaly. Host měří okamžik v PCM. K latenci na rádiu se přidává čekání na blok a překreslení.
- `verified` na PC. Robot 72 má 320 × 240 s jedním chybějícím řádkem. PD120 a PD180 mají 640 × 496, PD290 má 800 × 616. Na testovacích kartách PD se dekódovaly všechny řádky s totožným výsledkem při blocích 383 a 1 500 vzorků. Sedm záznamů ISS dalo šest úplných snímků PD120/180 a jeden částečný. [Robot a PD timing](https://www.classicsstv.com/downloads/daytonpaper.pdf)
- `verified` na PC. Fázování testovací meteorologické mapy se podařilo udržet až do přechodu na obraz v čase 32,125 s. Průběžný režim vydal 1 132 řádků a uložil dostupný obraz jako částečný. Testovací karta skončila na APT po 302 řádcích. Na syntetickém obrazu se osm obrazových řádků zachovalo při koncové sekvenci 450 Hz. Kontrolní 300Hz sekvence příjem neukončila. [WEFAX APT](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289)
- `verified` na PC. Výsledky 1 456 původních FT průchodů, 108 kontrol hranic bloků a přerušení a 36 průchodů CW, RTTY, NAVTEX, PSK a DTMF souhlasí s etapou C.
- `verified` na PC jako lokální prototyp WSPR. Po převodu na 375 komplexních vzorků/s použil 395 500 B kvantizované spektrální historie a z místního `150426_0918.wav` přečetl 6 z 9 položek nezávislého výpisu. Po posunu stejného vstupu o 4,7 s přečetl 7 z 9. Souhlasily texty a frekvence s rozdílem do 0,3 Hz. Na 120 s generovaného šumu nedal žádný výsledek. Nižší práh vyrobil dva výsledky bez shody v referenčním výpisu. Prototyp je v ignorovaném `build/digital-signal-c5b13ce/wspr-prototype.py`. [Protokol WSPR](https://r9ofg.ru/_content/wspr_manual/download/wspr_coding_process.pdf) · [Nezávislý výpis](https://using.tech/posts/wspr-spread/)
- `implemented-unverified` na přijímači. Ověřit odezvu indikace na slabé a rušené signály, zatížení FT fronty, rozměry a barvy BMP, úsporný režim PD a přerušený WEFAX na obou variantách. Nativní WSPR a další plánované režimy zůstávají otevřené. [Matice funkcí](docs/open/FEATURE_MATRIX.md#zbývající-dekodéry)

Lokální protokoly, ověřené obrazy, rastry a diff jsou v ignorované složce `build/digital-signal-c5b13ce/`.

## R1 sdílená historie PCM

- `verified` hostitelský DSP. Historie ověřila ticho, přetočení, neplatný rozsah, mezeru, přepsání, starou epochu, chybějící alokaci a 600 s průběžných 32vzorkových zápisů. Analýza koncové synchronizace reagovala na zrušení a odmítla ticho, zadaný šum a samostatnou nosnou. Na třech syntetických vstupech se známou frekvencí klesla chyba z 1,88 na 0,20 Hz (FT8), z 6,25 na 0,57 Hz (FT4) a z 12,50 na 1,42 Hz (FT2).
- `verified` hostitelské přehrání R0 na sdíleném DSP. Po vyloučení časů běhu souhlasí 1 456 FT průchodů, kontroly hranic bloků a epochy, 111 textových a obrazových průchodů i doplňkové zkoušky. AUTO DEEP při stejných textech a počtech zpráv změnil odhad audio frekvence u `F4BNZ AE6CH R-13` z 2598,438 na 2598,245 Hz a u `CQ WW KC9EOQ EN51` z 901,042 na 902,798 Hz. Skutečná frekvence těchto dvou vysílání není nezávisle změřená.
- `implemented-unverified` plánování na přijímači. Dva připravené pokusy LDPC mají přednostně krátký časový rozpočet v době bez živých bloků a používají soft data i při nedostupném PCM. Platný dekód může použít zpřesnění z jednoho společného 8s bufferu a pracovního prostoru 19 200 B v PSRAM. Čtení po 64 vzorcích ověřuje celý úsek, epochu a revizi alokace. Zachovává se původní odhad, pokud úsek chybí, je rušený nebo vyprší čas. Prvním odběratelem segmentů jsou FT8/4/2. Navázání SSTV a WEFAX je `planned` v R3/R4.
- `verified` standardní `pio run --jobs 8` pro oba profily a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK z kořene projektu. Prošly čtyři parserové testy, dva host testy audio FFT a `uv run prek run --all-files` v oddělené kopii.
- Hardware `NOT RUN`. Na obou variantách je třeba ověřit souběh záznamu, Wi-Fi a živého příjmu při zatížení, přeladění a změně UTC. [Zkouška DEEP‑1](docs/open/TEST_PLAN.md)

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 898 371 B | 1 944 800 B | 74 212 B | `c1b9cc181f5c3c73e7927664df4bf592838a59c697fa7d469b8db9d8d4ba3199` |
| `universal-n16r8` | 1 900 603 B | 1 947 024 B | 74 592 B | `1f79519cfd41f6899333a1609e253f1ddd38be08ff1b79926c0c7e22d805db47` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `fae5cb7dfef1400394c1b0e48f8eeaa816c2baf89735e045547d25e3a097b52f` |

Ověřeny integrita obrazů, hlavičky ESP32-S3 a velikosti flash, OTA 130 u univerzálních profilů a OTA 1 u STOCK, rozložení sloučených obrazů a shodná tabulka oddílů se dvěma 3MiB OTA sloty. Statická RAM proti R0 narostla o 224 B na N8R2 a 208 B na N16R8. V závěrečném běhu se neobjevila varování kompilátoru. Rozpis sekcí, obrazy, hashe a protokoly jsou v `build/r1-5aed59bb/`.

Výchozí revize, použitý upstream a korpus jsou stejné jako při R0.

## R0 nového zadání

Výchozí revize `5aed59bb6674bb0376aea0806f5032cd37ed528a`, čistá pracovní kopie. `upstream` odkazuje na `esp32-si4732/ats-mini`, převzatý v2.50 je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. R0 přidává testovací nástroje, manifest a dokumentaci. [Postup reprodukce](docs/open/DSP_REFERENCE.md#reprodukce-baseline-r0)

- `verified` korpus, 804 položek včetně 789 WAV s odlišným SHA‑256. Z nich 724 rozbalených FT WAV souhlasí bajt po bajtu se členy čtyř ZIP archivů. Vlastní ADC WAV má 178 200 vzorků a CRC32 PCM `4f166fd6`. Původní JSON k tomuto WAV se v místním korpusu a specifikacích nepodařilo najít.
- `verified` hostitelský DSP. Nový CMake build dekodéru sdílí zdroje s `AtsOpenDsp`. Shodovalo se 732 průběžných FT průchodů, 108 porovnání délek bloků, kontrola hranice epochy, 74 přehrání textových a obrazových režimů a doplňkové zkoušky s předchozími protokoly. WEFAX APT 450 Hz zachoval osm obrazových řádků, 300 Hz příjem neukončilo. Celá dostupná mapa dala 1 132 řádků v průběžném přehrání. Pro převody byl použit FFmpeg 9.1.
- `verified` hostitelský AUTO DEEP při dvou sekundách koncového ticha na soubor. NORMAL a AUTO DEEP zopakovaly 1 901 a 1 903 výstupů FT8, 757 a 760 FT4 a v obou případech 650 shod FT2 z 982 referencí. Přeplněné ukázky mají stejné počty 20/98, 33/118 a 10/27. Přímý ADC WAV znovu nedal zprávu v projektovém DSP. Nezávislé dekódování tohoto WAV zůstává otevřené.
- `verified` hostitelský prototyp WSPR Type 1. Přenesený do `tests/host/wspr_prototype.py` a znovu ověřen na místním referenčním WAV, s posunem 4,7 s a se 120 s šumu. Výstupy mají 6, 7 a 0 zpráv. Nativní WSPR zůstává `planned`. [Referenční výpis](https://using.tech/posts/wspr-spread/)

### Sestavení R0

`verified` sestavení a integrita obrazů. Standardní `pio run --jobs 8` použil PlatformIO Core 6.2.0, pioarduino 55.03.313 a Arduino ESP32 3.3.13 (ESP-IDF `v5.5.6-436-ga45de8ccca1`). Po dokončení obou profilů prošel `arduino-cli compile --jobs 8 --warnings all ats-mini` s Arduino CLI 1.6.0 a profilem STOCK `esp32s3-ospi`. V protokolech z těchto běhů nejsou hlášená varování kompilátoru.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 895 655 B | 1 942 016 B | 73 988 B | `53902f1e8d442fabf14cb19d996f2e7781111f0b803fcb5312498f73e2f0cfa7` |
| `universal-n16r8` | 1 897 883 B | 1 944 240 B | 74 384 B | `7143eb1eedad1872ca5294f2683e91e195ee446583785d6cca8b442c8613a419` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `4ca11224f050ed44f55cccdfdc006875ef81c1c610107321fce4029c5c0d3613` |

Ověřeny hlavičky ESP32-S3 a kapacity flash, checksum a vnitřní SHA-256 aplikací i bootloaderů, generace OTA 130 u univerzálních profilů a 1 u STOCK, umístění jednotlivých částí ve sloučených obrazech a shoda tabulek oddílů se dvěma 3MiB OTA sloty. SHA-256 tabulky je `e62c77319610898fb524685f371a95a100686bea384cf43df43503a243dd303c`. Program a statická RAM mají stejné velikosti jako v předchozí kontrole. SHA-256 obou univerzálních aplikací se proti archivovaným obrazům liší. Úplný rozpis sekcí je v `sections-*.txt`, hashe ve `firmware-images.json` a `stock-images.txt`.

Prošly čtyři existující testy parserů, dva host testy audio FFT a `uv run prek run --all-files` v oddělené pracovní kopii. Kontrola GitHub Actions se přeskočila podle výběru souborů hooku. Kontrola `decode_wav.py` přečetla známé zprávy z místního FT8 slotu a potvrdila prázdný výsledek přímého ADC WAV.

Provozní měření na přijímači jsou `NOT RUN`. Protokoly a výchozí kopie revize jsou v ignorovaném `build/r0-5aed59bb/`.

### Další etapy k samostatnému schválení

| Etapa | Návrh a přejímka |
| --- | --- |
| R1 | V `ats-mini/DigitalEngine.cpp` využít jeden stávající volitelný 8s PCM buffer v PSRAM (192 000 B). Ověřovat celý rozsah v jedné epoše a číst ho po dávkách do předalokovaného pracovního prostoru s navrženým limitem 24 KiB. Oddělit pokusy LDPC ze soft dat od úloh vyžadujících PCM. Ověřit ticho, přetočení, mezeru, přepsání, starou epochu, deadline, přetížení a souběh se záznamem. Přejímka vyžaduje doložené čtení PCM následnou analýzou a shodu NORMAL na korpusu. |
| R2–R4 | Samostatně porovnat citlivost FT, obnovu řádků a všech devět formátů SSTV a příjem WEFAX včetně APT 450 Hz. Každé porovnání zahrne základní průchod, pokus o opravu a případy bez potvrzené opravy. |
| R5–R7 | Pro textové režimy ověřit známý text a chování při ztrátě synchronizace. Nativní WSPR porovnat s nezávislým dekodérem při driftu a na šumu. Zbývající plánované režimy nejprve posoudit podle přijímaného pásma, veřejné specifikace, licence, FEC a rozpočtu N8R2. |
| R8a–R8b | Oddělit laboratorní transport Local FM od síťového MP3 přehrávače. Před zkouškami s RF schválit převzetí GPIO38, obnovu stavu přijímače a samostatný laboratorní postup. Síťovou část ověřit i s diagnostickým PCM výstupem při výpadku, zastavení a podtečení. |
| R9 | Na obou variantách změřit odezvu indikace během rámce či obrazu, poté zkontrolovat výsledky, chyby a diagnostiku. |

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
