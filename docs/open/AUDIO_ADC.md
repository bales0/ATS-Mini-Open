# Audio ADC a měřicí firmware

## Digitální příjem v hlavním firmwaru

Po proměření [úpravy ADC1_MOD](HARDWARE.md) vyberte toto zapojení v nabídce univerzálního firmwaru, případně použijte pevný profil `adc1-n8r2` nebo `adc1-n16r8`. V nabídce **Digital audio** jsou spektrum, FT8, FT4, FT2, CW, RTTY, RTTY DWD, NAVTEX, PSK31/63/125, DTMF, SSTV a WEFAX. Kliknutí spustí nebo zastaví příjem. Stisk na 0,5 až 2 s přepíná poslechové umlčení. Delší podržení při zastaveném příjmu otevře nastavení. Při příjmu otáčením listujete výsledky a otáčením se stisknutým tlačítkem měníte hlasitost. Volba **Back** zavře panel. Nastavení panelu včetně CZ/EN zůstává v aktuálním běhu přijímače.

FT8, FT4 a FT2 hledají zprávy průběžně. **AUTO** používá dostupný UTC pro přiřazení výsledku ke slotu, **SIGNAL** vyhodnocuje zprávy podle signálu a **UTC** přijímá výsledky v okolí očekávaného začátku slotu. Bez UTC mohou **AUTO** a **SIGNAL** dekódovat po studeném startu. Při ztrátě nebo skoku UTC pokračuje záznam PCM a obrazový příjem. **FAST**, **NORMAL** a **DEEP** mění rozsah vyhledávání a počet korekcí chyb. **DEEP** také zkouší frekvenční korekci u některých nerozpoznaných zpráv. `DT~` se zobrazí při přiřazení k UTC slotu. `SNR~` je odhad pro pásmo 2500 Hz. Úroveň audia je ve dBFS a `limit` udává počet vzorků na hranici ADC.

Pro krátkovlnný FT příjem nalaďte stanici v USB ještě před otevřením panelu. RTTY DWD používá 50 Bd a posun 450 Hz s nastavitelným mark tónem, polaritou a AFC.

Digitální panel ukazuje stav signálu ještě před dokončením zprávy nebo snímku. Zelená označuje rozpoznanou synchronizaci FT, přijatá data, hlavičku SSTV VIS, opakované fázování WEFAX nebo pokračující obrazový signál. Žlutá označuje tón CW, nosnou v pásmu PSK nebo dvojici tónů FSK. Tyto žluté stavy pomáhají s naladěním. Jakmile důkaz o signálu zestárne nebo se změní příjem, panel se vrátí do hledání.

V nastavení **FT hloubka analýzy** je pro FT8, FT4 a FT2 volba **AUTO DEEP**. Příjem běží jako v režimu **NORMAL**. Při volné kapacitě zkouší dodatečnou korekci driftu u kandidátů se silnou synchronizací, kteří prvním průchodem neprošli. U platné zprávy může zpřesnit audio frekvenci z poslední synchronizační skupiny. Při výpadku PCM nebo nedostatku paměti pro historii zůstává k dispozici pokus ze živého spektra. Pro obnovení historie spusťte příjem znovu. Příchozí živý blok má před dodatečným pokusem přednost. `/digital.json` uvádí zvlášť dostupnost AUTO DEEP a PCM historie, počty pokusů a důvody přeskočení.

Panel uchovává 20 posledních řádků. `/digital.tsv` exportuje historii a u FT také monotónní čas signálu `signal_mono_us`. Výsledek bez přiřazeného UTC slotu má `utc_epoch_us` rovno nule. `/spectrum.csv` exportuje poslední platné spektrum ve dBFS s časem středu FFT, příznakem platného UTC, indexem PCM vzorku a epochou příjmu. V nastavení panelu lze změnit paletu waterfallu, rychlost a dynamický rozsah. Text CW, RTTY, RTTY DWD a PSK se objevuje po blocích.

Čítače **ADC**, **RF** a **DSP** ukazují mezery na vstupu, změny příjmu a bloky zahozené při vytížení dekodéru. `/digital.json` přidává ztráty překryvu textových oken, pozorované maximum obsazení fronty, časy úloh a rezervu zásobníků. Odhad frekvence ADC vychází z nejméně desetisekundových souvislých úseků. Sledujte počet měření a jejich rozpětí. Před prvním měřením je odhad `null`, po jediném měření je rozpětí `null`. WAV a dekodéry používají nominálních 12 kHz. Exporty používají stejné přihlášení jako nastavení rádia.

