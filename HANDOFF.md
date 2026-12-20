# Stav projektu k 20. 12. 2026

Obnova navazuje na zálohu `main` v commitu `c388f4ea74ebc658996464b300f9ac9c2a63376b`. Dokumentovaný původ firmwaru je upstream v2.50, commit `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54` z 5. 12. 2026. Lokální remote `upstream` odkazuje na `esp32-si4732/ats-mini`. [Upstream vydání v2.50](https://github.com/esp32-si4732/ats-mini/releases/tag/v2.50)

## Nezávislá akvizice CW AUTO DEEP

- `implemented-unverified` na zařízení proti základu `fb172e85f2f78b4766f29ddc8a7ade25aeb62505`. Samostatná akvizice běží jen v CW AUTO DEEP. Čte čtyřsekundová okna z původní 12kHz PCM historie, v tichu dekodéru je posouvá o dvě sekundy a uvnitř okna používá 50% překryv FFT. Po obnovení znaků zamezuje duplicitám podle epochy, intervalu a tónu. Živý dekodér má přednost, dávka má limit 1,5 s. Změny jsou v `dsp/ft8/text_decoder.{h,cpp}`, `ats-mini/DigitalEngine.{h,cpp}`, `ats-mini/Digital.cpp` a `ats-mini/Web.cpp`. [Obsluha a diagnostika](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)
- `verified` na PC. Porovnání FFT 512/1024/2048 a prvního přehrání po I/Q dolní propusti je v `build/cw-deep-independent/probe.log`. Dvě centrované obálky s časovou shodou obnovily přesné `CQ TEST` v 15 případech nízké amplitudy a přesné `TEST` ve dvou případech s přidaným bílým šumem při −12 dB při značce před QSB v celém pásmu vzorkovaného PCM. NORMAL v těchto 17 případech nevydal znak. Formální sada prošla 28 případy a doplňkových 60 syntetických FSK oken nevydalo CW znak. Test skutečné PCM historie prošel přetočením kruhu a čekáním na vzorky a při mezeře, cizí epoše, přepsání nebo timeoutu nic nezveřejnil. Přehrání úplného okna spotřebovalo 370 dávek a 56 600 B hostitelské pracovní paměti. [Reprodukovatelná zkouška](docs/open/TEST_PLAN.md)
- `verified` regrese na PC. NORMAL prošel 162 páry včetně W1AW a úseku `last_500khz_cw.wav`. Stávající oprava AUTO DEEP prošla 51 případy a sedmi poruchami historie se shodou tras NORMAL proti zmrazené binárce. Výstupy 24 rozbalených WAV FT8/FT4/FT2 a vybraných WAV PSK31/63/125, RTTY a DTMF se shodují bajt po bajtu. Prošel hostitelský test Local FM waveform. Logy jsou v `build/cw-deep-independent/`.
- `verified` standardní sestavení PlatformIO v obou profilech. N8R2 má 4 040 256 B v obrazu, 93 156 B statické RAM a rezervu slotu 14,38 %. N16R8 má 4 042 512 B, 93 568 B statické RAM a rezervu 35,75 %. SHA-256 `firmware.bin` jsou `54d642607005f06dae7dc0d4b5021114686495166e96f8cca05ff134dbf54b9c` a `67205e20f8df0f36f7ff5ba285f0ec34f28d62f0595a5a66d3424487d1e77c97`. Log je v `build/cw-deep-independent/platformio-release.log`. `git diff --check` prošel.
- `implemented-unverified` na přijímači. Doba dávek, ADC dropy, odezva, skutečná špička DRAM/PSRAM, síťový souběh a čitelnost TFT jsou `NOT RUN`. Hostitelské ASan/UBSan a STOCK Arduino CLI nejsou v místním toolchainu dostupné. Úplná kontrola `prek` je `blocked`, nástroj není v místní offline cache.

## CW doladění a barevné kanály

- `implemented-unverified` na zařízení proti základu `fb172e85f2f78b4766f29ddc8a7ade25aeb62505`. V USB/LSB se při spuštěném CW ladí přímo z obrazovky po 10 Hz. **Auto x3** zobrazuje až tři barevné kanály v dosavadním audio rozsahu 300–1200 Hz. Automatické přelaďování se nepoužívá. Nezávislá akvizice AUTO DEEP je `planned` mimo schválenou úpravu. [Ovládání CW](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)
- `verified` na PC. Směs tónů 430/755/1050 Hz v rychlostech 20/18/24 WPM vrátila přesně tři referenční texty a tři odlišné kanály. V 20 sekundách dříve zaznamenaného RTTY vícetónový režim nevydal žádný znak. Hostitelský dekodér při tomto přehrání vykázal 17 312 B pracovní paměti. Výsledky jsou v `build/cw-multitone/approved-three.log`. TFT, BFO, odezva a headroom při souběhu na přijímači jsou `NOT RUN`.
- `verified` hostitelská regrese. NORMAL prošel 162 případy včetně W1AW a úseku `last_500khz_cw.wav`. Stávající AUTO DEEP prošel 51 případy včetně sedmi simulovaných závad historie. Logy jsou v `build/cw-multitone/approved-normal.log` a `build/cw-multitone/approved-deep.log`.
- `verified` standardní sestavení PlatformIO. N8R2 má 4 034 112 B v `firmware.bin`, 93 092 B statické RAM a rezervu slotu 14,51 %. N16R8 má 4 036 400 B, 93 504 B statické RAM a rezervu 35,84 %. Logy jsou v `build/cw-multitone/platformio-n8r2-final.log` a `build/cw-multitone/platformio-approved.log`. Kontrola `git diff --check` prošla. Úplná kontrola `prek` je `blocked`, nástroj není v místní offline cache.

## Mapa světa ve FT dekodérech a záhlaví internetového rádia

- `implemented-unverified` na zařízení. Internetové rádio má samostatná pole pro místní čas, Wi-Fi a baterii. Ve FT8, FT4 a FT2 lze přejít ze seznamu přímo na mapu. Mapa opakovaně používá podklad v PSRAM při nezměněném výřezu a přepočítává polohy při nových výsledcích. Rozložení na TFT a prodleva ovládání při aktivním dekódování jsou `NOT RUN`.
- `verified` na PC. Všechny tři mapové hlavičky odpovídají výstupu generátoru z Natural Earth v5.1.2. Kontrola ověřila rastr 720 × 360 s jezerem, vzorky pevniny a oceánu, 3 816 vrcholů pozemních hranic a jejich pokrytí v šesti oblastech světa. Přímá azimutální projekce odpovídala referenci ve 12 000 případech. Protokol je v `build/world-map/validation.log`. [Obsluha a zdroje mapy](docs/open/DX.md#stanice-radar-a-mapa-světa)
- `verified` standardní sestavení PlatformIO. N8R2 má 4 031 536 B v `firmware.bin`, 93 020 B statické RAM a rezervu slotu 14,56 %. N16R8 má 4 033 808 B, 93 416 B statické RAM a rezervu 35,88 %. Protokol je v `build/world-map/platformio-final.log`. `git diff --check` prošel. Úplná kontrola `prek` je `blocked`, nástroj není v místní offline cache.

## Automatické HF Conditions

- `verified` sestavení standardních profilů PlatformIO. N8R2 má 3 601 120 B v `firmware.bin`, 92 132 B statické RAM a rezervu slotu 23,68 %. N16R8 má 3 603 376 B, 92 528 B statické RAM a rezervu 42,73 %. Logy jsou v `build/hf-auto-n8r2-final.log` a `build/hf-auto-n16r8-final.log`.
- `implemented-unverified` na zařízení. Po otevření HF Conditions se při platném UTC a dostupné Wi‑Fi načtou chybějící nebo stará data NOAA SWPC a KC2G. QTH se používá lokálně. Výpočet porovnává HF pásma s orientačním rozmezím MUF pro krátkou nebo dlouhou trasu k šesti cílům. Uvádí pokrytí, stáří a samostatný ukazatel NVIS. Pozorované dekódy zůstávají na stránce Band Activity a volitelný import na Imported P.533. [Obsluha, zdroje, atribuce a omezení](docs/open/DX.md#počasí-a-hf-podmínky)
- `verified` na PC. Parser prošel živou odpovědí KC2G z 19. 12. 2026 v 11:01 UTC a syntetickými případy včetně dělení vstupu po bajtu, duplicit, neplatného UTC, přerostlého záznamu a neúplné odpovědi. V tomto snímku bylo 11 použitelných záznamů. Z Prahy do Berlína měl výpočet pokrytý jeden z jednoho skoku a odhad MUF 6,73–9,04 MHz. Prosincový model CQDX pro JO62 → JO70 vracel v nejbližším slotu 12 UTC MUF 8,7 MHz pro 40 m. Jde o orientační porovnání jednoho vzorku s měsíčním modelem získaným 19. 12. 2026, 11:14 UTC. U ostatních cílů a dlouhých tras chyběl alespoň jeden skok. Hostitelská kontrola pokryla NVIS, datovou hranici, antipody a vypršení platnosti. Nezávislé srovnání pro více tras a ročních období je `NOT RUN`. [Referenční model CQDX](https://cqdx.io/api/docs)
- `verified` na PC. Prošlo všech 480 porovnání FT8 Normal a Auto Deep nad 240 rozbalenými WAV s 3 825 shodnými záznamy. Prošel úplný hostitelský replay včetně R7, Packet/APRS a CW. U CW byly dva volitelné případy nedostupné. Prošly čtyři stávající testy parserů, hostitelský test průběhu Local FM a kontrola playlistů HLS. Protokoly jsou v `build/hf-auto-regression/`, `build/hf-auto-all-replay/` a `build/hf-auto-parser/`. `git diff --check` prošel. Úplná kontrola `prek` je `blocked`, nástroj není v místním prostředí ani v offline cache.
- `implemented-unverified` Běh na přijímači, první start bez HFR, restart offline, chyby sítě a souborového systému, čitelnost obou rozložení, konfigurace STOCK mimo standardní profily PlatformIO, souběh ADC/DSP a audio, špička heapu a minimum zásobníku jsou `NOT RUN`. Limit automatických veřejných dotazů zahrnuje omezené DNS, TLS a postupné čtení odpovědi. Volitelný vlastní odkaz HFR a Weather používají stávající HTTP klient s časovým limitem operace. [Paměťový rozpočet](docs/open/MEMORY_BUDGET.md#zásobník-při-aktualizaci-hf-a-weather)

## HLS v internetovém rádiu

- `implemented-unverified` **Settings → FM Range** určuje běžné ladění v CCIR, OIRT nebo OIRT/CCIR. Obě dřívější volby s prioritou se načtou jako OIRT/CCIR. Auto hledá nejdřív v opačném pásmu, pokud běžný přijímač používá jen jedno pásmo. Při volbě obou pásem se používá společné pořadí podle vypočtené síly obrazu 40MHz výstupu I²S. Pevný kanál se vybírá ze stejného kompatibilního seznamu bez rozdělení podle pásma běžného příjmu. Auto přeskočí obsazené kandidáty a před povolením výstupu zopakuje kontrolu. Obrazovka ztiší přijímač hned při otevření a po zastavení ho nechá ztišený až do odchodu. [Obsluha a rozsahy](docs/open/LOCAL_FM.md#internetové-rádio-přes-local-fm)
- `verified` na PC. Všechny tři způsoby řazení obsahují 105 unikátních kandidátů. Počáteční kandidát je 65,8 MHz při prioritě OIRT, 98,3 MHz při prioritě CCIR a 65,8 MHz v obou pásmech dohromady. Odhad se shoduje s výpočtem `|sin(x)/x|` s absolutní odchylkou pod 0,000001. Skutečné pořadí intenzit a chování ztišení na fyzickém přijímači jsou `NOT RUN`.
- `verified` sestavení verze se spektrálním řazením v obou standardních profilech PlatformIO. N8R2 má 3 921 840 B v `firmware.bin` a rezervu slotu 16,89 %. N16R8 má 3 924 096 B a rezervu 37,63 %. Log je v `build/inet-fm-spectrum-platformio.log`. Prošel stávající hostitelský test Local FM waveform a `git diff --check`.
- `verified` na PC. Kontrola ověřila obě hranice příjmu, mezeru mezi pásmy a kompatibilitu všech 63 kanálů CCIR a 42 kanálů OIRT se stávajícím výstupem. Prošel Local FM waveform a `git diff --check`. `prek` je `blocked`, nástroj není v místní offline cache. Obsazený kanál, průběh ztišení na STOCK a ADC1_MOD, obnovení zvuku a RF výstup jsou na zařízení `NOT RUN`.
- `verified` finální sestavení obou standardních profilů PlatformIO. N8R2 má 3 921 248 B v `firmware.bin`, 92 172 B statické RAM a rezervu slotu 16,90 %. N16R8 má 3 923 520 B, 92 568 B statické RAM a rezervu 37,64 %. Protokoly jsou v `build/inet-auto-fm-n8r2-final.log` a pro N16R8 v `build/inet-auto-fm-platformio.log`.

- `implemented-unverified` obrazovka internetového rádia ukazuje místní čas přijímače a při chybějícím údaji od dekodéru odhaduje bitrate z bajtů a délky dekódovaného zvuku. Názvy z ICY metadat zachovávají UTF‑8 a přijímají starší Windows‑1252. FM RDS PS a RadioText se pro zobrazení převádějí z EBU Latin do UTF‑8. [Zdroj převodní tabulky RDS](https://github.com/bales0/SI4684-FMDAB-Receiver/blob/main/src/si4684.cpp)
- `verified` na PC. Prošel převod českého RDS textu, zachování UTF‑8 při příjmu názvu skladby po jednotlivých bajtech, převod Windows‑1252 včetně uvozovek a eura a zkrácení na hranici znaku. Ověřena dostupnost českých a slovenských glyfů ve fontu LovyanGFX. Čitelnost TFT a naměřený bitrate živých stanic na zařízení jsou `NOT RUN`.
- `verified` obě běžná sestavení PlatformIO. N8R2 má 3 918 240 B v `firmware.bin`, 92 156 B statické RAM a rezervu slotu 16,96 %. N16R8 má 3 920 496 B, 92 552 B statické RAM a rezervu 37,69 %. Font přidává přibližně 301 KiB do flash. Logy jsou v `build/inet-metadata-platformio.log` a `build/inet-metadata-n8r2-final.log`. Prošel hostitelský test Local FM i `git diff --check`. `prek` je `blocked`, nástroj není v místní offline cache.

- `implemented-unverified` oprava po hlášení „Invalid stream or playlist“. FLAC ve fMP4 zachovává hranice rámců až k dekodéru ESP32. Stav „Invalid playlist“ se zobrazí při chybě playlistu a „Audio decode error“ při chybě dekodéru. Původní příčina na přijímači nebyla přímo ověřena.
- `verified` na PC. Aktuální Groove Salad FLAC prošel se stejnou adresou a HTTP hlavičkami jako přijímač. Dva fragmenty obsahovaly 234 úplných rámců FLAC 48 kHz, 16 bitů, největší měl 13 200 B. Po rozbalení je PCM SHA‑256 shodné s přímým dekódováním fMP4. Protokol je v `build/hls-fmp4/live-recheck/validation.log`.
- `verified` oprava se sestavila běžným PlatformIO pro `universal-n8r2` (3 606 464 B) i `universal-n16r8` (3 608 672 B). Prošel také hostitelský test Local FM waveform. Log sestavení je v `build/hls-fmp4/platformio-frame-fix-final.log`. Přehrání FLAC přes dekodér ESP32 a výstup Local FM je `NOT RUN`.
- `verified` sestavení fMP4 v obou standardních profilech PlatformIO. N8R2 má 3 606 128 B v `firmware.bin`, 92 132 B statické RAM a rezervu slotu 23,58 %. N16R8 má 3 608 368 B, 92 528 B statické RAM a rezervu 42,65 %. Log je v `build/hls-fmp4/platformio.log`. `git diff --check` prošel. Úplná kontrola `prek` je `blocked`, nástroj není v místní offline cache.
- `implemented-unverified` na zařízení. Internetové rádio přijímá nešifrované HLS s AAC/ADTS, AAC v MPEG‑TS nebo čistě zvukové fMP4 s AAC‑LC a FLAC. fMP4 podporuje jednu zvukovou stopu a jeden běh vzorků na fragment. Inicializace a tabulka vzorků využívají pracovní paměť v PSRAM. Změna inicializačního souboru se uplatní po obnovení spojení. Stávající ověřování HTTPS a výstup Local FM se používají i pro fMP4. Šifrované playlisty, rozsahy bajtů, multiplexované video a explicitní nespojitosti jsou `unsupported`. [Obsluha internetového rádia](docs/open/LOCAL_FM.md#internetové-rádio-přes-local-fm)
- `verified` na PC. Parser zpracoval inicializaci a dva veřejné fragmenty Groove Salad FLAC (234 vzorků fMP4) i AAC 128k (936 vzorků fMP4) stažené 19. 12. 2026. Po rozbalení a dekódování pomocí FFmpeg měly oba kodeky shodný PCM SHA‑256 s původním fMP4. Stejná kontrola prošla na nezávisle zabalených mono vzorcích 44,1 kHz. Prošel parser ADTS a MPEG‑TS playlistů, MP3 CBR/VBR odpovídají referenci a prošel Local FM waveform. Vzorky a protokoly zůstávají v ignorovaném `build/hls-fmp4/`. Běh streamu přes dekodér ESP32 a Local FM, obnovení playlistu a špička paměti zůstávají `NOT RUN`. [SomaFM Groove Salad](https://somafm.com/groovesalad/)
- `verified` starší sestavení ADTS/MPEG‑TS a obrazy obou profilů mají záznamy v `build/inet-hls.log`, `build/inet-hls-n8r2-final.log` a `build/inet-hls-images.json`.
- `verified` na PC. Parser načetl dva referenční playlisty z FFmpeg se čtyřmi MPEG‑TS segmenty a pěti ADTS segmenty. Ověřen je výběr varianty, relativní adresy, zachování HTTPS a odmítnutí nepodporovaných nebo neúplných playlistů. CBR/VBR MP3 reprodukce odpovídá referenci, prošel Local FM waveform a čtyři stávající testy parserů. Obnovování živého playlistu, přechody mezi segmenty a špička paměti nebo zásobníku při přehrávání na přijímači jsou `NOT RUN`.

## Ogg a FLAC v internetovém rádiu

- `verified` sestavení a obrazy obou profilů PlatformIO. N8R2 má 3 575 664 B aplikace, 91 964 B statické RAM a rezervu 24,22 %. N16R8 má 3 577 888 B aplikace, 92 360 B statické RAM a rezervu 43,13 %. Ověřena SHA‑256, kontrolní suma obrazu a shoda oddílů. Protokol a hashe jsou v `build/inet-ogg-flac.log` a `build/inet-ogg-flac-images.json`.
- `implemented-unverified` na zařízení. Internetové rádio přijímá Ogg Vorbis, Ogg Opus a FLAC přes HTTP(S). Vedle MIME podporuje pro obecný typ odpovědi koncovky `.ogg`, `.oga`, `.opus` a `.flac`. Používá parser a dekodéry ze stejné připnuté revize Espressif jako AAC. Přijímá mono/stereo do 48 kHz a PCM 16, 24 nebo 32 bitů. Výstup přechází do dosavadní mono cesty Local FM. [Původ knihovny](third_party/espressif-aac/README.md)
- `verified` na PC. Výsledky MP3 CBR/VBR jsou bitově shodné s referencí. Prošel Local FM waveform a čtyři stávající testy parserů. FFmpeg přečetl referenční vzorky Vorbis 44,1 kHz, Opus 48 kHz a FLAC 44,1 kHz s dvěma kanály. Živé dekódování Ogg/FLAC, výkon při 80 MHz a špička paměti s Wi‑Fi a Local FM jsou `NOT RUN` na zařízení.

## Volba zdvihu Local FM a AAC

- `verified` sestavení a obrazy obou profilů PlatformIO. N8R2 má 3 369 392 B aplikace, 91 948 B statické RAM a rezervu 28,59 %. N16R8 má 3 371 632 B aplikace, 92 344 B statické RAM a rezervu 46,41 %. Ověřena SHA‑256, kontrolní suma obrazu a shoda oddílů. Protokoly a hashe jsou v `build/inet-aac-local-fm.log`, `build/inet-aac-local-fm-n8r2-final.log` a `build/inet-aac-local-fm-images.json`.
- `implemented-unverified` na zařízení. **Settings → Local FM dev** ukládá společný zdvih ±25, ±35 nebo ±45 kHz. Výchozí zdvih je ±25 kHz, včetně načtení staršího nastavení. Volba se uplatní při příštím přehrání nebo tónu na CCIR i OIRT.
- `implemented-unverified` na zařízení. Internetové rádio přijímá AAC-LC, HE-AAC a HE-AACv2 v ADTS přes HTTP(S). Přijímá mono/stereo s dekódovanou vzorkovací frekvencí do 48 kHz a využívá dosavadní cestu ICY, PCM a Local FM. Stav dekodéru se uvolňuje při konci přehrávání nebo novém spuštění dekodéru. HLS, AAC v MP4 a Opus jsou `unsupported`. [Původ a licence knihovny](third_party/espressif-aac/README.md)
- `verified` na PC. Výsledky MP3 CBR/VBR jsou bitově shodné s uloženou referencí. Prošel Local FM waveform, čtyři stávající testy parserů a kontrola 384 rámců referenčního ADTS souboru AAC-LC. Skutečný živý AAC, zátěž při 80 MHz, výkon PCM, zásobník, spotřeba paměti dekodéru a měření zvuku a spektra pro vyšší zdvih zůstávají `NOT RUN`.

## Delší bufferování internetového rádia

- `verified` sestavení obou profilů v PlatformIO. N8R2 má 3 250 688 B aplikace a 91 932 B statické RAM, N16R8 má 3 252 960 B a 92 328 B. Ověřena SHA‑256, kontrolní součet a shoda oddílů. Výsledky jsou v `build/inet-buffering.log` a `build/inet-buffering-images.json`.
- `implemented-unverified` na zařízení. Přijímač se před přehráním snaží vyhradit až 384 001 B PSRAM pro čtyři sekundy PCM. Při nedostatku souvislé paměti zkouší 2,5 s a 1,5 s. Při startu a novém naplnění čeká na tři čtvrtiny fronty. Web vykazuje špičku výstupní fronty místo mezifronty dekodéru. Neúplný PCM blok se doplní v původní časové lhůtě před vyhlášením výpadku.
- `implemented-unverified` na zařízení. Při vyprázdnění PCM fronty internetové rádio pozastaví výstup a nejvýše dvakrát doplní PCM ze stejného HTTP spojení. Po 30 s souvislého audio výstupu se počítadlo obnov může vynulovat. Před opětovným spuštěním výstupu firmware znovu ověří naladění a volný kanál. Výpadek DMA nebo ztráta spojení používá stávající postup obnovy. Provoz na živém streamu a měření rezervy PSRAM na přijímači jsou `NOT RUN`.
- `verified` na PC. Prošel Local FM waveform a čtyři stávající testy parserů.

## Obnova výpadků internetového rádia

- `verified` sestavení obou univerzálních profilů v PlatformIO. N8R2 má 3 250 208 B aplikace a 91 932 B statické RAM, N16R8 má 3 252 464 B a 92 328 B. Ověřena SHA‑256, kontrolní součet a shoda oddílů. Protokol a hashe jsou v `build/inet-recovery.log` a `build/inet-recovery-images.json`.
- `implemented-unverified` na zařízení. PCM fronta Local FM pro stream pojme až 1,5 s a při startu se plní do 1 s. Při výpadku spojení nebo underrunu přehrávač z hlavní nabídky provede až tři pokusy o obnovu. Před obnovením RF znovu ověří ladění a volný kanál. Po neúspěšné obnově vrátí původní příjem. Tón si ponechává původní velikost fronty.
- HTTPS má delší lhůtu pro navázání spojení. Hlášení rozlišují chybu certifikátu, selhání TLS, přerušení spojení a nepodporované formáty. Ověřování certifikátu se využívá dál. Podporovaný zvuk zůstává MP3 přes HTTP(S). Přibyly běžné typy obsahu pro MP3 a M3U/PLS. HLS, AAC a Opus jsou `unsupported`. [Obsluha Local FM](docs/open/LOCAL_FM.md#internetové-rádio-přes-local-fm)
- `verified` na PC. Prošel Local FM waveform a výstupy PCM z MP3 CBR/VBR jsou bitově shodné s uloženou referencí. Dávkované přerušení živého streamu, automatický návrat v CCIR/OIRT a rezerva paměti s Wi‑Fi zůstávají `NOT RUN` na zařízení.

## Hlavní nabídka a restart při aktualizaci HF

- `verified` sestavení. Standardní `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8` prošlo v obou profilech. N8R2 má 3 248 976 B aplikace a 91 932 B statické RAM, N16R8 má 3 251 200 B a 92 312 B. Ověřena SHA‑256, kontrolní suma obrazu a shoda oddílů. Výsledky jsou v `build/inet-menu-hf-reset.log` a `build/inet-menu-hf-reset-images.json`.
- `implemented-unverified` na zařízení. Internet radio je v hlavní nabídce a přehrávač vedle uloženého názvu zobrazí odlišný název stanice z hlavičky `icy-name`. Název skladby či pořadu zůstává samostatný.
- Na COM8 byla zachycena hláška `Guru Meditation Error: Core 1 panic'ed (Double exception)` bez použitelného backtrace. Starší sestavení používalo v těle úlohy aktualizace 3 072 B z přidělených 6 144 B před započtením volaných funkcí. Po přesunu pracovních dat do PSRAM má tělo úlohy v objektu pro ESP32‑S3 rámec 640 B a úloha má přidělených 12 288 B. Jde o možnou příčinu podle rozboru obrazu. `implemented-unverified` opakování aktualizace HF a Weather na přijímači, ověření nejmenší rezervy zásobníku a přesná příčina původního pádu.
- `verified` na PC. Prošly čtyři stávající testy parserů, Local FM waveform a kontrola vzorků Open‑Meteo, NOAA a ITU‑R P.533.

## Internetové rádio a stahování tras HF

- `verified` sestavení. `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8` prošlo v obou profilech. N8R2 má 3 248 704 B aplikace, 91 932 B statické RAM a rezervu 31,15 %. N16R8 má 3 250 944 B aplikace, 92 312 B statické RAM a rezervu 48,33 %. Ověřena kontrolní suma segmentů, SHA‑256 a shoda oddílů s etapou 4. Výstupy ověření jsou v `build/inet-radio-hf.log` a `build/inet-radio-hf-images.json`.
- `implemented-unverified` v novém firmware na přijímači. Internet radio má plnou obrazovku a přehrává MP3 přes existující Local FM. Web nabízí vytvoření, úpravu a smazání až 16 názvů a adres. Dříve uložené tři adresy se načítají ze starých klíčů. Web zvolí CCIR, OIRT nebo pásmo podle Local FM a přehrávač naladí uložený kanál příslušného pásma. Obnova používá stávající cestu Local FM. Podle uživatele jeho nová hardwarová vazba funguje na CCIR i OIRT bez nabíječky. Při této změně se zařízení neflashovalo a ovládání, NVS po restartu, potvrzení kanálu i provoz obou pásem z nového menu čekají na ověření. [Obsluha internetového rádia](docs/open/LOCAL_FM.md#internetové-rádio-přes-local-fm)
- `implemented-unverified` na zařízení. HF Conditions volitelně stahuje připravený HFR1 z uložené přímé HTTPS adresy při ruční nebo povolené automatické aktualizaci. Ověří limit, formát a CRC. Chybný přenos ani souběžný ruční import nenahradí poslední platný soubor. Při nezměněném souboru se flash nepřepisuje. Přijímač neodesílá QTH a pro výpočet trasy potřebuje soubor připravený na PC nebo na zdrojovém serveru. [Stažení souboru trasy](docs/open/DX.md#offline-import-p533)
- `verified` na PC. Prošly čtyři stávající testy parserů, test Local FM waveform a kontrola vzorků Open‑Meteo, NOAA a ITU‑R P.533. MP3 CBR a VBR daly bitově shodné PCM s uloženou referencí. Kontroly upravených souborů prošly s vynechanou normalizací smíšených konců řádků kvůli nastavení CRLF na Windows. Živý HTTPS přenos připraveného HFR1 a flashová aktivace na přijímači jsou `NOT RUN`.

## DX a HF, etapa 4 z 18. 12. 2026

Etapa 4 navazuje na lokální etapy 1–3 nad `0be49ba0941c12c97d8cf78ff70b84155dd4db7e`. Ovládání přijímače a offline import tras popisuje [návod DX](docs/open/DX.md#offline-import-p533).

- `verified` sestavení. `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8` prošlo v obou profilech. N8R2 má 3 237 664 B aplikace, 91 572 B statické RAM a rezervu 31,38 %. N16R8 má 3 239 904 B aplikace, 91 968 B statické RAM a rezervu 48,50 %. Ověřena kontrolní suma segmentů, interní SHA‑256, obsah sloučených obrazů a shoda oddílů s etapou 3. Protokol je v `build/dx-stage4-final.log`, hashe v `build/dx-stage4-images.json`.
- `implemented-unverified` na zařízení. HF Overview načítá lokální výsledky ITU‑R P.533 pro aktuální UTC měsíc a hodinu, QTH v dosahu 10 km od modelovaného příjmu a zvolenou krátkou nebo dlouhou trasu. Zobrazí základní a provozní MUF a základní spolehlivost vůči požadavku. Přijímač může načíst až 1 024 výpočtů v jednom souboru HFR1 s CRC. Bez shody ukazuje UNKNOWN. Import je volitelný, model se na mikrokontroléru nespouští. [Zdroj modelu ITU](https://github.com/ITU-R-Study-Group-3/ITU-R-HF)
- `implemented-unverified` na zařízení. Space Weather zobrazuje doložený souhrn 1dB útlumu D‑RAP v mřížce 20 × 20° a nejvýše šest platných textových výstrah NOAA. Výstrahy mají vydání, platnost, deduplikaci a expiraci. NOAA cache uchová platná data jednotlivých zdrojů i při selhání WWV nebo kontrolovaného zdroje. Weather má sedm dní, vlhkost, rosný bod, tlak, vítr a 24h graf. Volitelný CET/CEST používá pravidla střední Evropy a fallback na UTC. Automatické počasí je výchozí vypnuté. Souhlas je vázaný na konkrétní QTH a zařízení odesílá jen souřadnice na dvě desetinná místa.
- `verified` na PC. Parser počasí zpracoval 1 722 B skutečné odpovědi Open‑Meteo pro veřejné souřadnice Prahy. Prošel výpadek volitelných hodnot, obě hranice změny CET/CEST a čtení cache DXA2–DXA5 včetně odmítnutí porušeného CRC. Tabulka 42 469 B NOAA D‑RAP prošla kontrolou 90 × 90, odmítnutím neúplného přenosu a kontrolou agregace na pólech a datové hranici. Výstrahy 25 247 B včetně opravy a zrušení staršího watch daly platný záznam 1145 s koncem 22. 12. v 00:00 UTC. Pro trasu Kranji–Peking je z referenčního reportu ITU importováno 6,200 MHz, základní MUF 27,770 MHz, provozní MUF 36,101 MHz a základní REL 1,55 %. Ověřeno CRC a odmítnutí duplicitní prognózy. Další reálné trasy a UTC hodiny nebyly proti modelu porovnány. [Referenční report](https://github.com/ITU-R-Study-Group-3/ITU-R-HF/blob/master/ITURHFProp/ReportsPDD190122-124921.txt)
- `verified` na PC. Ve všech 1 440 porovnáních FT8, FT4 a FT2 v Normal a Deep byly stejné výsledky jako v etapě 3. Použily se rozbalené FT8 WAV. Sady AUTO DEEP, audio, supplemental, WSPR, R7a, Packet, CW a R7 daly stejné dekódování. Nahrávka `SSTV/sstv_sample.wav` má nadále nula rozpoznaných řádků. Prošly čtyři parsery, dva FFT testy a Local FM waveform. Výsledky leží v `build/dx-stage4-host/`.
- `blocked` živé foF2 po HTTP 429 na veřejném GIRO FastChar, Tropo DX bez ověřených přízemních profilů a předpovědi. LUF není v použitém reportu. 24 s je rozpočet mezi operacemi síťového klienta, blokující DNS může zrušení protáhnout. Ověření nejhorší celkové lhůty, výpadku Wi‑Fi/TLS, cache a plného LittleFS, fyzického enkodéru v obou layoutech, souběhu s příjmem a dynamické paměti zůstává `NOT RUN` na zařízení.
- Cache DXA2–DXA4 se načítají vedle DXA5. Při návratu ke staršímu firmwaru zůstávají NVS a databáze použitelné, nový soubor cache počasí/HF starší firmware vynechá a vytvoří při vlastní aktualizaci. Samostatné soubory HFR1 a DXS1 může starší firmware ponechat na disku. Aktualizace cache a import nenahrazují uložené stanice.

## DX a HF, etapa 3

- `verified` sestavení. `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8` prošlo v obou profilech. N8R2 má 3 218 016 B aplikace, 89 540 B statické RAM a 31,80 % rezervy. N16R8 má 3 220 240 B aplikace, 89 920 B statické RAM a 48,82 % rezervy. SHA‑256 uvnitř obou obrazů a velikosti oddílů prošly kontrolou. Protokol je v `build/dx-stage3-final.log`, hashe v `build/dx-stage3-images.json`.
- `implemented-unverified` na zařízení. Dva profily ETM+ a Band Watch pokrývají zvolený rozsah v aktuálním pásmu. Přijímač po skončení nebo zrušení obnovuje frekvenci, SSB BFO, AGC a režimy ztlumení. Dočasné ladění nemění uložený VFO. Digitální Band Watch čeká na ukončení vlastního dekodéru před přeladěním. Dva profily lze používat na různých pásmech po ručním výběru pásma. Souhrny dekódů jsou trvalé, posledních 128 měření ETM+ a Band Watch zůstává v RAM do restartu. [Obsluha](docs/open/DX.md#etm-a-band-watch)
- `implemented-unverified` na zařízení. Pětiminutové agregace podle pásma a režimu, odhad pomocí sjednocené 64bitové mapy značek, monotónní měření poslechu a značení neúplných výsledků. DX soubor HFA1 má CRC a vyměňuje se atomicky. Četnost zápisu je omezena na jeden pokus za 30 minut a vyžaduje volný přijímač i rezervu LittleFS. NCDXF ukazuje očekávané sloty souběžně s RSSI/SNR kanálu. RDS diagnostika využívá stávající skupiny a indikátory chyb bloků. [NCDXF/IARU](https://www.ncdxf.org/beacon/)
- `verified` na PC. Simulace 57 600 dekódů za 24 hodin obsadila 288 souhrnů pro jedno pásmo a režim. Ověřen je odhad a jeho saturace, rotace při naplnění v několika pásmech a režimech, odmítnutí chybějícího UTC a starých položek po rotaci, okno přes půlnoc a hranice digitálních slotů. Čtyři testy parserů, dva FFT testy a Local FM waveform prošly.
- `verified` na PC. 1 440 porovnání FT8, FT4 a FT2 v Normal a Deep odpovídá etapě 2, FT8 použilo rozbalené WAV. Sady AUTO DEEP, audio, supplemental, WSPR, R7a, Packet, CW a R7 mají shodná data jako etapa 2. `SSTV/sstv_sample.wav` má nadále nula rozpoznaných řádků. Prošly `git diff --check` a cílené kontroly upravených souborů s přeskočenou normalizací CRLF. Výsledky jsou v `build/dx-stage3-host/`.
- `implemented-unverified` na zařízení. Obnova po výpadku, plný LittleFS, přerušení scanu, fyzické časování slotů, SSB/BFO/AGC, RDS a souběh s Local FM čekají na přejímku. Dynamické využití paměti, výkon a opotřebení flash jsou `NOT RUN`.

## DX a HF, etapa 2 z 18. 12. 2026

Etapa 2 navazuje na ověřené lokální změny etapy 1 nad `0be49ba0941c12c97d8cf78ff70b84155dd4db7e`. Obsluha společné mapy, historie a exportu je v [návodu DX](docs/open/DX.md).

- `verified` sestavení. `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8` prošlo v obou profilech. N8R2 má 3 204 208 B aplikace, 88 452 B statické RAM a 32,09 % rezervy. N16R8 má 3 206 464 B aplikace, 88 848 B statické RAM a 49,03 % rezervy. Ověřena interní SHA‑256 obou obrazů a velikosti oddílů factory a LittleFS. Protokol je v `build/dx-stage2-acceptance.log` a hashe v `build/dx-stage2-images.json`.
- `implemented-unverified` na zařízení. Společný offline renderer používá Natural Earth v5.1.2 a podporuje výřez všech nebo vybraných bodů, evropské pobřeží a volitelné hranice, posun, měřítko, azimutální ekvidistantní pohled z QTH, soumrak a geometrické krátké i dlouhé trasy. Vybraný kandidát je zvýrazněný a shluky mají počet bodů. Evropu lze znovu převést příkazem v návodu DX. [Podmínky Natural Earth](https://www.naturalearthdata.com/about/terms-of-use/)
- `implemented-unverified` na zařízení. Příjem místně sbírá omezené souhrny značek po režimech. Přednost má přímo dekódovaný lokátor, dále dřívější lokátor ze session nebo časově ověřený lokátor ze souhrnů s limitem 30 dnů, potom přibližná entita CTY. Historie a CSV mají oddělené ukládání a smazání. Souhrny DXH1 lze stáhnout a nahradit ověřenou zálohou s CRC. Zápis do LittleFS čeká na volný přijímač. Systém neposílá výsledky externí službě.
- `verified` na PC. Parser DXH1 ověřen na správných datech, zkráceném souboru, poškozeném CRC, duplicitách, chybných značkách a rozporném čase. Testováno numerické chování kolem datové hranice, na pólech, u antipodu a při chybějícím QTH, včetně shody konců krátké a dlouhé trasy. Hranice a pobřeží Evropy jsou reprodukovatelné ve stejných bytech. JavaScript historie prošel kontrolou syntaxe.
- `verified` na PC. Typovaná metadata otestována na FT8, FT4, FT2, WSPR, JT9, JT65A/B, FST4 a FST4W. Volný JS8 text zůstal bez identity, syntetický adresovaný rámec vrátil `K1ABC/P`. Zdroj AX.25 je z ověřovaného adresního pole rámce, poloha z APRS payloadu není součástí tohoto rozsahu. U JTTY se samostatná poloha nepřiřazuje k jiné zprávě. Testy a výstupy jsou v `build/dx-stage2-host/`.
- `verified` na PC. FT8, FT4 a FT2 v Normal a Deep odpovídají výstupům etapy 1 ve 1 440 porovnáních s krátkým doběhem. FT8 použilo 240 rozbalených WAV. Sady AUTO DEEP, audio, supplemental, WSPR, R7a, Packet, CW a R7 mají shodná data jako etapa 1. Prošly čtyři parserové testy, dva FFT testy a Local FM waveform. `SSTV/sstv_sample.wav` má nadále nula rozpoznaných řádků. Prošly kontroly upravených souborů, kontrola smíšených konců řádků byla přeskočená kvůli nastavení CRLF na Windows.
- `implemented-unverified` na zařízení. Fyzicky je potřeba ověřit oba layouty, práci enkodéru, výměnu QTH, plné LittleFS, ztrátu napájení při ukládání a souběh TFT, Wi‑Fi a DSP. Dynamická RAM, PSRAM, ADC a latence renderu jsou `NOT RUN`. `planned` etapa 3 ETM+ a etapa 4 HF.

## DX a HF, etapa 1 z 18. 12. 2026

Etapa vychází z `0be49ba0941c12c97d8cf78ff70b84155dd4db7e`. Importéry a jejich datové zdroje, licence, příkazy a obsluha jsou v [návodu DX](docs/open/DX.md#balíky-stanic). Výchozí sestavení zůstává standardní PlatformIO v lokálním `main`.

- `verified` sestavení obou profilů pomocí `pio run --jobs 14 -e universal-n8r2 -e universal-n16r8`. N8R2 má 3 160 432 B aplikace, 88 284 B statické RAM a 33,02 % rezervy. N16R8 má 3 162 640 B aplikace, 88 664 B statické RAM a 49,73 % rezervy. Ověřeny byly interní SHA‑256 obou obrazů a velikosti oddílů factory a LittleFS. Protokol je v `build/dx-stage1-acceptance.log` a hashe v `build/dx-stage1-images.json`.
- `verified` `git diff --check` a kontroly konců souborů a mezer na upravených souborech. Kontrola smíšených konců řádků byla přeskočená kvůli nastavení CRLF pracovního stromu na Windows.
- `verified` na PC. ČTÚ 1 409 FM záznamů pro 993 kombinací stanice a kanálu v 91 023 B. EiBi B26 8 212 záznamů v 525 192 B, z toho 5 691 má jednoznačné souřadnice vysílače z EiBi README. Vyřazeno bylo 122 neaktivních, 109 nepravidelných nebo nejistých, 352 pro druhou sezónu, 46 mimo rozsah přijímače a 27 mimo platnost sezóny a jeden se shodným začátkem a koncem. CTY.DAT 7 603 klíčů v 380 610 B.
- `verified` na PC. Kontrola všech záznamů a řetězců v reálných balících, poškozeného CRC a manifestu, 1 222 záznamů se sdíleným PI a 131 vysílání s omezením data. Ověřená je délka databáze, typ manifestu, chybná SHA položka, neprůchozí název payloadu, nedělní vysílání po půlnoci v pondělí, přechod sezóny, výjimky a přenosné značky CTY. Výsledky nativních testů a soubory v `build/dx-stage1-host/`.
- `verified` na PC. Čtyři existující testy parserů, dva testy FFT a Local FM waveform. FT8, FT4 a FT2 v Normal a Deep přesně odpovídají výstupům bezprostřední hostitelské reference `build/hf-host/ats-ft8-pcm.exe` v celkem 1 440 porovnáních. FT8 použilo 240 rozbalených WAV. Prošly také sady AUTO DEEP, audio, supplemental, WSPR, R7a, Packet, CW a R7 včetně JS8. Nahrávka `SSTV/sstv_sample.wav` má nadále nula rozpoznaných řádků.
- `implemented-unverified` na zařízení. Web DX umožňuje místní upload i HTTPS kontrolu pomocí manifestu s SHA‑256. Automatická kontrola je vypnutá, dokud uživatel nenastaví pro daný zdroj kladný interval. ETag a výsledek HTTPS kontroly jsou v paměti od startu rádia. Při výpadku zůstává stávající ATDX aktivní, ověřený soubor se vyměňuje až po dokončení kontroly. Starý `schedules.bin` je offline záloha pro Schedule i Station Info. K návratu k dřívějšímu firmware lze předem stáhnout balíky z DX, formát SW v2 potřebuje firmware této etapy a dřívější SW v1 je dále čitelný.
- `implemented-unverified` na zařízení. Přejímka živého HTTPS včetně certifikátu, přerušení a restartu, zaplněného LittleFS, obou layoutů, offline navigace a souběhu s příjmem zůstává otevřená. Heap, největší volný blok, PSRAM, zásobníky, latence a ADC jsou `NOT RUN`. Žádný zápis do rádia.
- `blocked` přímý import FMLIST. Oprávnění nebylo doloženo. Pro ČR je přímý import ČTÚ, pro okolní země je dostupné spojení autorizovaných vstupů. `planned` etapa 2 společné mapy, etapa 3 ETM+ a etapa 4 HF.

| Oblast | Stav |
| --- | --- |
| STOCK | `implemented-unverified` na zařízení. Původní RF, UI, paměti, boot, CAT a Wi‑Fi zdroje, nové lokální sestavení pro obě paměti. |
| ADC1_MOD | `implemented-unverified` na zařízení. Přijímací profily `adc1-n8r2` a `adc1-n16r8` přidávají průběžný ADC1 DMA na GPIO4, poslechovou politiku a kalibrovaný ADC2 vstup baterie na GPIO12. Samostatná měřicí verze používá FM a Wi‑Fi AP. |
| USB záznam ADC1 do WAV | `verified` převod na PC, dekódování z přeneseného referenčního signálu a plánování FT na PC. Oba obrazy sestaveny. `implemented-unverified` sběr a USB na zařízení. [Postup záznamu](docs/open/AUDIO_ADC.md#záznam-wav-přes-usb) |
| Host testy | `verified`. Čtyři sady upstream parserů a dva testy host FFT. |
| Dekodéry z WAV | `verified` na PC v rozsahu uvedených zkoušek. FT8, FT4, FT2, CW, RTTY, RTTY DWD, PSK31/63/125/250, NAVTEX, SSTV, WEFAX, DTMF, WSPR, Feld Hell a Packet/APRS. |
| Provozní RF a ADC zkoušky | `blocked`. Vyžadují fyzický V4/V4B, ověření měřicích bodů, zátěže, biasu a obou poslechových větví. |
| Univerzální firmware V4/V4B | `implemented-unverified` na zařízení. `universal-n8r2` a `universal-n16r8` mají volbu STOCK / ADC1_MOD v **Settings → HW wiring**. Volba nabývá účinku po restartu. Digitální panel v ADC1_MOD zahrnuje FT2, RTTY DWD, NAVTEX, SSTV, WEFAX a WSPR. VS Code nabízí univerzální sestavení jako výchozí. [Volba zapojení](docs/open/HARDWARE.md#volba-zapojení-ve-firmwaru) |
| PlatformIO v běžném VS Code | `verified` na úrovni sestavení obou profilů. Rozšíření PlatformIO IDE spouští standardní build z `platformio.ini`. [Postup sestavení](docs/open/BUILD.md#platformio) |
| Digitální příjem v ADC1_MOD | `implemented-unverified`. FT8/4/2 průběžně, volba AUTO/SIGNAL/UTC a FAST/NORMAL/DEEP, PSK63/125, DTMF, záznam WAV+JSON při příjmu a rozšířené SSTV včetně částečného BMP. [Obsluha](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru) |

## CW krok 1 LIVE/NORMAL

Výchozí SHA je `ed10d8646bf0ede475adbde2741952bd11460ed6`. Host i firmware používají `CwStream` z `dsp/ft8/text_decoder.{h,cpp}`. `dsp/ft8/pcm_main.cpp` poskytuje referenční režim `cw-window` a vzorkové události `cw-events`. `ats-mini/Digital{,Engine}.cpp` a `DigitalEngine.h` připojují krátké bloky, stav akvizice a ruční volbu 5–60 WPM. `tests/host/radio_replay.py` obsahuje párovou sadu CW. [Reprodukce zkoušky](docs/open/TEST_PLAN.md#host-přejímka-cw)

| Zkouška na shodném PCM | Výchozí | LIVE/NORMAL |
| --- | ---: | ---: |
| CW PCM fronta v PSRAM | 336 000 B | 19 200 B |
| Čisté klipy 5–60 WPM ručně i AUTO | 2 editace | 0 editací |
| Sousední nosná ±100 Hz, +6 dB, dva klipy | 38 editací | 0 editací |
| AWGN 0 / −5 / −10 / −15 dB, po deseti seedech | 0 / 73 / 189 / 190 editací | 3 / 55 / 140 / 187 editací |
| Fading s AWGN 0 dB, deset seedů | 135 editací | 132 editací |
| W1AW 5 / 20 / 40 WPM, porovnání referenčního prefixu | 3 / 3 / 0 editací | 0 / 3 / 0 editací |
| Přibližně 605 s opakovaného klipu, host čas běhu | 1 742 ms, 0 editací | 102 ms, 0 editací |

- `verified-host` 162 párů, shodné události při osmi velikostech bloku, správné mezery v připravených Farnsworth případech a nulový výstup na kontrolách ticha, DC, bílého a barevného šumu, nosné, impulsů a nahrávky RTTY DWD. Při čistém AUTO 20 WPM byla latence od konce značky p50 152,5 ms a p95 i maximum 155 ms. Latence výchozího dekodéru nemá vzorkovou stopu pro stejné měření. Host DSP pracovní paměť je 10 016 B s ručním tónem a 15 424 B v AUTO, bez zásobníku. Fronta CW v NORMAL nepoužívá společnou osmivteřinovou historii.
- Krátký výpadek 0,25 tečky snížil chyby ze 4 na 0. Při výpadku 0,5 tečky vzrostly chyby ze 4 na 6. Výřez `last_500khz_cw.wav` má čitelné části a chyby v obou dekodérech. Přepis výřezu ani úplný CER nejsou doložené. Per fixture výstupy, hashe PCM a zbývající odchylky jsou v `build/cw-live/results/cw-results.json`.
- `verified-host` proběhly existující sady FT, AUTO DEEP, audio, supplemental, WSPR, R7a, Packet a R7, čtyři parserové testy a dva testy audio FFT. Sada audio hlásí u `SSTV/sstv_sample.wav` nulový počet rozpoznaných řádků. Kontroly změněných souborů, YAML a konců řádků proběhly v `main`.
- `verified-build` STOCK přes Arduino CLI 1.6.0 a ESP32 3.3.13. Obraz má 1 830 560 B a 63 120 B statické RAM. Překlad vypsal dvě varování ze stávající knihovny PU2CLR. Protokol je v `build/cw-live/arduino-stock.log`.
- `verified-build` PlatformIO Core 6.2.1 s pioarduino 55.03.313. N8R2 má 3 101 968 B, 78 204 B statické RAM a rezervu 43 760 B v OTA oddílu. N16R8 má 3 104 208 B, 78 600 B statické RAM a rezervu 41 520 B. Aplikace se zvětšily o 4 160 B a statická RAM o 32 B proti výchozím oběma profilům. Ověřeny obě varianty paměti, oddíly, integrita a SHA‑256 obrazů. Protokol je v `build/cw-live/platformio-final.log`, hashe v `build/cw-live/firmware-images.json`.
- `NOT RUN` měření RF citlivosti, latence displeje, souběhu WAV a Wi‑Fi, času DSP a heap/stack za běhu na obou přijímačích. Řeč a hudba nebyly součástí negativních kontrol.

Vratný diff kroku 1 je v `build/cw-live/step1.patch`. Jeho obrácené použití lze před případnou obnovou zkontrolovat pomocí `git apply --reverse --check build/cw-live/step1.patch`.

## CW krok 2 AUTO DEEP

Výchozím stavem byl krok 1 nad `ed10d864`. Je zachovaný v `build/cw-live/start-step2.patch` a ve zmrazeném hostitelském dekodéru `build/cw-live/step1/ats-ft8-pcm.exe`. AUTO DEEP před zveřejněním nejistého znaku znovu čte společnou osmivteřinovou historii a porovnává úzkopásmovou obálku, alternativní prahy a časování. Pracuje v krátkých dávkách při prázdné LIVE frontě. Nejvýše čtyři opravy a fronta osmi výsledků zachovávají pořadí textu. Při překročení limitu se vydá původní výsledek. Příjemce může v nastavení CW zvolit AUTO DEEP. Výchozí režim je NORMAL. Společný DSP je v `dsp/ft8/text_decoder.{h,cpp}`, zapojení v `ats-mini/DigitalEngine.{h,cpp}`, nabídka v `Digital.cpp` a export počitadel v `Web.cpp`.

| Párové host zkoušky | NORMAL | AUTO DEEP |
| --- | ---: | ---: |
| Editace s mezerami, 50 známých případů | 381 | 379 |
| Editace bez mezer | 319 | 317 |
| Užitečné / škodlivé náhrady | 0 / 0 | 2 / 0 |
| Čtení historie na pěti čistých signálech 5–60 WPM | 0 | 0 |

- `verified-host` 51 párových případů, z toho jeden rozhlasový CW výřez bez ověřeného přepisu, a sedm závad historie. Dokončeno 61 pokusů, 59 zamítnuto, skutečně znovu přečteno 407 792 vzorků. Ověřen je přechod přes konec kruhového bufferu, reset epochy, nedostupná historie, mezera, přepis, vypršení, zrušení mezi dávkami a přetížení. Výstup NORMAL souhlasí s krokem 1 v 162 případech. Stopa událostí NORMAL souhlasí také ve všech 51 případech kroku 2.
- Přidaná latence v host simulaci je pro jisté události p50/p95/max **0 / 0 / 65 ms**, pro nejisté **60 / 95 / 130 ms**. U tří výřezů W1AW 5, 20 a 40 WPM je výstup NORMAL a AUTO DEEP shodný. Na `last_500khz_cw.wav` se zamítlo všech pět pokusů. Přínos zůstává malý. [Testovací postup](docs/open/TEST_PLAN.md#host-přejímka-cw)
- PSRAM vyhrazená pro PCM frontu, společnou historii a pracovní prostor je **218 880 B**. Stav oprav na PC má dalších **736 B**. Sousední úlohy se stejným tónem a překrývajícím se intervalem mohou využít společné přečtení, což potvrzuje zátěžová zkouška při 60 WPM. Při nedostupné historii nebo jejím odebrání rekordérem se pokračuje v NORMAL. Společný správce historie ani nastavení ADC se neměnily.
- `verified-host` proběhly FT, AUTO DEEP, audio, supplemental, WSPR, R7a, Packet a R7, čtyři parserové testy, dva FFT testy a kontrola manifestu 803 předloh. Rozbalené FT8 WAV souhlasily přímo s manifestem.
- `verified-build` oba profily PlatformIO z `main`. N8R2 má 3 108 528 B, 78 236 B statické RAM a rezervu 37 200 B v OTA oddílu. N16R8 má 3 110 768 B, 78 632 B statické RAM a rezervu 34 960 B. Proti kroku 1 přibylo u obou obrazů 6 560 B a 32 B statické RAM. Integrita, paměťové varianty i rozložení obrazů prošly kontrolou. Protokol a SHA‑256 jsou v `build/cw-live/platformio-step2-final.log` a `build/cw-live/firmware-images-step2.json`.
- `blocked` nové sestavení Arduino CLI STOCK. První běh zůstal při hledání knihoven, opakování s explicitními cestami se zastavilo při řešení `Wire.h` a běh mimo sandbox nedodal výstup kompilátoru. Poslední dokončený STOCK build je z kroku 1. Protokoly pokusů jsou `build/cw-live/arduino-stock-step2.log` a `build/cw-live/arduino-stock-step2-retry.log`.
- `NOT RUN` měření na N8R2 a N16R8, včetně času dávky, největšího volného bloku a souběhu WAV s Wi‑Fi. Výsledky po jednotlivých vstupech jsou v `build/cw-live/step2-results/cw-deep-results.json`. Vratný diff kroku 2 je v `build/cw-live/step2.patch` a diff obou kroků v `build/cw-live/step2-combined.patch`.

- `verified` hostitelské opakování CW po doplnění kontroly časového limitu i při zpracování LIVE bloků. Prošlo 162 párových případů NORMAL, 51 párových případů AUTO DEEP, 7 závad historie, 4 parserové a 2 FFT testy. Výstupy CW jsou v `build/cw-live/final-cw-normal` a `build/cw-live/final-cw-deep`. Zátěžová zkouška časování při souvislé frontě na přijímači je `NOT RUN`.
- `verified` hostitelský běh všech sad `radio_replay.py` a kontrola manifestu 803 předloh. FT8 replay použil rozbalené WAV. Výstupy jsou v `build/cw-live/final-regression`. Nahrávka `SSTV/sstv_sample.wav` stále neposkytla rozpoznaný obraz.
- `verified` sestavení obou standardních profilů PlatformIO s posledními změnami CW a Local FM. N8R2 má 3 109 824 B, 78 276 B statické RAM a rezervu 35 904 B v OTA oddílu. N16R8 má 3 112 064 B, 78 672 B statické RAM a rezervu 33 664 B. Kontrola ověřila integritu, velikost flash, varianty PSRAM a oddíly. Log a hashe jsou v `build/cw-live/platformio-local-fm-cw.log` a `build/cw-live/firmware-images-local-fm-cw.json`.
- `blocked` doplňkový pokus o sestavení STOCK v Arduino CLI skončil ručním ukončením po více než 13 minutách při zjišťování knihoven. Poslední dokončený STOCK build je z kroku 1. [Protokol](build/cw-live/arduino-stock-final.log)

## R8a a R8b Local FM a diagnostika internetového streamu

- `implemented-unverified` sjednocení Local FM na `main` nad `830b8bca4487538f803d628efad34fdc2c06e425`. CCIR/OIRT sdílejí potvrzené ladění v PU2CLR a kontrolovaná čtení TUNE/RSQ. Relace může přejít z AM/LSB/USB do FM, ukládání čeká na návrat a oba layouty zobrazují potvrzené naladění. Obnova znovu použije konfiguraci původního pásma a SSB patch. Při selhání zůstává zvuk ztlumený s možností opakování. Stávající interní čekání PU2CLR při ladění a načítání patchů nemá zaručený celkový limit. Fyzické ověření 65,8/99,1 MHz, přechody FM/AM/LSB/USB, poslech při různém napájení a chyby obnovy jsou `NOT RUN`.
- `verified` hostitelská regrese sjednocení Local FM. Prošel stávající model CCIR/OIRT včetně kontrolního otisku CCIR, 4 parserové a 2 FFT testy a běh CW nad 162 párovými případy NORMAL a 51 AUTO DEEP se 7 závadami historie. Model, dekodéry a běžné profily PlatformIO se neměnily. Přechody hardwarových režimů nebyly simulovány náhradou ovladače.
- `verified` oba standardní buildy PlatformIO. N8R2 má 3 114 448 B a rezervu OTA 31 280 B. N16R8 má 3 116 704 B a rezervu 29 024 B. Ověřena integrita aplikací, flash, varianty PSRAM i dva 3MiB OTA sloty. Protokol `build/local-fm-unified-final.log`, hashe a statická RAM `build/local-fm-unified-images.json`. Samostatný diagnostický obraz se nesestavoval. Při kontrole 14. 12. 2026 nebyl dostupný sériový port.
- `blocked` poslech OIRT podle hlášení obsluhy z 14. 12. 2026. OIRT ukazuje **Local FM playing** a **R0 S0** bez slyšitelného tónu. CCIR při nabíjení zůstává slyšitelný se šumem. V aktuálním kódu stav Playing následuje po potvrzení naladění a spuštění DMA, údaje R/S jsou z platné odpovědi Si4732. Přesná nahraná revize, zobrazená frekvence, konečný stav a napájení při OIRT zatím nejsou zaznamenány. Přijímač je dostupný na COM8. Pasivní čtení nezachytilo souhrn Local FM. Spektrum a příčina jsou neověřené.
- `verified` softwarový výsledek samostatně schváleného pokusu OIRT na COM8. Běžný firmware vypsal `Local FM 65800 kHz - Local FM finished`. Obsluha při stejném pokusu potvrdila **R0/S0** a neslyšitelný tón. Záznam je v `build/local-fm-monitor.log`. Obsah dokončených bloků DMA, skutečná nosná a příčina chybějícího příjmu zůstávají neověřené.
- `implemented-unverified` rozšířený jednorázový USB souhrn Local FM je součástí standardních profilů v `main`. Zachytí čtení Si4732 před obnovou, poslední platné R/S, BCLK z ovladače, monotónní dobu relace, bajty DMA a omezený vzorek slov z dokončených bloků. První nevyčtený souhrn zůstává v RAM. Sériový výpis se odešle po skončení relace při vypnutém USB ovládání. Ověření nového výpisu na přijímači je `NOT RUN`.
- `verified` oba standardní buildy PlatformIO s rozšířeným USB souhrnem. N8R2 má 3 115 536 B a rezervu OTA 30 192 B, N16R8 má 3 117 792 B a rezervu 27 936 B. Ověřena integrita aplikací, flash, varianty PSRAM, oddíly a přítomnost souhrnu ve standardních ELF. Protokol `build/local-fm-monitor-platformio.log`, velikosti a hashe `build/local-fm-monitor-images.json`. Prošel stávající hostitelský test modelu CCIR/OIRT.
- `verified` aplikační zápis N16R8 dne 14. 12. 2026 na COM8 po ověření modulu s 16MB flash a 8MB PSRAM, tabulky oddílů, OPI metadat aplikace a platného výběru OTA. `ota_0` od `0x10000` obsahuje 3 117 792 B se SHA-256 `38b7461aa1a21bbb997d2df74181c58756de384e574c087b7aa0a5ab10f8699a`. Samostatné čtení ověřovacím příkazem potvrdilo shodu se souborem, následoval reset a opětovná dostupnost COM8. Zapsán byl pouze rozsah aplikace. Původní obraz oddílu a protokoly jsou v `build/local-fm-monitor-upload/`. Běh UI, nový sériový řádek a RF pokus po nahrání jsou `NOT RUN`. [Výběr oddílu pro boot v ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32/api-reference/system/ota.html)
- `verified` rozšířený výpis z jednoho schváleného pokusu N16R8 na COM8. OIRT dohrál s potvrzeným naladěním 65,800 MHz, `R0/S0`, `mute=0` a `restore_err=0`. Ovladač I²S uvádí 40 MHz a DMA nahlásilo 15 064 000 B ve 3 766 blocích za 3,013780 s, tedy zhruba 39,987 Mbit/s podle čítačů. Všech 15 vzorkovaných bloků mělo nenulová slova. První slovo `24b692da` se shoduje s výpočtem modelu pro začátek tónu OIRT. Jde o pozorování uvnitř ovladače, skutečný průběh na GPIO38, RF vazba a spektrum zůstávají neověřené. [Sériový výpis](build/local-fm-monitor-extended-oirt.log)

- `verified` model OIRT na PC nad `28190070d84ddf699ea63c028f5bb6fcfcc0d04d`. Přijímá dvě oddělené mřížky, 63 CCIR a 42 OIRT kanálů. Potvrzena správná polarita dolního obrazu v modelu, spojitost fáze a bitová shoda CCIR na 99,10 MHz pro dvě fáze proti původnímu generátoru. Při 70,00 MHz model vykazuje THD přibližně 26–52 %, při 70,20 MHz pod 0,4 %. Jde o výpočet nad packed bity. [OIRT](docs/open/LOCAL_FM.md#laboratorní-ovladač)
- `implemented-unverified` experimentální volba OIRT a samostatná paměť kanálu v LAB. OIRT odmítne neplatný přenos stavu Si4732. Diagnostika uchová první nevyčtenou ukončenou relaci v RAM do připojení USB. Výstup na baterii, šum, spektrum, poslech a obnova naladění OIRT jsou `NOT RUN`.
- `verified` čisté sestavení OIRT v obou standardních profilech PlatformIO. Aplikace N8R2 má 3 111 616 B a 34 112 B rezervy OTA, N16R8 má 3 113 840 B a 31 888 B rezervy. Byla ověřena integrita aplikací, velikost flash, varianty PSRAM a oddíly. Log `build/local-fm-oirt/platformio-final.log`, hashe a statická RAM `build/local-fm-oirt/firmware-images.json`.
- `verified` oddělené sestavení N16R8 s `ATS_LOCAL_FM_DIAG`. Aplikace má 3 117 968 B a rezervu OTA 27 760 B. Integrita prošla, symboly pro uchování relace jsou pouze v diagnostickém sestavení. Log je v `build/local-fm-oirt/platformio-diag.log`, hash v `build/local-fm-oirt/firmware-diagnostic.json`.

- `verified` na PC. PCM transport převádí mono a stereo na 48 kHz, nabízí preemfázi a limiter, řídí předplnění i výpadek fronty. Prošlo 50 cyklů startu, výpadku a zastavení. Z místní stereo WAV vzniklo 425 038 výstupních mono vzorků.
- `verified` v softwarovém modelu. Plnění po částech dalo stejných 50 000 slov jako zpracování 1 920 PCM vzorků najednou. Tabulka pro 40Mbit/s proud zabírá 135 168 B. Numerický výpočet a protokol jsou v `build/r8-pcm/local-fm-packed.*`.
- `verified` na PC. MP3 používá schválenou revizi minimp3 `a01e51e230b58a27f234b60ceece2e76f501f517` pod CC0-1.0. CBR stereo 44,1 kHz a VBR mono 32 kHz se proti FFmpeg lišily nejvýš o jednu jednotku PCM16. Bloky 1, 383 a 8 192 B daly stejné výsledky. Prošlo dělení dat s ICY metadaty, změna formátu v jednom vstupu a odmítnutí useknutého rámce i metadat. Místní HTTP testovací server s přesměrováním a 29B chunky předal do hostitelského dekodéru bitově shodné PCM s přímým vstupem.
- `verified` hostitelský běh 60 minut a 5,94 s zdrojového audia. Dekodér a převod vydaly 173 085 257 vzorků při 48 kHz bez ztraceného vzorku nebo výpadku fronty. Omezený PCM sink vyvolal 526 472 zpomalení vstupu. Výsledky jsou v `build/r8-pcm/host-60min.log`.
- `verified` pro PCM diagnostiku v uživatelské zkoušce na přijímači. **Settings → Internet radio** spouští test jedné ze tří uložených stanic. Nastavení stanice je dostupné z hlavní webové nabídky pod **Internet radio / Internetové rádio**. Nový odkaz je `implemented-unverified` na přijímači. Knihovna se překládá z místních zdrojů běžným PlatformIO.
- `implemented-unverified` pro volbu 10 sekund, 1 minuty a 60 minut PCM diagnostiky a zobrazení stavu na webu. Přehled zachovává počet pokusů o obnovu a nejvyšší zaplnění PCM fronty. Název stanice a skladby závisí na ICY údajích ze streamu. Hodinová diagnostika na obou variantách je `NOT RUN`. [Obsluha diagnostiky](docs/open/LOCAL_FM.md#diagnostika-internetového-streamu)
- Změna diagnostiky prošla `git diff --check` a kontrolou `uv run prek run --all-files` v kopii s konci řádků LF. Nové sestavení a zkouška na přijímači jsou `NOT RUN`.
- `implemented-unverified` laboratorní ovladač Local FM vázaný na příznak `ATS_LOCAL_FM_LAB`. Místní tón 1 kHz i dekódovaný MP3 vstup používají stejný časovaný I²S/DMA výstup na GPIO38. Výstup se spustí po místním potvrzení uživatele, předplnění a opakované kontrole ručně naladěného kanálu. Po Stop, výpadku nebo chybě následuje vypnutí výstupu a návrat PWM a ztlumení. `blocked` zůstává laboratorní přejímka, měření emisí, běh na V4/V4B a ověření reproduktoru i sluchátek. Hardware `NOT RUN`. [Local FM](docs/open/LOCAL_FM.md)
- `implemented-unverified` čítání přehrání podle dokončených bloků I²S/DMA, čekání na dohrání konce streamu a stav Local FM s frekvencí při přehrávání. Výpočet počtu vzorků a posledního bloku prošel kontrolou na PC od 1 ms po 60 minut. [Postup zkoušky](docs/open/LOCAL_FM.md#laboratorní-ovladač)
- `verified` laboratorní sestavení přes `pio run --jobs 8` s příznakem `ATS_LOCAL_FM_LAB`. N8R2 má 3 097 264 B a rezervu 48 464 B v OTA oddílu. N16R8 má 3 099 520 B a rezervu 46 208 B. Kontrola ověřila integritu obou obrazů, varianty paměti, oddíly a umístění obou obsluh DMA v IRAM. Záznam je v `build/r8-pcm/local-fm-validation.log`. Pro aktivní zkoušku bylo potvrzeno připravené pracoviště. Nahrání obrazu, měření a poslech zůstávají `NOT RUN` do potvrzení přijímače a výslovného souhlasu s nahráním.
- `implemented-unverified` ruční ladění Si4732 přímo v nabídce **Local FM LAB** stiskem a otočením ovladače před startem. Výchozích 103,9 MHz leží mimo rozsah zkoušky. Ladění vybírá kanály 87,5–99,9 MHz po 200 kHz. Nové sestavení a zkouška na desce jsou `NOT RUN`.

R8 je součástí hlavního projektu. Profily `universal-n8r2` a `universal-n16r8` zahrnují PCM diagnostiku pod **Settings → Internet radio** a samostatnou položku **Settings → Local FM LAB**. Výstup Local FM se spouští dvoukrokovým fyzickým potvrzením. [Sestavení](docs/open/BUILD.md#platformio)

- `verified` základní funkční zkouška podle hlášení obsluhy z 13. 12. 2026. Na N16R8 byl přes Local FM při 99,10 MHz slyšet testovací tón 1 kHz i zvuk internetového rádia. Přesná revize nahraného firmwaru a použitý zvukový výstup nebyly zaznamenány. Měření spektra, hodinový běh, chování při výpadku Wi-Fi a zkouška N8R2 jsou `NOT RUN`.
- `implemented-unverified` Local FM používá vlastní uložený kanál s výchozí hodnotou 99,10 MHz. Po potvrzení v režimu FM přijímač přeladí, před povolením výstupu dvakrát zkontroluje obsazenost a po skončení obnoví předchozí naladění. Výsledek se zobrazuje na panelu a při vypnutém ovládání přes USB i na sériovém monitoru. Automatické přeladění, návrat a odmítnutí obsazeného kanálu na přijímači jsou `NOT RUN`.

- `verified` sestavení obou standardních profilů přímo z `main` přes `pio run --jobs 8`. N8R2 má 3 097 808 B a rezervu 47 920 B v OTA oddílu. N16R8 má 3 100 048 B a rezervu 45 680 B. Oba obrazy obsahují nabídku a ovladač Local FM. Kontrola ověřila integritu, rozložení obrazů a varianty paměti. Záznam je v `build/platformio/local-fm-main.log`. Kontroly změněných souborů a YAML prošly na `main`. Plošnou kontrolu `prek` omezil přístup k `.agents`. Nahrání a přehrávání na přijímači jsou `NOT RUN`.

Dřívější sestavení obrazů PlatformIO prošla. Arduino STOCK prošlo s varováními stávající knihovny PU2CLR. Kontrola ověřila hlavičky ESP32-S3, metadata formátu OTA, kontrolní součty a rozložení obrazů. U obou dřívějších laboratorních obrazů je obsluha výpadku DMA v IRAM. Záloha, obrazy a úplné kontrolní součty jsou v `build/r8-pcm/` kořene projektu.

| Profil | Aplikační obraz | Rezerva v 3MiB OTA slotu | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 3 070 704 B | 75 024 B | 77 900 B | `474639cbe067e684e3894787218a22000174db7503afe66c1877ccfb0853b2ae` |
| `universal-n16r8` | 3 072 960 B | 72 768 B | 78 296 B | `8d16a91c1749890b769c1d7e029eb829a7d8f999110e5b64849c99c21f1717e1` |
| Dřívější laboratorní obraz N8R2 | 3 094 336 B | 51 392 B | 78 012 B | `a9f88e925e9e2773a80d61d7e0d7d8a656d456239ea5ffdd9e5c1664b506273b` |
| Dřívější laboratorní obraz N16R8 | 3 096 608 B | 49 120 B | 78 408 B | `fae91b00cd2723c247f9282a5ba0cd3e316e824b3190d0b1688b0b7a92e4c34b` |
| STOCK `esp32s3-ospi` | 1 830 576 B | 1 315 152 B | 63 120 B | `812005c8fec54b457f231ce8b1509a824abf20edfc86ad48cc349ae6f4d46b13` |

Po začlenění R8 a změn dekodérů do `main` prošel z kořene projektu příkaz `pio run --jobs 8`. Obraz N8R2 má 3 070 560 B a obraz N16R8 má 3 072 832 B. Ověřeny byly kontrolní součty, varianty paměti a obě 3MiB OTA pozice. Protokol a SHA-256 jsou v `build/r8-pcm/platformio-main.log` a `build/r8-pcm/main-firmware-images.json`.

## Etapa A zadání AUTO DEEP

Výchozí revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16`. Rozšířený host CLI používá stejné DSP jako firmware a umí zadat délku PCM bloku i hranici epochy. Běh na PC neověřuje FreeRTOS, ADC ani chování při souběhu s Wi-Fi. V korpusu `tests/fixtures/radio` bylo 789 WAV. Všech 724 rozbalených WAV ze sad FT souhlasilo s archivy. Vlastní ADC záznam měl 178 200 vzorků při 12 kHz a CRC32 `4f166fd6`. [Přehrání na PC](docs/open/DSP_REFERENCE.md#průběžné-přehrání)

- Oba profily jsou `verified` na úrovni sestavení. `pio run --jobs 8` v čisté kopii revize výše prošel s PlatformIO Core 6.2.0 a pioarduino 55.03.313. Aplikace N8R2 má 1 928 976 B a 73 796 B statické RAM. Aplikace N16R8 má 1 931 216 B a 74 176 B statické RAM. Ověřeny hlavičky ESP32‑S3 pro 8/16 MiB, interní SHA‑256, generace OTA 130, varianty PSRAM a shodné oddíly se dvěma 3MiB OTA sloty. Prošly také `prek` a dva existující host testy audio FFT. Ověření nevyžadovalo zápis do rádia.

| Sada | Jedno okno | Průběžný NORMAL | Interpretace |
| --- | ---: | ---: | --- |
| FT8, 240 period | 1 907 | 1 882 | Počty výsledků. Pro celou sadu chybí nezávislý výpis zpráv. |
| FT4, 240 period | 776 | 757 | Průběžný běh doplněn 2 s koncového ticha. Původní klipy mají 6,048 s a samy nedosáhnou prvního hledání za 7,488 s. |
| FT2, 240 odvozených period | 680 / 982 | 649 / 982 | Shoda textu a frekvence ±25 Hz s referenční tabulkou v pásmu 200–3000 Hz. |

- V přeplněných ukázkách odpovídalo referenci ve volbě NORMAL 20/98 zpráv u FT8, 10/27 u FT2 a po přidání koncového ticha 33/118 u FT4. DEEP na těchto ukázkách nepřidal potvrzenou zprávu. Vlastní ADC WAV vydal nula zpráv i s koncovým tichem. Dvě delší 48kHz nahrávky vydaly čtyři a pět zpráv na kanál po přidání koncového ticha. Tyto výsledky nemají novou nezávislou referenci.
- V 108 kontrolách FT byly výsledky shodné pro různé délky bloků. Jedna 60s šumová zkouška bez vysílání dala nula výsledků pro NORMAL i DEEP u FT8/4/2. DTMF obou ukázek dal sekvence `0123456789` a `01234456789`. PSK125 vrátil celý text referenční věty po prodloužení konce vstupu o 2 s ticha. U CW, RTTY/DWD a NAVTEX byly porovnány zvolené výřezy. Přesná chybovost textu zůstává otevřená.
- Průběžné SSTV dalo obraz u všech pěti podporovaných formátů. Na čistých předlohách Robot 36 a Scottie byly některé řádky označené jako chybějící. U tří formátů se podařil příjem uprostřed po oříznutí VIS a částečný export po vloženém tichu nebo resetu. WEFAX testovací karta dala 331 řádků. U celé meteorologické mapy se při zvoleném nastavení nepodařilo najít fázování.
- Host měření je `verified` v rozsahu uvedených dat a metrik. Runtime dekodérů včetně výpadků, času zpracování ESP32, taktu CPU a paměťových rezerv zůstává `implemented-unverified`. Samostatné nové ověření proti WSJT-X/JTDX zůstává otevřené. WSPR ve firmwaru, společný AUTO DEEP a nové SSTV formáty jsou `planned`.

Lokální protokoly a reprodukční příkazy jsou v ignorované složce `build/auto-deep-a-9f2cb2d/`.

## AUTO DEEP, etapa B

Základ je revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16`. Digitální příjem ADC1_MOD na V4/V4B používá společný index PCM a epochu pro dekodér, spektrum a WAV. Mezery ADC, změny příjmu a bloky vynechané dekodérem mají samostatné čítače. UTC mapování se udržuje odděleně od PCM. Filtr, poměr 48 → 12 kHz, piny, rozměry PCM bufferů a profily sestavení zůstaly stejné. [Diagnostika a exporty](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)

- `verified` sestavení. `pio run --jobs 8` prošel z kořene projektu v PlatformIO Core 6.2.0 s pioarduino 55.03.313. N8R2 má 1 932 992 B v `firmware.bin` a 73 892 B statické RAM. N16R8 má 1 935 232 B a 74 272 B statické RAM. Oba obrazy přidaly 4 016 B flash a 96 B statické RAM oproti etapě A. Ověření zahrnulo checksum a SHA‑256 ESP32‑S3, flash 8/16 MiB, metadata PSRAM a OTA 130, dva 3MiB OTA sloty a obsah sloučeného obrazu. Prošly čtyři stávající testy parserů a kontroly `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` kontrolní sestavení STOCK. `arduino-cli compile --jobs 8 --warnings all ats-mini` prošel pro výchozí profil `esp32s3-ospi`. Linker vykázal 1 830 319 B programu a 63 120 B statické RAM. Varování vydala převzatá knihovna PU2CLR SI4735 2.1.8.
- `verified` na PC. Opakované přehrání referenční sady zachovalo výsledky FT8, FT4 s koncovým tichem, FT2, vybraných textových a obrazových režimů a DTMF. U FT8 v kontrolním vstupu s vloženou hranicí epochy vyšly nezávisle 7 a 7 výsledků. Prošlo všech 108 porovnání délek bloků a dva existující host testy audio FFT.
- `verified` na PC. Impulsní odezva decimátoru při 48 kHz potvrdila zpoždění 48 vzorků (1 ms). Zvlnění 0–3 kHz bylo přibližně 0,032 dB, nejnižší zisk do 4 kHz −0,71 dB a nejvyšší zisk od 6 do 24 kHz −59,1 dB vůči DC. Tón 9,5 kHz klesl o přibližně 67 dB. U obou polarit dosáhl výstup hranice PCM16 bez přetečení.
- `verified` na PC v šesti vybraných WAV pro každý režim. S konstantní odchylkou ±100, ±500, ±1600 a ±3000 ppm přetrvalo 42–45 z 46 původních textů FT8, 17–19 z 19 FT4 a 12–13 z 13 FT2. Lineární změna mezi ±1600 ppm zachovala 42, 18 a 13 textů. Jedna sinusová změna ±3000 ppm v délce klipu zachovala 6, 15 a 12 textů. Počty srovnávají text s přehráním stejného WAV bez časové deformace.
- `implemented-unverified` na přijímači. Do zkoušek patří skutečný takt ADC, latence, reálné přeladění, zaplnění fronty, souběžný WAV a obraz, změna UTC během příjmu, zátěž při 80/160/240 MHz a paměťové rezervy. Na desku se nezapisovalo.

Lokální měření, protokoly a diff před i po úpravách jsou v ignorované složce `build/auto-deep-b-9f2cb2d/`. Podrobnosti host přehrání jsou v [referenci DSP](docs/open/DSP_REFERENCE.md#průběžné-přehrání). Společná historie PCM a plánovač AUTO DEEP patří do další etapy.

## AUTO DEEP, etapa C

Základ je revize `9f2cb2d6838d61c947025fcfe83e0f5d869a9b16` s lokálními změnami etapy B z `start.diff`. FT8, FT4 a FT2 používají v AUTO DEEP živý průchod NORMAL a omezenou frontu se dvěma připravenými pokusy. Vlastní LDPC běží v existující úloze dekodéru při prázdné živé frontě. Pokus používá přepočtenou frekvenci a kontrolu CRC. Mezi iteracemi LDPC kontroluje limit 24 ms, přeladění, ztrátu vstupu a nový živý blok. Kandidát vyprší 600 ms po konci živého okna. Historie PCM zabírá nejvýše 192 000 B PSRAM a ověřuje dostupnost původního úseku. Připravené pokusy přidávají přibližně 1,5 KiB do stávajícího zásobníku dekodéru. Rekordér může při nedostatku paměti uvolnit historii. Přijímač pak používá NORMAL. [Nastavení a export](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)

- `verified` sestavení a obrazy. Profily prošly standardním `pio run -e universal-n8r2` a `pio run -e universal-n16r8` s PlatformIO Core 6.2.0 a pioarduino 55.03.313. N8R2 má 1 936 272 B v obrazu a 73 972 B statické RAM, o 3 280 B flash a 80 B RAM více než v etapě B. N16R8 má 1 938 640 B v obrazu a 74 368 B statické RAM, o 3 408 B flash a 96 B RAM více. Ověření potvrdilo integritu, typ PSRAM a rozložení obou 3MiB OTA slotů. První souběžné použití stejné pracovní kopie narazilo na dočasný `.ino.cpp` a adresář `.pio`. Výsledné běhy prošly odděleně bez změny konfigurace.
- `verified` kontrolní STOCK přes `arduino-cli compile --jobs 8 --warnings all ats-mini`. Velikost programu je 1 830 319 B a statická RAM 63 120 B. Prošly čtyři stávající testy parserů, dva host testy audio FFT a `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` hostitelský DSP. Referenční scénáře etapy B pro původní režimy daly shodné výsledky včetně 108 kontrol délek bloků a přerušení. Při shodných 2 s koncového ticha na 240 WAV každého FT režimu daly NORMAL a AUTO DEEP postupně 1 901 a 1 903 výsledků FT8, 757 a 760 FT4 a 650 a 650 FT2. U FT8 a FT4 bez úplné reference jde o počty výstupů. U FT2 odpovídalo referenci 650 z 982 položek v obou režimech. Přeplněné ukázky vyšly shodně.
- `verified` hostitelský DSP. Ve 24 testech pro každý režim se nosná měnila lineárně celkem o 4 až 14 Hz v obou směrech. AUTO DEEP oproti NORMAL obnovil referenční text ve 13 případech u FT8 a ve dvou u FT4. FT2 v téže zkoušce nic nepřidal. Tři šedesátisekundové průchody šumem daly nula výsledků. Zkouška s připraveným kandidátem z FT2 WAV potvrdila zrušení LDPC a platný výsledek po povoleném dokončení.
- `implemented-unverified` na rádiu. Provozní ověření zahrnuje reálnou dobu pokusu, zásobník, dostupnost PSRAM při 15s WAV, chování v přetížení a návrat po přepnutí režimu nebo přeladění. Přesná velikost dodatečné pracovní sady na fyzickém ESP32 vyžaduje měření. [Plán zkoušek](docs/open/TEST_PLAN.md#fyzický-hardware)

Lokální protokoly, ověřené obrazy, měření a diff jsou v ignorované složce `build/auto-deep-c-9f2cb2d/`.

## Indikace příjmu, SSTV PD a fázování WEFAX

Základ je `c5b13ceebdfd5532c24777c9e433f5f6fdfce9b5`. Digitální panel rozsvítí zelenou indikaci při synchronizaci FT, platné hlavičce SSTV, opakovaném fázování WEFAX nebo nových datech. U CW, PSK a FSK odlišuje žlutý tónový indikátor od dekódovaných dat. Stav zaniká po ztrátě důkazu o signálu nebo při přeladění. Piny, ADC 48 kHz, poměr decimace a konfigurace PlatformIO zůstaly stejné.

- `verified` sestavení a obrazy. Standardní `pio run --jobs 8` prošel z kořene projektu. N8R2 má 1 942 016 B v obrazu a 73 988 B statické RAM, N16R8 má 1 944 240 B a 74 384 B. Ověření zahrnulo checksum, SHA‑256, variantu PSRAM, flash 8/16 MiB a dva 3MiB OTA sloty. Prošel výchozí STOCK přes `arduino-cli compile --jobs 8 --warnings all ats-mini`, dva host testy audio FFT a kontroly `uv run prek run --all-files` v normalizované pracovní kopii.
- `verified` hostitelský DSP. Na šesti referenčních WAV pro každý režim se indikace objevila před první zprávou u 6/6 FT8, 6/6 FT4 a 5/6 FT2. První detekce přišla za 1,60–1,92 s u FT8, 2,30–5,57 s u FT4 a 1,06–1,95 s u FT2. Bílý šum a stejný souvislý tón za šest minut souhrnného testu indikaci nevyvolaly. Host měří okamžik v PCM. K latenci na rádiu se přidává čekání na blok a překreslení.
- `verified` na PC. Robot 72 má 320 × 240 s jedním chybějícím řádkem. PD120 a PD180 mají 640 × 496, PD290 má 800 × 616. Na testovacích kartách PD se dekódovaly všechny řádky s totožným výsledkem při blocích 383 a 1 500 vzorků. Sedm záznamů ISS dalo šest úplných snímků PD120/180 a jeden částečný. [Robot a PD timing](https://www.classicsstv.com/downloads/daytonpaper.pdf)
- `verified` na PC. Fázování testovací meteorologické mapy se podařilo udržet až do přechodu na obraz v čase 32,125 s. Průběžný režim vydal 1 132 řádků a uložil dostupný obraz jako částečný. Testovací karta skončila na APT po 302 řádcích. Na syntetickém obrazu se osm obrazových řádků zachovalo při koncové sekvenci 450 Hz. Kontrolní 300Hz sekvence příjem neukončila. [WEFAX APT](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289)
- `verified` na PC. Výsledky 1 456 původních FT průchodů, 108 kontrol hranic bloků a přerušení a 36 průchodů CW, RTTY, NAVTEX, PSK a DTMF souhlasí s etapou C.
- `verified` na PC jako lokální prototyp WSPR. Po převodu na 375 komplexních vzorků/s použil 395 500 B kvantizované spektrální historie a z místního `150426_0918.wav` přečetl 6 z 9 položek nezávislého výpisu. Po posunu stejného vstupu o 4,7 s přečetl 7 z 9. Souhlasily texty a frekvence s rozdílem do 0,3 Hz. Na 120 s generovaného šumu nedal žádný výsledek. Nižší práh vyrobil dva výsledky bez shody v referenčním výpisu. Prototyp je v ignorovaném `build/digital-signal-c5b13ce/wspr-prototype.py`. [Protokol WSPR](https://r9ofg.ru/_content/wspr_manual/download/wspr_coding_process.pdf) · [Nezávislý výpis](https://using.tech/posts/wspr-spread/)
- `implemented-unverified` na přijímači. Ověřit odezvu indikace na slabé a rušené signály, zatížení FT fronty, rozměry a barvy BMP, úsporný režim PD a přerušený WEFAX na obou variantách. Nativní WSPR a další plánované režimy zůstávají otevřené. [Matice funkcí](docs/open/FEATURE_MATRIX.md#zbývající-dekodéry)

Lokální protokoly, ověřené obrazy, rastry a diff jsou v ignorované složce `build/digital-signal-c5b13ce/`.

## Nastavení komprimovaných zpráv JS8

- `verified` na PC. Výchozí volba **Dekódovaný text** rozbalí starší slovníkově komprimovaný rámec i nový datový rámec bez aplikační hlavičky. **Kód rámce** ponechá původní řetězec a příznaky. Na dvou referenčních WAV se obě varianty zobrazily přesně při blocích 383 a 3 840 vzorků. Neúplný obsah se zobrazí jako kód rámce.
- `verified` všech 262 144 indexů proti původní mapě JSC. Zkomprimovaná data zabírají 914 405 B před započtením indexu, tabulek a zarovnání. Slovník je z revize `657a6eceb7af9aca816d1350aac12a473fbf0343` vydané pod MIT. Údržbový generátor slouží pouze k reprodukci kontrolovaného souboru se slovníkem. [Referenční JSC](https://github.com/js8call/jsc/tree/657a6eceb7af9aca816d1350aac12a473fbf0343)
- `verified` celé přehrání host korpusu na rozbalených WAV. Dvanáct výstupních protokolů souhlasí s R7 bez započtení času běhu. Nastavení na přijímači je `implemented-unverified`.

| Profil | Aplikační obraz | Rezerva v 3MiB OTA slotu | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 3 001 344 B | 144 384 B | 77 228 B | `e331b609b9506d78d67880245a3aa0359463f946558506c99096fd92b66d2b67` |
| `universal-n16r8` | 3 003 600 B | 142 128 B | 77 608 B | `e16262e3b5af373f958a695806330200b3e33cd2373f88aee7af657cad7ec2f6` |
| STOCK `esp32s3-ospi` | 1 830 576 B | 1 315 152 B | 63 120 B | `d24f5e3178975d339aafccf3db2fcb0c7eb82a01537fe3efaffb7c85644f6d37` |

Obrazy, protokoly a obnovovací diff jsou v `build/js8-text/`. Sestavení používá stávající profily `pio run --jobs 8` a `arduino-cli compile --jobs 8 --warnings all ats-mini`. Hardware `NOT RUN`.

## R7c–R7h Příjem dalších digitálních režimů

Záloha rozpracované etapy je `4e3a0770` nad původním stavem `a6e0bce9`. Upstream `esp32-si4732/ats-mini` má nadále pin `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Příjem používá 12kHz PCM ze stávající cesty ADC1_MOD na V4/V4B. DSP, validace rámců, indikace synchronizace a webový export jsou součástí programu.

| Skupina | Ověření na PC | Rozsah |
| --- | --- | --- |
| R7c JS8 | `verified` čtyři rychlosti. Nezávisle sestavený signál se zprávou `HELLO WORLD` prošel v režimech Normal, Slow, Fast i JS8 40. | Čitelný Huffman text, základní adresované a složené rámce. Slovníkové rámce pokrývá doplněk výše. JS8 60 je `planned`. [Referenční JS8Call](https://js8call.com/downloads/JS8Call_User_Guide.pdf) |
| R7d JT9 a JT65 | `verified` JT9 přečetl přesný text tří zpráv z `130418_1742.wav`, které potvrdil samostatný WSJT-X. JT65A/B přečetly předlohu z dokumentace WSJT-X. Reed–Solomon opravil pět poškozených symbolů v syntetickém JT65A. | JT9A a JT65A/B se standardním textem a volným textem. Další varianty a složené značky jsou `planned`. [Referenční vektory WSJT-X](https://wsjtx.github.io/wsjtx/guide-full.html) |
| R7e FST4 a FST4W | `verified` FST4-60 z WAV `210115_0058.wav` přečetl `CQ K9KFR EN71`. FST4W-120 přečetl syntetický `K1ABC FN42 30` s referenčním kódováním. | Zvolené periody 60 a 120 sekund. FST4W zobrazuje běžné zprávy se značkou, lokátorem a výkonem. [Referenční WAV](https://github.com/WSJTX/wsjtx/blob/v3.0.2/samples/FST4%2BFST4W/210115_0058.wav) |
| R7f MFSK a Olivia | `verified` syntetický MFSK16 s přesným textem a veřejná ukázka Olivia s úsekem `LUCK QSO NUMBER`. MFSK16 z krátkého BARTG klipu nemá potvrzený přepis. | MFSK16 s konvoluční korekcí, Olivia 32/1000 s Walshovým kódem a volba polarity. [Olivia](https://www.arrl.org/olivia) · [Ukázky BARTG](https://bartg.org.uk/mode-samples/) |
| R7g DominoEX a MT63 | `verified` DominoEX 11 a MT63-1000S přečetly část veřejných WAV. DominoEX 16 a MT63-1000L přečetly známý text ze syntetických WAV. Syntetický MT63-1000L měl na začátku nadbytečné znaky `@`. | DominoEX 11 a 16 používají základní Varicode bez volitelného FEC. MT63 podporuje 1 kHz s krátkým nebo dlouhým prokládáním. [DominoEX](https://www.qsl.net/z/zl1bpu/MFSK/Technical.htm) · [MT63](https://www.arrl.org/mt-63) |
| R7h JTTY | `verified` osm platných rámců z veřejného vzorku `260807_134110.wav`. Výsledek poskytuje čitelnou část testovacího textu. | Rámcování WSJT-X 3.2.0-rc1, TEXT5, základní volací a výměnné rámce. Zbývající typy výměn a kompatibilita s novějšími revizemi jsou `planned`. [Protokol JTTY RC1](https://github.com/WSJTX/wsjtx/blob/v3.2.0-rc1/lib/jtty/jtty_design.md) |

Osmnáct přehrání R7 dalo stejné výsledky po 383, 1 500 a 3 840 vzorcích a kontrolní ticho nedalo zprávu. Přehrání lze zopakovat pomocí `tests/host/radio_replay.py --suite r7 --r7-reference build/r7-a6e0bce9/reference` s běžnými argumenty `--decoder` a `--out`.

Ve 320ms blocích se první indikace JS8 objevila v čase 2,56 s a první zpráva v čase 14,40 s. V ukázce JTTY přišla indikace v čase 3,84 s a první výsledek v čase 5,12 s. Ve třech 120s úsecích bílého šumu se u JS8 Normal ani u JTTY indikace neobjevila. Shoda s R7b pokrývá 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, 109 přehrání ostatních režimů a samostatné zkoušky WSPR, Feld Hell, PSK250 a Packet/APRS. Prošly čtyři parserové testy, dva host testy audio FFT a manifest se 789 rozbalenými WAV.

Po umělé mezeře se správná zpráva načetla v nové epoše u JS8, JT9, JT65A, FST4 a FST4W. První verze indikace JTTY měla jeden falešný záchyt synchronizace v šumu. Po zpřesnění prahu prošly všechny tři šumové zkoušky bez záchytu synchronizace a bez dekódované zprávy.

`verified` standardní kompilace `pio run --jobs 8` obou univerzálních profilů a závěrečné sestavení N8R2 se stejnou revizí DSP. Prošel také `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, interní kontrolní součty, rozložení obrazů a generace OTA 130 u univerzálních profilů a 1 u STOCK.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 978 347 B | 2 028 160 B | 77 228 B | `5d35026b40f8875164ca29a8deb297a29e5b7e1876b452250dda664248e3d3d8` |
| `universal-n16r8` | 1 980 587 B | 2 030 400 B | 77 608 B | `31fab9df4b6997ac56712d7610fa641cd8006d44c289d765fca0fa1b3feac27b` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `d24f5e3178975d339aafccf3db2fcb0c7eb82a01537fe3efaffb7c85644f6d37` |

Měření, sestavené obrazy a obnovovací diff jsou v `build/r7-a6e0bce9/`. Na zařízení jsou režimy ve stavu `implemented-unverified`. Čas dekódování, špičku využití paměti, odezvu displeje, citlivost a souběh s Wi-Fi je třeba změřit na obou variantách. Hardware `NOT RUN`. [Plán zkoušek](docs/open/TEST_PLAN.md)

## R7b Packet/APRS 1200

Základem je stav R7a nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream `esp32-si4732/ats-mini` zůstává připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Packet/APRS používá stávající audio ADC1_MOD na V4/V4B.

- `verified` hostitelské dekódování Bell 202 a AX.25. Dva rámce sdílející jeden příznak HDLC byly přijaty samostatně. Chybný FCS, chybějící koncový příznak, abort a rámec přerušený mezerou vyšly bez vadného výsledku. Přehrání `--suite packet` pokrývá sedm případů při pěti velikostech bloků. Doplňkové syntetické zkoušky zachovaly text v rozsahu 8–48 kHz na krajních vzorkovacích frekvencích, při taktu 1 175 a 1 225 Bd, rozdílu úrovní tónů ±12 dB s šumem a posunu tónů ±70 Hz s šumem. Úplný 256bajtový informační obsah se přijal. [AX.25 v2.2](https://tapr.org/pdf/AX25.2.2.pdf)
- `verified` na veřejné ukázce BARTG Packet1200. Po převodu na mono PCM16 12 kHz přijata jedna 22bajtová zpráva `NOCALL>CQ:hello\x0D` s platným FCS. Zdrojový SHA-256 je `63e506180396f9bd61905912d818a7249920fe1421bb8ac5b10c883abb1c77bb`. [Ukázka BARTG](https://bartg.org.uk/mode-samples/)
- `verified` na druhé veřejné zvukové ukázce Signal Identification Wiki. Po převodu na 12 kHz dekodér přijal 13 rámců s platným FCS. Referenční počet rámců pro tuto nahrávku není uveden. Při syntetickém přehrání po 40ms blocích se první synchronizace objevila v čase 80 ms. První rámec dokončil dekodér přibližně v čase 492 ms. [Ukázka Signal Identification Wiki](https://www.sigidwiki.com/wiki/Automatic_Packet_Reporting_System_%28APRS%29)
- `verified` také nad zkušebními WAV projektu gr-APRS. V `aprs.wav` a `aprs_random.wav` dekodér přijal 82 a 69 rámců s platným FCS po převodu na 12 kHz. Jde o výsledek přehrání. Úplný referenční výpis obou souborů není k dispozici. [Zkušební WAV gr-APRS](https://github.com/handiko/gr-APRS/tree/master/WAV)
- `implemented-unverified` na přijímači. Panel ukazuje synchronizaci HDLC před výsledkem. Po ověření FCS zobrazí rámec a uchová až osm úplných výsledků pro `/packets.tsv`. Hardwarová přejímka zahrnuje odezvu indikace, příjem při souběhu s Wi‑Fi a průchod tónů přes FM, AM a SSB audio filtry. Si4732 má FM rozsah 64–108 MHz. Pro 144 MHz je potřeba externí přijímač. [Plán zkoušek](docs/open/TEST_PLAN.md) · [Parametry Si4732](https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-shorts/Si4732-A10-short.pdf#page=1)
- `verified` regresní shoda s R7a. Prošlo 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, 109 přehrání ostatních režimů, zkoušky WSPR, PSK250 a Feld Hell, čtyři parserové testy, dva host testy audio FFT a manifest se 789 rozbalenými WAV.
- `verified` laboratorní zkouška audio filtrů na PC. Oba známé rámce prošly po aplikaci horní propusti 300 Hz a dolní propusti 1 800, 2 300 nebo 2 700 Hz. Oba prošly také samostatnou FM deemfází 50 µs. Maximální 328bajtový rámec s osmi digipeatery prošel a neplatná značka s korektním FCS byla odmítnuta. Třicet sekund bílého šumu a třicet sekund nepřerušovaných tónů nedalo žádný rámec.
- `verified` standardní `pio run --jobs 8` pro oba univerzální profily a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, interní kontrolní součty a rozložení obrazů včetně bootloaderu a tabulky oddílů. Univerzální profily mají generaci OTA 130, STOCK generaci 1.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 944 707 B | 1 992 896 B | 77 212 B | `52d0b8f83264cbe616b1aacf7da71c7ad1862f2b78318d9a8a95c8148521936c` |
| `universal-n16r8` | 1 946 947 B | 1 995 136 B | 77 608 B | `2a0379a2f5e598503821d9f20cb4824782229515ae59c5ffcc22734fecfa89c6` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `d24f5e3178975d339aafccf3db2fcb0c7eb82a01537fe3efaffb7c85644f6d37` |

Měření, firmware a obnovovací diff jsou v `build/r7b-a6e0bce9/`. Hardware `NOT RUN`.

## R7a Feld Hell a PSK250

Základem byl pracovní strom R6 nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream `esp32-si4732/ats-mini` je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Oba režimy používají stávající vstup ADC1_MOD na V4/V4B.

- `verified` Feld Hell na PC. Výsledný rastr má dva pruhy po 14 řádcích a 17,5 sloupce za sekundu. Známá 1 666pixelová předloha souhlasila bez chyb v pěti variantách, které zahrnují rozladění +45 Hz s přidaným šumem, změnu taktu ±1 500 ppm a nativní 8kHz vstup. Bloky 383, 1 500 a 4 096 vzorků se shodují. Dvě veřejné předlohy daly čitelné rastry o 192 a 349 sloupcích při 750 Hz a 1 310 Hz. V šestnáctisekundových kontrolách s nosnou a bílým šumem se indikace synchronizace neobjevila. [ÖVSV](https://wiki.oevsv.at/wiki/Hellschreiber) · [BARTG](https://bartg.org.uk/mode-samples/)
- `verified` PSK250 na PC. Známou PSK125 předlohu jsme převedli na dvojnásobný symbolový takt a stejnou nosnou 1 kHz. PSK250 přečetl všech 62 znaků i při rozladění nastaveného tónu o ±85 Hz. Obsazené pásmo s 99 % měřeného výkonu vyšlo 185 Hz u PSK125 a 369 Hz u odvozeného PSK250. Druhá nezávislá nahrávka BARTG obsahovala čitelný meteorologický text při nastavení 1 400 Hz. Úplný referenční přepis BARTG není k dispozici. [BARTG](https://bartg.org.uk/mode-samples/) · [Tabulka režimů Fldigi](https://www.w1hkj.org/FldigiHelp/mode_table_page.html)
- `implemented-unverified` firmware. PSK250 používá stávající historii a TSV. Feld Hell zobrazuje průběžný dvojitý rastr, indikuje časování a přes `/hell.bmp` exportuje posledních 304 sloupců. Po přerušení se obnoví časování a do rastru se vloží oddělovač. Hardwarová přejímka zahrnuje odezvu displeje, BMP při souběhu s příjmem a odolnost proti rušení. [Plán zkoušek](docs/open/TEST_PLAN.md)
- `verified` shoda s R6 u 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, 109 přehrání ostatních režimů a pěti případů WSPR. Prošly čtyři parserové testy, dva host testy audio FFT a manifest se 789 rozbalenými WAV. Existující přehrávací program reprodukuje přejímku volbou `--suite r7a`.
- `verified` standardní `pio run --jobs 8` obou profilů a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, interní kontrolní součty, generace OTA 130 a rozložení obrazů. STOCK má generaci OTA 1 a shodnou tabulku oddílů.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 937 299 B | 1 985 040 B | 76 964 B | `e20ce5b06490bb6ebdcfe988b29ed801c71ab8f0c36b107162fb20a28010de9f` |
| `universal-n16r8` | 1 939 539 B | 1 987 280 B | 77 360 B | `df4b140d409b8f6a2c3d1c4f0405c42b4bfc95512a8e81b749b9dbe96aa8fad2` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `ddeb893905d24221e66830b67c583dd19ac80cee2a1203100e1935578186237d` |

Měření, rastry, firmware a diff jsou v `build/r7a-a6e0bce9/`. Hardware `NOT RUN`.

## R6 Nativní WSPR

Základem byl pracovní strom R5 nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream `esp32-si4732/ats-mini` je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Příjem používá stávající ADC1_MOD na V4/V4B. Původní experiment zůstává reprodukovatelný v `tests/host/wspr_prototype.py`.

- `verified` nativní DSP na PC. Na `150426_0918.wav` souhlasilo 6 z 9 zpráv s referenčním WSJT‑X. Posun začátku o 4,7 s umožnil přečíst 7 z 9. Přehrání dvou navazujících záznamů bez resetu dalo 13 zpráv, šest v první relaci a sedm ve druhé. Po hranici epochy se načetl druhý celý vstup a z neúplné první relace nevznikla žádná zpráva. [Referenční WAV](https://github.com/WSJTX/wsjtx/blob/v3.0.2/samples/WSPR/150426_0918.wav) · [Nezávislý výpis](https://using.tech/posts/wspr-spread/)
- `verified` druhý referenční vstup z KiwiSDR. Po převodu na mono PCM16 12 kHz a posunu audio pásma o 750 Hz souhlasilo 7 z 11 zpráv s WSJT‑X, včetně hashované zprávy podle lokátoru a výkonu. Nativní výstup zobrazil přijatý hash `<#0215>`. Soubor neobsahoval ověřený UTC čas. Datum v názvu kopie použil pouze referenční nástroj. [Nahrávka KiwiSDR](https://distro.kiwisdr.com/samples/WSPR.test.au)
- `verified` syntetické přehrání s 12, 24 a 48 kHz, s driftem −2,93 a +5,86 Hz za rámec a s nastaveným SNR −24 dB v jednom vzorku bílého šumu. Změna vzorkovacího taktu referenčního vstupu o ±100 a ±1 000 ppm zachovala šest zpráv. Zkoušky proti WSJT‑X pokryly složenou značku s předponou i příponou a šestiznakový lokátor s hashem. Přijatý hash je dostupný jako hodnota, překlad na značku je `planned`. Čtyři nezávislé 120s úseky bílého šumu a kontrolní nosná nedaly žádnou zprávu ani indikaci synchronizace. [Protokol WSPR](https://wsjtx.github.io/wsjtx/guide-full.html#WSPR_PROTOCOL)
- `verified` indikace DSP na PC. Na dvojici referenčních relací se první synchronizace objevila v čase 50,880 s, první zpráva v 115,904 s a žádný čekající začátek nevypršel. Detekce běží nad 433 920 B spektrální historie a kompaktní pracovní pamětí. `implemented-unverified` provoz na obou přijímačích. Na zařízení zbývá ověřit UTC, dobu zpracování při 80/160/240 MHz, výpadky se zapnutou Wi‑Fi a rezervu PSRAM. [Provozní přejímka](docs/open/TEST_PLAN.md) · [Rozpočet paměti](docs/open/MEMORY_BUDGET.md)
- `verified` shoda s R5 u 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, tří sad FT diagnostiky, 109 přehrání ostatních režimů a tří zkoušek WEFAX APT. Prošly čtyři parserové testy, dva host testy audio FFT, manifest s 789 rozbalenými WAV a kontrola prek v oddělené pracovní kopii.
- `verified` standardní `pio run --jobs 8` obou profilů a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, kontrolní součty, interní SHA‑256, generace OTA 130 a rozložení obrazů. STOCK má generaci OTA 1 a shodnou tabulku oddílů.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 931 763 B | 1 979 232 B | 74 812 B | `1546c0c0299206ce01220d1b94c74c63de245fcd638cce65991d4a360f2aa732` |
| `universal-n16r8` | 1 934 019 B | 1 981 488 B | 75 192 B | `643e11bd432eeb932c631e7346390aa8ca5b28a5d2b8df75eb1c9e9da83b2a62` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `171a6c981ac1d93d0eaab67d31d8be5e10d84bf59b85e3322224c02d0bb5772a` |

Lokální měření a obrazy jsou v ignorované složce `build/r6-a6e0bce9/`. Základní reprodukce používá `tests/host/radio_replay.py --suite wspr --decoder <hostitelský dekodér> --out <výstup>`. Hardware `NOT RUN`.

## R5 Textové dekodéry

Základem byl pracovní strom R4 nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream `esp32-si4732/ats-mini` je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Firmware nadále zpracovává 12kHz PCM ze stávajícího ADC1_MOD.

- `verified` RTTY na PC. Stav ITA2 zachovává číslice a rozpracovaný rámec mezi bloky. Známé předlohy při 45,45/50/75 Bd, s obrácenou polaritou a s driftem prošly beze změny textu. Na 14,086MHz anténním záznamu je čitelná celá referenční věta testu W6IWI. Při vložené hranici epochy se oba známé úseky přečetly samostatně. Na 7086kHz nahrávce není nezávislý úplný přepis. Přímý PCM rozpočet fronty RTTY klesl z 336 000 na 24 000 B.
- `verified` DWD na předlohách 50 Bd se zdvihem 85/450 Hz. Pro dodané WAV byly zjištěny tóny 1315/1400 a 1130/1580 Hz. Krátkovlnná nahrávka dala seznam tří frekvencí DDK9 včetně 10100,8 kHz. Dlouhovlnná nahrávka zůstala částečně čitelná bez nezávislého přepisu celého záznamu. [Vysílací plán DWD](https://www.dwd.de/DE/derdwd/it/_functions/Teasergroup/sendeplan_rtty.pdf?__blob=publicationFile&v=2)
- `verified` PSK31/63/125 na PC po 62 z 62 znacích ve známých WAV. R4 při průběžném přehrání emitoval 48/32/0 znaků. První okno PSK má 1,44 s a další výsledek připadá na krok 0,96 s. Dvojice PCM bufferů klesla na 115 200 B. Výsledky na 383 a 3 840 vzorcích byly totožné.
- `verified` CW na syntetických 5, 12, 20 a 40 WPM, včetně delších mezer při 12 WPM. U syntetického 40 WPM klesl počet editací z 12 na 0. U prvních 80 s záznamů W1AW s ruční volbou tónu 750 Hz a AUTO WPM měl přečtený prefix bez mezer po jedné editaci na 28, 113 a 247 znaků při 5, 20 a 40 WPM. U 5 WPM zůstaly chyby v oddělení slov. [Předlohy CW](https://www.arrl.org/code-practice-files) · [Časování Farnsworth](https://www.arrl.org/files/file/Technology/x9004008.pdf)
- `verified` NAVTEX s referenčními tóny 1085/915 Hz. Přehrání obou celých nahrávek dalo 5 hlaviček stanice S a 9 hlaviček stanice P, z toho 2 a 8 rozpoznaných ukončení `NNNN`. Zkoušky zahrnuly poškozené kopie znaků a krátké záznamy. Firmware omezuje opakování dokončených zpráv podle identifikátoru, sériové číslo 00 prochází vždy. `implemented-unverified` pro filtrování v přijímači a chování při výpadcích RF. [Referenční nahrávky a hlavičky](https://fractaldoctor.github.io/PhosphorTEX/tests.html) · [ITU‑R M.625](https://www.itu.int/dms_pubrec/itu-r/rec/m/R-REC-M.625-4-201203-I%21%21PDF-E.pdf#page=19)
- `verified` DTMF s úplnými sekvencemi z obou WAV. Při krátkých pulzech zůstal výstup prázdný. Při nadměrném druhém harmonickém R4 přijal tři klávesy a R5 žádnou. Na třech 30sekundových kontrolách s tichem, nosnou a bílým šumem žádný textový režim nic nevydal. Delší zkouška řečových falešných detekcí je `planned`.

- `verified` shoda s R4 u 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, tří sad FT diagnostiky, 81 přehrání SSTV/WEFAX/DTMF a tří zkoušek koncového WEFAX APT. Prošly čtyři parserové testy, dva host testy audio FFT a manifest včetně 789 rozbalených WAV.
- `verified` standardní `pio run --jobs 8` obou profilů a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřené obrazy mají hlavičky ESP32‑S3, interní kontrolní součty a SHA‑256, generace OTA 130 a 1 pro STOCK a shodnou tabulku oddílů.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 918 715 B | 1 965 872 B | 74 796 B | `f06024ecd5f0f13edb8d2822c9a6f18ec56882892149cdafdde5ef4e6e7188fe` |
| `universal-n16r8` | 1 920 947 B | 1 968 096 B | 75 176 B | `f1cd149a006bdc0ac536c463f442b2cc1e40626342f049bd10c24576bebbaf5a` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `22dc6bf914c7e6c65cc5721077fc9391395b3941f6f70417383d4a3190d6c4df` |

Výstupy host zkoušek, referenční audio, diff a firmware jsou v ignorované složce `build/r5-a6e0bce9/`. Hardware `NOT RUN`. Zbývá měření latence, interní RAM a provozu s Wi‑Fi u obou variant. Hostitelská měření jsou v `known-text.json`, `reference-text.json` a `replay/audio-results.json`. Korpus se přehrává přes existující `tests/host/radio_replay.py --decoder <hostitelský dekodér> --out <výstup>`.

## R4 WEFAX a oprava řádků

Základem byl pracovní strom R3 nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream `esp32-si4732/ats-mini` je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Příjem používá stávající ADC1_MOD na V4/V4B a společnou časovou osu PCM 12 kHz.

- `verified` hostitelský DSP. Nezávislé kalibrační pruhy při 60, 90, 120 a 240 LPM daly po 32 řádcích, pixelově shodných s R3. Proti zdrojové předloze je MAE 2,34–2,61 z 255 a PSNR 35,77–37,60 dB. U syntetického sklonu 1,5 px na řádek klesla MAE z 24,88 na 2,46. Při posunu naladění −85/+85 Hz klesla MAE proti výstupu bez posunu z 25,64 na 2,71/6,11. Výsledek nezávisel na blocích 512, 1 500 a 4 096 vzorků. [Kalibrační předlohy](https://sstv.org.uk/docs/weather-fax/)
- `verified` protokol na PC. Signál APT 300/675 Hz se ohlásil po 0,625 s, fázování následovalo po 4,5 s v syntetické sadě při 120 LPM. Obě úvodní sekvence prošly při 60/90/120/240 LPM. ITU/WMO profily používají 300 Hz pro IOC 576 a 675 Hz pro IOC 288 nebo alternativní řádkové snímání IOC 576. Šířka uloženého rastru je vždy 576 px. Potvrzený konec APT 450 Hz se odebere z obrazu i při začátku uprostřed řádku. Zkoušky pokryly 455 Hz, obrácenou polaritu, černý doběh, třísekundový vzor 450 Hz uvnitř obrazu, samostatný tón 300 Hz a ořez po 1 200 řádcích. [WMO-No. 386, část 5](https://www.weather.gov/media/marine/WMO_386_Vol_I_2009_en.pdf#page=289)
- `verified` přehrání WAV na PC. `phosphorfax_test_card.wav` dal 301 řádků a potvrzený konec APT. Ruční `hffax.wav` dal 20 řádků. NOAA Wind/Wave dal 1 132 řádků automaticky a NOAA Surface 943 při ručním začátku. Obě mapy zůstaly částečné bez potvrzeného konce APT. Při analýze mají 70 a 74 řádků s nedostatečným signálem. AUTO DEEP je ponechal označené. Pro mapy chybí nezávislá obrazová předloha a samostatný potvrzený záznam USCG v ověřené sadě.
- `verified` segmentová oprava na PC. Při vynechání 100 ms ve vstupu živého dekodéru AUTO DEEP obnovil jeden řádek, pokud byl v PCM historii. Při skutečné ztrátě vzorků nebo zrušení opravy řádek zůstal označený. `implemented-unverified` provoz firmwaru na přijímači. Zbývá ověřit obnovu při příjmu s Wi‑Fi, rezervu PSRAM a latenci indikace na obou variantách. Stránkování delších map je `planned`. [Provozní přejímka](docs/open/TEST_PLAN.md) · [Rozpočet paměti](docs/open/MEMORY_BUDGET.md)
- `verified` regrese na PC. S R3 se shoduje 1 456 FT průchodů, 1 448 AUTO DEEP průchodů, tři sady FT diagnostiky a 102 přehrání ostatních audio režimů včetně SSTV. Prošly čtyři parserové testy, dva host testy audio FFT a manifest z rozbalených 789 WAV.
- `verified` standardní `pio run --jobs 8` obou profilů a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, kontrolní součty, interní SHA‑256, generace OTA 130 a rozložení obrazů. STOCK má generaci OTA 1 a shodnou tabulku oddílů.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 912 979 B | 1 959 936 B | 74 476 B | `fc0e01802009d26749305b59c1203543c3d48423edde6701eaac7d1e7939e6c7` |
| `universal-n16r8` | 1 915 211 B | 1 962 160 B | 74 856 B | `5d58c8dd95b184d75b048dbfd322468a35127f7b3a5e94c71945d6b401ec1cae` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `22dc6bf914c7e6c65cc5721077fc9391395b3941f6f70417383d4a3190d6c4df` |

Obrazy, měření, záznamy přehrání a diff jsou v `build/r4-a6e0bce9/`. Hardware `NOT RUN`.

## R3 SSTV a oprava řádků

Základem byl pracovní strom R2 nad `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`. Upstream a profily ESP32‑S3 zůstávají podle záznamu R2.

- `verified` hostitelský SSTV. Devět čistých testovacích WAV dalo 3 112 řádků bez ztrát. R2 vynechal první dvojici v Robot 36 a první řádek v Robot 72 a Scottie S1/S2. Oba Martin a všechny tři PD zůstaly vůči R2 pixelově shodné. U zbývajících čtyř formátů klesla MAE proti zdrojovým kartám. Automatická i ruční akvizice signálu bez VIS správně identifikovala všech devět formátů a označila obraz jako částečný. [Robot 36 a zdrojové testovací obrazy](https://sstv.org.uk/docs/modes/detail/robot-r36/) · [Časování SSTV](https://www.classicsstv.com/downloads/daytonpaper.pdf)
- `verified` hostitelská oprava. Po ztlumení dvou synchronizačních pulzů na předlohu chybělo při NORMAL 26 řádků. AUTO DEEP obnovil 26 řádků a zvýšil PSNR vůči zdrojovým předlohám o 0,18–0,93 dB v jednotlivých obrazech. Při ztlumení celého obrazového úseku zůstala ztráta označena, bez opravy. Bloky 512, 1 500 a 4 096 vzorků daly totožné výstupy. Dvě známé mezery dlouhé 125 ms v Martin M1 s dostupným PCM opravily 2 a 1 řádek podle pozice mezery. Po neznámé mezeře se obraz označil jako částečný. Nový VIS během výpadku ukončil rozpracovaný obraz a přijímač zahájil nový.
- `verified` přehrání ISS na PC. Šest ze sedmi nahrávek dalo plný počet řádků bez ztráty. U částečného PD180 z 12. dubna 2016 dekodér znovu navázal a vytvořil 496 pozic řádků s 12 označenými ztrátami. R2 skončil na 384 pozicích se dvěma označenými ztrátami. Pro ISS není k dispozici přesná zdrojová předloha.
- `implemented-unverified` provoz na obou přijímačích. Živý demodulátor průchodů nulou má doplňkovou kvadraturní opravu s fázovým rozdílem a středově zarovnaným FIR. Oprava používá jednu 8s PCM historii a 24 000 B pracovního místa. Fronta drží nejvýše čtyři časové záznamy. Opravy probíhají jen v aktivním snímku a export zůstává po uzavření neměnný. Po přepsání historie se zachová RGB565 a stav chybějících řádků. Globální nová demodulace celého snímku je `planned`. [Provozní přejímka](docs/open/TEST_PLAN.md)
- `verified` regrese a sestavení. Stejné výsledky mělo 1 456 FT průchodů, 1 448 průchodů s koncovým tichem, 45 přehrání ostatních audio režimů a tři zkoušky WEFAX APT. Prošly čtyři parserové testy, dva host testy audio FFT, kontrola manifestu z rozbalených FT8 WAV i prek. Standardní `pio run --jobs 8` prošel pro oba profily a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeny hlavičky ESP32‑S3, kontrolní součty, konfigurace flash a PSRAM, generace OTA 130 a rozložení obrazů. STOCK má generaci OTA 1 a shodnou tabulku oddílů.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 909 815 B | 1 956 656 B | 74 316 B | `0c78dc942ee8e9f98627a45eec70d40335553fed66627a5ed5e0bdb1225c7b77` |
| `universal-n16r8` | 1 912 031 B | 1 958 864 B | 74 696 B | `e9fad277b056066f4f2e08e64dfdfe307f6046b67976b43b93fd1ea0f5f98d00` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `15a0a7979baa4df2b5e4a0f877e6663e5cfed664d4224c0a0cfc8da17272b204` |

Lokální měření MAE, PSNR, časů, obrazy, výpisy sekcí, původní rastry a zkoušky výpadků jsou v `build/r3-a6e0bce9/`. Hardware `NOT RUN`.

## R2 časování a drift FT8, FT4 a FT2

Výchozí stav `a6e0bce92d6c96f11adb681a1e417ba2dbb5d9a1`, čistá pracovní kopie. `upstream` odkazuje na `esp32-si4732/ats-mini`, převzatý v2.50 je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. R2 upravuje sdílený DSP pro stávající ADC1 na V4/V4B. Při prvním silném FT8 Costas bloku je dostupná průběžná indikace. Další odpovídající skupina potvrdí čas a frekvenci pro omezené sledování kandidátů. Nová hypotéza AUTO DEEP vybírá sousední časovou fázi a interpoluje frekvenci a drift po symbolech z FFT historie. Zprávu přijme stávající LDPC a CRC.

- `verified` hostitelský DSP. Přesná shoda s R1 u 1 456 FT průchodů, 724 dodatečných běhů NORMAL s koncovým tichem, kontrol hranic bloků a epochy i 111 přehrání textových a obrazových režimů. Na 12 po sobě jdoucích původních WAV na režim bez vloženého ticha dal AUTO DEEP počty FT8 78 → 78, FT4 35 → 36 a FT2 36 → 37. Shoda výstupů mezi bloky 512, 1 500, 3 840 a 8 192 vzorků.
- `verified` včasná synchronizace na syntetických klipech při 12 kHz. Indikace přišla v čase 1,76 s z 13,22 s (FT8), 2,40 s z 5,57 s (FT4) a 1,20 s z 2,79 s (FT2), měřeno od začátku jednotlivých vstupů. Zkouška ověřuje DSP indikaci. Odezva displeje je součástí ověření přijímače.
- `verified` hostitelské srovnání po textu, periodě a toleranci 25 Hz v pásmu 200–3000 Hz. WSJT‑X 3.0.2, hloubka 1, po 240 slotech FT8 a FT4. JTDX Contest 3.0.0-rc13, FT2 3,75 s, hloubka 3 a dvě vlákna, 240 odvozených slotů. První sloupec výstupů zahrnuje i položky bez shody s daným dekodérem. [WSJT‑X](https://github.com/WSJTX/wsjtx/releases/tag/v3.0.2) · [JTDX Contest a zdroje testovacích dat](https://ce3tsk.com/download/wav/index.html?lang=en)

| Sada | AUTO DEEP výstupy R1 → R2 | Shody NORMAL | Shody AUTO DEEP R1 → R2 | Reference |
| --- | ---: | ---: | ---: | ---: |
| FT8 | 1 903 → 1 924 | 1 883 | 1 885 → 1 906 | 3 644 |
| FT4 | 760 → 773 | 738 | 741 → 753 | 1 081 |
| FT2 | 650 → 657 | 646 | 646 → 653 | 909 |

- `verified` testy se známým obsahem. V přeplněných ukázkách má FT2 11 z 27 shod místo 10, FT8 20 z 98 a FT4 33 ze 118. V odvozené periodické sadě má FT2 657 z 982 shod podle manifestu. Syntetický FT8 s lineárním driftem 9 Hz přes rámec a SNR −16 dB měl 5/6 úspěchů oproti 1/6 v R1. Postup zahrnul tři hladiny šumu, dvě hodnoty driftu pro každý režim a šest seedů na kombinaci. Na 12 samostatných šumových vstupech nebyla žádná zpráva. Stejná zpráva na dvou frekvencích a v následujících periodách zůstala rozlišitelná. Explicitní konec souboru našel úplný rámec i v krátkém klipu všech tří režimů a nezpracoval nedokončený rámec.
- Vlastní ADC záznam `real_adc_261209_114845.wav` má 14,85 s. WSJT‑X odmítl kratší vstup na konci souboru. Po doplnění přesně 1 800 nulových vzorků na 15 s v pracovní kopii nepřečetl žádnou zprávu ani v hloubce 3. Lokální projekt má stejný nulový výsledek.
- `verified` korpus. Ověření přehrání používá rozbalené FT8 WAV. FT8 ZIP je volitelný a při příštím ověření se kvůli manifestu neobnovuje. Ověřeno na kopii korpusu bez archivu (803 položek a všech 789 WAV) i s archivem (804 položek včetně 724 potvrzených rozbalených členů ZIP).
- `implemented-unverified` provoz na obou přijímačích. Na přijímači zbývá změřit latenci, čas zaplněného dekodéru, rezervu zásobníků a souběh s Wi-Fi a WAV. Další opravy přímo v PCM uvnitř rámce, SIC a OSD jsou `planned`. R2 využívá FFT historii po symbolech a PCM pro zpřesnění konce platné zprávy.

`verified` standardní `pio run --jobs 8` pro oba profily a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK. Ověřeno ESP32‑S3 s flash 8/16 MiB, PSRAM QSPI/OPI u obou univerzálních profilů, kontrolní součty, generace OTA 130 a rozložení sloučených obrazů. Shodnou tabulku se dvěma 3MiB OTA sloty používá i STOCK. Všechny obrazy STOCK mají stejný SHA‑256 jako ověřené obrazy R1. Prošly čtyři parserové testy, dva host testy audio FFT a kontrola prek v oddělené pracovní kopii. Obrazy, výpisy sekcí, výsledky a reprodukční příkazy jsou v ignorovaném `build/r2-a6e0bce9/`.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 901 927 B | 1 948 384 B | 74 212 B | `9f57820f068b85f5923f113f573c038e5136e4681870e54bd1b7bc3f95ada820` |
| `universal-n16r8` | 1 904 175 B | 1 950 624 B | 74 592 B | `9c51702325a774e360dd11e2247952ef7b7bd90a613eb452b3e9bbc1d9c6a227` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `fae5cb7dfef1400394c1b0e48f8eeaa816c2baf89735e045547d25e3a097b52f` |

Hardware `NOT RUN`.

## R1 sdílená historie PCM

- `verified` hostitelský DSP. Historie ověřila ticho, přetočení, neplatný rozsah, mezeru, přepsání, starou epochu, chybějící alokaci a 600 s průběžných 32vzorkových zápisů. Analýza koncové synchronizace reagovala na zrušení a odmítla ticho, zadaný šum a samostatnou nosnou. Na třech syntetických vstupech se známou frekvencí klesla chyba z 1,88 na 0,20 Hz (FT8), z 6,25 na 0,57 Hz (FT4) a z 12,50 na 1,42 Hz (FT2).
- `verified` hostitelské přehrání R0 na sdíleném DSP. Po vyloučení časů běhu souhlasí 1 456 FT průchodů, kontroly hranic bloků a epochy, 111 textových a obrazových průchodů i doplňkové zkoušky. AUTO DEEP při stejných textech a počtech zpráv změnil odhad audio frekvence u `F4BNZ AE6CH R-13` z 2598,438 na 2598,245 Hz a u `CQ WW KC9EOQ EN51` z 901,042 na 902,798 Hz. Skutečná frekvence těchto dvou vysílání není nezávisle změřená.
- `implemented-unverified` plánování na přijímači. Dva připravené pokusy LDPC mají přednostně krátký časový rozpočet v době bez živých bloků a používají soft data i při nedostupném PCM. Platný dekód může použít zpřesnění z jednoho společného 8s bufferu a pracovního prostoru 19 200 B v PSRAM. Čtení po 64 vzorcích ověřuje celý úsek, epochu a revizi alokace. Zachovává se původní odhad, pokud úsek chybí, je rušený nebo vyprší čas. Prvním odběratelem segmentů jsou FT8/4/2. Navázání SSTV a WEFAX je `planned` v R3/R4.
- `verified` standardní `pio run --jobs 8` pro oba profily a `arduino-cli compile --jobs 8 --warnings all ats-mini` pro STOCK z kořene projektu. Prošly čtyři parserové testy, dva host testy audio FFT a `uv run prek run --all-files` v oddělené kopii.
- Hardware `NOT RUN`. Na obou variantách je třeba ověřit souběh záznamu, Wi-Fi a živého příjmu při zatížení, přeladění a změně UTC. [Zkouška DEEP‑1](docs/open/TEST_PLAN.md)

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 898 371 B | 1 944 800 B | 74 212 B | `c1b9cc181f5c3c73e7927664df4bf592838a59c697fa7d469b8db9d8d4ba3199` |
| `universal-n16r8` | 1 900 603 B | 1 947 024 B | 74 592 B | `1f79519cfd41f6899333a1609e253f1ddd38be08ff1b79926c0c7e22d805db47` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `fae5cb7dfef1400394c1b0e48f8eeaa816c2baf89735e045547d25e3a097b52f` |

Ověřeny integrita obrazů, hlavičky ESP32-S3 a velikosti flash, OTA 130 u univerzálních profilů a OTA 1 u STOCK, rozložení sloučených obrazů a shodná tabulka oddílů se dvěma 3MiB OTA sloty. Statická RAM proti R0 narostla o 224 B na N8R2 a 208 B na N16R8. V závěrečném běhu se neobjevila varování kompilátoru. Rozpis sekcí, obrazy, hashe a protokoly jsou v `build/r1-5aed59bb/`.

Výchozí revize, použitý upstream a korpus jsou stejné jako při R0.

## R0 nového zadání

Výchozí revize `5aed59bb6674bb0376aea0806f5032cd37ed528a`, čistá pracovní kopie. `upstream` odkazuje na `esp32-si4732/ats-mini`, převzatý v2.50 je připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. R0 přidává testovací nástroje, manifest a dokumentaci. [Postup reprodukce](docs/open/DSP_REFERENCE.md#reprodukce-baseline-r0)

- `verified` korpus, 804 položek včetně 789 WAV s odlišným SHA‑256. Z nich 724 rozbalených FT WAV souhlasí bajt po bajtu se členy čtyř ZIP archivů. Vlastní ADC WAV má 178 200 vzorků a CRC32 PCM `4f166fd6`. Původní JSON k tomuto WAV se v místním korpusu a specifikacích nepodařilo najít.
- `verified` hostitelský DSP. Nový CMake build dekodéru sdílí zdroje s `AtsOpenDsp`. Shodovalo se 732 průběžných FT průchodů, 108 porovnání délek bloků, kontrola hranice epochy, 74 přehrání textových a obrazových režimů a doplňkové zkoušky s předchozími protokoly. WEFAX APT 450 Hz zachoval osm obrazových řádků, 300 Hz příjem neukončilo. Celá dostupná mapa dala 1 132 řádků v průběžném přehrání. Pro převody byl použit FFmpeg 9.1.
- `verified` hostitelský AUTO DEEP při dvou sekundách koncového ticha na soubor. NORMAL a AUTO DEEP zopakovaly 1 901 a 1 903 výstupů FT8, 757 a 760 FT4 a v obou případech 650 shod FT2 z 982 referencí. Přeplněné ukázky mají stejné počty 20/98, 33/118 a 10/27. Přímý ADC WAV znovu nedal zprávu v projektovém DSP. Nezávislé dekódování tohoto WAV zůstává otevřené.
- `verified` hostitelský prototyp WSPR Type 1. Přenesený do `tests/host/wspr_prototype.py` a znovu ověřen na místním referenčním WAV, s posunem 4,7 s a se 120 s šumu. Výstupy mají 6, 7 a 0 zpráv. Nativní WSPR zůstává `planned`. [Referenční výpis](https://using.tech/posts/wspr-spread/)

### Sestavení R0

`verified` sestavení a integrita obrazů. Standardní `pio run --jobs 8` použil PlatformIO Core 6.2.0, pioarduino 55.03.313 a Arduino ESP32 3.3.13 (ESP-IDF `v5.5.6-436-ga45de8ccca1`). Po dokončení obou profilů prošel `arduino-cli compile --jobs 8 --warnings all ats-mini` s Arduino CLI 1.6.0 a profilem STOCK `esp32s3-ospi`. V protokolech z těchto běhů nejsou hlášená varování kompilátoru.

| Profil | Program | Aplikační obraz | Statická RAM | SHA-256 aplikace |
| --- | ---: | ---: | ---: | --- |
| `universal-n8r2` | 1 895 655 B | 1 942 016 B | 73 988 B | `53902f1e8d442fabf14cb19d996f2e7781111f0b803fcb5312498f73e2f0cfa7` |
| `universal-n16r8` | 1 897 883 B | 1 944 240 B | 74 384 B | `7143eb1eedad1872ca5294f2683e91e195ee446583785d6cca8b442c8613a419` |
| STOCK `esp32s3-ospi` | 1 830 319 B | 1 830 576 B | 63 120 B | `4ca11224f050ed44f55cccdfdc006875ef81c1c610107321fce4029c5c0d3613` |

Ověřeny hlavičky ESP32-S3 a kapacity flash, checksum a vnitřní SHA-256 aplikací i bootloaderů, generace OTA 130 u univerzálních profilů a 1 u STOCK, umístění jednotlivých částí ve sloučených obrazech a shoda tabulek oddílů se dvěma 3MiB OTA sloty. SHA-256 tabulky je `e62c77319610898fb524685f371a95a100686bea384cf43df43503a243dd303c`. Program a statická RAM mají stejné velikosti jako v předchozí kontrole. SHA-256 obou univerzálních aplikací se proti archivovaným obrazům liší. Úplný rozpis sekcí je v `sections-*.txt`, hashe ve `firmware-images.json` a `stock-images.txt`.

Prošly čtyři existující testy parserů, dva host testy audio FFT a `uv run prek run --all-files` v oddělené pracovní kopii. Kontrola GitHub Actions se přeskočila podle výběru souborů hooku. Kontrola `decode_wav.py` přečetla známé zprávy z místního FT8 slotu a potvrdila prázdný výsledek přímého ADC WAV.

Provozní měření na přijímači jsou `NOT RUN`. Protokoly a výchozí kopie revize jsou v ignorovaném `build/r0-5aed59bb/`.

### Další etapy k samostatnému schválení

| Etapa | Návrh a přejímka |
| --- | --- |
| R1 | V `ats-mini/DigitalEngine.cpp` využít jeden stávající volitelný 8s PCM buffer v PSRAM (192 000 B). Ověřovat celý rozsah v jedné epoše a číst ho po dávkách do předalokovaného pracovního prostoru s navrženým limitem 24 KiB. Oddělit pokusy LDPC ze soft dat od úloh vyžadujících PCM. Ověřit ticho, přetočení, mezeru, přepsání, starou epochu, deadline, přetížení a souběh se záznamem. Přejímka vyžaduje doložené čtení PCM následnou analýzou a shodu NORMAL na korpusu. |
| R2–R4 | Samostatně porovnat citlivost FT, obnovu řádků a všech devět formátů SSTV a příjem WEFAX včetně APT 450 Hz. Každé porovnání zahrne základní průchod, pokus o opravu a případy bez potvrzené opravy. |
| R5–R7 | Pro textové režimy ověřit známý text a chování při ztrátě synchronizace. Nativní WSPR porovnat s nezávislým dekodérem při driftu a na šumu. Zbývající plánované režimy nejprve posoudit podle přijímaného pásma, veřejné specifikace, licence, FEC a rozpočtu N8R2. |
| R8a–R8b | Oddělit laboratorní transport Local FM od síťového MP3 přehrávače. Před zkouškami s RF schválit převzetí GPIO38, obnovu stavu přijímače a samostatný laboratorní postup. Síťovou část ověřit i s diagnostickým PCM výstupem při výpadku, zastavení a podtečení. |
| R9 | Na obou variantách změřit odezvu indikace během rámce či obrazu, poté zkontrolovat výsledky, chyby a diagnostiku. |

## Aktuální etapa obnovy dekodérů

- FT8, FT4 a FT2 používají omezenou historii magnitud. Při chybějícím UTC dávají výsledky v režimech AUTO a SIGNAL s monotónním časem signálu. DEEP může zopakovat omezený počet pokusů s odhadem frekvenčního driftu ze synchronizačních symbolů.
- V SSTV lze zvolit automatický nebo ruční příjem bez VIS. Po ztrátě synchronizace se zkouší navázat podle poslední známé periody. Poslední dokončený nebo přerušený snímek je dostupný při příjmu dalšího.
- Z hlavního firmwaru lze uložit až 15 s decimovaného PCM a příslušný JSON. Záznam běží souběžně s dekódováním. Odhady vzorkovací frekvence, výpadky a souběh s Wi-Fi je nutné změřit na obou variantách.
- Výsledky host přehrání a sestavení jednotlivých etap jsou v záznamech R1 až R6. Provoz na přijímači zůstává `implemented-unverified`.
- Otevřené části zadání zahrnují zbývající plánované dekodéry, nový hlavní layout, pokročilé RF skenování a měření citlivosti, latence a paměti. [Matice funkcí](docs/open/FEATURE_MATRIX.md) · [Plán zkoušek](docs/open/TEST_PLAN.md)

## Historické kontroly

- Při obnově se vstupní funkce přesunuly do `ats-mini/Main.cpp`. Arduino CLI nadále otevírá sketch `ats-mini/ats-mini.ino` a PlatformIO překládá vstupní funkce přímo jako C++. Výstupy standardního buildu jsou v `.pio/build/`. Paměťové profily, pinová mapa, závislosti a oddíly zůstaly beze změny.
- `pio run --jobs 8` s PlatformIO Core 6.2.0 a pioarduino 55.03.313 sestavil oba profily. Kontrola ověřila ESP32‑S3, flash v hlavičce aplikace a bootloaderu, interní SHA‑256, generaci OTA 130, variantu PSRAM, dvě 3MiB OTA oblasti, shodu tabulek oddílů a obsah sloučených obrazů. RAM v tabulce je údaj z linkování bez měření dynamických alokací.

  | Profil | `firmware.bin` | Statická RAM | SHA-256 aplikace |
  | --- | ---: | ---: | --- |
  | `universal-n8r2` | 1 914 048 B | 73 380 B | `b91048dba7970b1eba12cd7014ba64f895a26d61f0e58ebaaa37f00a8004a4d3` |
  | `universal-n16r8` | 1 916 288 B | 73 760 B | `328002684adcf166ae7b362f5738b72cb85b8cecdf60fc20bd60c6f146600998` |

- Oba profily prošly také v čerstvých kopiích s oficiálním PlatformIO Core 6.2.0 z PyPI. Ověření začalo s prázdnou cache balíků. PlatformIO stáhlo překladač, framework a knihovny podle `platformio.ini`. Aplikace z této kontroly mají 1 914 224 B a 1 916 464 B a prošly stejnou kontrolou obrazů a oddílů.

- Příkaz `arduino-cli compile --jobs 8 --warnings all ats-mini` prošel s Arduino CLI 1.6.0 a výchozím STOCK profilem `esp32s3-ospi`. Linker vykázal 1 830 131 B programu a 63 120 B statické RAM. Převzatá knihovna PU2CLR SI4735 2.1.8 vydala známá varování. Kontroly `prek` prošly v oddělené pracovní kopii po normalizaci konců řádků.

- Historický build PlatformIO před obnovou měl aplikace N8R2 1 913 984 B a N16R8 1 916 256 B. Zahrnoval kontrolu shody binárních oddílů s Arduino CLI.

- Před přidáním PlatformIO vznikly aktuální univerzální obrazy s NAVTEX, SSTV a WEFAX. Aplikace N8R2 má 1 912 064 B a N16R8 má 1 914 336 B. Při zaseknutí detekce knihoven v Arduino CLI se překlad a linkování dokončily přímo recepty Espressif 3.3.13 se shodnými připnutými objekty ostatních knihoven a core. Esptool ověřil integritu obou obrazů, metadata OTA 130 a shodnou tabulku oddílů. Aplikační i sloučené obrazy jsou v `build/universal-n8r2-wefax/` a `build/universal-n16r8-wefax/`.

- Hostová kompilace sdíleného DSP prošla. Průběžný WEFAX ověřil automatický začátek podle fázování, ruční začátek, obrácenou polaritu i ukončení na 1 200 řádcích. Průběžné SSTV potvrdilo správný režim, počet řádků a referenční barvy všech pěti formátů. Nový průběžný NAVTEX zpracoval přes okna hlavičku, text a ukončovací skupinu, PC režim navíc prošel filtry stanice a typu. Provozní zkoušky na rádiu zůstávají `implemented-unverified`. [Testovací plán](docs/open/TEST_PLAN.md)

- Obrazy před etapou NAVTEX, SSTV a WEFAX měly 1 891 808 B pro N8R2 a 1 894 048 B pro N16R8. Prošly kontrolou hlavičky ESP32‑S3, kontrolního součtu, interního SHA‑256, generace OTA `130`, paměťové varianty a oddílů. Arduino CLI 1.6.0 se při standardním sestavení zdrželo ve fázi detekce knihoven. Lokálně byl proto sketch znovu přeložen a linkován příkazy Espressif 3.3.13 s knihovnami a core ze shodného profilu paměti. Obrazy jsou v `build/universal-n8r2-replay/` a `build/universal-n16r8-replay/`.
- Pro FT2 prošlo 10 referenčních zpráv i po odříznutí 150 ms ze slotu. Syntetické RTTY DWD potvrdilo 50 Bd, obrácenou polaritu, AFC a správný text s přechodem na číslice. Čtyři testy parserů a dva host testy prošly. Kontrola workflow, YAML, konců souborů a mezer prošla. Hook pro smíšené konce řádků na Windows přepsal soubory v celém checkoutu, proto se před opakováním kontroly obnovily původní konce řádků a tento hook se vynechal.

- Arduino CLI 1.6.0 a Arduino ESP32 3.3.13 dříve sestavily oba STOCK profily a nyní i oba probe profily s USB záznamem. Oba nové app obrazy `build/probe-n8r2/adc1_probe.ino.bin` (913 536 B) a `build/probe-n16r8/adc1_probe.ino.bin` (915 776 B) se vejdou do obou OTA slotů. `esptool image-info` potvrdil čip, flash, checksum a interní SHA‑256 u aplikací i bootloaderů. Oba probe mají stejnou binární tabulku oddílů. [Obsazenost paměti](docs/open/MEMORY_BUDGET.md) · [Formát obrazu Espressif](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/firmware-image-format.html)
- Finální přijímací profily `adc1-n8r2` a `adc1-n16r8` byly sestaveny ze zdrojů P0. Obrazy mají 1 888 704 B a 1 890 944 B. Prošly kontrolou ESP32‑S3 hlaviček, integrity, paměťové varianty, generace OTA `129` a shody tabulek oddílů. Provozní zkoušky na přijímači jsou `NOT RUN – hardware required`. [Obsazenost paměti](docs/open/MEMORY_BUDGET.md)
- Kontrolní sestavení STOCK pro oba moduly se v Arduino CLI zastavila při detekci `HTTPClient`. Překlad sketche a core proběhl s cache zahrnutých hlaviček a bez `ATS_ADC1_MOD`. Linkování použilo recepty Espressif a objekty stejných připnutých knihoven z párového sestavení pro daný modul. Aplikace mají 1 828 528 B a 1 830 768 B, generaci OTA `1` a stejné oddíly jako ADC1_MOD. Nástroje pro lokální obnovu sestavení jsou v ignorovaném `build/cli-diagnostics/`.
- Host přijal přes pySerial po lokálním socketu dva referenční bloky po 720 000 vzorcích a uložil je beze změny. Ze zapsaných WAV dekodéry přečetly `CQ SOS 42` a `CQ R7IW LN35`. Zkoušky odmítnutí poškozeného CRC, chyby ADC, neplatné hlavičky a zkráceného přenosu nevytvořily WAV. FT plánovač prošel kontrolou všech tří period a odmítnutí posunu hodin. Skutečné zpoždění mezi PC a ADC se změří na rádiu.
- Host FFT prošla také z příkazové řádky od syntetického WAV po CSV. Změněné soubory prošly kontrolou YAML, JSON, interních odkazů, konců řádků a mezer.
- FT8 na PC zachytil 71 z 87 položek s tolerancí 10 Hz a jeden další neověřený výsledek. Po převodu z 24 a 48 kHz s rušivým tónem 9,5 kHz zachytil stejnou čtveřici textů jako 12kHz vstup. FT2 přečetl 10 potvrzených zpráv z nezávislého vícesignálového WAV. WSPR přečetl devět zpráv přes externí `wsprd`. [Měření a použití](docs/open/DSP_REFERENCE.md#dekódování-na-pc)
- FT4 na 12 slotech z antény zachytil 36 ze 48 zpráv referenčního WSJT‑X 3.0.2. Po přidání 250 ms ticha na začátek zachytil 38 ze 48. [Metoda a zdroje](docs/open/DSP_REFERENCE.md#dekódování-na-pc)
- Hostová zkouška překryvných oken v číselné přesnosti používané na ESP32 přečetla beze změny známý CW, ITA2 a PSK31 text. FT8 a FT4 přečetly referenční zprávy i po odříznutí 150 ms na konci okna. Odhad FT4 SNR při čtyřech úrovních bílého šumu klesl z 20,9 na −5,3 dB. Přesnost proti reálnému přijímači vyžaduje měření.
- Textové a obrazové režimy prošly syntetickými zkouškami. Stávající překladač ESP32‑S3 sestavil statickou knihovnu `ats_ft8` včetně nativních dekodérů a decimátoru. Živý ADC, časování slotů, zásobníky a PSRAM vyžadují zkoušku na přijímači.
- Instalace hooku `actionlint` z Go zdrojů skončila timeoutem na `proxy.golang.org`. Všechna workflow prošla samostatným `actionlint` 1.7.12 z ověřeného distribučního ZIP.
- Připnutá knihovna PU2CLR SI4735 kompiluje s varováními o odsazení v `removeUnwantedChar()` a možné neinicializované hodnotě v `getRdsDateTime()`. Jsou v převzaté verzi 2.1.8.
- Na zařízení se neflashovalo a workflow nebylo spuštěno.

Záznam licencí, testů a měření je v [auditu](docs/open/LICENSE_AUDIT.md), [plánu zkoušek](docs/open/TEST_PLAN.md) a [rozpočtu paměti](docs/open/MEMORY_BUDGET.md). Návod k provedení, ověření a vratnosti úpravy je v [HARDWARE](docs/open/HARDWARE.md).

Přijetí P0 na zařízení závisí na měření GPIO4 a GPIO12, chování jacku při `AMP_EN=LOW`, čerstvosti a přesnosti baterie a souběhu TFT, ADC, Wi‑Fi a DSP. Měření podvybití je podmínkou automatického vypínání. Původní menu přijímače používají jazyk upstreamu, nastavení CZ/EN platí pro digitální panel. [Zkoušky P0](docs/open/TEST_PLAN.md#fyzický-hardware)

## Etapy DX bez aktualizace firmwaru přes Wi‑Fi (17. 12. 2026)

Výchozí pracovní kopie byla `main` na `830b8bca`, se schválenou rozpracovanou diagnostikou Local FM. Remote `upstream` dál odkazuje na `esp32-si4732/ats-mini`, převzatý v2.50 je `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Nové režimy používají existující tuner Si4732, displej a síťovou infrastrukturu. Zapojení, I²S parametry a RF frekvence Local FM se neměnily. Sestavení je ve stávajících prostředích `universal-n8r2` a `universal-n16r8` bez dalších build skriptů.

| Etapa | Změny | Ověření a stav |
| --- | --- | --- |
| 1 | Odstranění obsluhy OTA a stránky Update, factory CSV pro N8R2 a N16R8, bezpečný mount LittleFS, oprava kontroly velikosti staršího nástroje Arduino CLI, postup zálohy a USB migrace. | `verified` validace obou tabulek pomocí `gen_esp32part.py` s limity 8 a 16 MiB, rozbalení a opětovné zabalení syntetických souborů při změně geometrie FS. `implemented-unverified` start z nového layoutu, app-only update a návrat na skutečném zařízení. |
| 2 | `DxFormat`, `DxStations`, `Station`, web DX, lokální polohy a PC konvertor `dx_database.py`. Stávající EiBi `schedules.bin` zůstává čitelný. | `verified` na hostu binární formát a CRC, shodné frekvence, sdílené PI, odlišný kanál, desetinná frekvence, půlnoc a přelom týdne, neplatný formát a souřadnice. `implemented-unverified` přepínání databází, skutečné RDS a offline UI. Vzory mají 373 B FM a 360 B AM/SW. Data ČTÚ/FMLIST/EiBi se nepřibalují. Vstup AM/SW je normalizované CSV. |
| 3 | Radar FM/AM/SW a FT8, `Digital`/`DigitalEngine` a typovaná pole stávajícího FT8 dekodéru, `DxLog` a místní CSV. | `verified` 240 již rozbalených FT8 WAV, 480 porovnání Normal/Deep proti předchozímu host buildu, shodných 3 805 výstupů, hostová kontrola USB/LSB vztahu. `implemented-unverified` živý dekodér, export logu a chování při plné flash. Fallback CTY.DAT/DXCC zůstává `planned`. |
| 4 | `Scan` přidal přerušitelný ETM, `DxConditions` ruční TLS dotazy s omezením odpovědi a offline cache. | `implemented-unverified` ladění a návrat kontextu ETM, skutečný dotaz z rádia, zamítnutí poškozené odpovědi a timeout. ETM ukládá poslední měření, výsledek se přenese do běžných pamětí po explicitním naladění a uložení. |

Původní lokální obrazy před zásahem měly 3 115 536 B (N8R2) a 3 117 792 B (N16R8). Statická RAM byla 78 636 B a 79 032 B. Původní LittleFS měl 1 900 544 B. Izolovaná etapa odstranění OTA na N16R8 vytvořila 3 103 664 B, tedy úsporu 14 128 B aplikačního obrazu. Nový limit app je 4 718 592 B a 6 291 456 B. Hrubý LittleFS má 3 473 408 B a 10 289 152 B. To přidává 1 572 864 B a 8 388 608 B pro soubory.

Hostové regresní WAV pro CW/DTMF/NAVTEX/PSK/RTTY/SSTV/WEFAX poskytly shodné výstupy mezi normálními a malými bloky. Nahrávka `SSTV/sstv_sample.wav` stále nevrací obraz. Prošly čtyři sady upstream parserů a `local-fm-waveform`. Reprodukce parseru DX z kořene po [konverzi vzorových dat](docs/open/DX.md#balíky-stanic):

```sh
g++ -std=c++17 -Wall -Wextra -Werror -I ats-mini tests/host/dx_format.cpp -o build/dx-format-check
build/dx-format-check dx-fm.atdx dx-sw.atdx
```

Na začátku zadání nebyl přepočítán dynamický heap a PSRAM z fyzického zařízení. Při kontrole portů na konci Windows nezobrazil žádný sériový port. Zápis do rádia neproběhl. Na zálohovaném přijímači proveďte [první USB migraci a obnovu](docs/open/RECOVERY.md), potom ověřte FM CCIR/OIRT, RDS a AM/SW/SSB, zvuk, seek, uložené paměti, Wi‑Fi/NTP a přehrávání internetového rádia i Local FM. Pro databáze zkuste soubory se stejnou frekvencí a různým PI, odstavený čas, nesprávné CRC, zaplněný LittleFS a vypnutí během nahrávání. Pro ETM ověřte návrat původní frekvence při zrušení, příjem bez Wi‑Fi a čas výsledku. Počasí a HF vyzkoušejte bez cache, z Wi‑Fi a po odpojení. Na obou modelech zaznamenejte heap, největší volný blok v interní RAM a PSRAM při běžném příjmu, dekódování a aktualizaci. Ovládání popisuje [návod DX](docs/open/DX.md).

### Výsledky integrovaného sestavení PlatformIO

| Cíl | App `.bin` [B] | Volno v app oddílu [B] | LittleFS [B] | Statická RAM [B] |
| --- | ---: | ---: | ---: | ---: |
| `universal-n8r2` | 3 144 944 | 1 573 648 (33,35 %) | 3 473 408 | 82 484 |
| `universal-n16r8` | 3 147 168 | 3 144 288 (49,98 %) | 10 289 152 | 82 864 |

Obě prostředí `verified` sestavením. Tabulky z výsledných obrazů se binárně shodují s validovanými tabulkami. `esptool image-info` potvrdil platné kontrolní součty ESP32-S3 a velikosti flash v bootloaderu 8 MB a 16 MB. Sloučené obrazy obsahují tabulku na `0x8000` a shodnou app binárku na `0x10000`. Pomocný soubor frameworku zůstává na `0xe000` mimo všechny oddíly. Pro migraci jsou určeny samostatné soubory v [USB návodu](docs/open/RECOVERY.md). V hostovém vzorku 16 FT8 nahrávek bylo ověřeno 72 platných lokátorů, 32 zpráv bez lokátoru a 28 reportů. Parser WWV zpracoval syntetický test přelomu roku a odmítl chybějící či neplatný Kp. Arduino CLI nebyl v prostředí dostupný.

- N8R2 SHA-256 `1aaaf7dc87b0d4795c5318eb90a03b9ac9ebb89523ba01fb29a2e4873680c80a`
- N16R8 SHA-256 `0d4834b20e5c53808f52d9bf57ff540fe13d06d6f9d61220fb62ae64f31aea08`

## Offline mapa světa a samostatné obrazovky podmínek

Navazuje na `e90236b8` v `main`. Mapa je stejná pro Station Info a FT8. Používá 4 032 B rastrových dat Natural Earth 1:110m, připravených z `ne_110m_land.geojson` v distribuci `v5.1.2`. Vykresluje se do stávajícího TFT sprite. Hostová kontrola vzorků souše a oceánu i vizuální náhled mapového podkladu prošly. [Natural Earth](https://github.com/nvkelso/natural-earth-vector/blob/v5.1.2/geojson/ne_110m_land.geojson) · [Podmínky použití](https://www.naturalearthdata.com/about/terms-of-use/)

Počasí přidává 24 hodinových hodnot ve dvou řadách a detail větru a tlaku. Kontrolní odpověď Open-Meteo pro veřejné souřadnice centra Prahy měla 1 445 B, 24 hodinových a tři denní intervaly. Hostová zkouška použila skutečný parser s cJSON 1.7.19. Prošla platná odpověď, mezera v grafu při `null`, odmítnutí prázdné odpovědi, kompatibilita starší cache, deduplikace HF historie a detekce poškozeného kontrolního součtu. Vykreslení na TFT, ovládání fyzickým enkodérem a TLS přímo na rádiu jsou `implemented-unverified`. [Návod DX](docs/open/DX.md)

PlatformIO ověřeno pro oba profily. N8R2 má 3 157 440 B aplikace a 83 804 B statické RAM. N16R8 má 3 159 680 B aplikace a 84 184 B statické RAM. Firmware se do rádia nenahrával.

## HF Conditions, čtyři etapy

Výchozí HEAD byl `e90236b89ac310e24cd6a9bbd8a63f7e16283804` s lokálními změnami předchozí etapy pro mapu a samostatné obrazovky. Upstream zůstává připnutý na `8c33ad47d71a1fa05ae7cdacd26bd2438440aa54`. Základ před rozšířením měl 3 157 440 B aplikace a 83 804 B statické RAM u N8R2 a 3 159 680 B a 84 184 B u N16R8. Do rádia se nezapisovalo. Oddíly flash, zapojení, ADC a konfigurace Local FM se neměnily.

| Etapa | Změny a kontrola | Otevřené ověření |
| --- | --- | --- |
| 1 | `DxConditions`, `Menu`, `Main`, `Scan`, `Web`. HF Overview pro oba layouty, označení stáří a UNKNOWN bez modelu trasy. HTTPS používá existující ESP klient, 8 KiB maximální tělo, omezení hloubky JSON, 3s I/O timeout a kontrolu celkové 24s lhůty mezi operacemi. Ruční zrušení, omezený opakovaný pokus, volitelný interval 15–240 min na otevřené stránce. | `implemented-unverified` souběh TLS, ETM, Local FM, ladění, digitálního příjmu a selhání Wi‑Fi na zařízení. Pokročilý model trasy a MUF/foF2 jsou `planned`. |
| 2 | `DxSolar`, `DxStations`, `DxWorldCoast`, `scripts/dx_world.py` a `tests/host/hf_solar.cpp`. Sdílená mapa má režim den/soumrak/noc, volitelný dvojnásobný výřez kolem QTH a přibližný východ či západ. Aproximaci NOAA ověřují hostové sezónní zkoušky, polarita, datová hranice a referenční západ Slunce v Praze dne 21. 12. 2026. Kvantizované obrysy lze regenerovat z připnutého Natural Earth. | `implemented-unverified` rychlost vykreslení a enkodér na TFT. Azimutální projekce a odhad dlouhé trasy zůstávají volitelné budoucí funkce. |
| 3 | `DxConditions`. Solární historie 7 dní, Kp 24 h, mezery, měření podle UTC a oddělené stáří. Prostorové počasí čte SSN, vítr, Bz, GOES třídu a pozorované R/S/G. Host ověřil skutečné NOAA odpovědi včetně Kp bez stanic, chybějících polí, zkráceného formátu WWV, časové chyby, omezení hloubky, pořadí a korekcí historie a CRC předchozího formátu cache. | `implemented-unverified` restart z cache a výpadek při skutečném zápisu LittleFS. Textové alerty a D-RAP jsou `planned`. Aplikační přehled neodvozuje předpověď z pozorování. |
| 4 | `DxHfActivity`, `Digital`, `DigitalEngine`, `Scan`. Aktivita FT8 za 15/60 min a 24 h, skutečná doba monitoringu od startu, nejlepší SNR FT8, dovolená geometrická vzdálenost, samostatné ETM a výsledky bez času. Aktivita sdílí existující typované výsledky s RX logem. Host prověřil prázdné okno, omezení dobou monitoringu, deduplikaci a skok času. | `implemented-unverified` zátěž na živém DSP. Aktivita je zatím jen pro FT8 a od aktuálního startu. |

Syntetický host test NOAA používá skutečný parser a cJSON 1.7.19. Vzorky veřejných odpovědí měly 485 B WWV, 2 919 B denní solární indexy, 3 877 B denní geomagnetické indexy, 4 786 B planetární Kp a méně než 1 097 B každý z dalších použitých zdrojů. Ověřená výstupní schémata a omezení jsou v [DX](docs/open/DX.md#zdroje-noaa-swpc). Dlouhé produkty, například úplný GOES časový soubor a textové výstrahy, nejsou v pracovní sadě firmwaru.

Host replay použil existujících 240 rozbalených FT8 WAV. Všech 480 výstupů Normal/Deep se shodovalo s bezprostřední hostovou referencí. Medián měřený na stejném PC během sestavování byl 44,469 ms před změnou a 43,904 ms po změně. Variabilita hostu nedokládá změnu výkonu přijímače. Shodovalo se dalších 109 výstupů CW, DTMF, NAVTEX, PSK, RTTY, SSTV a WEFAX. Prošly čtyři hostové testy parserů.

Pro návrat softwarové etapy lze obnovit změněné zdroje samotné funkce. Nadále je čitelná cache formátů 2 a 3. Před případným návratem na firmware, který nečte novou verzi cache, uchovejte původní soubor ze zálohy nebo obnovte síťová data aktualizací. Ostatní oddíly se nemigrují. Ke zkoušce na rádiu zůstává výkon TFT, heap, největší volný blok DRAM/PSRAM, zásobník TLS, ADC/DSP dropy, odpojení Wi‑Fi, chybné TLS, vypnutí při zápisu, plný LittleFS a současný příjem nebo Local FM. Status hardwarových zkoušek je NOT RUN.

Finální příkaz PlatformIO prošel pro oba univerzální profily. `esptool image-info` potvrdil kontrolní součty a obě partition binárky se shodují s validovaným předchozím layoutem. Výsledný N8R2 má 3 186 832 B (+29 392 B) a 86 380 B statické RAM. N16R8 má 3 189 056 B (+29 376 B) a 86 776 B statické RAM. Volno v app je 32,46 % a 49,31 %. Raster a obrysy dohromady obsahují 18 032 B. Host test průběhu Local FM prošel. Port COM8 byl viditelný, firmware se do zařízení nenahrával. [Paměťový rozpočet](docs/open/MEMORY_BUDGET.md#sestavení-s-hf-conditions)
