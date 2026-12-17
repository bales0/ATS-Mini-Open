# Příjem a nástroje DX

## Stanice a radar

Otevřete **Menu → Settings → Station Info** na naladěné frekvenci. V FM se zobrazí databázové záznamy pro skutečný kanál tuneru. Stabilní PI dává přednost shodě RDS a při shodě se zohlední dostupná vzdálenost nebo ERP. PS se zobrazuje samostatně. V režimech AM/SW panel používá frekvenci v Hz a vysílací čas podle UTC. Bez platného času nebo mimo platnost databáze ukáže všechny záznamy na frekvenci a stav času či sezóny.

Otáčením procházíte kandidáty. Podržením přepnete seznam a radar. Radar má sever nahoře a okraj 500 km pro FM nebo 10 000 km pro AM/SW. Krajní bod může ležet dál. Body s chybějící polohou zůstávají dostupné v seznamu. Shoda RDS včetně sdíleného PI označuje kandidáta. U AM/SW vzdálenost udává geometrii k vysílači.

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

Ve spuštěném dekodéru FT8 otáčením vyberte výsledek. Řádek pod zprávou ukáže přenesený lokátor, dostupnou vzdálenost, azimut a odhad RF podle USB či LSB. Audio offset zůstává u SNR a DT. Podržením enkodéru na 2 sekundy otevřete či zavřete radar posledních výsledků. Ukazuje středy lokátorů z přijatých zpráv. Při kolizi bodů použijte seznam výsledků.

V **Settings → RX DX log** podržením zaznamenejte právě slyšený signál. Pokud jste kandidáta na stejné frekvenci ručně vybrali ve **Station Info** a výběr je stále platný, CSV uvede jeho ID jako ruční přiřazení. Na webové stránce **DX** lze zapnout automatické ukládání dekódovaných FT8 volacích znaků a stáhnout CSV. Prázdný UTC označuje nesynchronizovaný čas. Log zaznamenává příjem.

Limit je 192 KiB. Automatické záznamy zůstávají ve frontě, která se zapisuje v dávkách po skončení příjmu dekodérem. Fronta má 48 míst, stav i zahozené položky ukazuje panel. Při výpadku napájení může fronta zmizet. Pro smazání exportujte log a na webu potvrďte volbu textem **CLEAR**.

## ETM

V **Settings → ETM** podržením spusťte scan aktuálního pásma FM nebo AM. Použije nastavený krok se zohledněním rastru tuneru a velikosti pásma. Prah RSSI je alespoň 12 a lze jej zvednout nastavením squelche. Minimální SNR je 4 dB. Otočením nebo kliknutím během scanu jej přerušíte. Po skončení se vrátí původní naladění. Otáčením vyberte z nejvýše 64 změřených výsledků a kliknutím na vybraný výsledek přelaďte. K uložení použijte běžné paměti stanic. Položka **Click: back** vrací nastavení. Čas u seznamu je okamžik spuštění scanu v UTC.

## Počasí a HF podmínky

**Settings → Weather** ukazuje aktuální teplotu, srážky a vítr a třídenní rozsah teplot s pravděpodobností srážek. Podržením spustíte jednorázový dotaz. Vyžaduje uloženou polohu, připojenou Wi‑Fi a platný čas pro HTTPS. Data poskytuje Open‑Meteo. Veřejný endpoint je určen pro nekomerční využití, data jsou pod CC BY 4.0. [Dokumentace Open‑Meteo](https://open-meteo.com/en/docs) · [Podmínky](https://open-meteo.com/en/terms) · [Licence dat](https://open-meteo.com/en/license)

**Settings → HF conditions** stejně aktualizuje SFI, odhad planetárního A a Kp ze zprávy NOAA SWPC WWV. Panel zobrazuje časy měření a čas stažení. Počasí i HF používají poslední ověřenou odpověď i offline. Stáří se vyhodnocuje s platným časem. [NOAA SWPC WWV](https://services.swpc.noaa.gov/text/wwv.txt)
