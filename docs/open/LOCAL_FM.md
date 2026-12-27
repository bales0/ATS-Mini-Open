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

## Internetové rádio přes Local FM

1. Připojte přijímač k Wi-Fi. Na počítači nebo telefonu ve stejné síti otevřete hlavní stránku přijímače a v nabídce zvolte **Internet radio / Internetové rádio**.
2. Přidejte název a adresu HTTP(S) streamu MP3, AAC v ADTS, Ogg Vorbis, Ogg Opus, FLAC nebo rozhlasového HLS playlistu `.m3u8`. Seznam pojme až 16 stanic. U existující stanice lze upravit název a adresu nebo ji smazat. Při změnách na webu nejprve zastavte přehrávání. Dříve uložené odkazy zůstávají dostupné. Pro HTTPS musí mít přijímač nastavený čas.
3. V **Settings → FM Range** zvolte rozsah běžného příjmu **CCIR**, **OIRT** nebo **OIRT/CCIR**. Výchozí volba zahrnuje oba rozsahy a při ladění přeskočí mezeru mezi nimi.
4. V **Settings → Local FM** nebo ve webovém nastavení zvolte **Auto** či pevný kanál. Při běžném ladění v CCIR zkouší Auto nejdřív kanály OIRT, při ladění v OIRT nejdřív CCIR. Při volbě obou rozsahů se kanály řadí společně. V každé skupině začne od nejsilnějšího vypočteného kandidáta a obsazený přeskočí. Ruční seznam je také seřazený podle vypočtené síly a obsahuje jen kompatibilní kanály. Při ruční volbě se ověří obsazenost zvoleného kanálu.
5. Už otevřením **Menu → Internet radio** se běžný příjem ztiší. Otočením vyberte stanici a kliknutím ji spusťte. Zvuk se otevře až po kontrole kanálu a naplnění audio bufferu. Po zastavení zůstane obrazovka ztišená. Původní příjem se obnoví při odchodu z obrazovky. Obrazovka ukazuje hledaný nebo potvrzený kanál, stav, rychlost streamu a dostupné údaje o stanici či pořadu.

6. Stisk s otočením mění hlasitost. Kliknutí zastaví stream. Podržením ovladače po zastavení se vrátíte do hlavní nabídky.

V záhlaví obrazovky jsou místní čas, stav Wi-Fi a baterie.

Ruční seznam používá kompatibilní obrazy signálu na pinu podsvětlení v rastru 200 kHz. Síla je odhad z modelu 40MHz jednobitového výstupu I²S. Vlastní vazba v přijímači může pořadí při skutečném měření změnit.

Automatický spánek displeje je při přehrávání odložený. Ruční uspání, vypínací časovač nebo opuštění obrazovky přehrávání ukončí. Když se PCM fronta vyprázdní a spojení ještě funguje, rádio pozastaví výstup Local FM a znovu naplní frontu ze stejného spojení. Při výpadku spojení nebo opakovaném vyprázdnění fronty zkusí až třikrát obnovit spojení. Před obnovením výstupu ověří naladění a volný kanál. Po zastavení nebo neúspěšné obnově vrátí původní naladění. Stop přeruší navázané spojení. Dokončení probíhajícího DNS nebo TLS může chvíli trvat. [ESP HTTP Client](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/protocols/esp_http_client.html)

Dekódování běží na pozadí s rezervovaným zásobníkem 24 KiB. Výstupní fronta Local FM drží až čtyři sekundy PCM v PSRAM. Při nedostatku souvislé paměti zkusí kapacitu 2,5 s a pak 1,5 s. Přehrávání začne po naplnění tří čtvrtin fronty. Web zobrazuje nejvyšší zjištěné zaplnění výstupní fronty v milisekundách.

