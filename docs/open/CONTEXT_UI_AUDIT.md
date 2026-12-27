# Kontextové ovládání, etapa A

## Referenční stav

- Lokální `main` začínal na `f82a12bfc2a64bb600a178bbc23fe3e533e07530` s čistým pracovním stromem. Původ firmwaru je uveden v [HANDOFF](../../HANDOFF.md). Etapa A přidává dokumentaci.
- Oba profily mají stejný firmware Arduino ESP32 3.3.13 při 80 MHz s `ATS_UNIVERSAL`, `ATS_ADC1_MOD`, `ATS_LOCAL_FM_LAB` a `ATS_INET_AAC`. N8R2 má QSPI PSRAM a oddíl factory 4,5 MiB. N16R8 má OPI PSRAM a 6 MiB. Arduino STOCK a samostatný ADC probe jsou odlišné konfigurace. T‑Embed používá jiné mapování HW a výchozí půlkrok enkodéru. Tyto konfigurace se podle potřeby ověří v etapě E.

| Profil | Obraz firmwaru | Program ve slotu | Statická RAM | SHA-256 obrazu |
|---|---:|---:|---:|---|
| universal-n8r2 | 3 964 976 B | 3 903 159 B | 100 428 B | `e293c7cbfb524c1e272da131d7984aed79ddb77adfbc3c8086c9bec6a5b037c7` |
| universal-n16r8 | 3 967 232 B | 3 905 411 B | 100 824 B | `e91af7717939b8947bac94ba23d799c8429c137e76cc4f2ededcffb2154cb32a` |

Příkaz `pio run -e universal-n8r2 -e universal-n16r8` prošel. Protokol je v `build/context-ui-a-platformio.log`. Od statických velikostí je potřeba odlišit volný heap, největší volný blok, dynamickou PSRAM, čas renderu a reakci ovladače. Tyto údaje vyžadují běh na zařízení a mají stav `NOT RUN`.

## Referenční testy

- `verified` čtyři parsery sestavené podle příkazů z `ats-mini/Makefile` a CTest 2/2 v `build/catalog-host`.
- `verified` `radio_replay.py --suite all` s rozbalenými WAV. CW má 158 párových případů bez povinné chyby a dva nedostupné případy. CW AUTO DEEP má 50 párů bez chyby a samostatná akvizice 45 případů bez chyby. Paket/APRS prošel v sedmi případech přes pět délek bloku. Souhrny v `build/context-ui-a-replay/` a log v `build/context-ui-a-replay.log`. Dekodér byl ověřen CMake cílem `build/wefax-stage2-final`; referenční slotový dekodér je z `build/wefax-stage2-reference`.
- `blocked` offline `uv run prek run --all-files`, protože místní cache neobsahuje `furo`.
- `NOT RUN` snímky obou layoutů aktuálního firmwaru, měření LovyanGFX během vykreslení, odezva enkodéru, runtime DRAM/PSRAM, audio a RF souběh. Ověření na přijímači vyžaduje funkční spojení s režimem Ad hoc nebo autentizovaný web a samostatnou domluvu případného uploadu.

## Vstup a vlastníci stavu

`Main.cpp` má kombinaci `currentCmd`, `dialVolume`, `handleRotation`, `handleClick` a zvláštní fyzické obsluhy digitálních režimů a Local FM. `ButtonTracker` používá debounce 50 ms a hranice 500 a 2 000 ms. `wasClicked` znamená uvolnění před 500 ms. Pojmenování `wasShortPressed` ve zdroji znamená uvolnění po delším stisku. Rotace při stisku potlačuje akci po uvolnění. Dlouhý stisk nad 2 s mění digitální zobrazení, ovládá mapu nebo přepíná spánek. Při zamčeném spánku je normální rotace blokovaná. BLE HID a vzdálené příkazy se částečně dělí o stejné obsluhy. Běžné přechodné ovládání má timeout 10 s. Seznam výjimek pro režimy s delší relací je v `Main.cpp`.

