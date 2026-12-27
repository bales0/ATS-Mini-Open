# Rozpočet paměti

| Modul | Flash | PSRAM | App slot | LittleFS |
| --- | ---: | ---: | ---: | ---: |
| ESP32‑S3‑WROOM‑1‑N8R2 | 8 MiB QSPI | 2 MiB QSPI | 4,5 MiB | 3 473 408 B |
| ESP32‑S3‑WROOM‑1‑N16R8 | 16 MiB QSPI | 8 MiB OPI | 6 MiB | 10 289 152 B |

Tabulka uvádí prostředí PlatformIO. Při prvním přechodu na nové oddíly použijte [USB migraci](RECOVERY.md). LittleFS je hrubá kapacita před režií souborového systému.

## Zásobník při aktualizaci HF a Weather

Síťová úloha při aktualizaci rezervuje 12 288 B zásobníku. Společný buffer pro HTTP, dočasná čtení, URL počasí a čtečka D‑RAP používají přibližně 10,8 kB v PSRAM. Rámec těla úlohy v objektu ESP32‑S3 klesl z 3 072 B na 640 B před započtením volaných funkcí. Skutečné minimum při TLS a parsování čeká na měření na přijímači.

Autonomní HF odhad přidává 4 048 B v PSRAM pro poslední sadu až 144 měření. Během stahování přibude druhá sada 4 048 B a přibližně 2,1 KiB pro čtení jednoho záznamu. Limit přenosu je 80 KiB. Parsuje se průběžně přes stávající 512B blok. Zásobník síťové úlohy zůstává stejný. Skutečné minimum interního heapu, rezerva zásobníku, latence a největší souvislý blok s aktivní Wi‑Fi jsou `NOT RUN`.

## Internetové rádio a stahování tras HF

Časová maxima internetového rádia a katalogové čítače používají pevně velké hodnoty. Diagnostika síťových fází neukládá URL. Špičky TLS, hodnotu volného zásobníku a souběh katalogu s přehráváním je nutné změřit na přijímači.

Displej drží v PSRAM až tři stránky katalogu po 20 výsledcích. Web drží aktuální a přednačtenou stránku. Export PLS nebo M3U potřebuje po dobu odesílání přibližně 142 KiB PSRAM na jeden požadavek. Plný import může současně držet až 160 000 B souboru, 144 500 B výsledků parseru a při potvrzení 282 750 B pracovních záznamů v PSRAM. Při potvrzení importu je přehrávač zastavený. Náhled loga přidává 3 872 B pixelů RGB565 plus režii sprite a dekodéru. Špičky heapu, doba importu a dekódování obrázku jsou `NOT RUN`.

Index předvoleb je kompaktní. Plná generace má v LittleFS 282 766 B před režií souborového systému. Při ověřování zápisu mohou dočasně existovat tři generace o celkové velikosti až 848 298 B. Plný LittleFS a přerušení zápisu je potřeba ověřit na rádiu.

HLS ve fMP4 používá přibližně 16 KiB navíc v PSRAM pro inicializaci a tabulku vzorků právě čteného fragmentu. Cesta zpracovává zvuk průběžně. Celé segmenty, například FLAC segmenty Groove Salad o velikosti přibližně 0,8 MB, se do paměti nekopírují. Špička interní paměti, PSRAM a zásobníku při přehrávání na přijímači jsou `NOT RUN`.

Pro AAC přibude po dobu dekódování 16 384 B v PSRAM na vstupní rámce a PCM. Další paměť alokuje dekodér Espressif. Jeho skutečný heap, minimum zásobníku a rychlost při 80 MHz jsou `NOT RUN`.

Ogg a FLAC používají vstupní blok 16 KiB a výstupní blok od 24 KiB do 128 KiB v PSRAM. Interní alokace parseru a dekodérů se do těchto hodnot nepočítají. Špička při síti a Local FM čeká na zkoušku na zařízení.

