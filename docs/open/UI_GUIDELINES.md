# UI přijímače

STOCK používá původní ovládání LovyanGFX a enkodér. Před změnou hlavní obrazovky je třeba zachytit upstream zobrazení a zkontrolovat ovládání i na kusu s alternativním TFT řadičem.

- CZ/EN texty budou ve společném katalogu. Zkoušky vykreslení mají ověřit české znaky, maximální šířku, desetinný oddělovač, kontrast a čitelnost na 320 × 170.
- Zobrazovat stav HW profilu, skutečný mód, frekvenci a stav příjmu. Zobrazit vadný nebo starý údaj baterie, kvalitu UTC, slabý audio vstup, clipping a výpadky capture, jakmile je firmware umí měřit.
- Každý dlouhý režim musí jít přerušit enkodérem. Osa grafu uvádí jednotku a popis zdroje, například `Audio Hz`, `USB dial + AF` nebo `RF sweep`.
- Nabídka dekodérů se rozšiřuje až s funkčními režimy. Sken zastaví příjem na původní frekvenci a musí být přerušením vratný. TFT a web čtou stejný stav a používají stejné validace.
