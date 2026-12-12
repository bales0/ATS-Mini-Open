# Architektura

## Současná struktura

`ats-mini/` má původní vstupní bod, RF ovladač, patch, display a persistentní formáty. Oba STOCK profily používají tento stejný firmware. `hardware/adc1_probe/` je samostatný Arduino sketch. Zpracovává ADC1 DMA a ADC2 oneshot v jednom měřicím programu, inicializuje omezený FM příjem a umožňuje reprodukovat RF a Wi‑Fi podmínky na pracovním stole. `tests/host/` obsahuje test nezávislý na firmware s referenční FFT nad WAV vstupem.

`dsp/ft8/` obsahuje dekodéry nezávislé na I/O. Přijímač je sestavuje přes lokální knihovnu `dsp/AtsOpenDsp` ze stejných zdrojů jako host. `ats-mini/DigitalEngine.cpp` vlastní ADC1 DMA, filtr DC a FIR decimaci 48 → 12 kHz. Úloha dekodéru převezme dokončené okno z omezené fronty. ADC mezitím pokračuje. Přeladění nebo mezera ve vstupu začnou novou epochu, změna UTC ovlivní jen časové přiřazení. Výsledky i waterfall mají omezenou historii a displej i web čtou jejich snímek.

FT8, FT4 a FT2 přijímají průběžné PCM a používají dostupný UTC pro přiřazení výsledku ke slotu. CW, RTTY a PSK31 analyzují překryvné bloky a z každého vydávají jen znaky ze své časové oblasti. Textové a obrazové host dekodéry přijímají `AudioView` nad WAV a host adaptér volá i externí WSPR. Měřicí sketch umí samostatně poslat 15sekundový záznam po USB. [Záznam WAV přes USB](AUDIO_ADC.md#záznam-wav-přes-usb)

## Audio cesta a řízení rádia

```text
V4/V4B HAL ── ADC ADC1/ADC2 ── bloky raw PCM + stav času
                                      │
                                      ▼
                        DC filtr, decimace, měření
                          ├── jeden aktivní dekodér
                          ├── audio FFT a waterfall
                          └── volitelné USB/LAN sink

TFT, web, USB, BLE ── příkazy ── vlastník RF ── Si4732/I²C
                             └── audio politika, ADC a RF koordinace
```

Vlastnictví GPIO4 určuje pevný profil nebo uložená volba načtená při startu univerzálního firmwaru. V ADC1_MOD patří audiu a GPIO12 baterii. Analogové piny v digitálním profilu vyžadují paralelní displej V4/V4B. Hlavní úloha přijímače spravuje příkazy I²C, ladění, ruční mute, squelch a stav záznamu. Úlohy ADC a DSP pracují s audiem bez příkazů do čipu Si4732.

Čas v PCM okně vychází z počtu vzorků a z vazby DMA na monotónní hodiny. Index PCM roste po dobu příjmu. Při ztrátě vstupu označí mezeru nová epocha, čítač zahrnuje jen vytvořené vzorky. Podle režimu jsou v PSRAM dva nebo osm PCM bufferů. DMA pool zůstává v interní paměti. Při vynechání bloku dekodér zjistí mezeru podle indexu. FFT a záznam mezitím pokračují. Na obou deskách zbývá změřit čas zpracování, vzorkovací drift, ztráty a největší volný blok paměti.

SSTV zachová časovou osu při krátké mezeře známé délky uvnitř jedné epochy. Při nové epoše uloží přijatou část obrazu. AUTO DEEP sdílí osmivteřinovou PCM historii a v době volné živé fronty může opravit řádek nebo dvojřádek s potvrzeným časováním. Oprava používá kvadraturní fázový odhad v krátkém úseku a nahradí pouze řádky označené za chybějící. Po uzavření snímku se export už nepřepisuje.

WEFAX sdílí PCM historii a kvadraturní odhad se SSTV. Při známé mezeře do 2 s pokračuje podle délky řádku a označí zasažená místa. Při změně epochy exportuje částečný obraz a automatický režim znovu čeká na fázování. Fázování WEFAX určuje začátek rastru a umožňuje korekci společného posunu černé a bílé.

WSPR převádí PCM na 375 komplexních vzorků za sekundu kolem audio středu 1500 Hz. Uchovává kvantizovaná spektra a dokončené časové hypotézy zpracovává po částech mezi příchozími PCM bloky. Další relace se sbírá průběžně. Mezery resetují synchronizaci. UTC slot se přiřazuje až k nalezenému začátku rámce.

FT AUTO DEEP připravuje nejvýše dva pokusy s původním odhadem driftu a jeden pokus se zpřesněným časováním a frekvencí ze synchronizačních skupin. Detekované skupiny mohou upřesnit výběr kandidáta ještě před koncem přenosu. Po platném dekódu může přijímač zpřesnit odhad audio frekvence z koncových synchronizačních symbolů. Tento krok potřebuje celý úsek PCM ze stejné epochy. Používá jedinou osmivteřinovou historii a ověřuje dostupnost před kopírováním i po něm. Živé dekódování, spektrum a volitelný záznam používají stejnou časovou osu. Příchozí živý blok přeruší následnou analýzu. Přeladění, ukončení a zastaralé mapování UTC ruší příslušné pokusy.
