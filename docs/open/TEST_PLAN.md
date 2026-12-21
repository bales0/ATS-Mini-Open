# Plán zkoušek

## Host a CI

1. Sestavit STOCK N8R2 a N16R8 plus samostatný probe pro obě paměti. Uložit logy, ELF/map, app bin a zapsat obsazenou statickou RAM. Ověřit hlavičku flash a shodu obou partition CSV.
2. Spustit upstream `make -C ats-mini test` nebo Windows skript. Úspěch jsou všechny případy parserů Adhoc, Kenwood, FM‑DX a obecného parseru. Spustit host FFT testy a ověřit správné zpracování neplatného vstupu.
3. Sestavit host dekodéry. Porovnat FT8, FT4, FT2 a WSPR s referenčními daty. U textových režimů ověřit přesný text, ticho a chybný WAV. U obrazů zkontrolovat rozměry, vzorové pixely, VIS nebo phasing a neúplný signál. [Výsledky](DSP_REFERENCE.md#dekódování-na-pc)
4. U budoucích dekodérů porovnat s referenčním SW. V tabulce uložit počet správných/chybných výsledků, frekvenční chybu, DT, čas, peak CPU/paměti a reprodukovatelné vstupy.
5. Přehrát syntetický přenos `PCM1` s referenčním CW do host zapisovače. Ověřit shodu WAV po vzorcích a očekávaný text v existujícím dekodéru. Při chybné délce, CRC, hlavičce nebo chybě ADC nesmí vzniknout výstupní WAV. U FT plánovače ověřit hranice všech tří period a odmítnutí časového skoku před příkazem.
6. Sestavit pro oba typy paměti univerzální firmware a pevné profily ADC1_MOD a STOCK. Porovnat jejich velikost a tabulky oddílů. V host DSP posunout PSK přes hranici překryvných oken. U stavového CW a RTTY změnit velikost bloků a přidat hranici epochy. Ověřit čistý text, zdvihy DWD 85 a 450 Hz a prázdný výstup na šumu. U FT4 ověřit pokles odhadu SNR při přidávání referenčního šumu.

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
| P1‑WEFAX | Na obou ADC1_MOD profilech přehrát známý WEFAX s fázováním i bez něj. Vyzkoušet obrácenou polaritu, korekci sklonu, AUTO DEEP při výpadku, ruční ukončení a limit 1 200 řádků. Zopakovat s Wi‑Fi a přeladěním během příjmu. | Správné odstíny a pořadí řádků, průběžná indikace a BMP o šířce 576 pixelů. Přerušení uloží částečný BMP. Limit označí ořez a automatický režim znovu čeká na fázování. |
| P1‑SSTV | Na obou ADC1_MOD profilech přehrát devět formátů s VIS i při vstupu do rozběhnutého snímku. Zkusit posuny ±50, ±100 a ±180 Hz, chybnou paritu, chybějící synchronizaci 1/2/4/8/12 řádků, chybějící obrazové tóny a přeladění. U slabého Robot 36 porovnat jas a barvy v NORMAL a AUTO DEEP na baterii i USB. Stáhnout PD290 během dalšího příjmu. | Správné rozměry a barvy. Při ztrátě chrominance zůstane důvěryhodný jas viditelný. Panel označí šedou náhradu a částečný export. Změřit dobu opravy, ztráty, zásobník dekodéru a největší volný blok PSRAM. |
| P1‑NAV | Pustit referenční NAVTEX do ADC1_MOD. Posunout začátek tak, aby hlavička, přepnutí číslic a konec zprávy protínaly hranice zvukových oken. Zopakovat s obrácenou polaritou, po přeladění uprostřed zprávy a s filtrem stanice a typu. | Text souhlasí s referencí, znaky na hranicích se nevkládají dvakrát, rozpracovaný příjem se po přeladění zahodí a vybrané zprávy se objeví v historii i TSV. |
| P0‑1 | Na obou ADC1_MOD profilech přehrát FT8/FT4/FT2 s UTC i po studeném startu bez Wi‑Fi. Posouvat fázi signálu přes hranice vyhledávacích bloků, měnit čas, přelaďovat a ověřit všechny tři hloubky včetně frekvenčního driftu. Ověřit CW, RTTY a PSK přes více oken a DTMF s opakováním znaku. | AUTO a SIGNAL přijímají bez hodin, režim UTC čeká. Skok hodin sám nezpůsobí výpadek ADC. Výsledky bez UTC mají monotónní čas. Změřit počet správných a chybných zpráv, DT, SNR a čas zpracování. |
| PCM‑3 | V hlavním ADC1_MOD firmwaru pořídit současně s dekódováním záznam 1 a 15 s, porovnat WAV a JSON, poté záznam přerušit přeladěním. Zopakovat na obou variantách při aktivním webovém klientu. | Soubory mají shodné ID, počet vzorků a CRC. Přerušený WAV a JSON jsou zkrácené na stejnou délku. Sledovat mezery, rezervu interní RAM a největší volný blok PSRAM. |
| PCM‑4 | Přehrát referenční signál s Wi-Fi vypnutou a se souběžným WAV a webovým klientem. Při dlouhém příjmu odečíst `/digital.json`, přeladit, změnit BFO a ověřit návrat. Zopakovat se změnou UTC během příjmu. | Přeladění i BFO mění epochu. Změna UTC ponechá PCM i snímek souvislý. Při měřitelném přetížení samotného dekodéru roste čítač DSP a ADC zůstává beze změny. Porovnat odhad ADC proti známému tónu, rezervy zásobníků a počet překročených lhůt. |
| DEEP‑1 | Přehrát stejné FT WAV v NORMAL a AUTO DEEP, i s Wi-Fi a 15s WAV. Během pokusu přeladit, změnit UTC a zastavit nebo přepnout režim. Sledovat `/digital.json` a rezervu PSRAM na obou variantách. | Živé výsledky a záznam pokračují při přetížení. Po změně epochy se staré výsledky neobjeví. Při uvolnění historie pro WAV se `pcm_history_available` změní na `false` a pokusy ze spektrálních dat pokračují. Zaznamenat zpřesněné frekvence, důvody přeskočení a časovou režii. |
| RX‑1 | Přehrát FT WAV, samotný nosný tón, SSTV VIS a WEFAX fázování. Poté přeladit, ztlumit zdroj signálu a přepnout režim. | FT synchronizace, VIS a fázování se zobrazí před výsledkem. Tónové indikátory CW, PSK a FSK se odlišují od dekódovaných dat. Stará indikace po přeladění zhasne. |
| P1‑WSPR | Na obou ADC1_MOD profilech přehrát dvě navazující relace WSPR. Zopakovat s Wi‑Fi, bez UTC a s přeladěním během rámce. Změřit při 80/160/240 MHz počty výpadků, odezvu indikace, nejdelší řez DSP a volný blok PSRAM. | Obě relace mají výsledek, přeladění zruší rozpracovaný rámec. Volba SIGNAL zobrazí relativní výsledek. Změřit pokles počtu zpráv a vypršení vyhledávání podle `/digital.json`. |
| P1‑Packet | Přehrát známé Bell 202 audio na obou variantách ADC1_MOD. Ověřit odezvu displeje během preambule, platný a chybný FCS, dva navazující rámce a přeladění uvnitř rámce. Změřit průchod tónů 1 200/2 200 Hz přes audio filtry FM, AM a SSB a přečíst `/packets.tsv` při aktivní Wi‑Fi. | Synchronizace je vidět během delšího rámce. Na displeji a v TSV se objeví pouze úplné platné rámce. Přeladění ukončí rozpracovaný rámec. |
| P2‑R7 | Přehrát známé WAV vybraných režimů JS8, JT9, JT65, FST4, FST4W, MFSK, Olivia, DominoEX, MT63 a JTTY. Změřit odezvu indikace, nejdelší blok, rezervu PSRAM a ztráty při současném webovém exportu. | Při výpadku PCM se obnoví synchronizace. Na obou deskách souhlasí text a výstup TSV v předepsaném rozsahu. |
| P1‑HELL/PSK250 | Na obou profilech ADC1_MOD přehrát známý rastr a text BPSK250. Vyzkoušet nosnou bez modulace, přeladění a stažení BMP během příjmu. | Feld Hell kreslí čitelný dvojitý rastr a indikace reaguje na časované pulzy. PSK250 dekóduje text přes hranice bloků. BMP obsahuje poslední sloupce a souběh s Wi-Fi nemění pořadí příjmu. |
| IMAGE‑1 | Přehrát Robot 72, PD120/180/290 a referenční WEFAX včetně APT. Současně stáhnout předchozí obraz a zkusit přerušení příjmu. | Ověřit rozměry a barvy BMP, úsporný výstup PD při nedostatku PSRAM a částečný BMP po přerušení. Koncová sekvence APT se ve výsledném faxu neobjeví. |
| P0‑2 | Zatížit FT8 během příjmu při zapnuté Wi‑Fi a obnovování TFT, poté opakovat start a stop všech módů. Zaznamenat počty mezer, přeskočených oken, nejdelší dobu zpracování a rezervu zásobníků. | Změřit, zda se dekódování vejde do rytmu slotů na obou variantách. Při neudržení rytmu musí růst počitadlo přeskočených oken. V režimu bez dekodéru se uvolní pracovní paměť. |
| BATT‑1 | Porovnat výpis raw/mV s multimetrem v několika bodech a při USB, Wi‑Fi a baterii. Zopakovat s timeouty. | Odpovídá převodu konkrétního děliče, neplatná okna mají označení stavu. |
| MUTE‑1 | Změřit signál před vazebním C, na jacku a reproduktoru při clampu, AMP_EN a mute čipu. | Zaznamenané řízení obou poslechových větví a ověřená možnost samostatného odběru. |
| STRESS‑1 | 24 h reprezentativního provozu, opakovaný start/stop, přepínání Wi‑Fi a přeladění. | Bez watchdog resetu, zhoršení citlivosti, růstu spotřeby paměti či nehlášených výpadků. |
| REC‑1 | V laboratorním cyklu zkontrolovat zálohu, boot režim a obnovu původního obrazu i HW. | Obnovený boot, zachovaná data a původní funkce po návratu. |

## Host přejímka CW

`tests/host/radio_replay.py --suite cw` porovnává spojitý dekodér s oknovým. Parametr `--slot-decoder` přijímá uložený výchozí dekodér. Parametr `--cw-reference` ukazuje na složku s W1AW PCM a přepisy. Připravené výřezy lze předat přes `--cw-radio-pcm` a `--cw-rtty-pcm`.

```powershell
ffmpeg -v error -i tests/fixtures/radio/CW/last_500khz_cw.wav -t 60 -ac 1 -ar 12000 -f s16le build/cw-live/last_500khz_cw-60s.pcm
ffmpeg -v error -i tests/fixtures/radio/RTTY_DWD/rtty_lw_50_85.wav -t 20 -ac 1 -ar 12000 -f s16le build/cw-live/rtty-negative-20s.pcm
python tests/host/radio_replay.py --suite cw --decoder build/cw-live/current/ats-ft8-pcm.exe --slot-decoder build/cw-live/baseline/ats-ft8-pcm.exe --cw-reference build/r5-a6e0bce9/reference --cw-radio-pcm build/cw-live/last_500khz_cw-60s.pcm --cw-rtty-pcm build/cw-live/rtty-negative-20s.pcm --out build/cw-live/results
```

V `cw-results.json` je SHA-256 každého společného PCM vstupu, výsledek obou dekodérů, počet editací a u shodného syntetického textu latence vůči skutečnému konci značky. `last_500khz_cw.wav` vyhodnocujte podle čitelnosti, dokud není k dispozici ověřený přepis konkrétního výřezu.

Pro porovnání **NORMAL / AUTO DEEP** spusťte `tests/host/radio_replay.py --suite cw-deep`. Parametr `--cw-step1` přijímá uložený dekodér z kroku 1. Soubor `cw-deep-results.json` uvádí užitečné, škodlivé a neutrální náhrady, dotčené PCM vzorky, latenci a zkoušky nedostupné historie.

Nezávislou akvizici ověřuje `tests/host/radio_replay.py --decoder <ats-ft8-pcm> --out build/cw-acquire --suite cw-acquire`. Volitelný parametr `--cw-rtty-pcm` přidá skutečný záznam RTTY. Sada pokrývá slabé zprávy bez výstupu NORMAL, frekvenční okraje, ruční i automatickou rychlost do 60 WPM, krátké texty, drift, šum a nosnou. Výsledky včetně hashů PCM a CER jsou v `cw-acquire-results.json`. Volba `--suite cw --cw-wide` prověří rozšířené pásmo NORMAL.

Na N8R2 a N16R8 ověřte CW v USB nebo LSB. Při souběhu s Wi-Fi si uložte výpis `/digital.json` před zkouškou a po pěti minutách slabého příjmu. Sledujte přírůstky mezer ADC, zahozených bloků a timeoutů. Změňte SSB filtr z 3 kHz na 500 Hz při ručním tónu nad 500 Hz a ověřte, že se po rozšíření filtru obnoví jeho příjem. Přelaďte ovladačem uprostřed dávky a ověřte, že do nové relace nepřibydou znaky z původního naladění.

Vícekanálový replay spustíte přes `tests/host/radio_replay.py --decoder <ats-ft8-pcm> --out build/cw-acquire-x3 --suite cw-acquire-x3`. Parametr `--cw-rtty-pcm` přidá skutečný záznam RTTY. Při zkoušce na rádii začněte na N8R2 s 2 MiB PSRAM. Spusťte Auto x3 DEEP, porovnejte tři barvy s čísly kanálů v `/digital.tsv` a při změně naladění sledujte generace stanic v `/digital.json`. Během slabého příjmu ověřte ovladač a odezvu webu a po deseti minutách znovu odečtěte čítače ADC a timeoutů.

Při zkoušce AUTO DEEP na přijímači sledujte i vytížený průběžný příjem. Po vypršení času na opravu má přijímač zobrazit původní znak a zachovat pořadí následujícího textu. Počet vypršených oprav je v diagnostice dekodéru.

```powershell
python tests/host/radio_replay.py --suite cw-deep --decoder build/cw-live/current/ats-ft8-pcm.exe --cw-step1 build/cw-live/step1/ats-ft8-pcm.exe --cw-radio-pcm build/cw-live/last_500khz_cw-60s.pcm --out build/cw-live/step2-results
```

Na V4/V4B přehrajte stejnou CW předlohu na N8R2 a N16R8 v zapojení ADC1_MOD při 80 MHz. Ověřte ruční i automatický tón, sousední nosnou, přeladění uprostřed znaku a souběh s Wi‑Fi a 15sekundovým záznamem WAV. Zapište ztráty bloků, nejvyšší zaplnění fronty, maximální čas dekódování, rezervu zásobníku a největší volný blok interní paměti a PSRAM. Po odchodu z panelu ověřte obnovu běžného poslechu.
