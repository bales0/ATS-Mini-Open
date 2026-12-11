# Rozpočet paměti

| Modul | Flash | PSRAM | App slot | LittleFS |
| --- | ---: | ---: | ---: | ---: |
| ESP32‑S3‑WROOM‑1‑N8R2 | 8 MiB QSPI | 2 MiB QSPI | 3 MiB × 2 | 1 900 544 B |
| ESP32‑S3‑WROOM‑1‑N16R8 | 16 MiB QSPI | 8 MiB OPI | 3 MiB × 2 | 1 900 544 B |

Tabulka oddílů je shodná pro oba sketche. V N16R8 končí na hranici 8 MiB. Naplánovaný větší prostor může vyžadovat samostatnou migrační etapu. [Datasheet modulu](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf)

## Výsledky lokální kompilace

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

SSTV má v PSRAM dva PCM bloky po 125 ms (celkem 6 000 B) a kruhovou historii průchodů nulou pro nejdelší dvojřádek PD (6 656 záznamů, nejvýše 106 496 B). RGB565 zabere do 163 840 B u původních formátů a Robot 72, do 634 880 B u PD120/180 a do 985 600 B u PD290. Při nedostatku souvislé PSRAM použije zmenšený výstup PD široký 320 pixelů, pokud se do PSRAM vejde. Poslední uzavřený snímek může zůstat vedle rozpracovaného a HTTP může při stahování držet starší snímek. Souběh vyžaduje měření na N8R2 i N16R8.

WEFAX používá stejné PCM bloky, kruhovou historii do 131 072 B (do 196 608 B při 60 LPM) a obraz do 691 200 B v PSRAM. Obraz má 576 × nejvýše 1 200 jednobajtových odstínů šedi. Při exportu se BMP kóduje po částech. Největší volný blok při souběhu s Wi‑Fi a stažením dřívějšího snímku zůstává k ověření na N8R2.

- 320 × 170 × 2 B je 108 800 B na jeden 16bitový sprite. Upstream jej žádá v PSRAM. Skutečné režie alokátoru a počet souběžných bufferů bude nutné měřit.
- Probe konfiguruje 8192 B pool ADC a 512 B rámec. ADC1 TYPE2 záznam má na S3 4 B. Při 48 ksample/s představuje 8192 B přibližně 42,7 ms surových výsledků. Další režie driveru a DMA descriptorů se zjišťuje na hardwaru.
- Jednorázový USB záznam v probe vyžaduje souvislých 1 440 000 B v PSRAM. Firmware chybu alokace oznámí před startem. Buffer uvolní po přenosu, chybě nebo zrušení. Největší dostupný blok při aktivním AP je třeba změřit zejména na N8R2.
- FT a DTMF používají osm PCM bloků po 3 840 vzorcích, celkem 61 440 B PSRAM. FT8 navíc potřebuje waterfall o 167 028 B a pracovní paměť FFT. Pro CW, RTTY, NAVTEX a PSK zabírá dvojice sedmisekundových bufferů 336 000 B. Volitelný webový rekordér přidá až 360 000 B PSRAM.
- Úloha ADC má požadovaný zásobník 6 144 B a dekodér 16 384 B v interní paměti. Zbývající rezervu a nejdelší dobu zpracování zobrazuje digitální panel. Export `/digital.json` uvádí také počet překročených lhůt, pozorované maximum fronty a takt CPU. Skutečné minimum při Wi‑Fi, TFT a příjmu vyžaduje měření.
- AUTO DEEP v FT8/4/2 volitelně drží osm sekund 12kHz PCM16 v PSRAM (192 000 B) a jeden pracovní prostor pro nejvýše 0,8 s PCM (19 200 B). Před rezervací vyžaduje souvislý prostor také pro 15s rekordér a dalších 64 KiB. Dva připravené pokusy mají přibližně 1,5 KiB ve stávajícím zásobníku dekodéru. Při neúspěšné alokaci historie pokračuje analýza ze spektrálních dat. Při neúspěšné alokaci WAV může rekordér historii uvolnit a alokaci zopakovat. Zásobníky a největší volný blok při souběhu se ověřují na rádiu.
- Jeden 15s slot FT8 zabere 360 000 B. Celé dvě minuty WSPR by zabraly 2 880 000 B. Na N8R2 vyžaduje WSPR úzkopásmovou historii a omezenou pracovní sadu.
- Současný host dekodér FT8 ukládá kvantizovaný waterfall průběžně. Konfigurace 93 × 2 × 2 × 449 používá 167 028 B pro magnitudy. Navíc potřebuje vstupní rámec, FFT plán, okno, pracovní buffery a místo pro kandidáty. Pro ESP32‑S3 zbývá změřit požadavky na PSRAM, heap a zásobník v souběhu s Wi‑Fi.
- Před integrací do přijímačového firmwaru měl samostatný ESP32‑S3 archiv dekodérů podle `size -t` součet sekcí `text` 38 015 B. Tehdejší údaj zahrnoval i hostové obrazové dekodéry a vycházel z objektů před linkováním. Dlouhé záznamy a obrazové výstupy mají zatím paměťový model pro PC.
- Při budoucí integraci měřit po bootu, s aktivní Wi‑Fi, s ADC, s TFT a dekodérem. Zaznamenat interní heap a největší volný blok, DMA‑capable heap, PSRAM, task stack high-water, peak CPU a přeplnění bufferů. Algoritmus musí projít i na N8R2.

Výsledky provozních měření jsou `NOT RUN – hardware required`.