| Současná plocha a obsluha | Navržené umístění a ověření |
|---|---|
| `CMD_NONE`, `CMD_TUNE`, `CMD_FREQ`. Otočení ladí nebo mění hlasitost dle nastavení. Stisk s rotací otevře číslice a mění pozici. Obyčejná rotace v editoru mění číslici. | **Ladění**, **Hlasitost**, **Přímá frekvence**, výběr číslice klikem. Ověřit jemný krok, rychlý pohyb, VFO a změnu pásma bez nechtěného ladění při výběru. |
| Hlavní nabídka `menu[]` z `Menu.cpp`: Mode, Band, Volume, VFO A/B, Step, Seek, Scan, Memory, Squelch, Bandwidth, AGC/ATTN, AVC, SoftMute, Settings, Internet radio, Digital audio. | **Přijímač** pro pásmo, modulaci, filtr, krok a zesílení. **Audio** pro hlasitost, mute, squelch a soft mute. **VFO** pro volbu a potvrzenou kopii. **Stanice** pro seek, scan a paměti. **Nástroje** pro ostatní vstupy. Ověřit dostupnost po AM/FM/SSB a zachování potvrzení, zápisu a ladění. |
| `CMD_SEEK`, `CMD_SCAN`, `CMD_MEMORY`, `CMD_ETM`. Seek má též stisk+rotaci pro ladění. Scan kreslí vlastní výsledek, ETM vlastní profil, scan a watch. | **Stanice → Seek/Scan/Paměti/ETM**. Jasné Start, Stop a návrat ke zvolené frekvenci. Paměti mají výběr, uložení a potvrzení mazání. Zkouška obnovení původního stavu při Stop, vypršení, zavření a výpadku. |
| `settings[]`: Brightness, Date/Time, UTC Offset, Sleep Timer, Sleep Mode, Off Timer, Theme, UI Layout, Zoom Menu, Scroll Dir., Enc. Accel., RDS, FM Stereo, FM Region, Capacitor, Amp Class, Calibration, DSP Patches, Update EiBi, Station Info, USB Port, TCP Port, Bluetooth, Wi‑Fi, About, HW wiring, Local FM LAB, Local FM, FM Range, ETM, Weather, HF conditions, RX DX log. | **Systém → Displej/Ovládání/Čas/Síť/HW/Databáze/O zařízení**, **Přijímač → FM**, **Napájení**, **Nástroje**. U kalibrace otestovat hranice a obnovu. U Wi‑Fi, BLE, USB a CAT zkontrolovat ovládání a případný odložený zápis. U HW wiring zachovat potvrzení a skutečnou podporu zapojení. |
| `CMD_STATION_INFO` a `DxStations.cpp`: informační stránky, seznam vysílačů, cyklus zobrazení, mapa, režim mapy držením, ovládání mapy stiskem s rotací. `MapView::nextControl` má šest poloh. | **Mapa → Zvětšení/Posun X a Y/Stanice/Trasa/Zobrazení/Zpět**. Prověřit všechny polohy `MapView`, návrat ze zvětšení, výběr vysílače a pozice při přepnutí z EiBi nebo FT historie. |
| Weather, HF conditions, RX DX log a About. `clickHandler` obsluhuje obnovu podmínek a logování, `handleRotation` stisk+rotaci pro volby podmínek. Web má vlastní import a správu dat. | **Nástroje → Počasí/HF podmínky/DX log/O zařízení**, explicitní **Obnovit**, **Zapsat** a editor všech stávajících voleb. Ověřit stejný výsledek webu a TFT, offline chybu a zrušení bez restartu. |
| `CMD_STREAM_DIAG`, `CatalogView`: předvolby, skupiny, přesun, přejmenování, mazání, obnova URL, filtry, editor dotazu a vlastní URL, výsledky, Play/Save, historie, logo a webová kvalita HLS. Stisk+rotace otevírá katalog nebo mění hlasitost za poslechu. | Kontext **Internetové rádio → Hlasitost/Přehrát/Zastavit/Stanice/Historie/Local FM/Nástroje**. Katalog a editor jako plná plocha bez ztráty výběru nebo stránky. Ověřit hudební rezervu, přechod tam a zpět, opožděný výsledek, obnovu URL a stisk Stop během načítání. Webové operace používají stejné validace. |
| `CMD_LOCAL_FM_LAB`, `CMD_LOCAL_FM_DEV`, `internetRadioPhysical`: arm, tón, stream, volba pásma, kanálu a zdvihu, ruční obnova tuneru. | **Nástroje → Local FM LAB**, samostatná položka **Připravit zkoušku** a potvrzené spuštění, **Stop** a **Obnovit tuner**. Běžný kanál a zdvih v **Local FM**. Zachovat stávající ochrany. RF ověřovat po samostatném schválení. |
| `CMD_DIGITAL`, `digitalRotate`, `digitalClick`, `digitalPhysicalShortPress`, `digitalLongPress`. Volba režimu, nastavení, start/stop, mute, CW ladění po 10 Hz nebo procházení textu, historie, mapové zobrazení. | **Dekodér → Režim/Start/Stop/Nastavení/Zobrazení**. **Ladění** a **Historie** samostatně pro CW, **Mapa/Zvětšení/Posun/Stanice** pro odpovídající dekodéry. Ověřit, že menu, listování a přepnutí fullscreen nezastaví relaci. |
| Záznam, historie, export a diagnostika přes stávající webové cesty v `Web.cpp`, včetně dat digitálních režimů, záznamu PCM a snímků. `Storage.cpp` koordinuje uložení a stav LittleFS. | **Data → Záznam/Historie/Export** pouze pro akce, které již firmware umožňuje ovládat z rádia. Informace o existujících webových cestách zůstanou dostupné. Zkouška souběhu s příjmem a autentizace; vlastník stavu je původní modul. |
| Fyzický spánek, Sleep Timer/Mode a Off Timer, probuzení, zamčený ovladač. | **Napájení → Uspat/Vypnout/Časovače** podle podpory HW; velmi dlouhé gesto ponechat jako bezpečný přístup. Ověřit, že uvolnění po dlouhém stisku nepřidá druhou akci. |

