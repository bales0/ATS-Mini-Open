# Vratná úprava ATS Mini V4/V4B pro ADC1

**Měřicí a přijímací profily ADC1_MOD mají stav `implemented-unverified` na zařízení.** Postup vyžaduje multimetr, osciloskop s vysokoimpedanční sondou a práci pod zvětšením. Čísla padů níže patří modulu WROOM‑1. Umístění součástek a místo rozpojení spoje určete měřením na vlastní PCB.

## Zapojení

| Signál | STOCK | Navržený ADC1_MOD | Pad WROOM‑1 |
| --- | --- | --- | --- |
| Audio ADC | GPIO11 / ADC2_CH0 při osazené původní větvi | GPIO4 / ADC1_CH3 z jednoho výstupu Si4732 | GPIO11 = 19, GPIO4 = 4 |
| Baterie | GPIO4 / ADC1_CH3 | GPIO12 / ADC2_CH1, původní dělič s filtrem | GPIO12 = 20 |
| Analogový clamp | GPIO3, aktivní HIGH | GPIO3 | 15 |
| `AMP_EN` | GPIO10, aktivní HIGH | GPIO10 | 18 |
| I²C | SCL GPIO17, SDA GPIO18 | stejné | 10, 11 |
| Si4732 | napájení GPIO15, reset GPIO16 | stejné | 8, 9 |
| LCD | podsvit GPIO38, paralelní sběrnice | stejné | GPIO38 = 31 |

