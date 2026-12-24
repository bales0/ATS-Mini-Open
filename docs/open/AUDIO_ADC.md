# Audio ADC a měřicí firmware

## Digitální příjem v hlavním firmwaru

Po proměření [úpravy ADC1_MOD](HARDWARE.md) vyberte toto zapojení v nabídce univerzálního firmwaru, případně použijte pevný profil `adc1-n8r2` nebo `adc1-n16r8`. Nabídka **Digital audio** obsahuje spektrum, textové a obrazové dekodéry a režimy popsané níže. Kliknutí spustí nebo zastaví příjem. Stisk na 0,5 až 2 s přepíná poslechové umlčení. Delší podržení při zastaveném příjmu otevře nastavení. Při příjmu otáčením listujete výsledky a otáčením se stisknutým tlačítkem měníte hlasitost. Volba **Back** zavře panel. Nastavení panelu včetně CZ/EN zůstává v aktuálním běhu přijímače.

FT8, FT4 a FT2 hledají zprávy průběžně. **AUTO** používá dostupný UTC pro přiřazení výsledku ke slotu, **SIGNAL** vyhodnocuje zprávy podle signálu a **UTC** přijímá výsledky v okolí očekávaného začátku slotu. Bez UTC mohou **AUTO** a **SIGNAL** dekódovat po studeném startu. Při ztrátě nebo skoku UTC pokračuje záznam PCM a obrazový příjem. **FAST**, **NORMAL** a **DEEP** mění rozsah vyhledávání a počet korekcí chyb. **DEEP** také zkouší frekvenční korekci u některých nerozpoznaných zpráv. `DT~` se zobrazí při přiřazení k UTC slotu. `SNR~` je odhad pro pásmo 2500 Hz. Úroveň audia je ve dBFS a `limit` udává počet vzorků na hranici ADC.