## Digitální režimy a politika změn

`digital::Mode` obsahuje Spectrum, FT8/4/2, CW, RTTY/DWD, NAVTEX, PSK31/63/125/250, DTMF, SSTV, WEFAX, WSPR, Feld Hell, Packet1200, JS8, JT9, JT65A/B, FST4/FST4W, MFSK16, Olivia, Domino11/16, MT63Short/Long a JTTY. Podoba výsledků a dostupnost FT času a mapy se řídí stávajícími predikáty `isFt`, `isImage`, `usesTimeSync`, `hasStationFields` a příbuznými predikáty v `DigitalEngine.h`.

| Parametry ve zdroji | Politika pro návrh a regresi |
|---|---|
| Jazyk, paleta/rychlost/rozsah waterfallu, zobrazení, scroll, výběr historie, hlasitost, mute | Lokální zobrazení či stávající audio cesta. Ověřit, zda mute zasahuje vstup ADC; tuto vlastnost build neověřuje. |
| CW tón, rychlost, NORMAL/DEEP, multikanál a jemné ladění | Jemné ladění přes existující `updateFrequency`. Ostatní při nezajištěné živé změně aplikovat na další relaci. Ověřit generaci tří kanálů, barvy, text, WPM a zachování historie. |
| PSK tón, RTTY mark/baud/polarita/shift/AFC, DWD shift, NAVTEX mark/polarita/stanice/typ, JS8 rychlost a komprese, MFSK polarita, Hell tón, střed tónu rámcových režimů | Použít stávající nastavovací cestu; parametr potřebný k akvizici měnit nejdřív při další relaci, dokud není doložena bezpečná hranice bloku. Filtry historie a zobrazení oddělit od resynchronizace. |
| FT čas/hloubka, WSPR čas | Neměnit plánování slotů z renderu. Před živou úpravou doložit zachování slotu a generace výsledků. |
| SSTV formát při chybějícím VIS, AFC, oprava řádků | Nastavení pro další snímek, případně potvrzený nový příjem. Poměr stran a dekódovaný raster zachovat. |
| WEFAX LPM, začátek, polarita, posun, slant a oprava řádků | Po dobu příjmu zachovat stávající bezpečnost. Úprava obrazu jako zobrazení je možná až po doložení návratnosti. RF a mód jen přes stávající `prepareFaxTune`/`restoreFaxTune`. Zkoušet USB −1 900 Hz, LSB +1 900 Hz, posun BFO, pořadí Stop/chyba/přeladění a opožděnou obnovu. |

