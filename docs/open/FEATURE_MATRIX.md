# Matice funkcí

Stav `implemented-unverified` znamená, že zdroj je v projektu a příslušná HW zkouška dosud chybí. `verified` uvádí prostředí kontroly. `planned` označuje cílovou vhodnou funkci, `blocked` čeká na vstup nebo důkaz a `unsupported` je mimo rozsah zvoleného hardwaru. Sloupec HW uvádí cílové varianty paměti. Testy jsou popsány v [TEST_PLAN](TEST_PLAN.md).

## Převzatý STOCK a nový základ

Licence STOCK kódu je MIT. Závislosti mají vlastní licence podle [auditu](LICENSE_AUDIT.md). Relevantní zdroj je [upstream v2.50](https://github.com/esp32-si4732/ats-mini/tree/8c33ad47d71a1fa05ae7cdacd26bd2438440aa54).

| Funkce | Zdroj | Stav a priorita | HW a test |
| --- | --- | --- | --- |
| LW/MW/SW AM a FM/OIRT, místní a amatérské rozsahy | `Common.h`, `Main.cpp`, manuál Bands | `implemented-unverified`, P0 | Obě varianty, RF sada |
| USB/LSB, BFO, SSB patch a volitelné AM patche | `SI4735-fixed.h`, `Patches.cpp`, `patch_init.h` | `implemented-unverified`, P0 | Obě, naladit referenční signál a přepínat AM/SSB |
| Kroky, přímo zadaná frekvence, jemné ladění, lock, seznam pásem | `Menu.cpp`, `Main.cpp`, manuál Controls | `implemented-unverified`, P0 | Obě, enkodér a remote |
| FM/AM seek a pásmový scan, SSB podle omezení čipu | `Scan.cpp`, `Menu.cpp` | `implemented-unverified`, P0 | Obě, start/cancel a změna pásma |
| Šířka pásma, AGC/RF attenuator, AVC, squelch, AM anténní kondenzátor, soft mute | `Menu.cpp`, `Utils.cpp`, `SI4735-fixed.h` | `implemented-unverified`, P0 | Obě, různé úrovně/šířky na generátoru |
| FM RDS, mono/stereo, RSSI/SNR a zobrazení síly | `Main.cpp`, `Station.cpp`, `Menu.cpp`, `Draw.cpp` | `implemented-unverified`, P0 | Obě, FM nosná a známé RDS |
| NVS paměti a oblíbené, webová editace, import/export dle upstream | `Memories.cpp`, `Storage.cpp`, `Web.cpp` | `implemented-unverified`, P0 | Obě, opakovaný restart a round-trip dat |
| Kalibrace BFO a napětí, baterie, USB nabíjení | `Battery.cpp`, `Menu.cpp`, `Storage.cpp` | `implemented-unverified`, P0 | Obě, referenční signál a multimetr |
| Enkodér, alternativní LCD, motivy, S‑meter layout, screenshot | `Display.h`, `Layout-*.cpp`, `Themes.cpp`, `Screenshot.cpp` | `implemented-unverified`, P0 | Obě, test displeje a zátěže |
| Čas/UTC, EiBi a plán stanic | `EIBI.cpp`, `Station.cpp`, `Network.cpp` | `implemented-unverified`, P0 | Obě, čas a platný stažený rozpis |
| USB CDC adhoc/Kenwood/FM‑DX, TCP, BLE/UART/HID, síťové a webové nastavení | `Remote*.cpp`, `UsbMode.cpp`, `TcpMode.cpp`, `Ble*.cpp`, `Web.cpp` | `verified` na hostu jen syntaktické parsery, P0 | Obě, CAT příkazy a Wi‑Fi/BLE souběh |
| Boot, režimy spánku, vypnutí, USB aktualizace, export diagnostiky | `Utils.cpp`, `Web.cpp`, `Screenshot.cpp` | `implemented-unverified`, P0 | Obě, boot a recovery podle oddílů |
| ADC1 GPIO4 a ADC2 GPIO12 bench | `hardware/adc1_probe`, ESP-IDF ADC API | `implemented-unverified`, P0 | Obě s ADC1_MOD, měření a Wi‑Fi |
| Záznam ADC1 do WAV přes USB | `hardware/adc1_probe`, `scripts/record_adc1.py` | `verified` převod protokolu a plánování FT na PC. Oba obrazy sestaveny, `implemented-unverified` na zařízení, P0 | Obě s ADC1_MOD, 15 s, zkoušky PCM‑1 a PCM‑2 |
| Referenční audio FFT z mono WAV | `tests/host/audio_spectrum.py`, Python standardní knihovna | `verified` na hostu, P0 | PC, syntetický tón a validace vstupů |

## Cílové přírůstky

| Funkce | Stav a priorita | Závislost a test | HW |
| --- | --- | --- | --- |
| ADC1 PCM, umlčení poslechu, ADC2 baterie | `implemented-unverified` na zařízení, P0 | Společný PCM a audio politika. Ověřit ADC, jack, Wi‑Fi a kalibraci baterie. Automatická reakce na podvybití vyžaduje měření. | Obě s ADC1_MOD |
| ADC2 STOCK audio | `planned`, P0 | ESP-IDF oneshot. Měřit časy a dropout, nejprve bez Wi‑Fi. | Obě, volitelný GPIO11 |
| FT8 a FT4 | `implemented-unverified`, P0 | Průběžný příjem, AUTO/SIGNAL/UTC a FAST/NORMAL/DEEP. Zopakovat starší host regresi a změřit citlivost, CPU a mezery při příjmu bez času. | Obě s ADC1_MOD |
| WAV a JSON z hlavního firmwaru | `implemented-unverified`, P0 | Volitelný záznam 1 až 15 s z běžícího dekodéru. Ověřit CRC, skutečný vzorkovací kmitočet, přerušení a souběh s Wi-Fi. | Obě s ADC1_MOD |
| CW LIVE/NORMAL | `implemented-unverified` na zařízení, P0 | Stavový dekodér, ruční a automatický tón a 5–60 WPM. Výsledky host přejímky jsou v [HANDOFF](../../HANDOFF.md). | Obě s ADC1_MOD |
| CW AUTO DEEP | `implemented-unverified` na zařízení | Volitelná segmentová kontrola nejistých znaků před zveřejněním. Výchozí režim je NORMAL. | Obě s ADC1_MOD |
| RTTY | `verified` na PC, `implemented-unverified` na zařízení, P0 | Průběžný FSK/ITA2, mark, shift, rychlost, inverze, AFC a stav číslic mezi bloky. | Obě s ADC1_MOD |
| PSK31 | `verified` na PC, `implemented-unverified` na zařízení, P0 | DBPSK/Varicode s časováním a průběžnou korekcí malého posunu nosné. | Obě s ADC1_MOD |
| Audio FFT a digitální waterfall na displeji | `implemented-unverified` na zařízení, P0 | Živá úroveň dBFS, nastavitelná historie, značka výsledku, počty chyb a export spektra CSV. Porovnat s host FFT. | Obě s ADC1_MOD |
| CZ/EN digitální panel, identifikace HW a export výsledků | `implemented-unverified` na zařízení, P0 | CZ/EN panelu, označení ADC1_MOD, historie a export TSV po přihlášení. | Obě s ADC1_MOD |
| Výběr STOCK / ADC1_MOD | `implemented-unverified` na zařízení, P1 | Volba zapojení po restartu, výchozí STOCK, oddělené kalibrace. | Obě V4/V4B |
| VFO A/B, další FM/RDS a kalibrace podle dostupných příkazů | `planned`, P1 | Skyworks AN332 a existující driver. Uložení a obnovitelnost stavu. | Obě |
| ETM/ETM+, RF bandscope se sweepem, historie a RF auto-optimize | `planned`, P1 | Si4732 seek/RSQ. Změřit dwell a návrat na původní VFO. | Obě |
| Současné širokopásmové RF I/Q spektrum | `unsupported` | Si4732 nenabízí potřebný širokopásmový I/Q výstup. | Vyžadovalo by jiný HW |
| SAM, externí konvertory a Lo-offset | `planned`, P1 | SAM podmíněno doloženou metodou. Konvertor se testuje s externím LO. | Obě |
| WSPR | `verified` nativní DSP na PC, `implemented-unverified` na zařízení, P1 | Dvouminutový WSPR, příjem bez hodin, drift, běžné a složené značky, zobrazení přijaté hodnoty hashe. Volitelný UTC slot a export TSV. [Měření R6](../../HANDOFF.md#r6-nativní-wspr) | Obě s ADC1_MOD |
| Packet/APRS | `verified` nativní DSP na PC, `implemented-unverified` na zařízení, P1 | Bell 202 při 1 200 Bd, indikace synchronizace, rámce AX.25 s platným FCS, export do TSV. [Měření R7b](../../HANDOFF.md#r7b-packetaprs-1200) | Obě s ADC1_MOD |
| NAVTEX | `verified` přehrání referenčních WAV na PC, `implemented-unverified` na zařízení, P1 | SITOR‑B/CCIR 476, měkké hodnocení opakovaných znaků, filtry stanice a typu a potlačení nedávno dokončených zpráv. | Obě s ADC1_MOD |
| RTTY DWD | `verified` na předlohách obou zdvihů a částečně na anténních WAV, `implemented-unverified` na zařízení, P1 | 50 Bd, volba 85 nebo 450 Hz, polarita a AFC. | Obě s ADC1_MOD |
| SSTV | `verified` na PC pro devět formátů, `implemented-unverified` na zařízení, P1 | Příjem bez VIS, navázání po výpadku, segmentová oprava řádků v AUTO DEEP, částečný BMP a užší export PD při nedostatku PSRAM. | Obě s ADC1_MOD |
| WEFAX | `verified` na WAV a v průběžném DSP na PC, `implemented-unverified` na zařízení, P1 | Volitelné LPM, indikace APT a fázování, ruční začátek, polarita, sklon, náhled a BMP. AUTO DEEP obnovuje dostupné řádky z historie. Rozlišuje konec APT 450 Hz, částečný příjem a ořez po 1 200 řádcích. | Obě s ADC1_MOD |
| Včasný indikátor příjmu | `verified` v host testu FT synchronizace, `implemented-unverified` na zařízení | Rozpoznaná synchronizace, fázování, hlavička VIS a obrazové řádky. U textových režimů také pomocné tónové indikátory. | Obě s ADC1_MOD |
| FT2 | `implemented-unverified`, P1 | Průběžný příjem a volitelné přiřazení ke 3,75s UTC slotům. Zopakovat s nezávislým WAV a manifestem CE3TSK. | Obě s ADC1_MOD |
| FT8/4/2 AUTO DEEP | `verified` hostitelský DSP, `implemented-unverified` provoz na přijímači | Oprava časové fáze a driftu ze spektrálních dat, volitelné zpřesnění audio frekvence z konce rámce. Párované výsledky R2 jsou v předání. Změřit přínos v živém RF, latenci a souběh se záznamem a Wi-Fi. | Obě s ADC1_MOD |
| USB Audio a CAT, síťový PCM, REST/WebSocket, autentizace | `planned`, P1 | TinyUSB a baseline CAT. USB kombinace, reconnect, backpressure a validace. | Obě |
| RX DX log, radar, ETM, počasí a HF podmínky | `implemented-unverified` | [Ovládání a zdroje](DX.md). Parser formátu a FT8 DSP ověřeny na hostu. | Obě varianty, zkouška v přijímači čeká |
| ADIF, DXCC/QTH dle prefixu, opt‑in reportování, MQTT | `planned` | Audit formátů a zdrojů. | Obě podmíněně |
| PSK63/125, DTMF | `implemented-unverified` na zařízení, P1 | PSK s posunutou nosnou, DTMF s opakováním kláves a tóny přes hranice PCM bloků. | Obě s ADC1_MOD |
| PSK250 | `verified` hostitelský DSP, `implemented-unverified` na zařízení, P1 | BPSK při 250 Bd, Varicode, korekce nosné a výstup TSV. | Obě s ADC1_MOD |
| Feld Hell | `verified` rastr na WAV, `implemented-unverified` na zařízení, P1 | Průběžný dvojitý rastr, indikace časování a export BMP. | Obě s ADC1_MOD |
| JS8, JT9A, JT65A/B, FST4-60 a FST4W-120 | `implemented-unverified` na zařízení, P2 | Synchronizace a nativní příjem ve zvoleném profilu. JS8 přepíná čitelný text a kód komprimovaných rámců. | Obě s ADC1_MOD |
| MFSK16, Olivia 32/1000, DominoEX 11/16, MT63-1000S/L a JTTY 3.2 RC1 | `implemented-unverified` na zařízení, P2 | Příjem textu a indikace synchronizace. [Rozsah profilů](AUDIO_ADC.md#další-digitální-režimy) | Obě s ADC1_MOD |
| Diagnostika internetového streamu | `verified` hostitelský MP3 a PCM, `implemented-unverified` na zařízení | HTTP(S), tři uložené stanice a test MP3 až po PCM. [Local FM](LOCAL_FM.md) | Obě univerzální sestavení |
| Local FM přes Si4732 | `verified` základní přehrání na N16R8, `implemented-unverified` na N8R2 | **Settings → Local FM LAB**. Na 99,10 MHz zazněl testovací tón i internetové rádio. Zbývá měření spektra, dlouhodobý běh a zkouška obnovy po výpadku. | Obě univerzální sestavení |
| Bluetooth Classic/A2DP, IPTV, IP kamera a povinný dualboot | `unsupported` v aktuálním rozsahu | ESP32‑S3 podporuje BLE. Ostatní položky jsou mimo cíl první verze. | — |

## Host přehrání po etapě B

U všech implementovaných režimů níže je zdroj `implemented-unverified` pro provoz. Měření na N8R2 a N16R8 i celý řetězec živého RF příjmu čekají na zkoušky. WAV z antény dokládá pouze host dekódování uloženého signálu. [Logy, buildy a souhrn referencí](../../HANDOFF.md#auto-deep-etapa-b)

| Režim | Host ověření a otevřený rozsah |
| --- | --- |
| Spectrum a waterfall | `verified` referenční PC FFT. Souběh spektra s výpadkem dekodéru čeká na HW. |
| FT8, FT4, FT2 | `verified` přehrání period a přeplněných ukázek. FT4 krátké klipy vyžadují koncové ticho. FT2 má referenční text a frekvenci. |
| CW, RTTY, RTTY DWD, NAVTEX | `verified` host přehrání na známých textech a vybraných anténních nahrávkách. Dlouhovlnný profil DWD prošel na známé předloze a dostupná anténní ukázka má částečný výsledek. |
| PSK31, PSK63, PSK125 | `verified` host přehrání všech tří referenčních textů do konce ukázky. |
| DTMF | `verified` obě referenční sekvence a změna velikosti bloků. |
| SSTV Robot 36, Martin M1/M2, Scottie S1/S2 | `verified` úplný rastr všech pěti čistých referenčních předloh na PC. |
| SSTV Robot 72 a PD120/180/290 | `verified` na místních testovacích kartách. PD120/180 ověřeny také ze záznamů ISS. |
| WEFAX | `verified` přehrání testovací karty, dvou map NOAA a kalibračních předloh 60/90/120/240 LPM. Mapa Surface byla zpracována s ručním začátkem. |
| WSPR, Feld Hell, PSK250 a Packet/APRS | `verified` přehrání referenčních nebo syntetických vstupů na PC. |

## Zbývající dekodéry

| Režim | Rozsah pro příští ověření |
| --- | --- |
| Další rychlosti a typy rámců | `planned`. Další periody FST4/FST4W, další varianty MFSK, Olivia, DominoEX a MT63, pokročilé typy zpráv JT65/FST4W/JTTY a rychlejší PSK. |

## Funkční reference

| Zdroj | Doložené funkce | Využití a stav |
| --- | --- | --- |
| [Diamond Build 13 release notes](https://github.com/khanfar/diamond-radio-ats-mini/blob/31451d1ee8e0b538d394546a7b778e237636719c/RELEASE_NOTES.md) | VFO A/B, korekce LSB BFO, nové AM kroky, SW ALL seek, Quick Set, návrat z dekodéru, AIR LO a CB. Add-ons zabírají protilehlý slot. JTTY experimentální, WSPR nedostupný. | Veřejná dokumentace a binární distribuce. Funkce Open v matici výše. |
| [Diamond manifest](https://github.com/khanfar/diamond-radio-ats-mini/blob/31451d1ee8e0b538d394546a7b778e237636719c/diamond-mini-ota.json) | 1.1.1 Build 13, oba app obrazy 2 203 248 B. | Srovnání velikosti. Licenční podmínky výslovně odlišují freeware binárky od MIT upstreamu. |
| [Extended Edition 1.18](https://github.com/eldontyrellcorp/ats-mini-extended-edition/tree/31fa29c152b23fe9e4369e49bafe2964c0076d2b) | ETM+, Local FM, audio z externího DAC/PDM, FT8/FT4/WSPR/CW/RTTY/PSK31/SSTV/WEFAX/NAVTEX, web/MQTT, DX mapa a SWL log dle README. | Jako funkční reference. Ve stromu je README a screenshoty. Distribuční archivy nebyly auditovány. |
| [ATS Mini Pro](https://github.com/sirruf/ats-mini-pro/tree/298f9dc6e2464257eaa85b7d37de4a197eda25e8) | LVGL, pásmový sweep a waterfall, BLE/HTTP, web a MCP. | MIT dle README s vlastními licencemi bundlů. Architektonická reference. |
| [GNBD miniradio](https://github.com/GNBD/miniradio/tree/1279c92557cf35f172eb19332e7e85231a1083f3) | Veřejný alternativní kód pro Si4732. | MIT na úrovni repozitáře, audit komponent při případném převzetí. |
| [GNBD DBFM](https://github.com/GNBD/ats-mini-dualboot/tree/1ffc3a6e9d02b99f557005fa9aeeaaab1eda52e0) | Dualboot správce a obnovovací oddíly. | Dokumentace kompatibility, vlastní mapa oddílů. |
| [Monster fork](https://github.com/Ho52198/ats-mini-monster/tree/7ac1805492dfd79131e841000e5ff7f5583a09a8) | MIT fork s rozšířenými stavovými informacemi. | Srovnání UI, vlastní build se nepřebírá. |
| [Bostoneboy](https://github.com/bostoneboy/ats-mini/tree/aaad0f859db9edb9e60ec55a3d9725bdaa65af1a) | MIT fork. Sleep timer s vypnutím zesilovače dle [popisu autora](https://github.com/esp32-si4732/ats-mini/discussions/338). | Reference pro spotřebu a probuzení. |
| [F4DHY](https://github.com/F4DHY/ats-mini/tree/d85b6b255f8bfac02c25b70ce1cb63ca695e5ed3) | MIT fork s experimenty včetně měření baterie V4. | Porovnat skutečný dělič, převod a napájecí uzel. |
| [Kizito](https://github.com/kizomanizo/ats-mini-kizito/tree/d3c9196b736cfa4f1226ff6f18c8b32f8f17c62e) | MIT fork s herními doplňky dle autora. | Mimo rozsah přijímače. |