Je-li ztlumen poslech, profil během příjmu ponechává audio výstup Si4732 aktivní a vypíná `AMP_EN`. Při hlasitosti nula používá jako počáteční hodnotu Si4732 úroveň 20. Chování sluchátkového jacku, úroveň a rezerva proti clippingu vyžadují měření na desce. Při přeladění se dotčené okno zahodí. Baterie používá samostatně uloženou kalibraci z ADC2 a při neplatné nebo staré hodnotě ukáže `-- V`. Poměr děliče ověřte multimetrem.

### NAVTEX

V režimu **NAVTEX** přijímač zpracovává SITOR‑B při 100 Bd se zdvihem 170 Hz a využívá opakování znaků pro opravu chyb. Při ladění podle waterfallu je výchozí dvojice tónů 1585 a 1415 Hz. V nastavení digitálního panelu je možné upravit **NAVTEX mark** a **NAVTEX polarity**. **NAVTEX station** filtruje první písmeno hlavičky, **NAVTEX subject** druhé. Hodnota **All** propustí všechny stanice nebo typy. Příjem textu začne po platné skupině `ZCZC B1B2B3B4` a skončí skupinou `NNNN`. Text se průběžně zobrazuje v historii a exportuje přes `/digital.tsv`. Delší zprávy využívají stejnou průběžnou historii 20 řádků. [ITU‑R M.540](https://www.itu.int/rec/R-REC-M.540-2-199006-I/en)

### Záznam audia během příjmu

Spusťte některý režim v **Digital audio**, včetně samotného spektra. Na webové stránce stavu rádia otevřete **Audio recording** a zvolte 1 až 15 sekund. Po skončení obnovte stránku a stáhněte WAV a JSON. WAV obsahuje mono PCM16 při 12 kHz ze stejné ADC cesty jako dekodér. JSON uvádí ID, čas a index prvního vzorku, epochu, počet vzorků, úroveň, odhad vzorkovací frekvence a kontrolní součet PCM. Přeladění, mezera v záznamu PCM nebo zastavení příjmu zkrátí záznam a označí ho jako přerušený. Zahození bloku pouze dekodérem ponechá záznam souvislý. Výsledný soubor je k dispozici do dalšího záznamu nebo restartu rádia.

### SSTV

Po naladění SSTV signálu otevřete **Digital audio → SSTV** a kliknutím spusťte příjem. Podle platné hlavičky VIS přijímač zvolí **Robot 36/72, Martin M1/M2, Scottie S1/S2 nebo PD120/180/290**. V **SSTV without VIS** zvolte **AUTO** nebo známý formát pro příjem uprostřed obrázku. Takový snímek začíná prvním rozpoznaným řádkem a je označený jako částečný. **SSTV AFC** ovládá průběžnou frekvenční korekci. Po krátké ztrátě synchronizace se přijímač pokusí navázat. Chybějící řádky mezi zachycenými částmi zůstanou černé a panel zobrazí jejich počet.

Hotový nebo přerušený snímek lze stáhnout na `/sstv.bmp` po přihlášení k webu rádia. Plný BMP má 320 × 240 u Robot, 320 × 256 u Martin a Scottie, 640 × 496 u PD120/180 a 800 × 616 u PD290. Při nedostatku souvislé PSRAM se PD ukládá v šířce 320 pixelů se stejnou výškou. Částečný export má v názvu `partial`. Poslední export zůstává k dispozici i při příjmu nového snímku. [Časování a kódy VIS](https://www.classicsstv.com/downloads/daytonpaper.pdf)

### WEFAX

Nalaďte fax v USB tak, aby střed obrazového pásma ležel okolo 1 900 Hz, a otevřete **Digital audio → WEFAX**. Výchozí režim je 120 řádků za minutu a automatický začátek podle fázovacích impulsů. V nastavení panelu lze vybrat 60, 90, 100, 120, 180 nebo 240 LPM, ruční začátek, obrácenou polaritu i korekci sklonu v desetinách pixelu na řádek. Výstupní rastr 576 pixelů na řádek je velikost uloženého vzorkování obrazu.

Po kliknutí se příjem spustí. Náhled sleduje nejnovější část snímku. Druhým kliknutím potvrďte konec a stáhněte BMP na `/wefax.bmp` přes stejné přihlášení jako u nastavení rádia. Příjem se ukončí také při rozpoznání koncové sekvence APT 450 Hz nebo na 1 200 řádcích. Po přerušení se už uložené řádky exportují jako `partial`. [Referenční tóny a rychlosti WEFAX](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289)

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
