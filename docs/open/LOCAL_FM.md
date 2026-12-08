# Local FM

Stav `planned`, priorita P2. Extended Edition 1.18 popisuje přehrávání internetového streamu přes místní FM signál, demodulovaný stejným Si4732. Diamond má internetové rádio jako samostatný doplněk. Obě řešení slouží jako funkční reference. [Extended Edition 1.18](https://github.com/eldontyrellcorp/ats-mini-extended-edition/tree/31fa29c152b23fe9e4369e49bafe2964c0076d2b) · [Diamond Add-ons](https://github.com/khanfar/diamond-radio-ats-mini-addons)

Úvodní návrh zmiňuje DDS přes rychlý I²S výstup na GPIO38 a využití spektrálního obrazu. GPIO38 vlastní LCD podsvit. Případná laboratorní proveditelnost vyžaduje nezávisle ověřit RF spektrum a řízení periferií, včetně obnovy PWM, zvolené frekvence a stavu přijímače. Před provozem mimo laboratoř se musí posoudit nežádoucí emise a použitelné předpisy. Tato větev nemá implementaci Local FM.