Vývody a typy pamětí ověřte v tabulkách 1‑1 a 3‑1 datasheetu. GPIO11 a GPIO12 mají jinou funkci na profilu LILYGO T‑Embed, kde obsluhují SPI displej. Zde popsaná úprava je pro V4/V4B s paralelním LCD. [Espressif WROOM‑1/1U v1.8](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf) · [Upstream HW](https://esp32-si4732.github.io/ats-mini/hardware.html) · [Upstream konfigurace LCD](https://github.com/esp32-si4732/ats-mini/blob/8c33ad47d71a1fa05ae7cdacd26bd2438440aa54/ats-mini/Display.h)

```text
Si4732-A10 LOUT (1) NEBO ROUT (16), jeden kanál
     ├── stávající vazební C ── analogový clamp, zesilovače, sluchátka
     └── krátký odpojitelný spoj přes cca 1 kΩ ── GPIO4 (ADC1)

Napájecí měřicí bod ── původní horní R ──┬── GPIO12 (ADC2)
                                      ├── původní dolní R ── GND
                                      └── původní filtrační C ── GND

Původní větev V4B z NS4160 ── GPIO11 (samostatný spoj)
```

## 1. Identifikace a měření původního stavu

1. Identifikujte revizi PCB, skutečný modul a jeho orientaci. Vyfoťte obě strany desky a označte zem, pad GPIO4, pad GPIO12 a úsek měřicího děliče. Zálohujte flash podle [postupu obnovy](RECOVERY.md). S původním firmwarem změřte napětí na článku i měřicím uzlu při provozu z baterie a při USB. Některé desky s USB připojením snímají napájecí uzel se sdílením zátěže, který má vyšší napětí než článek.
2. Odpojte USB a konektor Li‑ion. Ověřte spoj GPIO4 k mezilehlému uzlu odporů a ke kondenzátoru filtru. Ověřte, že GPIO12 na dané desce nikam nevede, případně identifikujte jeho zátěž. Zkontrolujte i případný původní propoj z NS4160 ke GPIO11. Na V4B je podle komunitní dokumentace možné tovární osazení. [Fotografie a popis variant](https://peterneufeld.wordpress.com/2026/06/08/wefax-sstv-for-ats-miniradio-v1-to-v4b/)
3. Na označeném Si4732‑A10 v SOIC‑16 vyhledejte podle značky pin 1 `LOUT` nebo pin 16 `ROUT`. Vyberte jeden kanál. Proměřte kontinuitu k padu vazebního kondenzátoru **na straně čipu**. Na druhé straně kondenzátoru bývá jiný DC pracovní bod. [Skyworks Si4732‑A10](https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-shorts/Si4732-A10-short.pdf)
4. Připojte napájení a zatím pouze měřte sondou 10×. Použijte zem desky a nikdy nepřipojujte zemní svorku na aktivní výstup zesilovače. Zaznamenejte DC, minima a maxima při příjmu a různých hlasitostech, zapnutí a vypnutí, s jackem i bez něj. Ověřte zvlášť vliv hard mute Si4732, clampu a `AMP_EN`. Zkontrolujte, zda Si4732 drží výstup pod napětím i při vypnutém ESP32. Před připojením k ADC musí být celý rozkmit vůči GND kladný a uvnitř pracovního rozsahu ADC, včetně přechodových jevů. Výchozí útlum 6 dB na S3 má jmenovitý rozsah 0–1,75 V. Hodnota útlumu neurčuje absolutní limit GPIO. [Arduino ESP32 ADC](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/adc.html) · [Espressif WROOM‑1/1U](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf)

## 2. Přesuňte měřicí uzel baterie

1. Při odpojeném USB a článku najděte vratné rozpojení mezi GPIO4 a uzlem děliče. Izolujte **celý** uzel od GPIO4. Vzájemné spojení obou odporů a filtračního kondenzátoru ponechte zachované. K ADC nikdy nepřivádějte přímo napětí článku.
2. Propojte měřicí uzel krátkým izolovaným vodičem s GPIO12. Proměřte kontinuitu GPIO12 k uzlu, izolaci uzlu od GPIO4 a možný zkrat GPIO12 k sousedním padům. Před zapnutím zkontrolujte izolační mezery a mechanické odlehčení vodiče.
3. Zapněte a proměřte napětí děliče proti GND i při USB. Porovnejte s krokem 1. V měřicím firmwaru porovnávejte `node_mV` s multimetrem přímo na GPIO12. Napětí na článku vypočtěte až po ověření převodu pro dané zapojení. Poté znovu odpojte napájení.

## 3. Připojte audio

1. Odběr zvolte před původním vazebním kondenzátorem. Jeden kanál připojte ke GPIO4 odpojitelným krátkým vodičem přes zkušební sériový odpor kolem 1 kΩ. Ověřte, že je GPIO4 izolovaný od děliče i GPIO11. V4B ponechte původní odběr NS4160 → GPIO11 samostatně. Oddělte vodič od anténních a PWM spojů.
2. V měřicím firmwaru nastavte FM a spusťte ADC podle [příkazů měřicího firmwaru](AUDIO_ADC.md). Zopakujte osciloskopické měření s připojeným ADC. Sledujte změnu biasu, amplitudy, šumu a příjmu. Otestujte jack, clamp, hard mute, Wi‑Fi a USB. Při změně DC, nadměrném rozkmitu, šumu, clippingu nebo zpětném napájení odpojte audio spoj a vyhodnoťte zdrojovou impedanci, bias a filtraci.
3. Vyhoví-li odstup signálu od šumu a zatížení DAC Si4732, rozhodněte podle měření, zda ponechat 1 kΩ nebo použít propojku. Kondenzátor 10–22 nF u ADC je volitelný. Při 1 kΩ a 10 nF vychází ideální mez přibližně 15,9 kHz. Skutečná mez závisí i na zdrojové impedanci. Při 100 nF je ideální mez kolem 1,6 kHz, což už zasahuje do audio pásma dekodérů.

## 4. Výsledek a návrat

Pro každý kus zaznamenejte identifikaci PCB, podklady k poloze měřicích bodů, napětí a rozkmit na Si4732 i GPIO4, převod děliče, stav jacku a zesilovačů, počty chyb ADC a chování s Wi‑Fi. Vzory a očekávané výsledky jsou v [plánu zkoušek](TEST_PLAN.md).

## Volba zapojení ve firmwaru

Univerzální firmware V4/V4B sestavte pro skutečný modul jako `universal-n8r2` nebo `universal-n16r8`. Při prvním spuštění a po úplném vymazání uložených dat začíná v **STOCK**, a to i při přechodu z dřívějšího pevného ADC1_MOD. V STOCK rádio používá analogový poslech a měří baterii na GPIO4. Větev případně osazená na GPIO11 se pro dekódování nepoužívá. ESP32‑S3 nepodporuje spolehlivý průběžný záznam z ADC2 přes DMA. [Espressif ADC‑183](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32s3/03-errata-description/index.html#adc-183-the-digital-controller-dma-of-sar-adc2-cannot-work)

1. Po ověření fyzické úpravy měřicím firmwarem otevřete **Menu → Settings → HW wiring** a vyberte **ADC1_MOD**. Po fyzickém návratu k původnímu zapojení zvolte **STOCK**.
2. Kliknutím připravte změnu. Podržte tlačítko 0,5 až 2 sekundy a uvolněte ho. Firmware uloží volbu a restartuje se. Piny se při procházení voleb nepřepínají.
3. Na obrazovce **About** ověřte aktivní označení. V **ADC1_MOD** zkalibrujte baterii proti multimetru bez USB. Každé zapojení má vlastní kalibrační hodnotu. [Obsluha digitálního panelu](AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)

Pevné přijímací profily `adc1-n8r2` a `adc1-n16r8` zůstávají dostupné pro již proměřené úpravy.

Pro návrat odpojte USB i baterii, odeberte audio vodič a spoj k GPIO12, obnovte původní spoj měřicího uzlu baterie na GPIO4 a přeměřte kontinuitu i izolaci. Potom nahrajte odpovídající STOCK obraz nebo obnovte původní zálohu. STOCK používá GPIO4 pro baterii a některý cizí firmware může GPIO12 aktivně budit jako I²S. Na upravené desce používejte výhradně obraz s ověřenou mapou pinů.

[Komunitní precedent ADC1 pro starší revize s jiným cílovým pinem baterie](https://github.com/esp32-si4732/ats-mini/discussions/162) · [Katalog dalších úprav](https://esp32-si4732.github.io/ats-mini/mods.html) · [Datasheet NS4160 a podklady AN332/AN383](https://esp32-si4732.github.io/ats-mini/hardware.html#datasheets)
