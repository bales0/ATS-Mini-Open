# Local FM

PCM transport R8a a dekódování MP3 z R8b jsou `verified` na PC. Uživatel ověřil krátkou PCM diagnostiku na přijímači. Delší diagnostika a výstup přes Si4732 jsou `implemented-unverified` na V4/V4B. Aktivní přejímka je `blocked` do zajištění měřicího pracoviště a samostatného schválení. [Extended Edition 1.18](https://github.com/eldontyrellcorp/ats-mini-extended-edition/tree/31fa29c152b23fe9e4369e49bafe2964c0076d2b)

## PCM transport

`dsp/local_fm/` převádí PCM16 s jedním nebo dvěma kanály a vstupním taktem 8–48 kHz na mono PCM16 48 kHz. Volitelná preemfáze je 50 nebo 75 µs. Výchozí volba je 50 µs. Omezovač drží špičku na 90 % plného rozsahu.

Volající vlastní kruhový buffer a serializuje přístup. `push()` vrací počet přijatých vstupních rámců a volající může zopakovat zbytek. Výstup začíná po předplnění. Při živém výpadku vrací `read()` nulu a stav `Underrun`. Výstupní ovladač při tomto stavu ukončí přenos. `finish()` dokončí konečný vstup a umožní vyprázdnit frontu. Telemetrie uvádí přijaté, vydané a zahozené vzorky, omezení, přeplnění, výpadky a maximum zaplnění.

Host zkouška použila mono a stereo vstupy 16, 32, 44,1 a 48 kHz, různé velikosti bloků a omezenou frontu. Preemfáze 50 µs dala proti stejnému vstupu bez preemfáze +0,41 dB při 1 kHz a +8,38 dB při 8 kHz. Prošlo 50 opakování startu, výpadku a zastavení i vyprázdnění konečného vstupu. Hardware `NOT RUN`.

Přehrání místní 44,1kHz stereo ukázky `DTMF/not-perfect-example.wav` přijalo 390 504 vstupních rámců a vydalo 425 038 mono vzorků při 48 kHz. Fronta měla 900 míst. Po 1 387 případech zpomalení vstupu se doručily všechny očekávané vzorky. Výstupní WAV a měření jsou v `build/r8-pcm/` hlavního pracovního adresáře.

## Vlastnictví prostředků V4/V4B

| Prostředek | Současné použití | Podmínka před připojením laboratorního výstupu |
| --- | --- | --- |
| GPIO38 | Boot, spánek a nabídka jasu zapisují do LEDC podsvitu. `setup()` připojuje 16 kHz a 8 bitů. | Jeden vlastník přepnutí GPIO. Zablokovat další zápisy jasu během výstupu a obnovit původní PWM i hodnotu po ukončení. |
| Si4732 a audio | `muteOn()`, `receiverAudioRefresh()` a `receiverCaptureAudio()` rozlišují STOCK a ADC1_MOD. | Použít aktuální ruční naladění. Během relace odmítnout CAT a konfigurační požadavky webu. Obnovit stav squelche a dočasného ztlumení. |
| GPIO4 a ADC1 | Digitální panel používá průběžný ADC. Ukončení požádá o zastavení a úloha později ukončí DMA. | Před změnou audio cesty počkat na dokončení ADC i dekodéru. Zachovat dokončené záznamy. |
| GPIO12, GPIO3 a GPIO10 | Měření baterie, audio clamp a povolení zesilovače podle profilu. | Zachovat jejich vlastnictví ve stávající politice a ověřit měření baterie při souběhu s Wi-Fi. |

Laboratorní režim nejprve ověří ukončení digitálního příjmu včetně ADC a DSP, dočasně ztlumí zvuk a vyhradí přijímač. Po předplnění PCM se znovu pasivně zkontroluje kanál. Výstup převezme GPIO38 až po té kontrole a vrátí původní PWM, jas a buzení pinu při ukončení. Firmware používá stávající naladění, hlasitost a šířku pásma FM.

Sdílený GPIO38 obsluhuje PWM podsvitu nebo laboratorní datový výstup podle vlastníka. Interní FM vazbu přes spektrální obraz je třeba ověřit na desce v uspořádání s omezením úniku. Minimální buzení GPIO je pouze nastavení ovladače. Výkon, nežádoucí produkty a splnění podmínek se ověřují měřením. [I²S ESP-IDF 5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/i2s.html) · [ČTÚ, pásmo 87,5–108 MHz](https://spektrum.ctu.gov.cz/kmitocty/87%2C5-108-mhz)

Veřejný strom referenční revize Extended Edition obsahuje README a snímky obrazovky. README popisuje 40Mbit/s proud a spektrální obraz v pásmu FM. Hostitelský model v `dsp/local_fm/model/` balí 48kHz PCM do 32bitových slov s tabulkou 132 KiB. Z 1 920 PCM vzorků vytvořil 50 000 shodných slov v jednom bloku i při omezeném výstupu. První dvě dvojice postranních pásem u 1kHz testovací modulace mají odchylku do 0,04 dB od ideálního výpočtu s držením hodnoty mezi bity. Skutečné spektrum desky, úroveň vazby a schopnost ESP32-S3 udržet produkci 5 MB/s přes DMA zůstávají otevřené. [Popis referenčního Local FM](https://github.com/eldontyrellcorp/ats-mini-extended-edition/blob/31fa29c152b23fe9e4369e49bafe2964c0076d2b/README.md#internet-radio-through-the-receiver-a-pcm5102-dac-or-the-pdm-output)

Laboratorní ovladač používá pro 40 MHz dva 32bitové sloty při 625 kHz, osm DMA bloků po 4 000 B a frontu 32 KiB PCM v PSRAM. Datový proud spotřebuje 1,25 milionu slov za sekundu. Při CPU 80 MHz připadá teoreticky 64 cyklů na slovo před započtením Wi-Fi, dekódování, obsluhy DMA a výpadků cache. DMA maže odvysílané bloky. Při výpadku fronty nebo chybě běh končí a další pokus vyžaduje ruční volbu. [Hodiny a DMA v ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/i2s.html#i2s-clock)

## Laboratorní ovladač

Oba univerzální profily PlatformIO obsahují položku **Settings → Local FM LAB** pro samostatně schválenou hardwarovou zkoušku. Ve VS Code použijte standardní úlohy **Build** a **Upload** u profilu pro váš modul. Výstup je po startu vypnutý a zapíná se fyzickým ovladačem přijímače.

Na připraveném měřicím pracovišti otevřete **Settings → Local FM LAB**. Panel ukáže uložené pásmo a frekvenci. Výchozí kanál je CCIR 99,10 MHz. Otáčením přepínáte **Tón**, **Stream** a **Volba pásma**. Ve volbě pásma stiskem a otočením vyberete CCIR 87,5–99,9 MHz nebo experimentální OIRT 65,8–74,0 MHz. Pak otočením přejděte na tón nebo stream a stiskem a otočením nastavte kanál v rastru 200 kHz. Výběr kanálu se ukládá pro každé pásmo zvlášť. Podržte ovladač od 0,5 do 2 sekund a pusťte ho. Po zobrazení **Klik: FM start** krátce klikněte během 15 sekund. Další klik výstup zastaví.

OIRT zkoušejte ve stíněném měřicím uspořádání. Pásmo využívají i další služby a digitální výstup vytváří další obrazy. Při porovnání napájení použijte stejnou desku a nastavení. Na baterii zkoušejte bez jakéhokoli připojeného kabelu. Diagnostické sestavení po skončení uchová nevyčtený výsledek v RAM a vypíše ho po připojení monitoru při **USB Port → Off**. Pokud připojení vyvolá reset, výsledek z RAM se ztratí. [Tabulka přidělení frekvencí CEPT](https://docdb.cept.org/download/5040#page=59)

Výsledek pokusu zůstane na panelu a při **Settings → USB Port → Off** se zobrazí také v sériovém monitoru na 115200 baud. Řádek `Local FM` přidá poslední potvrzené naladění před obnovou (`rx_hz`), R/S, MUTE, hodinový údaj I²S z ovladače (`bclk_hz`), dobu aktivního výstupu (`tx_us`) a počty DMA. `sample_nz` udává počet vzorkovaných DMA bloků s nenulovými daty z celkového počtu vzorkovaných bloků. `word` je první slovo prvního vzorkovaného bloku. Hodnota `rx_hz=0` nebo `r=-1 s=-1` označuje nedostupné měření. Jeden nevyčtený výsledek zůstane v RAM pro pozdější připojení monitoru. Stav DMA a hodinový údaj z ovladače samy nedokládají RF nosnou ani zvuk. Volba **EU/JP/AU** nastavuje deemfázi. Obsazenost kanálu závisí na místě zkoušky. [Rozhlasová pásma ITU](https://www.itu.int/en/ITU-R/terrestrial/broadcast/Pages/Bands.aspx)

Při potvrzení startu přejde přijímač podle potřeby z AM, LSB nebo USB do FM a přeladí na kanál Local FM. Oba layouty ukážou nejdřív cíl ladění a po ověření skutečnou frekvenci. Výstup se povolí po potvrzení naladění a dvou kontrolách volného kanálu. Při přehrávání panel ukazuje čas, platné hodnoty **R** (RSSI), **S** (SNR) a stav **MUTE**. Po skončení se vrátí původní režim a frekvence. Pokud obnova selže, přijímač zůstane ztlumený a nabídne opakování kliknutím. [Stav ladění Si47xx](https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/application-notes/AN332.pdf#page=23)

## Diagnostika internetového streamu

1. Připojte přijímač k Wi-Fi. Na počítači nebo telefonu ve stejné síti otevřete hlavní stránku přijímače a v nabídce zvolte **Internet radio / Internetové rádio**.
2. Vyberte jednu ze tří pamětí, vložte přímou adresu HTTP(S) MP3 streamu a klikněte na **Uložit URL**. Pro HTTPS musí mít přijímač nastavený čas.
3. Na přijímači otevřete **Menu → Settings → Internet radio**. Otočením ovladače vyberte stejnou paměť. Stisknutím a otočením vyberte délku testu (10 sekund, 1 minuta nebo 60 minut). Kliknutím test spusťte nebo zastavte. Středně dlouhým podržením se vrátíte do nastavení.
4. Na webové stránce klikněte na **Obnovit stav**. Uvidíte délku dekódovaného audia, bitový tok, nejvyšší zaplnění PCM fronty, počet pokusů o obnovu a dostupné údaje o stanici a skladbě.

Po dosažení zvolené délky se zobrazí **PCM decoded** / **PCM ověřeno**. Předčasný konec zdroje zobrazí **Stream ended** / **Stream skončil**.

Výstup PCM končí v diagnostickém čítači. Při ztrátě spojení následují nejvýše tři pokusy s čekáním 0,5, 1 a 2 sekundy. Po opětovném připojení se délka dekódovaného audia počítá od začátku. Při testu je odložený automatický spánek displeje. Ruční spánek, vypínací časovač nebo opuštění nabídky test ukončí. Síť běží mimo úlohu displeje. Stop přeruší navázané spojení. Během DNS a TLS před navázáním spojení se uplatní timeout klienta. Odezva a maximální spotřeba paměti s TLS čekají na ověření na desce. [ESP HTTP Client](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/protocols/esp_http_client.html)

Diagnostika si vyžádá 24 KiB stacku. Ve výsledném objektu pro ESP32-S3 má samotné volání dekodéru MP3 stackový rámec 16 624 B. K tomu je potřeba přičíst volající funkce a změřit nejmenší rezervu stacku za běhu. Fronty PCM a komprimovaných dat jsou v PSRAM.

Podporovaný vstup je HTTP nebo HTTPS s MP3. Klient používá systémový svazek důvěryhodných certifikátů. Neklesá z HTTPS na HTTP při přesměrování nebo přes playlist. Umí jednoduché M3U/PLS, pokud je server označí příslušným typem obsahu. Limit URL je 512 znaků, playlistu 4 KiB a zpracovaných hlaviček 8 KiB. HLS a další zvukové kodeky jsou `unsupported`. Zpracování odpovědí se stavovým řádkem `ICY 200 OK` nebylo ověřeno. ICY metadata v běžném HTTP streamu jsou ověřená na PC.

Na PC lze přehrát stažené MP3 nebo tělo HTTP odpovědi s ICY metadaty. Výstup je surové mono PCM16 little endian při 48 kHz. Volitelný poslední argument je hodnota hlavičky `icy-metaint`.

```sh
cmake -S dsp/local_fm -B build/local-fm
cmake --build build/local-fm --config Release
build/local-fm/ats-local-fm-replay stream.mp3 stream.pcm
```

U generátorů s více konfiguracemi je program v podadresáři `Release`. Na Windows má příponu `.exe`.

MP3 používá schválenou revizi `a01e51e230b58a27f234b60ceece2e76f501f517` z minimp3 (CC0-1.0). Sestavení používá zdrojový soubor z repozitáře. CBR stereo 44,1 kHz a VBR mono 32 kHz se proti nezávislému FFmpeg lišily nejvýš o jednu jednotku PCM16. Výsledek souhlasil pro vstupní bloky 1, 383 a 8 192 B a s výstupem omezeným na 37 rámců v jednom kroku. Po vložení ICY metadat zůstal výstup bitově shodný. Ověřen je také přechod mezi oběma formáty v jednom vstupu a odmítnutí useknutého rámce či metadat. [minimp3](https://github.com/lieff/minimp3/tree/a01e51e230b58a27f234b60ceece2e76f501f517)

## Podmínky přejímky na desce

- Nejprve ověřit PCM diagnostiku na V4/V4B proti místnímu HTTP serveru. Zaznamenat CBR/VBR, chunked, přesměrování, korektní a neplatné HTTPS, výpadek Wi-Fi, Stop při DNS/TLS i dekódování a interní heap, PSRAM, stack a zátěž CPU.
- R8a vyžaduje samostatný souhlas s aktivní RF zkouškou. Nejdřív se deterministickým tónem ověřit modulaci, stabilitu interní vazby, harmonické a ostatní obrazy. Dále ověřit zvuk ze sluchátek i reproduktoru a návrat ke stejnému naladění a jasu po Stop a chybě.
- R8b vyžaduje po ověření Local FM kompletní přehrání stanice včetně nejméně hodinové zkoušky na každé dostupné variantě. Katalog stanic je samostatné rozšíření.

Do protokolu zapište revizi firmwaru, typ modulu, naladěnou frekvenci, naměřené spektrum a výsledek pro reproduktor i sluchátka. Po zkoušce tónu ověřte Stop a obnovu jasu za běhu streamu i při výpadku Wi-Fi. Před hodinovým během vypněte automatický spánek displeje a vypínací časovač. Zaznamenejte délku přehrávání na přijímači a případné výpadky nebo návrat do FM. Označte každý neprovedený bod jako `NOT RUN`.

Automatické přeladění ověřte z jiné FM frekvence, než je uložený kanál Local FM. Nechte tón dohrát a ověřte návrat k původnímu příjmu. Zopakujte se zastavením streamu a kontrolovaným odmítnutím obsazeného kanálu v měřicím zapojení.
