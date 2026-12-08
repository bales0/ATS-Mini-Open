# Záloha, flash a obnova

1. Identifikujte modul, velikost flash, PSRAM, fyzické zapojení, správný COM port a aktuální tabulku oddílů. Zaznamenejte firmware i případný dualboot. Exportujte nastavení a paměti z běžícího firmware. Připravte plnou binární zálohu flash (8 388 608 B nebo 16 777 216 B podle modulu) a spočítejte SHA‑256. Záloha může obsahovat Wi‑Fi údaje, proto ji uložte soukromě mimo git. [Upstream recovery](https://esp32-si4732.github.io/ats-mini/recovery.html) · [Espressif esptool pro S3](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/basic-commands.html)
2. Když USB CDC nereaguje, vstupte do ROM downloaderu postupem pro skutečnou revizi. Na deskách s tlačítky držte BOOT, stiskněte RESET a uvolněte BOOT po restartu. U verzí bez tlačítek použijte ověřené body podle dokumentace revize. Zkontrolujte připojení datového kabelu a znovu zjistěte COM port. [Upstream BOOT a RESET](https://esp32-si4732.github.io/ats-mini/recovery.html)
3. Ruční úloha **Flash firmware to confirmed COM port (manual)** vyžaduje výběr cíle, COM port a opsání potvrzení. Použijte ji pouze s ověřeným hardwarem a kompatibilní tabulkou oddílů. Standardní Arduino USB upload zapisuje bootloader, tabulku, inicializaci OTA a aplikaci. Do zařízení s DBFM, Diamond Dual Boot nebo jinou tabulkou použijte postup jeho boot manageru nebo plán obnovy celého zařízení. [Původní formát binárek](https://esp32-si4732.github.io/ats-mini/flash.html)
4. Pro návrat z ADC1_MOD fyzicky obnovte STOCK podle [návodu](HARDWARE.md). V univerzálním firmwaru pak zvolte STOCK v nabídce [HW wiring](HARDWARE.md#volba-zapojení-ve-firmwaru). U pevného ADC1_MOD použijte původní zálohu nebo správný STOCK obraz. Při obnově celé důvěryhodné zálohy dodržte kapacitu a nastavení daného kusu. Jestliže původní layout zůstává stejný, můžete nejdřív zkusit obnovit samotný odpovídající app obraz podle upstream postupu pro daný slot. Po restartu ověřte LCD, PSRAM, FM/AM, stav baterie a uložená data.

Upstream OTA může změnit právě běžící variantu a jiný profil může použít GPIO4 či GPIO12 jinak. Experimentální ADC1 firmware nahrávejte přes ověřené USB recovery, nepoužívejte k němu upstream OTA.

Plnou zálohu lze vytvořit v [ESPConnect](https://thelastoutpostworkshop.github.io/ESPConnect/) nebo nástrojem esptool. Příklad pro potvrzený port `COM7` a esptool s příkazem `read-flash`:

```powershell
esptool --chip esp32s3 --port COM7 read-flash 0 ALL original-flash.bin
Get-FileHash -Algorithm SHA256 original-flash.bin
```