Přijímač přijímá MP3, AAC-LC, HE-AAC a HE-AACv2 v ADTS, Ogg Vorbis, Ogg Opus a FLAC. Stream musí mít odpovídající typ obsahu. U obecného typu pomůže koncovka `.aac`, `.ogg`, `.oga`, `.opus` nebo `.flac`. FLAC, Ogg a AAC používají jeden nebo dva kanály se vzorkovací frekvencí do 48 kHz. Výstup Local FM míchá oba zvukové kanály do mono při 48 kHz. Klient používá systémový svazek certifikátů a rozlišuje chybu certifikátu, navázání TLS a výpadek spojení. Umí jednoduché M3U/PLS s odkazy na podporovaný stream. Limit URL je 512 znaků, jednoduchého playlistu 4 KiB a hlaviček 8 KiB. Stavový řádek `ICY 200 OK` nebyl ověřen. [Dekodéry Espressif](../../third_party/espressif-aac/README.md)

HLS přehrává AAC v ADTS nebo MPEG‑TS a zvukové fMP4 s AAC‑LC nebo FLAC. Přibyl packed MP3, MP3 v MPEG‑TS a mono či stereo Opus ve zvukovém fMP4. U HE‑AAC ve fMP4 se kontroluje konfigurace SBR/PS a skutečná výstupní frekvence a počet kanálů. Přehrávač přijímá rozsahy bajtů s odpovědí HTTP 206 a přesnou délkou, běžné AES‑128 s `KEYFORMAT=identity` a změny konfigurace na hranicích segmentů. Nové cesty čekají na provozní zkoušku na přijímači.