## Geometrie a metriky

Firmware alokuje jeden sprite 320 × 170 v `Main.cpp`. LCD RGB565 odpovídá 108 800 B pixelů. `Draw.cpp` používá samostatné plochy i renderery, které v současnosti předpokládají plný rozsah, například stupnice se středem `DISPLAY_WIDTH / 2` a mapa založená na `WorldWidth`. Oba layouty vyžadují společný viewport s vlastním měřítkem. Panel 112 × 154 zabere 34 496 B pixelů ve stávající ploše; jeho vlastní framebuffer není potřeba. Sedm řádků po 21 px je 147 px.

Šířky níže jsou součty advance z nainstalovaných tabulek LovyanGFX 1.3.0 a tabulek `RadioFontGlyphs.inc`. Jde o předběžnou kontrolu metrik, nikoli výsledek vykreslení a měření přes živé `textWidth`. Kód `RadioFont::updateFontMetric` používá původní font pro ASCII a tyto advance pro další znaky. Rozhraní má české a anglické řetězce, font navíc pokrývá řecké a cyrilské položky.

| Vzorek | Font0 | Font2 | Font4 | Font7 |
|---|---:|---:|---:|---:|
| Radio Browser | 78 | 89 | 164 | — |
| Local FM | 48 | 57 | 102 | — |
| Předvolby | 54 | 62 | 114 | — |
| Posun obrazu | 72 | 84 | 155 | — |
| Synchronizace času | 108 | 122 | 227 | — |
| Ελληνικά | 48 | 55 | 89 | — |
| Радиостанция | 72 | 86 | 149 | — |
| 108.00 | 36 | 45 | 77 | 172 |
| 29.999.99 | 54 | 66 | 112 | 248 |
| MHz | 18 | 25 | 51 | — |

Dlouhý český popisek přesáhne panel 112 px ve Font2 ještě před započtením hodnoty. Potřebuje zkratku a celý název v editoru. Číslice HF ve Font7 přesáhnou pracovní plochu 208 px, takže v kompaktním režimu dává smysl Font4 s oddělenými jednotkami. Font7 je číselný font; jednotky se zobrazují jiným fontem. K ověření zbývají přesné šířky všech finálních popisků přes `textWidth`, kerning/mezery, význam barev a tvarů v tématech a fyzická čitelnost.

Projektový postup pro screenshot byl vyzkoušen na nalezeném COM8. Příkaz `C` při 115200 baud nevrátil data. Aktivní režim Ad hoc nelze potvrdit. Snímek aktuálního firmwaru, jeho nastavení ani upload se v auditu nedokládají. Dřívější [výchozí snímek](../source/_static/screenshot-main.png) a [S-meter](../source/_static/screenshot-smeter.png) jsou pouze orientační.

## Hranice pro etapu B

Návrh používá jeden objekt geometrie a stav výběr/hodnota/editor/fullscreen. Samostatná ID položek oddělí ovládání od překladů a `currentCmd`. První svislý řez ověří rádio, Tune/Volume, Back a jeden most do stávajícího editoru s volitelným režimem A/B. Vzhled panelu a vstup se budou testovat bez kopírování obchodní nebo DSP logiky. Změny vlastnictví live parametrů, pokrytí všech obrazovek a fyzické přejímky patří do schválených navazujících etap.

