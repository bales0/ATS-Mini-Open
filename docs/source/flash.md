# Flashing the firmware

ATS Mini Open uses USB for firmware updates. For the first update to a factory partition layout, back up the receiver and use the [migration and recovery procedure](https://github.com/bales0/ATS-Mini-Open/blob/main/docs/open/RECOVERY.md). Choose the PlatformIO profile for your flash capacity and PSRAM type. The procedure lists both profiles and the addresses of their flash files.

For later updates with the same partition layout, write the application image at `0x10000` over USB. Follow the [build guide](https://github.com/bales0/ATS-Mini-Open/blob/main/docs/open/BUILD.md) to find the image for your receiver.
