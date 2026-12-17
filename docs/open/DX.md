# Příjem a nástroje DX

## Stanice, radar a mapa světa

Otevřete **Menu → Settings → Station Info** na naladěné frekvenci. V FM se zobrazí databázové záznamy pro skutečný kanál tuneru. Stabilní PI dává přednost shodě RDS a při shodě se zohlední dostupná vzdálenost nebo ERP. PS se zobrazuje samostatně. V režimech AM/SW panel používá frekvenci v Hz a vysílací čas podle UTC. Bez platného času nebo mimo platnost databáze ukáže všechny záznamy na frekvenci a stav času či sezóny.

Otáčením procházíte kandidáty. Podržením enkodéru na 0,5 až 2 sekundy přepínáte seznam, radar a mapu světa. Radar má sever nahoře a okraj 500 km pro FM nebo 10 000 km pro AM/SW. Na mapě je vlastní poloha azurovým křížem a vybraný bod žlutě. Mapa funguje i bez vlastní polohy a bez sítě. Body s chybějící polohou zůstávají dostupné v seznamu. U frekvence s více kandidáty ukazuje mapa až 24 bodů a vždy také polohu vybraného záznamu, pokud je známá. Shoda RDS včetně sdíleného PI označuje kandidáta. U AM/SW vzdálenost udává geometrii k vysílači. [Natural Earth 1:110m](https://www.naturalearthdata.com/downloads/110m-physical-vectors/110m-land/) · [Veřejná licence](https://www.naturalearthdata.com/about/terms-of-use/)

Ve webové nabídce **DX** zadejte zeměpisnou šířku, délku nebo lokátor Maidenhead. Uloženou polohu používají výpočty azimutu a vzdálenosti i bez připojení. Pro počasí ji přijímač použije až po stisku volby **Hold: send location** a zaokrouhlí ji na dvě desetinná místa.

## Balíky stanic

Připravte vlastní CSV a zkonvertujte jej na počítači standardním Pythonem 3. Přiložené příklady jsou syntetické. Pro ČR a okolí lze připravit regionální soubor z dat, která smíte použít. Pro EiBi+ připravte normalizovaný CSV podle příkladu a doplňte souřadnice pouze pro ověřené vysílací kódy. Balíky FMLIST, ČTÚ a EiBi nejsou distribuovány s firmwarem. Před použitím ověřte podmínky konkrétního datasetu. [FMLIST](https://www.fmlist.org/ul_login.php) · [EiBi](https://www.eibispace.de/)

```sh
python scripts/dx_database.py fm tests/fixtures/dx/fm.csv dx-fm.atdx --source-date 2026-12-17 --coverage "Synthetic CZ/DE"
python scripts/dx_database.py sw tests/fixtures/dx/sw.csv dx-sw.atdx --source-date 2026-12-17 --coverage "Synthetic SW"
```

Vstup je UTF‑8. Frekvence zapisujte jako jejich celé hodnoty v Hz, PI v hexadecimálním tvaru a ERP ve wattech. Souřadnice jsou v desetinných stupních. Pokud skutečné souřadnice neznáte, nechte obě kolonky prázdné. Pro AM/SW zapisujte časy `HH:MM` s koncem `24:00` u vysílání do půlnoci. Dny `Mo Tu We Th Fr Sa Su` oddělte mezerami, prázdná kolonka značí každý den. U vysílání přes půlnoc uveďte den začátku. Volby `--valid-from` a `--valid-until` omezí platnost sezóny.

Hotový soubor nahrajte v odpovídající části webové stránky **DX**. Přijímač po dokončení přenosu ověří formát, index a CRC, potom vymění databázi. Zkontrolujte výsledek obnovením stránky. Během dekódování se kontrola odloží. Pro výměnu ponechte místo pro obě verze databáze a 64 KiB volné rezervy. Při USB obnově můžete soubory `dx-fm.atdx` a `dx-sw.atdx` přidat do obrazu LittleFS podle [návodu migrace](RECOVERY.md). Starší plán `schedules.bin` se dál používá v původním režimu Schedule.

## FT8 a RX log

Ve spuštěném dekodéru FT8 otáčením vyberte výsledek. Řádek pod zprávou ukáže přenesený lokátor, dostupnou vzdálenost, azimut a odhad RF podle USB či LSB. Audio offset zůstává u SNR a DT. Podržením enkodéru na 2 sekundy postupně přepnete spektrum, radar a mapu světa. Radar a mapa ukazují středy lokátorů z posledních přijatých zpráv. Dekódování běží i při zobrazení mapy.

V **Settings → RX DX log** podržením zaznamenejte právě slyšený signál. Pokud jste kandidáta na stejné frekvenci ručně vybrali ve **Station Info** a výběr je stále platný, CSV uvede jeho ID jako ruční přiřazení. Na webové stránce **DX** lze zapnout automatické ukládání dekódovaných FT8 volacích znaků a stáhnout CSV. Prázdný UTC označuje nesynchronizovaný čas. Log zaznamenává příjem.

Limit je 192 KiB. Automatické záznamy zůstávají ve frontě, která se zapisuje v dávkách po skončení příjmu dekodérem. Fronta má 48 míst, stav i zahozené položky ukazuje panel. Při výpadku napájení může fronta zmizet. Pro smazání exportujte log a na webu potvrďte volbu textem **CLEAR**.

## ETM

V **Settings → ETM** podržením spusťte scan aktuálního pásma FM nebo AM. Použije nastavený krok se zohledněním rastru tuneru a velikosti pásma. Prah RSSI je alespoň 12 a lze jej zvednout nastavením squelche. Minimální SNR je 4 dB. Otočením nebo kliknutím během scanu jej přerušíte. Po skončení se vrátí původní naladění. Otáčením vyberte z nejvýše 64 změřených výsledků a kliknutím na vybraný výsledek přelaďte. K uložení použijte běžné paměti stanic. Položka **Click: back** vrací nastavení. Čas u seznamu je okamžik spuštění scanu v UTC.

## Počasí a HF podmínky

**Settings → Weather** otevře samostatnou obrazovku s aktuálním počasím, směrem a nárazy větru, tlakem, 24hodinovým grafem a třídenní předpovědí. Žlutá čára ukazuje teplotu, modré sloupce množství srážek. Graf používá UTC. Podržením na 0,5 až 2 sekundy spustíte jednorázový dotaz. Vyžaduje uloženou polohu, připojenou Wi‑Fi a platný čas pro HTTPS. Data poskytuje Open‑Meteo. Veřejný endpoint je určen pro nekomerční využití, data jsou pod CC BY 4.0. [Dokumentace Open‑Meteo](https://open-meteo.com/en/docs) · [Podmínky](https://open-meteo.com/en/terms) · [Licence dat](https://open-meteo.com/en/license)

**Settings → HF conditions** má pět stránek. Otočením přepínáte stránky, kliknutím se vrátíte. Podržením na 0,5 až 2 sekundy spustíte nebo zrušíte aktualizaci. Ve webovém **DX** lze zapnout automatickou aktualizaci během otevřené HF obrazovky a nastavit interval 15 až 240 minut. Nabídka předvyplňuje 60 minut. Aktualizace je z výroby vypnutá a používá stávající připojení Wi‑Fi a platný UTC.

- **HF Overview** ukazuje SFI, denní planetární A a desetinný Kp s UTC a stářím měření. Tabulka 160 až 10 m ukazuje `UNKNOWN`, protože přijímač nemá ověřený model pro konkrétní trasu. [VOACAP Online](https://www.voacap.com/)
- **Greyline** vypočítává den, občanský soumrak a noc z UTC. Žlutý bod ukazuje podsluneční bod. S uloženou polohou se zobrazuje stav Slunce a přibližný čas do východu nebo západu. Stisk s otočením přepne dvojnásobný výřez kolem vlastní polohy. Bez platného UTC zůstane mapa. Výsledek platí pro idealizovaný horizont. [Rovnice NOAA](https://gml.noaa.gov/grad/solcalc/solareqns.PDF)
- **Solar History** zobrazuje sedm dní SFI a planetárního A a posledních 24 hodin Kp. Čáry se přerušují v chybějících intervalech. Pokud doplňkový zdroj nedorazí, k dispozici zůstávají platná dřívější měření a hodnoty WWV.
- **Band Activity** používá stejné typované výsledky FT8 jako DX log. Stisk s otočením mění pásmo. Tabulka ukazuje příjem za 15 minut, 60 minut a 24 hodin, s počtem značek, dekódů, orientačním SNR a dobou sledování. Vzdálenost je ze středu přeneseného lokátoru. Měření bez UTC je uvedeno zvlášť. Historie začíná po zapnutí přijímače a má horní limit. Výsledky posledního ETM scanu se zobrazují odděleně. Nulový počet dekódů popisuje jen sledovaný příjem.
- **Space Weather** ukazuje SSN, rychlost protonů, Bz GSM, rentgenovou třídu GOES a pozorované R/S/G. Každý údaj má vlastní UTC a stav stáří. `--` znamená chybějící hodnotu, pozorovaný stupeň nula je platný údaj. [Význam stupnic NOAA](https://www.swpc.noaa.gov/noaa-scales-explanation)

Offline se používá poslední platná odpověď. Přijímač odděleně ukazuje čas stažení a čas měření. Podrobné textové výstrahy, MUF, foF2 a D‑RAP se v této verzi nezobrazují.

### Zdroje NOAA SWPC

| Zdroj | Zpracovaný obsah | Hranice označení starých dat |
| --- | --- | --- |
| [WWV](https://services.swpc.noaa.gov/text/wwv.txt) | Denní F10.7 v sfu a planetární A. Desetinný odhad Kp s časem UTC. | SFI a A po 72 h, Kp po 6 h |
| [Denní sluneční indexy](https://services.swpc.noaa.gov/text/daily-solar-indices.txt) a [geomagnetické indexy](https://services.swpc.noaa.gov/text/daily-geomagnetic-indices.txt) | Denní řádky s datem UTC. F10.7, počet skvrn a odhad planetárního A. | SSN po 72 h |
| [Planetární Kp](https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json) | `time_tag`, `Kp`, `station_count`. Čas označuje tříhodinový interval. Hlášení bez měřicích stanic se vynechávají. | Graf za 24 h |
| [Vítr](https://services.swpc.noaa.gov/products/summary/solar-wind-speed.json) a [Bz](https://services.swpc.noaa.gov/products/summary/solar-wind-mag-field.json) | `proton_speed` v km/s a `bz_gsm` v nT, každý s časem zdroje. | 30 min |
| [GOES X-ray](https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json) | `current_class` a `time_tag`, například třída B1.5. | 60 min |
| [R/S/G](https://services.swpc.noaa.gov/products/noaa-scales.json) | Pozorovaná položka `0` s UTC a stupni R, S a G. Ostatní položky jsou předpovědi nebo historické souhrny mimo tuto obrazovku. | 60 min |

NOAA/NWS poskytuje vlastní veřejná data jako public domain, pokud u produktu není uvedeno jinak. [Podmínky NOAA/NWS](https://www.weather.gov/disclaimer)

Pobřeží pro detail mapy lze znovu připravit z [připnutého Natural Earth 1:110m](https://github.com/nvkelso/natural-earth-vector/blob/v5.1.2/geojson/ne_110m_land.geojson) příkazem `python scripts/dx_world.py ne_110m_land.geojson ats-mini/DxWorldCoast.h`. Sestavení ve VS Code používá hotový podklad.
