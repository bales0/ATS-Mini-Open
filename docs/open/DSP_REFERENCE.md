# DSP a ověřovací signály

## WEFAX AUTO DEEP

Před změnou `dsp/ft8` sestavte samostatnou hostitelskou referenci. Po sestavení kandidáta spusťte:

```powershell
py -3 -B tests/host/wefax_deep_replay.py --reference build/wefax-deep-reference/ats-ft8-pcm.exe --decoder build/wefax-deep-final/ats-ft8-pcm.exe --out build/wefax-deep-final-trials --real tests/fixtures/radio/WEFAX/real_wefax.wav
```

Výsledky obsahují rastry PGM, stav synchronizace, LPM, AFC a časy hostitelského přehrání. Syntetický šum je bílý a SNR je vztažen k RMS nemodulované amplitudy nosné před ořezem. Záznam bez předlohy se hodnotí podle důkazu synchronizace. Vzorek může při ručním startu vytvořit rastr i bez potvrzení vysílání WEFAX. Časování zkoušky 120 LPM vychází z dokumentovaného HF vysílání. [Technické parametry HF faxu](https://www.bom.gov.au/marine/radio-sat/tech-voice-fax.shtml)

Druhá etapa přidává volbu `--stage2`. Předává identické PCM před a po třech nezávislých šumových seedech pro každé SNR a porovnává dlouhé obrazy s odchylkou hodin. Použijte vykopírovanou hostitelskou referenci před změnou. Stav `iq=1` znamená, že synchronizaci potvrdila nezávislá I/Q větev. Souhrn `line_us` je odhad délky na konci přijímaného obrazu. Posun hrany na výsledném rastru posuzujte zvlášť, protože koncová perioda nezachycuje celou počáteční konvergenci.

Host checkout poskytuje `tests/host/audio_spectrum.py`. Vstup je 16bitový mono PCM WAV a výstup je CSV s audio frekvencí a amplitudou v dBFS vůči špičce plného rozsahu. Jeden rámec odečítá DC průměr, používá periodické Hannovo okno, jednosměrnou FFT a korekci činitele okna. Referenční test generuje tón 800 Hz ve vzorcích při 8192 Hz a ověřuje −6,021 dBFS, odstranění DC, validaci rozsahu, ticho a chybnou délku FFT.

```powershell
py -3 -m unittest discover -s tests/host
py -3 tests/host/audio_spectrum.py recording.wav --size 2048 --offset 0
```

## Dekódování na PC

Pro host dekodér použijte CMake, Ninja, `gcc` a `g++` v `PATH`. Vstupem je mono PCM16 WAV. Přepínač `--start-sample` umožňuje vybrat další slot nebo začátek obrazu WEFAX. Přepínač `--output` uloží výstup do nového souboru. Firmware přijímače se sestavuje samostatně přes PlatformIO nebo Arduino CLI.

```powershell
cmake -S dsp/ft8 -B build/ft8 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build/ft8
py -3 dsp/ft8/decode_wav.py recording.wav
py -3 dsp/ft8/decode_wav.py recording.wav --mode ft2
py -3 dsp/ft8/decode_wav.py morse.wav --mode cw --tone 700
py -3 dsp/ft8/decode_wav.py weather.wav --mode rtty-dwd --afc 30
py -3 dsp/ft8/decode_wav.py navtex.wav --mode navtex --station C --subject AE
py -3 dsp/ft8/decode_wav.py sstv.wav --mode sstv --output image.ppm
py -3 dsp/ft8/decode_wav.py fax.wav --mode wefax --lpm 120 --width 1809 --phasing --output chart.pgm
py -3 dsp/ft8/decode_wav.py 150426_0918.wav --mode wspr --replay-block 1500
py -3 dsp/ft8/decode_wav.py packet.wav --mode packet1200 --replay-block 480
py -3 dsp/ft8/decode_wav.py 210115_0058.wav --mode fst4 --tone 1500 --replay-block 1500
py -3 dsp/ft8/decode_wav.py 150426_0918.wav --mode wspr --wsprd C:/WSJTX/bin/wsprd.exe --dial-mhz 14.0956
```

### Průběžné přehrání

`--replay-block` podává PCM do průběžných dekodérů v blocích zadané délky. `--replay-gap` vloží v daném vzorku hranici epochy a reset dekodéru. Index se počítá od zvoleného začátku. Pro FT lze zvolit `--depth fast`, `normal`, `auto-deep` nebo `deep`. Volba `auto-deep` na PC používá stejné vybrané kandidáty a následnou korekci driftu jako přijímač. Na PC se pokusy spustí hned po běžném hledání. Výstup FT uvádí epochu, relativní čas signálu, frekvenci, skóre a odhad SNR. Pro SSTV lze zvolit `--sstv-vis auto` nebo známý číselný kód. Průběžný WEFAX používá šířku 576 pixelů.

```powershell
py -3 dsp/ft8/decode_wav.py tests/fixtures/radio/real_adc_261209_114845.wav --mode ft8 --replay-block 3840 --depth normal
py -3 dsp/ft8/decode_wav.py sstv.wav --mode sstv --replay-block 1500 --sstv-vis auto --output live.ppm
py -3 dsp/ft8/decode_wav.py sstv-12k.wav --mode sstv --replay-block 1500 --depth auto-deep --output repaired.ppm
```

Přehrávač končí posledním vzorkem souboru. Volba `--replay-eof` pro FT8, FT4 a FT2 prohledá ještě kompletní rámce ve zbývající části okna. Kratší WAV tak lze zpracovat přímo, bez přidávání ticha. Výsledek na PC měří DSP. Provozní fronty, skutečné ADC mezery a dobu zpracování ESP32 ověřte na přijímači.

SSTV AUTO DEEP používá stávající osmivteřinovou kruhovou historii mono PCM16 o 12 kHz (192 000 B) a pracovní úsek do 12 000 vzorků (24 000 B). Pokud rychlá cesta nezachytí VIS, vyhodnotí historii podle energie tónů hlavičky a parity. Oprava kopíruje jen potřebný úsek se sousedními vzorky pro fázový odhad. U publikovaného nejistého řádku nahrazuje jen bloky po osmi pixelech, které měly neplatnou složku a prošly opakovaným měřením. Průběžný výstup uvádí vedle VIS a rozměrů počty chybějících, nejistých a opravených řádků.

AUTO DEEP měří tónovou energii v několika částech každé obrazové složky. Při slabém výsledku demoduluje bloky centrovaným pásmovým I/Q filtrem s krátkým nebo delším integračním oknem podle koherence a energie. Okna zůstávají uvnitř barevného scanu. Robot 36 ověřuje oba oddělovací tóny před použitím sdílených barev. Robot a PD mohou použít ověřený jas s neutrální barvou. Hostitelská diagnostika uvádí doplněné řádky jako `enhanced` a řádky s neutrální náhradou barvy jako `grayscale`.

Při příjmu bez VIS může AUTO DEEP ověřit délku a kadenci tónových impulsů přímo z PCM. Akvizice potřebuje nejméně pět potvrzených opakování a kontrolu obrazových tónů. Začátek částečného obrazu může zahrnout řádky ještě v PCM historii. Po akvizici se perioda počítá z hran a AFC z vnitřku sync impulsů. Hostitelský výstup uvádí `pcm_sync`, `afc_hz`, `period_ms` a skóre akvizice. `--sstv-metadata` vypisuje odhad vzorkovací frekvence z JSON pouze diagnosticky a `--sstv-afc-off` vypne AFC pro porovnání.

Reprodukce krátkého záznamu bez VIS s automatickou volbou formátu. Pro vynucený Martin M1 použijte `--sstv-vis 44`.

```powershell
py -3 dsp/ft8/decode_wav.py tests/fixtures/radio/SSTV/realsstvatsminiopen/ats-audio.wav --mode sstv --replay-block 383 --sstv-vis auto --depth auto-deep --sstv-metadata tests/fixtures/radio/SSTV/realsstvatsminiopen/ats-audio.json --output real-sstv.ppm
```

Pro reprodukci nepravidelného obrazce Robot 36 při 0 dB s rušením a výpadky chrominance použijte následující příkazy z kořene repozitáře.

```powershell
py -3 dsp/ft8/generate_sstv_wav.py robot36-weak.wav --mode robot36 --rows 80 --snr 0 --offset 80 --seed 817 --chroma-loss --jammer 2500
py -3 dsp/ft8/decode_wav.py robot36-weak.wav --mode sstv --replay-block 383 --depth auto-deep --output robot36-weak.ppm
```

Lokální reprodukce výpadku dvanácti synchronizačních impulsů na kartě Robot 72:

```powershell
py -3 dsp/ft8/generate_sstv_wav.py robot72.wav --rows 30 --sync-loss-rows 12 --snr 25
py -3 dsp/ft8/decode_wav.py robot72.wav --mode sstv --replay-block 383 --depth auto-deep --output robot72.ppm
```

### Reprodukce baseline R0

Z kořene projektu s Pythonem 3.11 nebo novějším, CMake a Ninja. FFmpeg slouží pouze k převodu obrazových a textových testovacích vstupů. Používá zvolený první kanál a převádí na 12 kHz PCM16. Pro samotné FT porovnání stačí `--suite ft` nebo `--suite auto-deep`.

```powershell
py -3 -B tests/host/radio_manifest.py
cmake -S dsp/ft8 -B build/r0-host -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build/r0-host
py -3 -B tests/host/radio_replay.py --decoder build/r0-host/ats-ft8-pcm.exe --out build/r0-replay
py -3 -B tests/host/wspr_prototype.py
py -3 -B tests/host/wspr_prototype.py --shift
py -3 -B tests/host/wspr_prototype.py --noise
```

Na systémech bez přípony `.exe` zadejte cestu k `ats-ft8-pcm`. Pokud FFmpeg není v `PATH`, předejte cestu přes `--ffmpeg`. Volitelný `--slot-decoder` používá starší referenční binárku pouze pro testy po jednotlivých souborech. Průběžné přehrání vždy používá zadaný aktuální dekodér. Výstupní složka obsahuje JSON výsledky, hash použité binárky a obrazové rastry.

Manifest `tests/fixtures/radio-manifest.tsv` uvádí relativní cesty v místním `tests/fixtures/radio`, SHA‑256 a údaje z hlaviček WAV. Pro FT8 stačí rozbalené WAV a jejich SHA‑256 z manifestu. Pokud je přítomen i původní FT8 ZIP, kontrola ověří shodu jeho obsahu. Velké nahrávky se uchovávají místně. Původ jednotlivých veřejných zdrojů je v [seznamu V3](../../ATS_Mini_Open_download_test_samples_v3.py). FT2 periodická sada je odvozená a vlastní ADC WAV se vedou samostatně. WSPR se srovnává s nezávislým výpisem stejné nahrávky. [Výpis WSPR](https://using.tech/posts/wspr-spread/)

Tabulka uvádí očekávaný výstup na revizi `5aed59bb6674bb0376aea0806f5032cd37ed528a` při dvou sekundách koncového ticha na každý soubor.

| Sada | NORMAL | AUTO DEEP |
| --- | ---: | ---: |
| FT8, 240 period | 1 901 výstupů | 1 903 výstupů |
| FT4, 240 period | 757 výstupů | 760 výstupů |
| FT2, 240 odvozených period | 650 / 982 shod | 650 / 982 shod |
| Přeplněné ukázky FT8, FT4 a FT2 | 20 / 98, 33 / 118, 10 / 27 | 20 / 98, 33 / 118, 10 / 27 |

WSPR prototyp Type 1 hlásí 6, 7 a 0 zpráv. Druhý běh posune nahrávku o 4,7 s a třetí použije 120 s bílého šumu se seedem 3107. Počty FT8 a FT4 z periodických sad jsou počty výstupů. Shody v ostatních sadách se počítají podle referenčního textu a tolerance 25 Hz.

Od R1 používá hostitelský AUTO DEEP stejnou historii PCM a analýzu koncové synchronizace jako přijímač. Počty zpráv v tabulce se zopakovaly. Změnil se odhad audio frekvence u dvou dodatečně dekódovaných zpráv. Dobu plánování, vytížení a souběh se záznamem ověřte na přijímači podle [plánu zkoušek](TEST_PLAN.md).

| Režim | Obsluha a rozsah na PC |
| --- | --- |
| FT8, FT4, FT2 | Jedno okno, minimálně 12,64 / 5,04 / 2,52 s, nejvýše 15 / 7,5 / 3,75 s. WAV 12, 24 nebo 48 kHz. Pro vyšší vstupní frekvence se použije 97koeficientový FIR a decimace na 12 kHz. FT2 označuje 3,75s variantu kompatibilní s JTDX‑VU s rámcem FT4 a 24ms symbolem. [FT2 parametry JTDX‑VU](https://github.com/vu2cpl/jtdx-vu/blob/eecb8139a762b5c0162f83376be5b7d65a1282e0/lib/ft2/ft2_params.f90) |
| CW | Stavový příjem klíčovaných tónů s odhadem rychlosti. Na přijímači **Auto x3** zpracovává až tři tóny v rozsahu 200–2700 Hz podle zvoleného SSB filtru. Při přehrání 12kHz PCM používá `cw-wide 12000 0 0 2700` rozšířený rozsah. `cw-events` vypisuje časové značky a nejistotu v původním rozsahu. `cw-acquire 0 0` zpracuje čtyři sekundy 12kHz PCM16 a vypisuje intervaly obnovených znaků. [ITU‑R M.1677](https://www.itu.int/rec/R-REC-M.1677-1-200910-I/) |
| RTTY, RTTY DWD | Výchozí RTTY 45,45 Bd / 170 Hz, DWD 50 Bd / 450 Hz. Pro dlouhé vlny použijte `--dwd-shift 85`. `--mark`, `--space`, `--baud`, `--reverse` a `--afc` upravují tóny a rychlost. Průběžné přehrání zachovává stav ITA2 mezi bloky. [Provozní parametry DWD](https://www.dwd.de/DE/derdwd/it/_functions/Teasergroup/sendeplan_rtty.pdf?__blob=publicationFile&v=2) |
| PSK31, PSK63, PSK125, PSK250 | Diferenciální BPSK, ASCII Varicode a korekce odchylky kolem `--tone`. PSK250 rozšiřuje rozsah korekce odhadem nosné z druhé harmonické. [Režimy PSK ve Fldigi](https://www.w1hkj.org/FldigiHelp/mode_table_page.html) |
| Feld Hell | `--mode feld-hell --tone 1000 --output hell.pgm` kreslí dvojitý rastr o 28 řádcích. Průběžné přehrání může vložit mezeru. Maximum je 900 s mono WAV při 8–48 kHz. [Protokol Feld Hell](https://wiki.oevsv.at/wiki/Hellschreiber) |
| NAVTEX | 100 Bd, CCIR 476 a SITOR‑B s opakovanými kódy. Výchozí mark/space 1585/1415 Hz. `--station` a `--subject` filtrují celé zprávy. [Popis SITOR‑B a rámců NAVTEX](https://github.com/airframesio/xng/blob/master/docs/notes/NAVTEX.md) |
| SSTV | Detekce VIS s paritou. Robot 36/72, Martin M1/M2, Scottie S1/S2, PD120/180/290. Export RGB PPM s příponou `.ppm`. Režim jednoho vstupu vyžaduje snímek od hlavičky VIS. [Specifikace časování SSTV](https://www.classicsstv.com/downloads/daytonpaper.pdf) |
| WEFAX | PGM s příponou `.pgm`, volitelné LPM, `--reverse` a `--slant`. Začátek přes `--phasing` nebo ručně podle prvního obrazového řádku. `--lines` omezuje výstup dávkového režimu. Při průběžném přehrání 12kHz WAV zapne `--depth auto-deep` opravu z historie. Stav obsahuje počty chybějících a opravených řádků, příznak potvrzeného konce APT, ořezu a částečného výsledku. [Profily a tóny WEFAX](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289) |
| WSPR | Nativní dekodér pro 12, 24 nebo 48 kHz, až 900 s na WAV. Výstup obsahuje epochu, relativní čas, audio frekvenci, drift za rámec, skóre a text. `--wsprd` a `--dial-mhz` volí nezávislé srovnání v WSJT‑X na celém 12kHz slotu `YYMMDD_HHMM.wav`. [WSJT‑X v3.0.2](https://github.com/WSJTX/wsjtx/releases/tag/v3.0.2) |
| Packet/APRS | Bell 202 při 1 200 Bd, AX.25 s kontrolou FCS. TSV obsahuje epochu, čas konce rámce od začátku přehrání, počet bajtů a čitelný rámec. Nezobrazitelné bajty se zapisují jako `\xHH`. Limit je 900 s na WAV. [AX.25 v2.2](https://tapr.org/pdf/AX25.2.2.pdf) · [Packet1200 WAV](https://bartg.org.uk/mode-samples/) |
| JS8, JT9A, JT65A/B, FST4-60, FST4W-120 a JTTY 3.2 RC1 | Mono PCM16 12 kHz. Volby `js8`, `js8-slow`, `js8-fast`, `js8-40`, `jt9`, `jt65a`, `jt65b`, `fst4`, `fst4w`, `jtty`. Výstup TSV uvádí čas začátku rámce, frekvenci nejnižšího tónu, skóre synchronizace a obsah rámce. [JS8Call](https://js8call.com/downloads/JS8Call_User_Guide.pdf) · [WSJT-X](https://wsjtx.github.io/wsjtx/guide-full.html) |
| MFSK16, Olivia, DominoEX a MT63 | Mono PCM16 12 kHz. Volby `mfsk16`, `olivia`, `domino11`, `domino16`, `mt63-1000s`, `mt63-1000l` a `--tone` pro audio střed. Výstup je přímo text. MFSK16, Olivia a DominoEX přijímají `--reverse`. [Ukázky BARTG](https://bartg.org.uk/mode-samples/) |
| DTMF | Rozpoznání dvojic tónů 4 × 4 včetně A–D. |

Samostatná akvizice CW AUTO DEEP používá překryvnou Hannovu FFT délky 1024 k odhadu tónu vůči lokálnímu šumu. Hodnotí až tři kandidáty a při neúspěchu zkoumá i kandidáty z poslední sekundy okna. Při shodě tří časově oddělených odhadů může sledovat lineární drift v rozsahu 5–30 Hz/s. Běžné délky dvou centrovaných I/Q integrací jsou 28 a 36 ms. AUTO DEEP je umí upravit podle ručního WPM nebo předběžného odhadu z délek značek a krátkých mezer. Časový dekodér Morse čte odstup od prahu přímo z obálky. Kratší izolovaný text vyžaduje shodu obou obálek, vysoký kontrast a nejméně tři časově potvrzené značky. Spektra a obálky se opakovaně používají při shodě epochy a parametrů. Živý příjem má přednost. Jedno okno má rozpočet nejvýše 1 000 kroků a časový limit 1,5 s.

Auto x3 DEEP sdílí 8s PCM historii, spektrální rámce a jednu pracovní sadu pro obálku a Morse. Každý kanál drží vlastní odhad tónu, driftu, rychlosti, čas posledního výstupu a krátký překryv obálky. Kandidáty hodnotí postupně. Platný živý příjem jednoho tónu odkládá jeho hlubší analýzu a výběr dál prověřuje ostatní tóny. Při průkazném sbíhání dvou frekvenčních trajektorií může dekodér kandidáta odmítnout. Při změně epochy se platnost kanálů obnoví. Režim `cw-acquire-x3 0 0` přidá k časovým značkám stabilní číslo kanálu a generaci stanice.

Textové a obrazové režimy mimo FT a WSPR přijímají WAV v rozsahu 8–48 kHz. Limit vstupu je 120 s pro text, 600 s pro průběžný NAVTEX, 310 s pro SSTV a 900 s pro WEFAX. Průběžné přehrání textu zpracuje i kratší koncový blok. Parametry přenosu a limity živého příjmu na rádiu se ověří zvlášť.

JS8 dekóduje slovníkové rámce JSC po ověření CRC. Přepínač `--js8-raw` zobrazí místo dekomprimovaného obsahu kód slovníkového rámce. Bajty mimo zobrazitelné ASCII jsou v dekomprimovaném textu ve tvaru `\xHH`. [Referenční kodek a slovník JSC](https://github.com/js8call/jsc/tree/657a6eceb7af9aca816d1350aac12a473fbf0343)

Výstup TSV pro FT režimy obsahuje audio frekvenci, odhad pozice synchronizace v okně, skóre synchronizace a text zprávy. Čas zahrnuje posun analýzy FFT a slouží pro relativní porovnání v témže nástroji. Skóre se uvádí v jednotkách dekodéru. UTC, kalibrované SNR a ekvivalent WSJT‑X `DT` vyžadují samostatnou časovou a úrovňovou kalibraci. Hashovaný volací znak bez známého protějšku se zobrazí jako `<...>`.

Referenční nahrávky zůstávají u upstreamu. Nahrávka `191111_110130.wav` obsahuje například `CQ R7IW LN35` kolem 1291 Hz a `CQ DX R6WA LN32` kolem 2096 Hz. [Referenční WAV a výpisy revize 9fec6ca](https://github.com/kgoba/ft8_lib/tree/9fec6ca39886edbf96f4f5e71edc76da5074e871/test/wav)

Ve Windows prošlo všech devět nahrávek `191111_*.wav`. Z 87 položek v referenčních výpisech se shodoval text a audio frekvence v toleranci 10 Hz u 71 položek. Jeden dekódovaný text nebyl v referenčním výpisu a zůstává neověřený. Běh včetně WAV adaptéru po zahřátí trval 0,10–0,12 s na nahrávku. Zkoušky na tichém záznamu, poškozeném souboru, nesprávné vzorkovací frekvenci a příliš krátkém či dlouhém vstupu prošly.

FT4 přečetl `CQ K1ABC FN42` z referenčního generátoru ft8_lib. FT2 přečetl 10 z 27 položek, jejichž základní audio tón je v analyzovaném úseku 200–3000 Hz. Všech deset odpovídalo textem a frekvencí v toleranci 25 Hz nezávislému manifestu vícesignálového syntetického WAV. `wsprd` dekódoval devět WSPR zpráv z referenčního záznamu WSJT‑X. Syntetické zkoušky potvrdily text CW, ITA2 s oběma polaritami, PSK s posunutou nosnou, obnovu vadného znaku NAVTEX z opakování, všech pět SSTV profilů a odhad začátku WEFAX podle phasingu. [FT2 nahrávka a manifest CE3TSK](https://ce3tsk.com/download/wav/crowded_band/index.html) · [WSPR nahrávka WSJT‑X](https://github.com/WSJTX/wsjtx/blob/v3.0.2/samples/WSPR/150426_0918.wav)

Na prvních 12 skutečných FT4 slotech CE3TSK (`260829_233845.wav` až `260829_234115.wav`, ověřené SHA‑256) zachytil ATS Mini Open 36 ze 48 zpráv referenčního `jt9 --ft4` z WSJT‑X 3.0.2. Po přidání 250 ms ticha na začátek zachytil 38 ze 48. V obou bězích se každý výsledek v pásmu 200–3000 Hz shodoval textem a audio frekvencí v toleranci 25 Hz. [Nahrávky CE3TSK a SHA‑256](https://ce3tsk.com/download/wav/ft4_onair_1h/index.html) · [WSJT‑X 3.0.2](https://github.com/WSJTX/wsjtx/releases/tag/v3.0.2)

| Protokoly | Reference | První validace |
| --- | --- | --- |
| FT8 a FT4 | [FT8 Library](https://github.com/kgoba/ft8_lib), [WSJT‑X](https://wsjt.sourceforge.io/) | UTC slot 15 s / 7,5 s, různé SNR, dt, audio offset, více stanic, RSSI vs. skutečné SNR |
| CW, RTTY, PSK31 | [Fldigi](https://www.w1hkj.org/) | Časování, ITA2, Varicode, chybné vektory a nosné mimo pásmo |
| WSPR | [WSJT‑X](https://wsjt.sourceforge.io/), [WSPRnet](https://www.wsprnet.org/) | Dvouminutové sloty s driftem a záznam očekávaných call/grid/power |
| NAVTEX a RTTY DWD | [ITU‑R M.540](https://www.itu.int/rec/R-REC-M.540), [DWD marine weather](https://www.dwd.de/EN/specialusers/shipping/shipping_node.html) | SITOR‑B FEC, ověřený tón, rychlost a profily reálných stanic |
| SSTV a WEFAX | [Fldigi](https://www.w1hkj.org/), [NOAA radiofax](https://www.weather.gov/marine/radiofax_charts) | VIS vs. fax phasing, slant, obrazové testy a zahození poškozeného řádku |

U vlastních vektorů dokumentujte generátor, seed, přesné parametry a očekávaný výsledek. U převzatých WAV zaznamenejte původ, revizi a právo k redistribuci. V benchmarku sledujte chybné dekódy, čas, peak RAM/PSRAM, latenci, drift a chování při hlášených mezerách. Výsledky porovnání patří ke konkrétnímu commitu a vstupu.
