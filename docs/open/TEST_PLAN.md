# Plán zkoušek

## Host a CI

1. Sestavit STOCK N8R2 a N16R8 plus samostatný probe pro obě paměti. Uložit logy, ELF/map, app bin a zapsat obsazenou statickou RAM. Ověřit hlavičku flash a shodu obou partition CSV.
2. Spustit upstream `make -C ats-mini test` nebo Windows skript. Úspěch jsou všechny případy parserů Adhoc, Kenwood, FM‑DX a obecného parseru. Spustit host FFT testy a ověřit správné zpracování neplatného vstupu.
3. Sestavit host dekodéry. Porovnat FT8, FT4, FT2 a WSPR s referenčními daty. U textových režimů ověřit přesný text, ticho a chybný WAV. U obrazů zkontrolovat rozměry, vzorové pixely, VIS nebo phasing a neúplný signál. [Výsledky](DSP_REFERENCE.md#dekódování-na-pc)
4. U budoucích dekodérů porovnat s referenčním SW. V tabulce uložit počet správných/chybných výsledků, frekvenční chybu, DT, čas, peak CPU/paměti a reprodukovatelné vstupy.
5. Přehrát syntetický přenos `PCM1` s referenčním CW do host zapisovače. Ověřit shodu WAV po vzorcích a očekávaný text v existujícím dekodéru. Při chybné délce, CRC, hlavičce nebo chybě ADC nesmí vzniknout výstupní WAV. U FT plánovače ověřit hranice všech tří period a odmítnutí časového skoku před příkazem.
6. Sestavit pro oba typy paměti univerzální firmware a pevné profily ADC1_MOD a STOCK. Porovnat jejich velikost, tabulky oddílů a oddělené generace OTA. V host DSP posunout CW, RTTY a PSK31 přes hranici překryvných oken a porovnat spojený text. U FT4 ověřit pokles odhadu SNR při přidávání referenčního šumu.

## Fyzický hardware

Všechny níže uvedené zkoušky jsou `NOT RUN – hardware required`. Evidujte datum, commit, modul, revizi, konkrétní nastavení, přístroje, naměřené hodnoty, log a PASS/FAIL.

| ID | Postup | Očekávaný výsledek |
| --- | --- | --- |
| STOCK‑1 | Boot z obou profilů, zapsat flash/PSRAM, LCD a ovládání. Úsporný režim a restart. | Správně rozpoznaná paměť a LCD, enkodér funguje i po probuzení. |
| RF‑1 | Známá FM stanice, AM referenční signál, SSB výměna USB/LSB na stejné referenci. Vyzkoušet AGC, BFO, bandwidth, squelch a seek/cancel. | Reprodukovatelná frekvence a známé RDS, žádná změna po restartu či přerušení skenu mimo očekávané chování. |
| DATA‑1 | Uložit paměť a nastavení, export/import, ověřit restart. Odeslat CAT příkazy přes USB, BLE a LAN. | Stav se obnoví, potvrzené příkazy mění stejný stav z každého rozhraní. |
| HW‑1 | Na V4 a V4B zmapovat pájecí body a dělič podle [návodu](HARDWARE.md). Proměřit oba napájecí zdroje, reverzibilitu a izolaci větví. | GPIO4 vede pouze k vybranému audio kanálu. GPIO12 má původní dělič a filtr. |
| ADC‑1 | Měřit vstup bez ADC a s ADC, včetně silného FM, ticha a referenčního tónu. Porovnat DC, rozkmit, čas, šum a citlivost příjmu. | Žádné překročení limitů, okna bez chyb, změřit rezervu a doložit aliasing podle stimulus. |
| ADC‑2 | Opakovat s Wi‑Fi off, AP idle a s připojeným a aktivním klientem. Srovnat počty timeoutů a chování při spouštění AP. | Záznam letmých i trvalých ztrát je explicitní. Stabilní stav se samostatně vyhodnotí. |
| PCM‑1 | Opakovaně zaznamenat přes USB referenční klíčovaný tón 700 Hz s Wi‑Fi off i s aktivním AP na N8R2 a N16R8. Zopakovat po odpojení USB během přenosu. | WAV má 720 000 vzorků, text CW odpovídá referenci, měření doloží přesnost frekvence a clipping. Přerušený přenos nevytvoří WAV. Další záznam po připojení funguje a neubývá volné PSRAM. |
| PCM‑2 | Použít synchronizované PC a referenční audio FT s časově známým začátkem. Spustit `--align-ft` pro každý FT režim na obou variantách. | Změřený posun referenčního signálu v WAV zachytí skutečné zpoždění USB a ADC. Záznam obsahuje rámec a dekodér vrátí jeho text. |
| P1‑HW | Na neupraveném V4/V4B spustit univerzální build s prázdným NVS, ověřit poslech, napětí a menu. Na proměřeném ADC1_MOD vybrat zapojení, zkusit změnu přerušit, poté ji potvrdit a zopakovat odpojení napájení. Ověřit kalibrace napětí v obou zapojeních a referenční FT2 a RTTY DWD. | STOCK má správné napětí a ukrytý digitální panel. ADC1_MOD přetrvá výpadek napájení, zpřístupní dekodéry a měří baterii na GPIO12. |
| P1‑WEFAX | Na obou ADC1_MOD profilech přehrát známý WEFAX s fázováním i bez něj. Vyzkoušet obrácenou polaritu, korekci sklonu, ruční ukončení a limit 1 200 řádků. Zopakovat s Wi‑Fi a přeladěním během příjmu. | Správné odstíny a pořadí řádků, průběžný náhled a BMP o šířce 576 pixelů. Přerušený obraz se neexportuje a automatický režim znovu čeká na fázování. |
| P1‑SSTV | Na obou ADC1_MOD profilech přehrát všech pět formátů od VIS i s ruční volbou uprostřed snímku. Vložit výpadky 0,1 až 15 s, přeladit, zkusit neplatnou paritu a stáhnout BMP během dalšího příjmu. | Správné rozměry a barvy, navázání bez posunu řádků. Částečný export je označený a chybějící řádky jsou zřetelné. Změřit rychlost, mezery a volnou paměť. |
| P1‑NAV | Pustit referenční NAVTEX do ADC1_MOD. Posunout začátek tak, aby hlavička, přepnutí číslic a konec zprávy protínaly hranice zvukových oken. Zopakovat s obrácenou polaritou, po přeladění uprostřed zprávy a s filtrem stanice a typu. | Text souhlasí s referencí, znaky na hranicích se nevkládají dvakrát, rozpracovaný příjem se po přeladění zahodí a vybrané zprávy se objeví v historii i TSV. |
| P0‑1 | Na obou ADC1_MOD profilech přehrát FT8/FT4/FT2 s UTC i po studeném startu bez Wi‑Fi. Posouvat fázi signálu přes hranice vyhledávacích bloků, měnit čas, přelaďovat a ověřit všechny tři hloubky včetně frekvenčního driftu. Ověřit CW, RTTY a PSK přes více oken a DTMF s opakováním znaku. | AUTO a SIGNAL přijímají bez hodin, režim UTC čeká. Skok hodin sám nezpůsobí výpadek ADC. Výsledky bez UTC mají monotónní čas. Změřit počet správných a chybných zpráv, DT, SNR a čas zpracování. |
| PCM‑3 | V hlavním ADC1_MOD firmwaru pořídit současně s dekódováním záznam 1 a 15 s, porovnat WAV a JSON, poté záznam přerušit přeladěním. Zopakovat na obou variantách při aktivním webovém klientu. | Soubory mají shodné ID, počet vzorků a CRC. Přerušený WAV a JSON jsou zkrácené na stejnou délku. Sledovat mezery, rezervu interní RAM a největší volný blok PSRAM. |
| P0‑2 | Zatížit FT8 během příjmu při zapnuté Wi‑Fi a obnovování TFT, poté opakovat start a stop všech módů. Zaznamenat počty mezer, přeskočených oken, nejdelší dobu zpracování a rezervu zásobníků. | Změřit, zda se dekódování vejde do rytmu slotů na obou variantách. Při neudržení rytmu musí růst počitadlo přeskočených oken. V režimu bez dekodéru se uvolní pracovní paměť. |
| BATT‑1 | Porovnat výpis raw/mV s multimetrem v několika bodech a při USB, Wi‑Fi a baterii. Zopakovat s timeouty. | Odpovídá převodu konkrétního děliče, neplatná okna mají označení stavu. |
| MUTE‑1 | Změřit signál před vazebním C, na jacku a reproduktoru při clampu, AMP_EN a mute čipu. | Zaznamenané řízení obou poslechových větví a ověřená možnost samostatného odběru. |
| STRESS‑1 | 24 h reprezentativního provozu, opakovaný start/stop, přepínání Wi‑Fi a přeladění. | Bez watchdog resetu, zhoršení citlivosti, růstu spotřeby paměti či nehlášených výpadků. |
| REC‑1 | V laboratorním cyklu zkontrolovat zálohu, boot režim a obnovu původního obrazu i HW. | Obnovený boot, zachovaná data a původní funkce po návratu. |
