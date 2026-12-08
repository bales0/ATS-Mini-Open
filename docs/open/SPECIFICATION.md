# Rozsah ATS Mini Open

Projekt navazuje na MIT firmware ATS Mini v2.50 pro Si4732 a ESP32‑S3. Cílem je komunikační přijímač V4/V4B s původním RF základem a s rozšířením pro digitální příjem na N8R2 i N16R8. Stav inicializace je v [HANDOFF](../../HANDOFF.md).

| Priorita | Cílový rozsah |
| --- | --- |
| P0 | RF regresní testy, STOCK a ADC1_MOD, časovaný PCM capture, FT8/FT4/CW/RTTY/PSK31, audio FFT a waterfall, CZ/EN UI, paměťové a stabilitní zkoušky |
| P1 | WSPR/NAVTEX/DWD/SSTV/WEFAX a FT2 po ověření protokolu, pokročilé skenování, kalibrace, síťové ovládání, USB Audio/CAT, SWL log a propagace |
| P2 | Další dekodéry, rozšířené DSP, internetové rádio a další volitelné úpravy |

Přijímač nezavádí vysílací funkce pro digitální módy. IPTV, IP kamery, povinný dualboot a nová hlavní PCB jsou mimo cílovou první verzi. ADC1_MOD má využít současnou analogovou cestu a přesunout pouze měření baterie a snímání audia.

- [Funkce a ověřené reference](FEATURE_MATRIX.md)
- [Architektura](ARCHITECTURE.md) a [pravidla UI](UI_GUIDELINES.md)
- [HW úprava](HARDWARE.md), [měřicí firmware](AUDIO_ADC.md) a [Local FM](LOCAL_FM.md)
- [DSP a referenční data](DSP_REFERENCE.md)
- [Paměť](MEMORY_BUDGET.md) a [postupy zkoušek](TEST_PLAN.md)
- [Sestavení](BUILD.md), [obnova](RECOVERY.md) a [audit licencí](LICENSE_AUDIT.md)