Pro krátkovlnný FT příjem nalaďte stanici v USB ještě před otevřením panelu. RTTY DWD používá 50 Bd a nastavitelný mark tón, polaritu a AFC. Volba **DWD zdvih** nastavuje 450 Hz pro krátkovlnný profil nebo 85 Hz pro dlouhovlnný profil. [Vysílací plán DWD](https://www.dwd.de/DE/derdwd/it/_functions/Teasergroup/sendeplan_rtty.pdf?__blob=publicationFile&v=2)

Digitální panel ukazuje stav signálu ještě před dokončením zprávy nebo snímku. Zelená označuje rozpoznanou synchronizaci FT, potvrzené klíčování CW, přijatá data, hlavičku SSTV VIS, start APT, opakované fázování WEFAX nebo pokračující obrazový signál. Žlutá označuje tón CW, nosnou v pásmu PSK nebo dvojici tónů FSK. Tyto žluté stavy pomáhají s naladěním. Jakmile důkaz o signálu zestárne nebo se změní příjem, panel se vrátí do hledání.

V nastavení **FT hloubka analýzy** je pro FT8, FT4 a FT2 volba **AUTO DEEP**. Příjem běží jako v režimu **NORMAL**. Při volné kapacitě zkouší dodatečnou korekci časování a driftu u zpráv, které prvním průchodem neprošly. U platné zprávy může zpřesnit audio frekvenci z poslední synchronizační skupiny. Při výpadku PCM nebo nedostatku paměti pro historii zůstávají k dispozici pokusy ze živého spektra. Pro obnovení historie spusťte příjem znovu. Příchozí živý blok má před dodatečným pokusem přednost. `/digital.json` uvádí zvlášť dostupnost AUTO DEEP a PCM historie, počty pokusů a důvody přeskočení.

Panel uchovává 20 posledních řádků. `/digital.tsv` exportuje historii, monotónní čas signálu FT nebo konce analyzovaného bloku u textu a odhad kvality `decode_quality` od 0 do 1 podle režimu. Hodnota `nan` znamená, že odhad není dostupný. Kvalita není kalibrovaný SNR. Výsledek bez přiřazeného UTC má `utc_epoch_us` rovno nule. `/spectrum.csv` exportuje poslední platné spektrum ve dBFS s časem středu FFT, příznakem platného UTC, indexem PCM vzorku a epochou příjmu. V nastavení panelu lze změnit paletu waterfallu, rychlost a dynamický rozsah. RTTY a RTTY DWD aktualizují text po půlsekundových blocích, PSK přibližně po sekundě. U Farnsworthova časování použijte u CW automatickou rychlost nebo nastavte rychlost jednotlivých znaků. [Časování Morse od ARRL](https://www.arrl.org/files/file/Technology/x9004008.pdf)

CW zobrazuje stav akvizice, audio tón, odhad rychlosti a kvalitu Q od 0 do 1. Rychlost nastavte na **Auto** nebo ručně od **5 do 60 WPM**. Ruční tón zůstává pevný. CW doplňuje znaky po potvrzené mezeře a uchovává rozpracovaný znak přes hranice bloků. Čas CW v exportu odpovídá odhadnutému konci značky.

V režimu CW v USB nebo LSB otáčením enkodéru doladíte přijímač po 10 Hz přímo během dekódování. Podržením na 2 sekundy přepnete mezi laděním a historií. Stisk s otočením dál mění hlasitost.

Volba tónu **Auto x3** zobrazuje až tři současné CW signály v audio rozsahu 200–2700 Hz omezeném zvoleným SSB filtrem. Každý má samostatnou barvu ve spektru a u textu s audio frekvencí a odhadem WPM. **Auto x1**, ruční tón a **AUTO DEEP** sledují jeden tón. Pokud zúžíte filtr pod ruční tón během příjmu, dekódování tohoto tónu se pozastaví. Při novém spuštění se pro nedostupný ruční tón použije automatická volba.

V nastavení **CW hloubka analyzy** lze místo výchozího **NORMAL** zvolit **AUTO DEEP**. V položce **Tón CW** pak vyberte **Auto x1 DEEP**, **Auto x3 DEEP** nebo ruční tón. Auto x3 DEEP zobrazuje až tři stanice v samostatných barevných řádcích. Písmeno **D** označuje text obnovený z historie. Údaj v Hz je audio tón. Pozdě nalezený text se na stejném kanálu nevkládá před již zobrazené znaky. Když není k dispozici paměť pro hlubší analýzu, panel zobrazí **Auto x3 NORMAL** a živý dekodér pokračuje. `/digital.tsv` uvádí číslo kanálu a generaci stanice. `/digital.json` přidává stav a počet obnovených znaků po kanálech.

Čítače **ADC**, **RF** a **DSP** ukazují mezery na vstupu, změny příjmu a bloky zahozené při vytížení dekodéru. `/digital.json` přidává ztráty překryvu textových oken, pozorované maximum obsazení fronty, časy úloh a rezervu zásobníků. Odhad frekvence ADC vychází z nejméně desetisekundových souvislých úseků. Sledujte počet měření a jejich rozpětí. Před prvním měřením je odhad `null`, po jediném měření je rozpětí `null`. WAV a dekodéry používají nominálních 12 kHz. Exporty používají stejné přihlášení jako nastavení rádia.

Je-li ztlumen poslech, profil během příjmu ponechává audio výstup Si4732 aktivní a vypíná `AMP_EN`. Při hlasitosti nula používá jako počáteční hodnotu Si4732 úroveň 20. Chování sluchátkového jacku, úroveň a rezerva proti clippingu vyžadují měření na desce. Při přeladění se dotčené okno zahodí. Baterie používá samostatně uloženou kalibraci z ADC2 a při neplatné nebo staré hodnotě ukáže `-- V`. Poměr děliče ověřte multimetrem.

### NAVTEX

V režimu **NAVTEX** přijímač zpracovává SITOR‑B při 100 Bd se zdvihem 170 Hz a využívá opakování znaků pro opravu chyb. Při ladění podle waterfallu je výchozí dvojice tónů 1585 a 1415 Hz. Pro dodané WAV z WebSDR nastavte 1085 a 915 Hz. **NAVTEX station** filtruje první písmeno hlavičky, **NAVTEX subject** druhé. Hodnota **All** propustí všechny stanice nebo typy. Text se zobrazí po platné hlavičce `ZCZC B1B2B3B4`. Po skupině `NNNN` si přijímač pamatuje až osm dokončených zpráv a po dobu deseti minut potlačí jejich opakovaný příjem ve stejné relaci. Zprávy se sériovým číslem `00` se zobrazují vždy. Text se exportuje přes `/digital.tsv`. [ITU‑R M.540](https://www.itu.int/rec/R-REC-M.540-2-199006-I/en) · [Referenční nahrávky](https://fractaldoctor.github.io/PhosphorTEX/tests.html)

### WSPR

Nalaďte WSPR v USB a soustřeďte signály do audio pásma přibližně 1400–1600 Hz. Panel ukazuje průběh sběru a může při silném signálu zobrazit synchronizaci během přenosu. WSPR průběžně dekóduje celé dvouminutové relace. **AUTO** přiřadí UTC slot, pokud má přijímač platné hodiny a začátek signálu odpovídá očekávanému času. **SIGNAL** používá relativní čas příjmu. **UTC** zobrazí pouze výsledky s přiřazeným slotem.

Výsledek obsahuje značku, lokátor a výkon dBm podle typu zprávy. Složená značka může přijít bez lokátoru. Zpráva s hashovanou značkou ukáže hodnotu v podobě `<#0215>`. TSV přidává odhad driftu v Hz za rámec, skóre synchronizace a důvěru dekódování. [Protokol WSPR](https://wsjtx.github.io/wsjtx/guide-full.html#WSPR_PROTOCOL)

### Feld Hell a PSK250

Pro **Feld Hell** nastavte ve volbě **Ton Feld Hell** střed audio signálu. Výchozí hodnota je 1000 Hz. Čtěte text v dvojitém rastru během příjmu. Zelený stav **Casovani Hell** označuje rozpoznané časování pulzů. Posledních 304 sloupců lze stáhnout z `/hell.bmp` během příjmu i po zastavení. [Feld Hell ve Fldigi](https://www.w1hkj.org/FldigiHelp/feld_hell_page.html)

**PSK250** přijímá BPSK při 250 Bd. Střed nastavíte stejnou volbou **PSK tone** jako pro ostatní rychlosti PSK. Text se zobrazuje v historii a exportuje přes `/digital.tsv`. PSK250R a QPSK250 jsou samostatné protokoly. [Režimy PSK ve Fldigi](https://www.w1hkj.org/FldigiHelp/mode_table_page.html)

### Packet/APRS

Zvolte **Packet/APRS** pro Bell 202 při 1 200 Bd s tóny 1 200 a 2 200 Hz. Zelená indikace potvrzuje rozpoznanou synchronizační sekvenci. Rámec se zobrazí po ověření AX.25 FCS. Posledních osm rámců v plné délce je k dispozici přes `/packets.tsv`. Export uvádí relativní čas od startu přijímače a při platných hodinách také UTC.

Si4732 přijímá FM v rozsahu 64–108 MHz. Pro běžné APRS v pásmu 144 MHz potřebujete audio z externího přijímače přivedené do ověřeného vstupu ADC1_MOD. Přenos tónů přes jednotlivé audio filtry přijímače čeká na zkoušku na zařízení. [Parametry Si4732](https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-shorts/Si4732-A10-short.pdf#page=1)

### Další digitální režimy

V režimu **JS8** zvolte rychlost Normal, Slow, Fast nebo JS8 40. V nastavení **Komprimované JS8** přepíná **Dekódovaný text** a **Kód rámce** zobrazení slovníkově komprimovaných zpráv. Výchozí volba zobrazuje text. Kód rámce se použije také při neúplném nebo neplatném komprimovaném obsahu.

Pro **JT9A**, **JT65A/B**, **FST4-60**, **FST4W-120** a **JTTY 3.2 RC1** nastavte audio střed v okolí signálu. U FST4W se zobrazují běžné značky s lokátorem a výkonem. JTTY zprávu zobrazuje po přijatých rámcích. Rozpoznaná synchronizace se v panelu ukáže zeleně během příjmu. Webový export `/digital.tsv` zahrnuje přijaté výsledky.

**MFSK16**, **Olivia 32/1000**, **DominoEX 11/16** a **MT63-1000S/L** zobrazují průběžný text. Nastavte audio střed doprostřed signálu. U MFSK16, Olivia a DominoEX lze obrátit pořadí tónů. DominoEX používá běžnou abecedu bez volitelného FEC. MT63 vyžaduje průchod celého přibližně 1kHz signálu a u dlouhého prokládání se text objeví se zpožděním.

### Záznam audia během příjmu

Spusťte některý režim v **Digital audio**, včetně samotného spektra. Na webové stránce stavu rádia otevřete **Audio recording** a zvolte 1 až 15 sekund. Po skončení obnovte stránku a stáhněte WAV a JSON. WAV obsahuje mono PCM16 při 12 kHz ze stejné ADC cesty jako dekodér. JSON uvádí ID, čas a index prvního vzorku, epochu, počet vzorků, úroveň, odhad vzorkovací frekvence a kontrolní součet PCM. Přeladění, mezera v záznamu PCM nebo zastavení příjmu zkrátí záznam a označí ho jako přerušený. Zahození bloku pouze dekodérem ponechá záznam souvislý. Výsledný soubor je k dispozici do dalšího záznamu nebo restartu rádia.

### SSTV

Po naladění SSTV signálu otevřete **Digital audio → SSTV** a kliknutím spusťte příjem. Podle platné hlavičky VIS přijímač zvolí **Robot 36/72, Martin M1/M2, Scottie S1/S2 nebo PD120/180/290**. V **SSTV without VIS** zvolte **AUTO** nebo známý formát pro příjem uprostřed obrázku. Takový snímek začíná prvním rozpoznaným řádkem a je označený jako částečný. **SSTV AFC** ovládá průběžnou frekvenční korekci. Po krátké ztrátě synchronizace se přijímač pokusí navázat. Chybějící řádky mezi zachycenými částmi zůstanou černé a panel zobrazí jejich počet.

Volba **SSTV row repair → AUTO DEEP** hledá i slabší hlavičky VIS, obnovuje chybějící řádky po ztrátě synchronizace a prověřuje i už zobrazené řádky se slabým obrazovým signálem. Příjem dalších řádků má přednost. **Seda** na panelu znamená, že některé bloky Robot nebo PD používají přijatý jas s neutrální náhradou nespolehlivých barev. Takový snímek se exportuje jako částečný. Panel ukazuje režim, korekci AFC v Hz a počty chybějících, nejistých a opravených řádků. Hláška **NORMAL (PSRAM)** označuje přechod na běžný příjem při nedostatku paměti.

Pro ověření slabého Robot 36 uložte během příjmu přes **Audio recording** 15sekundový WAV a doprovodný JSON. Záznam spusťte před hlavičkou VIS nebo během problematické části obrazu. Pořiďte jeden záznam na baterii a druhý přes USB se stejnou frekvencí, SSB filtrem, nastavením AGC a audio úrovní. Uložte i BMP a poznamenejte nastavení **SSTV without VIS**.

Pro slabý signál bez hlavičky zvolte **SSTV without VIS → AUTO** a **SSTV row repair → AUTO DEEP**. Příjem může potřebovat několik opakujících se řádků, než potvrdí jejich časování. Výsledek začíná částí zachycenou v audio historii a export je označený jako částečný.

Hotový nebo přerušený snímek lze stáhnout na `/sstv.bmp` po přihlášení k webu rádia. Plný BMP má 320 × 240 u Robot, 320 × 256 u Martin a Scottie, 640 × 496 u PD120/180 a 800 × 616 u PD290. Při nedostatku souvislé PSRAM se PD ukládá v šířce 320 pixelů se stejnou výškou. Částečný export má v názvu `partial`. Opravené řádky jsou uvedené v hlavičce `X-Image-Repaired-Rows`. Poslední snímek lze stahovat i během dalšího příjmu. Souběžný požadavek na tentýž export hlásí obsazeno. [Časování a kódy VIS](https://www.classicsstv.com/downloads/daytonpaper.pdf)

### WEFAX

Nalaďte nominální střed vysílače WEFAX podle značky a otevřete **Digital audio → WEFAX**. Výchozí **WEFAX Auto offset → ON** posune při spuštění SSB dial o −1 900 Hz v USB nebo +1 900 Hz v LSB. Panel zobrazuje nominální RF i skutečný dial. Pro ručně předladěný příjem se středem zvuku kolem 1 900 Hz zvolte **OFF**. Automatický offset v AM/FM vyžaduje ruční volbu USB nebo LSB. Po skončení příjmu se obnoví nominální ladění. Značky, pásmo a předvolby ukládají nominální RF.

**WEFAX polarita → Auto** použije v LSB obrácenou polaritu. **Normální** a **Obrácená** ji nastaví ručně. Výchozí režim je 120 řádků za minutu a automatický začátek podle fázovacích impulsů. V nastavení panelu lze vybrat jinou rychlost, ruční začátek a korekci sklonu v desetinách pixelu na řádek. Diagnostika `/digital.json` uvádí efektivní dial, mřížku a BFO. Nulový dial při chybě obnovy znamená nepotvrzený stav tuneru. Výstupní rastr má 576 pixelů na řádek.

Po kliknutí se příjem spustí. Panel může zobrazit start APT ještě před potvrzením fázování. **Oprava řádků WEFAX → AUTO DEEP** může zahájit příjem i uprostřed vysílání, pokud se opakuje struktura obrazových řádků. **LPM → AUTO** v tomto režimu vybírá mezi 60, 90, 100, 120, 180 a 240 řádky za minutu. Výsledek bez fázování se označí jako částečný a jeho vodorovná poloha je nejistá. V nastavení ji lze korigovat volbou **WEFAX posun obrazu**. Ruční začátek je dostupný i při slabém signálu bez potvrzené synchronizace.

Panel a `/digital.json` ukazují odhad rychlosti, stav synchronizace a korekci AFC. Korekce v AUTO DEEP vyžaduje důkaz dvojice obrazových tónů. Pokud signál zůstává ve stavu SEARCH, zkontrolujte SSB režim a šířku audio filtru. Náhled sleduje nejnovější část snímku a AUTO DEEP může z PCM historie doplnit dostupné dřívější nebo chybějící řádky.

Označení **IQ** ukazuje, že slabý signál zachytil druhý demodulátor. V tomto režimu může část řádku využít širší časovou integraci a výsledný BMP má stále 576 pixelů na řádek. AUTO DEEP může z dostupné PCM historie opravit část již zobrazeného řádku. `/digital.json` uvádí délku řádku a počty integrovaných pixelů a opravovaných bloků.

Druhým kliknutím příjem ukončíte a BMP stáhnete na `/wefax.bmp` přes stejné přihlášení jako u nastavení rádia. Automatický příjem ukončí potvrzená koncová sekvence APT 450 Hz. Ruční začátek, ruční ukončení a přerušení se exportují jako `partial`. Při dosažení 1 200 řádků panel zobrazí limit řádků a BMP se označí jako oříznuté a částečné. [Referenční tóny a rychlosti WEFAX](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289)

## Samostatný měřicí firmware

`hardware/adc1_probe` je samostatný měřicí sketch pro V4/V4B se zapojením [ADC1_MOD](HARDWARE.md). Ovládá se z USB sériového terminálu na 115200 baud. Displej ani původní nastavení přijímače nepoužívá. Měřicí firmware drží `AMP_EN=LOW` a při startu drží napájení Si4732 vypnuté až do příkazu `f`, `+` nebo `-`. První zapnutí a test výstupu jacku proveďte sondou s odpojenými sluchátky. Chování sluchátkového zesilovače při `AMP_EN=LOW` závisí na desce.

| Příkaz | Účinek |
| --- | --- |
| `?` | Nápověda, velikost flash a PSRAM, volná heap |
| `f`, `+`, `-` | Zapne Si4732, ladí FM od 100,00 MHz v krocích 100 kHz. Před změnou zastavte ADC. |
| `s`, `x` | Start nebo stop měření GPIO4 |
| `p` | Zaznamená 15 sekund z GPIO4 a odešle PCM přes USB. Použijte `scripts/record_adc1.py`. Během záznamu jej zruší `x`. |
| `w` | Zapíná nebo vypíná izolovaný Wi‑Fi AP s náhodným heslem v terminálu. Připojte jeden testovací počítač a zatěžte spoj průběžným pingem na zobrazenou adresu. Pro srovnání zapněte AP před zahájením sběru. |
| `c` | Přepíná analogový clamp. Změnu následně vyhodnoťte osciloskopem na obou stranách vazebního kondenzátoru. |
| `m` | Přepíná hard mute spuštěného čipu. Slouží jako kontrola změny audio signálu před clampem. |

ADC1 DMA používá 48 ksample/s nominálně, 12 bitů, jeden vstup, 6 dB. Rámec má 512 B, pool 8192 B. Jednosekundový výpis udává počet validních vzorků, čas od startu systému, min, mean, max, počet vzorků na digitálním limitu a události přeplnění poolu. `rate` je odhad propustnosti spotřebitele za měřicí okno. `valid=0` znamená chybné nebo prázdné okno. Události přeplnění neudávají počet ztracených vzorků. Analogové omezení před ADC ověřte samostatným měřením.

GPIO12 měří ADC2 oneshot s 12 dB. Skupina sbírá 16 platných hodnot, toleruje minimum 8 a končí nejpozději po 64 pokusech. Další skupina začíná po pěti sekundách. Timeout, jiné chyby a hodnoty na digitálním limitu jsou vykázány zvlášť. Medián se ukazuje v raw jednotkách a při dostupné kalibraci i v mV na padu. Po 30 s bez platné hodnoty výpis označí údaj za neaktuální. Měřicí sketch nepoužívá tyto hodnoty k řízení napájení a nenahrazuje ochranu Li‑ion.

## Záznam WAV přes USB

Použijte profil měřicího firmwaru odpovídající paměťové variantě. Až po ověření zapojení podle [návodu k ADC1_MOD](HARDWARE.md) připravte referenční audio signál. Měřicí firmware umí sám naladit FM. Pro ověření krátkovlnných dekodérů použijte referenční audio. V terminálu případně zastavte měření `x`, nastavte FM nebo Wi‑Fi a před spuštěním skriptu port zavřete.

```powershell
py -3 -m pip install pyserial==3.5
py -3 scripts/record_adc1.py COM7 capture.wav
py -3 dsp/ft8/decode_wav.py capture.wav --mode cw --tone 700
py -3 tests/host/audio_spectrum.py capture.wav --size 4096
```

Nahraďte `COM7` portem přijímače a pro další pokus zvolte nový název WAV. Host dekodéry se sestavují podle [návodu k DSP](DSP_REFERENCE.md#dekódování-na-pc). [Dokumentace pySerial](https://pyserial.readthedocs.io/en/latest/pyserial_api.html)

Jeden záznam má 720 000 vzorků, nominálně 48 kHz, mono PCM16. Převod centrovaný vůči středu rozsahu ADC zachovává případný zbytkový stejnosměrný posun. Přijímač uloží nejprve celý blok do PSRAM a po zastavení ADC ho odešle přes hardwarové USB CDC. Během sběru ADC2 dál měří a textový výpis baterie je pozastaven. Změny ladění, Wi‑Fi a mute se zadají před záznamem.

Firmware zruší záznam při přeplnění poolu, chybě ADC, neplatném rámci nebo timeoutu. Skript uloží WAV po ověření délky a CRC‑32. Pro diagnostiku vypíše dobu sběru podle časovače ESP32 a počet vzorků na digitálním limitu. Doba sběru zahrnuje start driveru a doručení posledního bloku. Pro přesné měření vzorkovacího času použijte známý referenční tón.

S volbou `--align-ft ft8`, `ft4` nebo `ft2` PC naplánuje odeslání příkazu 250 ms před příslušnou hranicí UTC. Použijte synchronizované hodiny počítače. Při odchylce host časovače přes 100 ms skript čekající požadavek ukončí. Skutečné zpoždění USB a start ADC je potřeba změřit na rádiu. Pro první dekódování použijte začátek WAV. [Časování FT8 a FT4](https://wsjt.sourceforge.io/wsjtx-main_en.html) · [Časování FT2](https://vu2cpl.com/projects/jtdx-vu/)

```powershell
py -3 scripts/record_adc1.py COM7 ft8-slot.wav --align-ft ft8
py -3 dsp/ft8/decode_wav.py ft8-slot.wav --mode ft8
```

Protokol `PCM1` potvrzuje příkaz `p` řádkem `PCM1 CAPTURE`. Po úspěchu následuje `PCM1 DATA` se vzorkovací frekvencí, počtem vzorků, dobou sběru v mikrosekundách, počtem vzorků na limitu a osmimístným hexadecimálním CRC‑32 dat. Za koncem řádku následují vzorky signed PCM16 little endian. Chybu sběru hlásí řádek `PCM1 ERROR`.

## Provozní ověření

- Porovnejte čas DMA a vzorkovací frekvenci s osciloskopem a známým tónem. Změřte souběh TFT, Wi‑Fi a baterie, odchylku `DT~` a chování při časovém skoku. [Plán zkoušek](TEST_PLAN.md)
- Podmínky tichého dekódování ověřte zvlášť pro reproduktor a jack. Proměřte úroveň na ADC při hlasitosti od nuly po maximum, při squelchi, při přeladění i při vypnutí přijímače.
- STOCK GPIO11 vyžaduje na V4 ověřenou původní větev, na V4B kontrolu osazení. Případný příjem z ADC2 musí použít měřené oneshot časování. Espressif nedoporučuje digitální ovladač ADC2 pro S3 kvůli ADC‑183. ADC2 sdílený s Wi‑Fi může ztrácet vzorky. [ADC‑183](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32s3/03-errata-description/index.html) · [ADC continuous](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/adc_continuous.html) · [ADC oneshot](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/adc_oneshot.html) · [ADC kalibrace](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/adc_calibration.html)