HLS používá PSRAM pro playlist 16 KiB a pevné tabulky až 64 segmentů, 16 inicializačních sekcí a 16 klíčových položek. AES‑128 přidává 256 B pro síťové čtení, čtyři 16B pracovní bloky a kontext mbedTLS. Segmenty se čtou po částech. MPEG‑TS a fMP4 Opus používají stejný pracovní rozpočet dekódování jako Ogg a FLAC. Špičky paměti, zásobníku a CPU při těchto kombinacích s TLS jsou `NOT RUN`.

Adaptivní výběr drží až osm variant. Při prověřování přechodu může v PSRAM dočasně přibýt druhý playlist se stejnými tabulkami, HE‑AAC používá stávající pracovní paměť AAC. MP3 v MPEG‑TS přidává stav minimp3 v PSRAM. Čas přechodu a špičky při souběhu TLS, demuxu a PCM jsou `NOT RUN`.

Síťové WAV a L16 přidávají k úloze přehrávače 1 KiB vstupních dat v PSRAM, pevný stav parseru a 256 B pro převod vzorků na zásobníku. Maximální rozpočet přeskočených WAV chunků včetně hlaviček je 64 KiB. Výstup používá společnou PCM frontu.

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 248 704 | 1 469 888 (31,15 %) | 91 932 |
| `universal-n16r8` | 3 250 944 | 3 040 512 (48,33 %) | 92 312 |

Oproti etapě 4 přibylo 360 B a 344 B statické RAM. Stanice využívají nejvýše 9 248 B dat NVS před započtením režie. Volitelné stahování HFR1 přidává po dobu aktualizace až 61 456 B v PSRAM vedle rozečtené trasy. Běhová měření jsou `NOT RUN`.

Při přehrávání streamu používá výstupní fronta Local FM až 384 001 B PSRAM. Při nedostatku souvislé paměti zkusí 240 001 B a 144 001 B. Při plné kapacitě se před startem nebo obnovením načte 288 000 B PCM. Testovací tón používá 32 769 B PSRAM. Běhová rezerva při Wi‑Fi a TLS čeká na měření.

## Předpověď HF a počasí, etapa 4

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 237 664 | 1 480 928 (31,38 %) | 91 572 |
| `universal-n16r8` | 3 239 904 | 3 051 552 (48,50 %) | 91 968 |

Proti etapě 3 přibylo 2 032 B a 2 048 B statické RAM hlavně pro rozšířené počasí a dvě kopie souhrnu NOAA. Síťová úloha má 6 144 B rezervovaného zásobníku. Dočasný buffer 8 193 B zůstává v PSRAM. Čtečka výstrah v PSRAM přidává přibližně 10,8 KiB a vstup se zpracovává po 512 B. Otevřený HF přehled může držet až 61 440 B záznamů P.533 v PSRAM. Limit souboru HFR1 je 61 456 B včetně hlavičky, výměna vyžaduje místo na nový soubor a rezervu LittleFS 64 KiB. Přenosové limity nejsou velikosti bufferů. Minimum heapu, největší volný blok DRAM/PSRAM, zásobník při TLS a dopad na ADC jsou `NOT RUN`.

## ETM+ a HF souhrny, etapa 3

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 218 016 | 1 500 576 (31,80 %) | 89 540 |
| `universal-n16r8` | 3 220 240 | 3 071 216 (48,82 %) | 89 920 |

Proti etapě 2 přibylo 1 088 B a 1 072 B statické RAM. Rozpočet zahrnuje 64 položek aktuálního scanu a řízení profilu. Historie ETM+ s až 128 měřeními používá přibližně 2,5 KiB PSRAM. Tabulka 768 HF souhrnů má při 40 B na záznam přibližně 30 KiB v PSRAM. Při nejvýše 48 zápisech za den připadá na plné obrazy souhrnů nejvýše 1,48 MB obsahu za den před režií LittleFS. Jde o výpočet horní meze. Skutečné zápisy, heap, ADC a latence jsou `NOT RUN`.

## DX mapa a historie, etapa 2

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 204 208 | 1 514 384 (32,09 %) | 88 452 |
| `universal-n16r8` | 3 206 464 | 3 084 992 (49,03 %) | 88 848 |

Proti etapě 1 přibylo 43 776 B aplikace a 168 B statické RAM na N8R2 a 43 824 B aplikace a 184 B statické RAM na N16R8. Statická RAM zahrnuje širší lokátory a metadata v historii dekodéru a ovládání mapy.