## Etapa B, ovládání hlavní obrazovky

V **Settings → UI Layout** nebo v nastavení webu vyberte **Context menu**. Po otevření hlavní obrazovky otáčení ladí. Klik přepne do výběru panelu. Na položce **Ladění** nebo **Hlasitost** klik aktivuje změnu hodnoty. Další klik nebo podržení po dobu 0,5 až 2 s se vrátí do výběru. Změny hlasitosti a frekvence se aplikují přímo a při návratu zůstávají platné.

**Frekvence** otevře současný číselný editor, **Nástroje** původní hlavní nabídku. **Celá plocha** roztáhne přijímač a stupnici na celou šířku, otočení ladí a klik vrátí panel. **Ztlumit** přepne mute, **Uspat** použije stávající režim spánku. Velmi dlouhý stisk nadále ovládá spánek. Původní **Default** a **S-Meter** jsou k dispozici v téže nabídce a nové rozložení se ukládá pod stávajícím klíčem `UILayout`.

Společná geometrie vyhrazuje 16 px stavové liště, 208 px pracovní ploše a 112 px panelu. Obě části se kreslí do stávajícího sprite. Volba kontextového rozložení zatím mění hlavní obrazovku a její fyzický enkodér. Vnořené obrazovky, digitální relace, BLE a dálkové zkratky používají stávající obsluhu. Rádio přepočítává stupnici pro aktuální šířku včetně oddělení OIRT a CCIR. Stavový automat lze ověřit přes `make -C ats-mini test`.

Statická kontrola advance potvrdila, že všech 14 českých a anglických názvů se vejde ve Font2 s rezervou pro hodnotu či šipku. Nejtěsnější položka **Celá plocha** používá 72 z 82 px. Vzorek `29999.999 kHz` se s číslicemi ve Font4 vejde do 208 px. Kontrola fyzického rasteru a odezvy je plánovaná do přejímky.

## Etapa C, ovládání digitálních dekodérů

V režimu **Context menu** otevřete **Digital audio**. Klik vybírá akci nebo aktivuje průběžnou změnu hodnoty. Další klik nebo podržení vrací výběr. Za příjmu položka **Zpět** přesune výběr na **Stop**. Po zastavení vrací na přijímač. Delší seznam položek drží výběr poblíž středu a na okraji panelu značí pokračování.

| Ovládání | Dostupnost |
|---|---|
| Ztlumit, historie, výběr CW kanálu, zobrazení a celá plocha | Za příjmu. Ztlumení používá audio politiku pro ADC a vypne reproduktor. |
| CW ladění po 10 Hz | V USB/LSB za příjmu i před ním. Přeladění může přerušit aktuální synchronizaci. |
| Hlasitost, nastavení režimu, formátu, hloubky, hodin, AFC a posunů obrazu | Po zastavení. Změna hlasitosti na Si4732 vyvolá v existující audio cestě diskontinuitu ADC. |
| Ladění ostatních režimů | Po zastavení. WEFAX používá původní obnovu nominální frekvence. |

Volba **CW kanál** zvýrazní vybraný text a ponechá barevné značky všech tří kanálů ve spektru. **Historie** prochází dostupné výsledky, **Celá plocha** rozšíří text nebo náhled. Mapa je na celou šířku, otáčení používá aktuální mapový nástroj. Pro změnu nástroje se klikem vraťte do panelu. Obrazový náhled SSTV se vejde do pracovní plochy se zachovaným poměrem stran. WEFAX zobrazuje výřez posledních řádků a samostatné hodnoty RF a efektivního naladění. **Uložit a stop** uzavře WEFAX stávajícím postupem. Datové exporty zůstávají dostupné přes stávající webové cesty.

Na zařízení je potřeba ověřit čitelnost, chování enkodéru, mezery ADC při navigaci a ztlumení, přehrání/export rozpracovaného obrazu a obnovení RF v USB i LSB. Hostitelská regrese WAV ověřuje DSP mimo uživatelské rozhraní.
