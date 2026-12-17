# Záloha, flash a obnova

## První přechod na firmware bez OTA

Nejdřív identifikujte modul, flash, typ PSRAM a původní tabulku oddílů. Zavřete Serial Monitor. Pokud USB CDC nereaguje, vstupte do ROM downloaderu podle revize desky. Na deskách s tlačítky podržte BOOT, stiskněte RESET a uvolněte BOOT. U dualbootu, DBFM nebo Diamond postavte návrat na obnově celého původního obrazu a postupujte podle dokumentace daného boot manageru. [Upstream recovery](https://esp32-si4732.github.io/ats-mini/recovery.html)

| Profil PlatformIO | Flash | Factory aplikace | LittleFS | Settings |
| --- | ---: | --- | --- | --- |
| `universal-n8r2` | 8 MiB | `0x10000` / `0x480000` | `0x490000` / `0x350000` | `0x7e0000` / `0x10000` |
| `universal-n16r8` | 16 MiB | `0x10000` / `0x600000` | `0x610000` / `0x9d0000` | `0xfe0000` / `0x10000` |

1. Ověřte `esptool --chip esp32s3 --port PORT flash-id`. Zaznamenejte firmware, aktivní oddíl, stav zapojení STOCK/ADC1 a aktuální tabulku. Exportujte paměti stanic a nastavení, kde to původní firmware umožňuje. Zálohujte celé zařízení. Soubor může obsahovat přihlašovací údaje k Wi-Fi, uložte ho soukromě mimo git.

   ```powershell
   esptool --chip esp32s3 --port PORT read-flash 0 ALL original-flash.bin
   Get-FileHash -Algorithm SHA256 original-flash.bin
   ```

2. Ověřte, že záloha má 8 388 608 B nebo 16 777 216 B a při opakovaném čtení stejný SHA-256. U původních ATS Mini Open oddílů přečtěte LittleFS na `0x610000` o velikosti `0x1d0000` a `settings` na `0x7e0000` o velikosti `0x10000`. U jiné tabulky použijte její skutečné adresy. Při problému se čtením nepokračujte k zápisu.

   ```sh
   esptool --chip esp32s3 --port PORT read-flash 0x610000 0x1d0000 old-littlefs.bin
   esptool --chip esp32s3 --port PORT read-flash 0x7e0000 0x10000 old-settings.bin
   ```

3. Ze starého LittleFS exportujte běžné soubory (např. pomocí `mklittlefs -u RECOVERED -b 4096 -p 256 -s 1900544 old-littlefs.bin`). Ověřte, že čitelný export obsahuje vlastní splash, patche a databáze. Pro nový oddíl připravte nový obrázek LittleFS. Vložte obnovované soubory do adresáře `data` v kořeni projektu a spusťte **Build Filesystem Image** pro svůj profil (`pio run -e PROFIL -t buildfs`). Pokud chcete čerstvý prázdný LittleFS, sestavte jej z adresáře s jedním neškodným souborem. Starý raw obraz LittleFS má jinou geometrii.
4. Zkontrolujte `bootloader.bin`, `partitions.bin`, `firmware.bin` a `littlefs.bin` v `.pio/build/PROFIL/`. Následující příkazy jsou alternativy pro konkrétní variantu a platí pro ověřené původní oddíly ATS Mini Open. N16R8 přesouvá kompatibilní `settings` ze zálohy na `0xfe0000`. V obou případech zůstává standardní NVS na `0x9000`. Studený start proveďte až po dokončení celého zápisu.

   ```sh
   # N8R2
   esptool --chip esp32s3 --port PORT write-flash 0x0 bootloader.bin 0x8000 partitions.bin 0x10000 firmware.bin 0x490000 littlefs.bin

   # N16R8, s ověřeným settings z původního ATS Mini Open
   esptool --chip esp32s3 --port PORT write-flash 0x0 bootloader.bin 0x8000 partitions.bin 0x10000 firmware.bin 0x610000 littlefs.bin 0xfe0000 old-settings.bin
   ```

   Pro N16R8 bez kompatibilní zálohy použijte po výslovném rozhodnutí čistá data a odstraňte dvojici argumentů pro settings. Sloučený obraz může přes zarovnávací výplň přepsat NVS. K migraci použijte výše uvedené samostatné soubory. [Espressif esptool pro S3](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/basic-commands.html)
5. Po restartu ověřte PSRAM a velikost flash v **Settings → About**, FM i AM, paměti stanic, Wi-Fi a obnovené soubory. Při potížích s LittleFS firmware zobrazí hlášku a pokračuje v příjmu. K obnově použijte ověřený obraz ze třetího kroku. Držení enkodéru při startu maže nastavení, LittleFS přitom zůstane beze změny.

## Další aktualizace se stejnou tabulkou

Vyberte odpovídající profil v PlatformIO a sestavte firmware. Pokud je nová tabulka binárně shodná s tabulkou v zařízení, přes USB zapište samotný `firmware.bin`:

```sh
esptool --chip esp32s3 --port PORT write-flash 0x10000 firmware.bin
```

Standardní úloha **Upload** u stejného profilu zapisuje také bootloader a tabulku. Použitá verze pioarduino navíc zapisuje pomocný soubor frameworku na `0xe000` do nealokované mezery. Bootloader u layoutu s jediným `factory` oddílem tento soubor nevyužívá. Použijte aplikační zápis, pokud chcete zachovat všechny ostatní adresy. [Oddíly ESP-IDF pro ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/partition-tables.html)

## Návrat

Ověřte SHA-256 originální zálohy a zapište ji pouze do stejného přístroje se stejnou kapacitou flash. Zápis celého obrazu obnoví původní bootloader, tabulku, oba obrazy i data a přepíše všechny změny od zálohy. Pokud jste po migraci přidali nové paměti nebo soubory, nejdřív je exportujte. Nepoužívejte `erase-flash` jako první krok obnovy.

```sh
esptool --chip esp32s3 --port PORT write-flash 0 original-flash.bin
```

Po návratu ověřte PSRAM, FM/AM, stav baterie a uložená data. Pokud měníte fyzické zapojení ADC1_MOD, postupujte podle [hardwarového návodu](HARDWARE.md).