Evropské pobřeží a hranice přidávají 13 772 B mapových bodů ve flash. Mapa kreslí do stávajícího sprite. Lokální souhrny drží 128 × 52 B, tedy 6 656 B v PSRAM. Jeden export JSON nebo validace importu si dočasně vyžádá dalších nejvýše 6 656 B PSRAM na kopii. Soubor DXH1 má nejvýše 6 672 B v LittleFS. Při výměně se zachovává prostor na předchozí obraz a minimálně 64 KiB volné rezervy. Příjem se kvůli ukládání historie nezastavuje, zápis se odloží.

Čas vykreslení stránek, největší volné bloky, vytížení DSP a ztráty ADC při současném vykreslování jsou `NOT RUN` do měření na přijímači.

## DX databáze, etapa 1

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 160 432 | 1 558 160 (33,02 %) | 88 284 |
| `universal-n16r8` | 3 162 640 | 3 128 816 (49,73 %) | 88 664 |

Proti výchozí revizi přibylo 1 904 B statické RAM na N8R2 a 1 888 B na N16R8. Do rozpočtu vstupují nastavení tří zdrojů, stav právě běžící aktualizace, ETag a mezipaměť výběru CTY. Oba aplikační obrazy jsou proti výchozí revizi menší přibližně o 26 kB.

Reálné balíky ČTÚ CZ, EiBi B26 a CTY.DAT mají dohromady 996 825 B. Pro současné uložení všech tří a nové verze největšího balíku počítejte se 1 587 553 B včetně 64 KiB volné rezervy, před režií LittleFS. Přijímač provádí jednu aktualizaci současně. Kontrola prostoru zaokrouhluje stahovaný soubor nahoru na blok flash a ponechává prostor pro metadata.

HTTPS úloha žádá 8 192 B zásobníku. V něm je mimo jiné 1 537 B pro manifest a 1 024 B pro přenos po blocích. cJSON a TLS navíc používají dočasný heap. Seznamy se prohledávají v LittleFS. Provozní maximum paměti, rezerva zásobníku a největší DRAM a PSRAM blok jsou `NOT RUN` do měření na přijímači.

## Sestavení s HF Conditions

