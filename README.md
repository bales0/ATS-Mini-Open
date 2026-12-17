# ATS Mini Open

Vývojový základ přijímače pro ATS Mini V4/V4B. Projekt vychází z ATS Mini
v2.50 a zachovává jeho historii i obsluhu přijímače v profilu STOCK.
Univerzální firmware umožňuje ve stejném obrazu pro daný modul vybrat
původní zapojení nebo úpravu ADC1_MOD.

- [Sestavení přes PlatformIO, VS Code nebo Arduino CLI](docs/open/BUILD.md)
- [Stanice, radar, RX log, ETM, počasí a HF podmínky](docs/open/DX.md)
- [Návod k úpravě V4/V4B pro ADC1](docs/open/HARDWARE.md)
- [Volba zapojení v menu](docs/open/HARDWARE.md#volba-zapojení-ve-firmwaru)
- [Měřicí firmware, audio cesta a záznam WAV přes USB](docs/open/AUDIO_ADC.md)
- [Digitální příjem na V4/V4B](docs/open/AUDIO_ADC.md#digitální-příjem-v-hlavním-firmwaru)
- [Digitální dekodéry pro nahrávky WAV](docs/open/DSP_REFERENCE.md#dekódování-na-pc)
- [Stav sestavení, testů a funkcí](HANDOFF.md)
- [Cíle projektu a dokumentace](docs/open/SPECIFICATION.md)

## ATS Mini upstream

![](docs/source/_static/esp32-si4732-ui-theme.jpg)

This firmware is for use on the SI4732 (ESP32-S3) Mini/Pocket Receiver

Based on the following sources:

* Volos Projects:    https://github.com/VolosR/TEmbedFMRadio
* PU2CLR, Ricardo:   https://github.com/pu2clr/SI4735
* Ralph Xavier:      https://github.com/ralphxavier/SI4735
* Goshante:          https://github.com/goshante/ats20_ats_ex
* G8PTN, Dave:       https://github.com/G8PTN/ATS_MINI

## Releases

Check out the [Releases](https://github.com/esp32-si4732/ats-mini/releases) page.

## Documentation

The hardware, software and flashing documentation is available at <https://esp32-si4732.github.io/ats-mini/>

## Discuss

* [GitHub Discussions](https://github.com/esp32-si4732/ats-mini/discussions) - the best place for feature requests, observations, sharing, etc.
* [TalkRadio Telegram Chat](https://t.me/talkradio/174172) - informal space to chat in Russian and English.
