# Příjem a nástroje DX

## Stanice, radar a mapa světa

Otevřete **Menu → Settings → Station Info** na naladěné frekvenci. V FM se zobrazí databázové záznamy pro skutečný kanál tuneru. Stabilní PI dává přednost shodě RDS a při shodě se zohlední dostupná vzdálenost nebo ERP. PS se zobrazuje samostatně. V režimech AM/SW panel používá frekvenci v Hz a platnost vysílání podle UTC, dne a sezóny. Bez platného času nebo mimo sezónu ukáže stav času či sezóny.

Otáčením procházíte kandidáty. Podržením enkodéru na 0,5 až 2 sekundy přepínáte seznam, radar a mapu. Radar má sever nahoře a okraj 500 km pro FM nebo 10 000 km pro AM/SW. Na mapě je vlastní poloha azurovým křížem a vybraný bod žlutě. Číslo v kroužku udává počet překrývajících se bodů. Kandidáti bez souřadnic zůstávají v seznamu. Mapa funguje offline a u frekvence s více kandidáty ukazuje až 24 bodů plus polohu vybraného záznamu.

Na mapě otevře podržení na 2 sekundy další volbu ovládání. Stisk s otočením pak mění vybranou volbu, například projekci, měřítko, posun, hranice nebo krátkou a dlouhou trasu. Dostupná je mapa světa, výřez všech bodů, detail vybraného bodu, Evropa a azimutální ekvidistantní mapa kolem uloženého QTH. Bez QTH je dostupná obdélníková mapa. Podklad v rozlišení 720 × 360 bodů čerpá z dat Natural Earth 1:50m. Pozemní hranice států jsou dostupné celosvětově a dají se vypnout. Stínování soumraku používá platný UTC. Zobrazené krátké a dlouhé trasy udávají geometrii po velké kružnici. Shoda RDS včetně sdíleného PI označuje kandidáta. [Pevnina 1:50m](https://www.naturalearthdata.com/downloads/50m-physical-vectors/) · [Hranice států](https://www.naturalearthdata.com/downloads/50m-cultural-vectors/50m-admin-0-boundary-lines-2/) · [Veřejná licence](https://www.naturalearthdata.com/about/terms-of-use/)

Ve webové nabídce **DX** zadejte zeměpisnou šířku, délku nebo lokátor Maidenhead. Uloženou polohu používají výpočty azimutu a vzdálenosti i bez připojení. Pro počasí ji přijímač použije až po stisku volby **Hold: send location** a zaokrouhlí ji na dvě desetinná místa.

## Balíky stanic

Stáhněte zdrojová data podle tabulky, po převodu nahrajte `.atdx` v části **Offline databases** na webové stránce **DX**. Převod spouští standardní Python 3 samostatně od sestavení firmwaru. S firmwarem se zdrojové soubory ani hotové datové balíky nedistribuují.

| Zdroj | Pokrytí, formát a podmínky | Ověřený vzorek |
| --- | --- | --- |
| ČTÚ | ČR, UTF‑8 CSV, aktualizace denně. Katalog uvádí absenci autorskoprávní a zvláštní databázové ochrany pro tuto distribuci. Převádějí se záznamy FM. [Katalog a podmínky](https://data.ctu.gov.cz/dataset/rozhlasove-vysilace/resource/a15b8fcc-391a-4cdb-9481-553c5e63d288) · [CSV](https://data.ctu.gov.cz/sites/default/files/imports/import_rozhlas/prehled_rozhlasovych_kmitoctu.csv) | 136 547 B → 993 kombinací stanice a kanálu, 1 409 záznamů včetně variant PI, 91 023 B. |
| EiBi | Celosvětové vysílací plány, sezóny A/B, průběžné revize bez garantované lhůty. README výslovně dovoluje použití a kopírování seznamů. Vzorek je CSV s oddělovačem středník v ISO‑8859‑1. Při ověření zdroje certifikát HTTPS neprošel, soubor B26 byl stažen pro lokální převod. [Sezóny](https://eibispace.de/) · [B26 CSV](http://www.eibispace.de/dx/sked-b26.csv) · [README a podmínky](http://www.eibispace.de/dx/README.TXT) | 482 452 B → 8 212 záznamů, 525 192 B. |
| CTY.DAT | Celosvětové amatérské entity, prefixy a přesné výjimky. Datový soubor se aktualizuje podle oznámených vydání. Při dalším šíření přiložte autorské a licenční oznámení. [CTY.DAT](https://www.country-files.com/cty/cty.dat) · [Formát](https://www.country-files.com/cty-dat-format/) · [Licence](https://www.country-files.com/copyright/) | 107 562 B → 7 603 klíčů, 380 610 B. |
| FMLIST | Přístup přes účet. Přímý převod a automatické stahování čekají na doložené oprávnění. Pro vlastní oprávněné zdroje lze použít normalizované CSV. [FMLIST](https://www.fmlist.org/ul_login.php) | `blocked` pro přímý import. |

```sh
python scripts/dx_database.py fm prehled_rozhlasovych_kmitoctu.csv dx-fm.atdx --input-format ctu --source-date 2026-12-18 --coverage "CTU CZ"
python scripts/dx_database.py sw sked-b26.csv dx-sw.atdx --input-format eibi --source-date 2026-12-18 --coverage "EiBi B26" --valid-from 2026-10-25 --valid-until 2027-03-27 --eibi-readme README.TXT
python scripts/dx_database.py cty cty.dat dx-cty.atdx --input-format cty --source-date 2026-12-18 --coverage "AD1C World"
```

Doplňte skutečná data pořízení. Pro sousední země lze přidat vlastní oprávněné soubory opakovanou volbou `--merge-fm SOUBOR` a výběr omezit opakovanou volbou `--country KÓD`. Vedle dalších regionů funguje samostatný převod normalizovaného CSV, viz příklady v `tests/fixtures/dx/`. Normalizované UTF‑8 CSV používá celé Hz, hexadecimální PI, ERP ve W, desetinné stupně a UTC `HH:MM`. U vysílání přes půlnoc zadejte den začátku. EiBi README doplnilo jednoznačné souřadnice vysílačů k 5 691 záznamům vzorku B26. Vlastní ověřené souřadnice lze zadat pomocí `--sites` a CSV se sloupci `country,site,lat,lon`. Neznámé souřadnice zůstanou prázdné. Převod hlásí vyřazené řádky podle důvodu. Nepravidelné a nepodporované rozvrhy se při hledání nevydávají za pravidelná vysílání.

**Schedule** používá pro původní navigaci po celých kHz stejný sezónní index jako **EiBi+**. Při nedostupnosti nové databáze nebo mimo její sezónu obě obrazovky použijí dostupný offline `schedules.bin`. Pro desetinné kHz použijte **Station Info** s databází EiBi+. Pro USB obnovu lze do obrazu LittleFS přidat `dx-fm.atdx`, `dx-sw.atdx` a `dx-cty.atdx`. [Obnova z USB](RECOVERY.md)

### Aktualizace

Lokálně lze nahrát i dříve vytvořený ATDX. Pro HTTPS přidejte k převodu volby `--manifest dx-sw.json --source-url https://eibispace.de/` a umístěte JSON a odpovídající ATDX do stejného adresáře na důvěryhodném HTTPS serveru. Projekt vlastní server neposkytuje. Adresu JSON nastavte v **DX → HTTPS database updates**. Interval `0` ponechá pouze tlačítko **Update now**. Interval 15 až 10 080 minut zapne periodickou kontrolu pro zvolenou databázi. Pro vypnutí i ručních aktualizací uložte prázdnou adresu s nulovým intervalem. **Cancel updates** ruší čekající požadavky a probíhající stahování.

V **Installed database details** najdete verzi ATDX, pokrytí, zdrojové datum, platnost, velikost, URL manifestu a výsledek kontroly. Čas poslední úspěšné HTTPS kontroly platí pro aktuální běh rádia. Podmíněné dotazy používají ETag, pokud jej HTTPS server poskytuje. Přijímač kontroluje certifikát, délku, SHA‑256, formát, pořadí a CRC. Poslední ověřený soubor zůstává aktivní až do úspěšné výměny. LittleFS musí mít místo na oba balíky a nejméně 64 KiB rezervy. Aktualizace vyžaduje platný UTC a čeká, když je přijímač zaneprázdněný.

## Digitální režimy a RX log

Ve spuštěných režimech FT8, FT4 a FT2 přepínáte podržením enkodéru na 2 sekundy mezi spektrem, seznamem a mapou. V režimech WSPR, JS8, JT9, JT65, FST4, FST4W, JTTY a AX.25 je mezi seznamem a mapou také radar. Otočením vyberete výsledek. Na mapě kratší podržení volí položku nastavení a stisk s otočením mění její hodnotu. Dekódování pokračuje při zobrazení všech pohledů.

Poloha používá střed přeneseného lokátoru. Při chybějícím lokátoru se může zobrazit starší lokátor stejné značky s uvedeným stářím nebo přibližná entita CTY s CQ a ITU zónou. U přibližné entity se vzdálenost k vysílači nepočítá. Údaje z typovaných polí rozlišují značku, lokátor a report. `RR73` v adresované výměně se bere jako potvrzení příjmu. U AX.25 se zaznamenává zdrojová adresa a její SSID. Pro CW, RTTY a volný text digitálních režimů je dostupný ruční záznam. Audio offset zůstává u SNR a DT. [Příručka WSJT‑X](https://wsjtx.github.io/wsjtx/guide-full.html)

V **Settings → RX DX log** podržením zaznamenejte slyšený signál. Pokud jste kandidáta na stejné frekvenci ručně vybrali ve **Station Info** a výběr je platný, CSV uvede jeho ID jako ruční přiřazení. Volitelné automatické zapisování do CSV se zapíná na webové stránce **DX**. CSV používá stejné sloupce a webový odkaz umožňuje filtrovat režim, pásmo a časové okno. Prázdný UTC označuje nesynchronizovaný čas.

V **DX → History map and filters** jsou místní souhrny až pro 128 dvojic značky a režimu. Tabulka ukazuje poslední platný lokátor a jeho čas, první a poslední příjem, pásma, počty a nejlepší dostupné SNR. Časový filtr tabulky používá poslední příjem a filtr pásma souhrn všech zaznamenaných pásem. Ve filtrovaném RX CSV odpovídají oba filtry jednotlivým záznamům. Výběrem položky zvýrazníte bod na mapě, kliknutím na shluk projdete jeho záznamy. Historii lze stáhnout jako zálohu DXH1, obnovit potvrzením **REPLACE** nebo smazat potvrzením **CLEAR**.

Souhrny se udržují místně i při vypnutém automatickém CSV. Zápis probíhá při volném přijímači v dávkách, při výpadku napájení se mohou nejnovější příjmy ztratit. CSV má limit 192 KiB a frontu 48 záznamů. Souhrny a CSV mají vlastní volbu smazání.

## ETM+ a Band Watch

V **Settings → ETM** podržením spusťte scan aktuálního pásma FM nebo AM. Otočení nebo kliknutí měření ruší. Po skončení přijímač obnoví původní naladění. Otáčením vyberte z nejvýše 64 výsledků a kliknutím na výsledek přelaďte. K uložení použijte běžné paměti.

Na webu **DX → ETM+ and Band Watch** jsou dva uložené profily s rozsahem, krokem a prahy RSSI/SNR. Scan se omezuje na aktuální pásmo přijímače. Po úpravě uložte profil a spusťte jeho scan nebo Band Watch. U Band Watch zadejte až 16 frekvencí aktuálního pásma, dobu poslechu, interval opakování a případné okno UTC. Band Watch měří jednu frekvenci po druhé a ruší se i opuštěním obrazovky ETM. Pro FT8, FT4 a WSPR je nutný ADC1_MOD, SSB a platný UTC. Doba poslechu se přizpůsobí celým slotům a zahrne čas pro dokončení dekódování. Na exportu CSV je čas jednotlivého měření, frekvence, režim tuneru, šířka pásma, RSSI, SNR a zvolený dekodér. Historie posledních 128 měření je dostupná do restartu.

Na obrazovce ETM v klidu se u naladěné frekvence majáků zobrazuje očekávaný UTC slot vedle RSSI a SNR kanálu. V režimu FM se zobrazí PI, PS, PTY, dostupné RT, nedávný CT a přijatý AF. Počítadlo chybných bloků vychází z indikátorů skupin doručených tunerem. [Plán NCDXF/IARU](https://www.ncdxf.org/beacon/) · [Pořadí majáků](https://ncdxf.org/beacon/beaconlocations.html)

## Počasí a HF podmínky

**Settings → Weather** ukazuje aktuální teplotu, srážky, vítr včetně směru a nárazů, relativní vlhkost, rosný bod a tlak přepočtený na hladinu moře. Sedmidenní přehled uvádí teplotní minima a maxima, pravděpodobnost srážek a nejvyšší rychlost větru. Na 24hodinovém grafu značí žlutá čára teplotu a modré sloupce množství srážek. Stisk s otočením přepíná mezi UTC a CET/CEST pro pásma Praha, Bratislava, Berlín, Vídeň a Varšava. Ostatní pásma a staré cache zůstávají v UTC.

Podržení enkodéru spustí jednorázový dotaz. Webové **DX → Weather** umožní automatické dotazy pouze při otevřené obrazovce. Výchozí stav je vypnuto. Povolení platí pro uloženou polohu a při změně polohy je potřeba nový souhlas. Open‑Meteo obdrží souřadnice zaokrouhlené na dvě desetinná místa. Aktualizace vyžaduje připojenou Wi‑Fi a platný UTC. Veřejný endpoint je určen pro nekomerční využití, data jsou pod CC BY 4.0. [Dokumentace Open‑Meteo](https://open-meteo.com/en/docs) · [Podmínky](https://open-meteo.com/en/terms) · [Licence dat](https://open-meteo.com/en/license)

**Tropo DX** zobrazuje stav nedostupnosti. Tlakové hladiny Open‑Meteo 1 000, 975 a 950 hPa odpovídají přibližně 110, 320 a 500 m nad mořem a neposkytují ověřené rozlišení pro mělké vrstvy u země. K výpočtu ductingu je potřeba vertikální gradient modifikované refraktivity podle ITU‑R P.834. [Tlakové hladiny Open‑Meteo](https://open-meteo.com/en/docs#pressure-level-variables) · [ITU‑R P.834](https://www.itu.int/dms_pubrec/itu-r/rec/p/R-REC-P.834-9-201712-I%21%21PDF-E.pdf#page=15)

Nastavte společnou polohu **QTH**, připojte Wi‑Fi a otevřete **Settings → HF conditions**. Při platném UTC rádio samo načte chybějící nebo zastaralá data. Další kontroly probíhají na otevřené obrazovce standardně po 60 minutách. Webové **DX** umožňuje změnit interval na 15 až 240 minut nebo vypnout opakované aktualizace. Otočením přepínáte stránky, kliknutím se vrátíte. Podržením na 0,5 až 2 sekundy spustíte nebo zrušíte aktualizaci.

- **HF Overview** ukazuje SFI, planetární A, Kp, QTH, UTC a odhad MUF pro aktuální trasu. Stisk s otočením vybírá krátkou nebo dlouhou trasu k Berlínu, Bostonu, São Paulu, Nairobi, Singapuru nebo Sydney. Pásma jsou pod, kolem nebo nad odhadovaným intervalem MUF. Pod MUF může příjem stále znemožnit absorpce, šum nebo útlum na trase. Otazník označuje nedostatek platných měření. Pro 160 m je uvedeno omezení MF. U NVIS se zobrazuje blízké měření foF2, pokud je dostupné. Skutečné dekódy jsou na samostatné stránce **Band Activity**.
- **Imported P.533** zobrazuje volitelný importovaný model včetně spolehlivosti, základní a provozní MUF pro zadanou frekvenci, měsíc a UTC hodinu. Stisk s otočením vybírá záznamy odpovídající poloze přijímače do 10 km. [Model ITU‑R P.533](https://github.com/ITU-R-Study-Group-3/ITU-R-HF)
- **Greyline** vypočítává den, občanský soumrak a noc z UTC. Žlutý bod ukazuje podsluneční bod. S uloženou polohou se zobrazuje stav Slunce a přibližný čas do východu nebo západu. Stisk s otočením přepne dvojnásobný výřez kolem vlastní polohy. Bez platného UTC zůstane mapa. Výsledek platí pro idealizovaný horizont. [Rovnice NOAA](https://gml.noaa.gov/grad/solcalc/solareqns.PDF)
- **Solar History** zobrazuje sedm dní SFI a planetárního A a posledních 24 hodin Kp. Čáry se přerušují v chybějících intervalech. Pokud doplňkový zdroj nedorazí, k dispozici zůstávají platná dřívější měření a hodnoty WWV.
- **Band Activity** používá typované výsledky FT8, FT4, FT2, WSPR a JS8 i při vypnutém RX CSV. Stisk s otočením mění páry pásma a režimu, včetně 60 m. Tabulka ukazuje příjem za 15 minut, 60 minut a 24 hodin, odhad unikátních značek, počet dekódů, orientační SNR a dobu sledování. Značky se odhadují společně za celé okno. Hvězdička označuje neúplná data a plus nasycený odhad. Výsledky bez UTC jsou uvedené zvlášť. Pětiminutové souhrny se ukládají při uvolněném přijímači nejvýše jednou za 30 minut a načtou se po restartu. Výsledky posledního ETM scanu jsou vedeny samostatně.
- **Space Weather** ukazuje SSN, rychlost protonů, Bz GSM, rentgenovou třídu GOES a pozorované R/S/G s časem UTC a stářím. Stisk s otočením otevře souhrn D‑RAP a dostupné textové výstrahy. D‑RAP uvádí globální maximum a maximum v buňce 20 × 20° kolem QTH pro modelovanou nejvyšší frekvenci s útlumem 1 dB. Watch a warning používají UTC platnost z hlášení. Události typu alert zůstávají v přehledu 24 hodin od vydání. `--` značí chybějící pozorování. [Význam stupnic NOAA](https://www.swpc.noaa.gov/noaa-scales-explanation) · [D‑RAP](https://www.swpc.noaa.gov/products/d-region-absorption-predictions-d-rap) · [Výstrahy NOAA](https://www.swpc.noaa.gov/products/alerts-watches-and-warnings)

Offline se používají poslední platné odpovědi jednotlivých zdrojů a přijímač uvádí stáří. Pro odhad v HF Overview platí měření nejvýše hodinu stará. Zdroj KC2G využívá měření observatoří GIRO a INGV. Tato funkce je určena pro osobní nekomerční použití. Data zůstávají v místní cache. Dotazy NOAA a KC2G neobsahují QTH. [Měření KC2G a atribuce](https://prop.kc2g.com/acknowledgments/) · [Podmínky GIRO](https://giro.uml.edu/didbase/RulesOfTheRoad.html)

Odhad používá stejně dlouhé skoky do 3 000 km. U každého středu skoku hledá měření do 900 km se skóre kvality alespoň 70. Virtuální výšku odvozuje z poměru MUF(3000) a foF2 pomocí kulové geometrie. Rozmezí ukazuje citlivost na změnu výšky o 50 km a foF2 o 10 %. Výsledek určuje nejslabší skok, při chybějícím skoku zůstane trasa neúplná. Pro NVIS se hledá měření do 400 km od QTH. Z modelu se neodvozuje budoucí vývoj, SNR ani pravděpodobnost spojení.

### Offline import P.533

V programu ITURHFProp vytvořte detailní report `DumpPathData` pro každou kombinaci cílového vysílače, frekvence, UTC měsíce a hodiny a krátké nebo dlouhé trasy. Jako přijímací polohu nastavte své QTH. Soubor vytvořte na PC a nahrajte přes **DX → HF conditions → Local ITU-R P.533 route file**.

```sh
python scripts/dx_hf_routes.py trasy.hfr report-1.txt report-2.txt
```

Jeden soubor pojme až 1 024 výpočtů. Pro každou kombinaci ponechte jeden report se zvolenými parametry antén, výkonu a požadovaného SNR. Zobrazené REL je základní spolehlivost okruhu podle těchto vstupů. LUF není součástí tohoto reportu. Import je lokální a model ani data nejsou součástí sestavení. [Ukázka zdrojového reportu ITU](https://github.com/ITU-R-Study-Group-3/ITU-R-HF/blob/master/ITURHFProp/ReportsPDD190122-124921.txt)

Ve stejné části webu lze uložit přímou HTTPS adresu vlastního připraveného souboru `.hfr`. Přijímač ho stáhne při ruční nebo povolené automatické aktualizaci HF Conditions. Úspěšně ověřený soubor se uloží pro offline použití. Při chybě zůstane poslední platný soubor. Prázdná adresa vypne stahování. Provozovatel adresy musí poskytovat již vypočtený soubor pro vaše QTH. Souřadnice se v dotazu neposílají.

### Zdroje NOAA SWPC

| Zdroj | Zpracovaný obsah | Hranice označení starých dat |
| --- | --- | --- |
| [WWV](https://services.swpc.noaa.gov/text/wwv.txt) | Denní F10.7 v sfu a planetární A. Desetinný odhad Kp s časem UTC. | SFI a A po 72 h, Kp po 6 h |
| [Denní sluneční indexy](https://services.swpc.noaa.gov/text/daily-solar-indices.txt) a [geomagnetické indexy](https://services.swpc.noaa.gov/text/daily-geomagnetic-indices.txt) | Denní řádky s datem UTC. F10.7, počet skvrn a odhad planetárního A. | SSN po 72 h |
| [Planetární Kp](https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json) | `time_tag`, `Kp`, `station_count`. Čas označuje tříhodinový interval. Hlášení bez měřicích stanic se vynechávají. | Graf za 24 h |
| [Vítr](https://services.swpc.noaa.gov/products/summary/solar-wind-speed.json) a [Bz](https://services.swpc.noaa.gov/products/summary/solar-wind-mag-field.json) | `proton_speed` v km/s a `bz_gsm` v nT, každý s časem zdroje. | 30 min |
| [GOES X-ray](https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json) | `current_class` a `time_tag`, například třída B1.5. | 60 min |
| [R/S/G](https://services.swpc.noaa.gov/products/noaa-scales.json) | Pozorovaná položka `0` s UTC a stupni R, S a G. Ostatní položky jsou předpovědi nebo historické souhrny mimo tuto obrazovku. | 60 min |
| [D‑RAP](https://services.swpc.noaa.gov/text/drap_global_frequencies.txt) | Čas platnosti a agregace globální tabulky NOAA. | 15 min |
| [Výstrahy](https://services.swpc.noaa.gov/products/alerts.json) | Typ, UTC, platnost, stručný text. Nejvýše šest platných položek. | Stáří poslední kontroly po 60 min, každá výstraha má vlastní expiraci |

NOAA/NWS poskytuje vlastní veřejná data jako public domain, pokud u produktu není uvedeno jinak. [Podmínky NOAA/NWS](https://www.weather.gov/disclaimer)

Aktualizace běží na pozadí s ověřováním TLS. Běžné odpovědi mají limit 8 KiB, tabulka D‑RAP 60 KiB a výstrahy 128 KiB. Časový rozpočet 24 s se kontroluje mezi síťovými operacemi, timeout klienta je 3 s. Při zrušení může trvat dokončení probíhajícího volání klienta včetně blokujícího DNS. [ESP HTTP Client](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32/api-reference/protocols/esp_http_client.html) · [DNS v ESP‑TLS](https://github.com/espressif/esp-idf/blob/release/v5.5/components/esp-tls/esp_tls.c)

Sestavení ve VS Code používá připravený podklad. Pro opakované vygenerování použijte soubory Natural Earth v5.1.2. Hranice pro evropský výřez jsou čáry Natural Earth. [Svět 1:110m](https://github.com/nvkelso/natural-earth-vector/blob/v5.1.2/geojson/ne_110m_land.geojson) · [Pobřeží 1:50m](https://github.com/nvkelso/natural-earth-vector/blob/v5.1.2/geojson/ne_50m_coastline.geojson) · [Hranice 1:50m](https://github.com/nvkelso/natural-earth-vector/blob/v5.1.2/geojson/ne_50m_admin_0_boundary_lines_land.geojson)

```sh
python scripts/dx_world.py ne_110m_land.geojson ats-mini/DxWorldCoast.h
python scripts/dx_world.py ne_50m_coastline.geojson ats-mini/DxEurope.h --europe-borders ne_50m_admin_0_boundary_lines_land.geojson --tolerance 0.12
```