Do seznamu stanic lze vložit přímo adresu playlistu Groove Salad FLAC nebo AAC 128k. V nastavení **Kvalita HLS** na webu zvolte při zastaveném přehrávání **Auto**, **Nízká**, **Standardní** nebo **Vysoká**. Pevná volba se použije při příštím spuštění a vychází z datových toků nabízených playlistem. Auto zahájí nižší kvalitou a může ji měnit podle skutečné propustnosti a zvukové rezervy. Přechod vyžaduje shodnou deklaraci kodeků a zvukové skupiny i ověřený společný bod časové osy v playlistu. U živých playlistů bez společné kotvy zůstane počáteční kvalita. Limit playlistu je 16 KiB, 64 segmentů v jednom seznamu a cílová délka segmentu do 20 s. [Specifikace HLS](https://www.rfc-editor.org/rfc/rfc8216)

Obrazovka internetového rádia ukazuje místní čas přijímače a datový tok. U HLS, FLAC a Ogg se datový tok podle potřeby dopočítá po první sekundě dekódovaného zvuku. Názvy stanic zachovávají původní velké písmo, názvy skladeb běžnou velikost textu. Displej podporuje evropskou diakritiku z UTF‑8 i Windows‑1252, řečtinu a azbuku. Nepodporované znaky se na displeji zobrazí jako otazník. Uložené názvy a metadata zůstávají v Unicode.

Do předvolby lze vložit také HTTP(S) adresu WAV nebo streamu `audio/L16`. WAV používá 16bitové RIFF/WAVE PCM a podporuje běžný živý zápis FFmpeg s neznámou délkou. U `audio/L16` musí server v typu obsahu uvést `rate`. Vynechaný parametr `channels` znamená mono. Oba formáty přijímají jeden nebo dva kanály při 8 až 48 kHz. Pro živý zdroj používejte řádně ukončovaný HTTP chunked přenos. [Specifikace audio/L16](https://www.rfc-editor.org/rfc/rfc2586)

### Online katalog

V obrazovce internetového rádia otevřete katalog přidržením a otočením enkodéru. Při přehrávání lze katalog otevřít krátkým stiskem. Volby **Země**, **Žánry** a **Jazyky** otevřou seznam kategorií. Kliknutím na kategorii otevřete její stanice. **Všechny stanice** řadí podle názvu, **Populární** podle poslechů. Další nebo předchozí stránka se načte otočením přes okraj seznamu. Pro hledání názvu použijte editor a volbu **Hotovo**. Z výsledku lze stanici přehrát nebo uložit do stávajících předvoleb. Katalog vyžaduje Wi‑Fi a čas pro ověření TLS.

Ve webu otevřete **Internetové rádio → Online katalog**. Web a displej mají vlastní výběr a stránku. Po otevření země, žánru nebo jazyka zvolte **Hledat v kategorii** a zadejte část názvu stanice. Prázdný dotaz obnoví celou kategorii. V klidu může být další stránka připravená předem. Při listování dopředu se opakovaná UUID ze sousední stránky skryjí. Při návratu se znovu zobrazí výsledky podle pořadí katalogu.

Internetové rádio nabízí 250 předvoleb a osm číslovaných skupin. Na displeji otevřete **Online katalog → Předvolby**. Zde můžete filtrovat podle skupiny nebo vybranou stanici přejmenovat, přesunout, zařadit do skupiny či smazat. Na webu jsou předvolby po osmi na stránku. Změny předvoleb ukládejte při zastaveném přehrávání.

Import M3U/M3U8 a PLS má náhled před zápisem. Pro seznam až 250 stanic použijte **Soubor seznamu**. Vložený text je určen pro nejvýše 16 stanic. Pole zdrojové URL umožní vyřešit relativní cesty. HLS manifest zadejte jako URL streamu. **Export M3U** a **Export PLS** uloží názvy a původně uložené adresy v UTF‑8. Tyto formáty nepřenášejí katalogové UUID, skupiny, náhradní adresy ani historii. Importované URL používají kontrolu veřejné adresy. Vlastní LAN stream lze přidat ručně.

U katalogové předvolby můžete po zastavení poslechu vybrat **Obnovit adresu z katalogu**. Rádio to zkouší také samo při vybraných trvalých chybách streamu. Potvrzenou náhradní adresu uloží po ukončení zkušebního přehrávání. Mezi pokusy je nejméně jedna minuta. Historie posledních 20 úspěšně spuštěných katalogových stanic se ukládá s odstupem po ukončení přehrávání.

Při poslechu katalogové stanice lze ve webu zvolit **Načíst logo stanice** nebo **Skrýt logo**. Po obnovení stránky se zobrazí obrázek nebo stav stažení. Podporovány jsou PNG a JPEG do 32 KiB na veřejných HTTPS adresách. Náhled na displeji se může zobrazit při dostatečné rezervě zvuku pro neprokládané PNG nebo základní JPEG do 192 × 192 px. Vlastní LAN stream lze přidat ručně.

Katalog a identifikátory stanic poskytuje [Radio Browser](https://api.radio-browser.info/). Po uživatelském spuštění katalogové stanice rádio nahlásí výběr poskytovateli. Nedostupnost tohoto hlášení přehrávání nezastaví.

Při otáčení enkodéru se výběr drží poblíž středu i přes hranici stránky. Displej ukazuje okolní položky z předchozí a přednačtené stránky. Když sousední stránka ještě není připravená, zobrazí se stav načítání nebo čekání na konec poslechu.

V hlavičce **Radio Browser** je stav načítání, baterie a Wi‑Fi. Pozice je vpravo dole. Při otevření země, žánru nebo jazyka se jako předběžný celkový počet použije hodnota v závorce a označí se znakem `~`. Po dalším filtrování se do načtení poslední stránky zobrazí otazník.

### Ověření přerušovaného zvuku na přijímači

Ve webu **Internetové rádio** porovnejte dobu posledního Stop do konce úlohy a do obnovy tuneru. Nejvyšší doby připojení zahrnují náklady uvnitř síťového SDK, včetně TLS a u ruční URL také DNS. Samostatný údaj DNS je doba ověření veřejného cíle u katalogových a importovaných URL. Maximální doba zápisu do PCM fronty zahrnuje čekání na místo ve frontě. Katalogové počty jsou od startu rádia, údaje o přehrávači se resetují při startu streamu.

Rozlišené chyby HLS zahrnují neplatný playlist, neznámý kodek, chybu rozsahu bajtů, neplatnou časovou sekvenci, init segment, limit, poškozený segment, timeout, chybu šifrování a ochranu obsahu. Web ukazuje také fázi a poslední identifikovaný formát. Pro srovnání bez katalogu a s katalogem zaznamenejte každou slyšitelnou závadu a související čítače. Délku čekání uvnitř DNS a TLS na zařízení je nutné ověřit zvlášť.

1. Na každé paměťové variantě spusťte stejnou URL postupně z ruční předvolby, z uložené katalogové předvolby a přímo z katalogu. Zopakujte pro MP3, AAC a podporované HLS. Pro srovnání použijte stejný Wi‑Fi signál, pásmo Local FM a hlasitost.
2. Na stabilním zdroji porovnejte 30 minut přehrávání s katalogem zavřeným a 30 minut s listováním na displeji i webu. Zkuste jedno logo až po rozběhnutí zvuku. Sledujte poslech ze SI4732 i stránku **Internetové rádio**. Zaznamenejte reconnecty, aktuální a minimální zaplnění PCM fronty, maximální dobu čtení, výpadky PCM versus DMA, RSSI a rezervu interní RAM a PSRAM.
3. Na N8R2 zopakujte nejméně 100 průchodů katalogem a 50 cyklů přehrát, zastavit a změnit stanici. Simulujte přerušení Wi‑Fi a ověřte, že zastavení reaguje i při obnově spojení. Po zastavení ověřte návrat původní frekvence a po restartu předvolby a historii. Při každém slyšitelném výpadku zaznamenejte čas, stream, stav displeje a změnu čítačů.

V **Settings → Local FM** přepnete pole krátkým podržením a otočením enkodéru. Samotné otočení mění vybranou hodnotu a kliknutí ji uloží. Pro CCIR i OIRT lze nastavit špičkový zdvih ±25, ±35 nebo ±45 kHz. Výchozí hodnota je ±25 kHz. Změna se použije při příštím spuštění Local FM.

Na PC lze přehrát stažené MP3 nebo tělo HTTP odpovědi s ICY metadaty. Výstup je surové mono PCM16 little endian při 48 kHz. Volitelný poslední argument je hodnota hlavičky `icy-metaint`.

```sh
cmake -S dsp/local_fm -B build/local-fm
cmake --build build/local-fm --config Release
build/local-fm/ats-local-fm-replay stream.mp3 stream.pcm
```

U generátorů s více konfiguracemi je program v podadresáři `Release`. Na Windows má příponu `.exe`.

MP3 používá schválenou revizi `a01e51e230b58a27f234b60ceece2e76f501f517` z minimp3 (CC0-1.0). Sestavení používá zdrojový soubor z repozitáře. CBR stereo 44,1 kHz a VBR mono 32 kHz se proti nezávislému FFmpeg lišily nejvýš o jednu jednotku PCM16. Výsledek souhlasil pro vstupní bloky 1, 383 a 8 192 B a s výstupem omezeným na 37 rámců v jednom kroku. Po vložení ICY metadat zůstal výstup bitově shodný. Ověřen je také přechod mezi oběma formáty v jednom vstupu a odmítnutí useknutého rámce či metadat. [minimp3](https://github.com/lieff/minimp3/tree/a01e51e230b58a27f234b60ceece2e76f501f517)

## Podmínky přejímky na desce

- Při přehrávání na V4/V4B ověřit CBR/VBR, chunked, přesměrování, korektní a neplatné HTTPS, výpadek Wi-Fi, Stop při DNS/TLS i dekódování a interní heap, PSRAM, stack a zátěž CPU.
- R8a vyžaduje samostatný souhlas s aktivní RF zkouškou. Nejdřív se deterministickým tónem ověřit modulaci, stabilitu interní vazby, harmonické a ostatní obrazy. Dále ověřit zvuk ze sluchátek i reproduktoru a návrat ke stejnému naladění a jasu po Stop a chybě.
- Ověřit přidání, úpravu, smazání a uchování stanic po restartu. Z běžné obrazovky internetového rádia vyzkoušet CCIR i OIRT a alespoň jednu hodinovou relaci na každé dostupné variantě.

Do protokolu zapište revizi firmwaru, typ modulu, naladěnou frekvenci, naměřené spektrum a výsledek pro reproduktor i sluchátka. Po zkoušce tónu ověřte Stop a obnovu jasu za běhu streamu i při výpadku Wi-Fi. Před hodinovým během vypněte automatický spánek displeje a vypínací časovač. Zaznamenejte délku přehrávání na přijímači a případné výpadky nebo návrat do FM. Označte každý neprovedený bod jako `NOT RUN`.

Automatické přeladění ověřte z jiné FM frekvence, než je uložený kanál Local FM. Nechte tón dohrát a ověřte návrat k původnímu příjmu. Zopakujte se zastavením streamu a kontrolovaným odmítnutím obsazeného kanálu v měřicím zapojení.