| Profil PlatformIO | App [B] | Volno v app oddílu [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: |
| `universal-n8r2` | 3 186 832 | 1 531 760 (32,46 %) | 86 380 |
| `universal-n16r8` | 3 189 056 | 3 102 400 (49,31 %) | 86 776 |

Mapa zabírá 18 032 B ve flash včetně 4 032 B podkladu a 14 000 B kvantizovaných obrysů. Žurnál aktivity se alokuje v PSRAM až při sběru FT8. Má rozpočet přibližně 30 KiB. Síťová obsluha používá dočasný buffer 8 193 B v PSRAM. Čísla statické RAM nezahrnují zásobníky, interní heap TLS ani pracovní alokace. Tyto hodnoty čekají na ověření na přijímači.

## Podrobná mapa světa

Mapa používá půlstupňový podklad ve flash o velikosti 32 400 B a samostatná data pobřeží a pozemních hranic. Sdílený podklad vykreslené mapy používá 64 512 B v PSRAM. Pokud se nevejde, mapa se kreslí přímo.

## Historická kompilace před USB migrací

| Cíl | App `.bin` [B] | Rezerva v jednom OTA slotu [B] | Statická RAM dle Arduino CLI [B] |
| --- | ---: | ---: | ---: |
| `stock-n8r2` | 1 828 528 | 1 317 200 | 62 732 |
| `stock-n16r8` | 1 830 768 | 1 314 960 | 63 136 |
| `adc1-n8r2` | 1 888 704 | 1 257 024 | 73 156 |
| `adc1-n16r8` | 1 890 944 | 1 254 784 | 73 536 |
| `universal-n8r2` | 1 912 064 | 1 233 664 | — |
| `universal-n16r8` | 1 914 336 | 1 231 392 | — |
| `probe-n8r2` | 913 536 | 2 232 192 | 47 168 |
| `probe-n16r8` | 915 776 | 2 229 952 | 47 572 |

Rezerva se počítá vůči skutečnému app slotu 3 145 728 B. `Sketch uses` je výpis velikosti sekcí a může se lišit od velikosti výsledné `.bin` s hlavičkou, segmenty a zarovnáním. Statická RAM nezahrnuje spotřebu heapu, stacku a PSRAM při běhu.

Hodnoty pro probe zahrnují USB záznam. Ten alokuje svůj buffer v PSRAM až po příkazu z PC.

## Provozní rozpočet

SSTV má v PSRAM dva PCM bloky po 125 ms (celkem 6 000 B) a historii průchodů nulou pro nejdelší dvojřádek PD (nejvýše 106 496 B). AUTO DEEP přidá jednu sdílenou 8s PCM historii (192 000 B) a pracovní prostor pro nejvýše 12 000 vzorků (24 000 B). Opravy drží nejvýše čtyři časové záznamy. RGB565 zabere do 163 840 B u původních formátů a Robot 72, do 634 880 B u PD120/180 a do 985 600 B u PD290. Při nedostatku souvislé PSRAM se PD zmenší na šířku 320 pixelů. Souběžně se drží nejvýše dva obrazové buffery SSTV, včetně snímku drženého starším HTTP exportem. Souběh a zásobník při opravě se měří na N8R2 i N16R8.

WEFAX používá stejné PCM bloky, kruhovou historii průchodů nulou do 131 072 B (do 196 608 B při 60 LPM) a obraz do 691 200 B v PSRAM. Obraz má 576 × nejvýše 1 200 jednobajtových odstínů šedi. AUTO DEEP používá společnou 8s PCM historii (192 000 B), pracovní prostor 24 576 B a nejvýše čtyři čekající řádky. BMP se kóduje po částech. Největší volný blok při souběhu s Wi‑Fi a stažením dřívějšího snímku zůstává k ověření na N8R2.

Pro delší mapy je `planned` stránkovaný export. Jedna stránka po 300 řádcích potřebuje 172 800 B. Před změnou limitu je potřeba změřit souběh kreslení, dekódování a HTTP na N8R2 a zvolit, kam mohou být hotové stránky odkládány.

WSPR drží spektrální historii o 433 920 B v PSRAM. Jeden záznam po 565 B přibývá každých 64 vzorků při 375 Hz. Kapacita 768 záznamů pokrývá asi 131 s. V PSRAM jsou také pracovní FFT buffery a stav FEC. Osm vstupních bloků PCM zabírá dalších 61 440 B. Živý odběr má přednost před vyhledáváním kandidátů. Dobu průchodu na 80/160/240 MHz a největší volný blok je třeba změřit na přijímači.

Packet/APRS používá osm 40ms bloků PCM o celkové velikosti 7 680 B v PSRAM. Export posledních osmi rámců drží dalších 2 624 B v PSRAM a běží i po zastavení příjmu.

Režimy JS8, JT9, JT65, FST4, FST4W a JTTY drží historii kvantovaných spekter pouze pro právě zvolený režim. Pracovní FFT a spektra jsou v PSRAM. JS8 Slow má přibližně 0,5 MB spekter. FST4W-120 omezuje spektrum na okolí zvoleného audiostředu. MFSK16, Olivia, DominoEX a MT63 ukládají do PSRAM pracovní vzorky nebo prokládané symboly. Každý z těchto režimů sdílí rozpočet 61 440 B na osm PCM bloků. Dobu zpracování na 80 MHz a rezervu PSRAM je třeba změřit na přijímači.

Feld Hell používá dva 125ms PCM bloky po 3 000 B a 4 256 B pro 304 sloupců po 14 pixelech v PSRAM. BMP potřebuje nejvýše 8 512 B pro jeden souběžný snímek. Náhled drží 2 128 B. PSK250 používá stejné PCM bloky jako pomalejší PSK a nejvýše přibližně 38,5 kB pro časové fáze v jednom 2,4s okně při 12 kHz.

- 320 × 170 × 2 B je 108 800 B na jeden 16bitový sprite. Upstream jej žádá v PSRAM. Skutečné režie alokátoru a počet souběžných bufferů bude nutné měřit.
- Probe konfiguruje 8192 B pool ADC a 512 B rámec. ADC1 TYPE2 záznam má na S3 4 B. Při 48 ksample/s představuje 8192 B přibližně 42,7 ms surových výsledků. Další režie driveru a DMA descriptorů se zjišťuje na hardwaru.
- Jednorázový USB záznam v probe vyžaduje souvislých 1 440 000 B v PSRAM. Firmware chybu alokace oznámí před startem. Buffer uvolní po přenosu, chybě nebo zrušení. Největší dostupný blok při aktivním AP je třeba změřit zejména na N8R2.
- FT a DTMF používají osm PCM bloků po 3 840 vzorcích, celkem 61 440 B PSRAM. FT8 navíc potřebuje waterfall o 167 028 B a pracovní paměť FFT. CW používá osm PCM bloků po 1 200 vzorcích, celkem 19 200 B PSRAM oproti dřívějším 336 000 B. Pracovní DSP paměť je oddělená od fronty. Dva PCM buffery zabírají u NAVTEX 336 000 B, u PSK 115 200 B a u RTTY 24 000 B. Stavový dekodér RTTY navíc drží do 6,4 kB PCM a 512 B symbolových metrik pro běžné rychlosti z nabídky. Volitelný webový rekordér přidá až 360 000 B PSRAM.
- Volitelný CW AUTO DEEP používá společnou osmivteřinovou historii **192 000 B** a **7 680 B** pracovního prostoru v PSRAM. Se živou PCM frontou jde o **218 880 B**. Stav nejvýše čtyř čekajících oprav a pořadí textu se účtuje zvlášť. Při nedostatku paměti zůstává dostupné NORMAL.
- Úloha ADC má požadovaný zásobník 6 144 B a dekodér 16 384 B v interní paměti. Zbývající rezervu a nejdelší dobu zpracování zobrazuje digitální panel. Export `/digital.json` uvádí také počet překročených lhůt, pozorované maximum fronty a takt CPU. Skutečné minimum při Wi‑Fi, TFT a příjmu vyžaduje měření.
- AUTO DEEP v FT8/4/2 volitelně drží osm sekund 12kHz PCM16 v PSRAM (192 000 B) a jeden pracovní prostor pro nejvýše 0,8 s PCM (19 200 B). Před rezervací vyžaduje souvislý prostor také pro 15s rekordér a dalších 64 KiB. Tři připravené pokusy mají přibližně 2,1 KiB ve stávajícím zásobníku dekodéru. Při neúspěšné alokaci historie pokračuje analýza ze spektrálních dat. Při neúspěšné alokaci WAV může rekordér historii uvolnit a alokaci zopakovat. Zásobníky a největší volný blok při souběhu se ověřují na rádiu.
- Jeden 15s slot FT8 zabere 360 000 B. Celé dvě minuty WSPR by zabraly 2 880 000 B. Na N8R2 vyžaduje WSPR úzkopásmovou historii a omezenou pracovní sadu.
- Současný host dekodér FT8 ukládá kvantizovaný waterfall průběžně. Konfigurace 93 × 2 × 2 × 449 používá 167 028 B pro magnitudy. Navíc potřebuje vstupní rámec, FFT plán, okno, pracovní buffery a místo pro kandidáty. Pro ESP32‑S3 zbývá změřit požadavky na PSRAM, heap a zásobník v souběhu s Wi‑Fi.
- Před integrací do přijímačového firmwaru měl samostatný ESP32‑S3 archiv dekodérů podle `size -t` součet sekcí `text` 38 015 B. Tehdejší údaj zahrnoval i hostové obrazové dekodéry a vycházel z objektů před linkováním. Dlouhé záznamy a obrazové výstupy mají zatím paměťový model pro PC.
- Při budoucí integraci měřit po bootu, s aktivní Wi‑Fi, s ADC, s TFT a dekodérem. Zaznamenat interní heap a největší volný blok, DMA‑capable heap, PSRAM, task stack high-water, peak CPU a přeplnění bufferů. Algoritmus musí projít i na N8R2.

Výsledky provozních měření jsou `NOT RUN – hardware required`.
