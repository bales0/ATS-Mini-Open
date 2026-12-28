# User Manual

## Main screen

The main screen shows the tuned frequency, signal meter and tuning scale beside the right-hand menu. The top bar shows the band, modulation and active VFO, along with settings save, Bluetooth, Wi-Fi and battery indicators. The hardware LED at the bottom of the receiver indicates charging.

The FM tuning scale follows **FM Range**. **OIRT/CCIR** shows the two ranges with a short gap between them. In **Scan**, RSSI and SNR graphs use the tuning scale area.

FM station names and RadioText support European accents, Greek and Cyrillic. Unsupported characters display as a question mark.

## Controls

| Gesture | Result |
| --- | --- |
| Turn | Tune, move the menu cursor or adjust an active value. |
| Click (under 0.5 s) | Switch from tuning to the menu, open an item or confirm a choice. |
| Hold for 0.5 to 2 s | Go back or perform the action shown by the current tool. |
| Hold for more than 2 s | Sleep or wake from the main screen. |
| Hold and turn while tuning | Select a frequency digit. Release and turn to tune at the displayed step. |

**Fullscreen** expands the tuning display. Click to restore the panel.

## Menu

Click the encoder to select an item in the right-hand panel.

* **Mode** - FM (only available on the VHF band); LSB, USB, AM (available on other bands). The receiver doesn't support the NFM mode (on any band, including the CB) due to limitations of the SI4732 chip.
* **Band** - List of [Bands](#bands-table).
* **Volume** - Click to adjust volume from 0 to 63. Use **Mute** to silence the speaker.
* **VFO A/B** - Choose a tuning slot or select **Copy VFO** and confirm the copy. Each slot remembers its frequency, band, mode, step and bandwidth. Other settings and memory slots are shared.
* **Step** - Tuning step (not every step is available on every band and mode).
* **Seek** - Seek up or down on AM/FM, normal tuning on LSB/USB (hardware seek function is not supported by SI4732 on SSB). Rotate or click the encoder to stop the seek. Use short press to switch between the seek and [schedule](#schedule) modes. Use press and rotate for manual fine tuning.
* **Scan** - Scan a frequency range and plot the RSSI (S) and SNR (N) graphs (unfortunately, these metrics are almost meaningless in SSB modes due to SI4732 patch limitations). Both graphs are normalized to 0.0 - 1.0 range. While the Scan mode is active, short press the encoder for 0.5 seconds to rescan. To abort a running scan process click or rotate the encoder.
* **Memory** - Turn to tune through 99 slots in the right-hand panel. Empty slots return to the station tuned when you opened the list. Click a slot to return to the main panel. Hold the encoder for 0.5 to 2 seconds to save the opening station into the selected slot. To erase an occupied slot, hold for over 2 seconds, select **Delete**, and click to confirm. Edit slot names on the receiver's **Memory** page over [Wi-Fi](#wi-fi) or via [remote control](remote.md).
* **Squelch** - mute the speaker when the selected RSSI (dBuV) or SNR (dB) level is lower than the defined threshold. The setting is saved separately for each mode (FM, LSB, USB, AM). When Off, short press the encoder button to switch between RSSI and SNR. When enabled, short press turns squelch Off. Unlikely to work in SSB mode.
* **Bandwidth** - Selects the bandwidth of the channel filter.
* **AGC/ATTN** - Automatic Gain Control (on/off) or Attenuation level. The attenuator is not applicable to SSB mode.
* **AVC** - Sets the maximum gain for automatic volume control (not applicable to FM mode). In LSB/USB, short press toggles Hold to disable AVC and hold the current gain. Rotate to resume automatic AVC and adjust the maximum gain. Hold is temporary and clears on band/mode reinitialization or restart; the displayed maximum gain is not a measurement of held gain.
* **SoftMute** - Sets softmute max attenuation (only applicable to AM/SSB).
* **Settings** - Settings submenu.

## Settings menu

* **Brightness** - Display brightness level (10...255). The minimal one draws about 80mA of the battery power, the default one about 100mA, the max level about 120mA.
* **Date/Time** - Set the UTC date and time with the encoder. Click to select the next field, or short press to set the clock and close the menu. A timeout closes the menu without changing the clock.
* **UTC Offset** - Affects the displayed date and time. Please note that automatic DST transitions are not supported; the offset needs to be adjusted manually.
* **Sleep Timer** - Automatic sleep interval in seconds (Off - disabled).
* **Sleep Mode** - Locked - lock the encoder rotation during sleep; Unlocked - allow the selected dial function while the screen is off; CPU Sleep - the maximum power saving mode. With the display being on, default brightness, and Wi-Fi the power consumption is about 170mA, without Wi-Fi 100mA, Locked/Unlocked modes draw about 70mA, CPU sleep mode draws about 40mA.
* **Off Timer** - Short press the menu entry to shut down immediately into deep sleep, or click to adjust the timer (5–240 minutes, in 5-minute steps). While adjusting, turn the encoder to start or restart the timer; short press to disable it (Off). The remaining time alternates with the date and time in the info panel. The timer works during sleep and restarts on each power-up. After shutdown, cycle the power switch or press reset to restart the receiver. This is not a true power-off state: the receiver still draws some current.
* **Theme** - Color theme.

**AGC**, **Bandwidth**, **AVC**, **Band**, **Mode**, **Squelch**, **SoftMute**, **VFO A/B** and **Step** open directly from the main panel. For a list of values, turn to highlight an option and click to apply it. **Back** closes the list. Numeric settings adjust as you turn. **AGC** offers **On** and **Off**. With AGC off in AM or FM, open **Manual attenuation** to set the gain separately. AVC and SoftMute are available in AM and SSB. **Settings** contains system options such as USB, TCP and calibration.

Open **Decoders** and select a decoder from the list. Click **Start** when ready to receive. While stopped, **Decoders** opens the list again and **Settings** shows the selected decoder's options in the same panel. Click a setting to open its choice list or numeric editor. Click **Tune** for 10 Hz steps in CW with USB or LSB. Use **History** to browse received results and **CW channel** to select a colored channel. **View** lists the spectrum, station list and map when available. The map appears beside the panel. **Map control** lists presets, zoom and pan, borders and path. **Auto Fit** adjusts the map to show the received locations and the receiver's position when known. The map redraws borders and the path after you stop turning. **Fullscreen** expands text, maps and image previews. Click to return to the panel.

During reception you can mute the speaker, adjust **Volume** and change views. The receiver applies the volume after a short pause in turning. A gain change can interrupt synchronization or an image. Set the other decoder parameters before starting or after stopping. WEFAX shows the nominal RF frequency and the dial after automatic offset, and **Save and stop** keeps the received image. Use **Back** from a stopped decoder to return to the receiver.

In CW, select **CW focus** and turn to move the box on the audio spectrum in 10 Hz steps. With **Enc. Accel.** enabled, turning quickly moves the box farther. Align it with the station's tone and click to decode that tone. **Clear focus** restores the decoder's previous tone selection. The receiver frequency and the audio sent to the speaker are unaffected by the box.
* **Zoom Menu** - Enlarge the selected item and show menu and info panel text in uppercase. Memory slot names keep their original spelling.
* **Scroll Dir.** - Menu scroll direction for clockwise encoder turn.
* **Enc. Accel.** - Increase tuning and adjustment speed when turning the encoder quickly (On by default). Disable for a constant step per click.
* **RDS** - Radio Data System options: PS - radio station name, CT - date and time, RT - text, PTY - genre, ALL (EU/US) - everything, OFF - turn RDS off. RDS CT should contain UTC date and time, but some stations incorrectly transmit local or completely bogus values. The clock is synchronized from RDS only once. To synchronize it again, disable and re-enable RDS CT or switch the receiver off and on.
* **FM Stereo** - **Auto** lets the receiver blend down to mono on its own as the signal gets worse, **Mono** forces mono audio, trading the stereo image for less hiss on a weak station.
* **FM Region** - FM de-emphasis time constant by region (50µs for EU/JP/AU and 75µs for the US).
* **Capacitor** - Automatically adjusts the antenna tuning capacitor on MW1, MW2, MW3, and 160 m bands. Off by default; only works on receivers without a Hi-Z input circuit.
* **Amp Class** - Select **AB** (default) or **D** on receivers with an NS4160 speaker amplifier. Class D can draw 10–30 mA less than Class AB, depending on volume. It may introduce noise when listening to weak stations. The LILYGO T-Embed SI4732 speaker amplifier is fixed at **D**.
* **Calibration** - SSB calibration offset (-2000...2000, per mode/band).
* **DSP Patches** - Select **Default** or an uploaded AM/SSB patch set. Manage these experimental patches on the web interface's **Patches** page.
* **Load EiBi** - download the EiBi [schedule](#schedule) (requires Wi-Fi internet connection).
* **Update FW** - **Check** shows the available firmware version; **Update** installs it (requires a Wi-Fi internet connection). See [updating over Wi-Fi](flash.md#update-over-wi-fi).
* **USB Port** - USB serial mode: Off (default), [Ad hoc](remote.md#ad-hoc-protocol), [CAT TS-2000](remote.md#kenwood-ts-2000-cat-protocol), or [FM-DX](remote.md#fm-dx-protocol). The selected protocol accepts [remote control](remote.md) commands over the USB serial port.
* **TCP Port** - TCP control mode: Off (default), [Ad hoc](remote.md#ad-hoc-protocol), [CAT TS-2000](remote.md#kenwood-ts-2000-cat-protocol), or [FM-DX](remote.md#fm-dx-protocol). One client can use the selected [remote control](remote.md#tcp-over-wi-fi) protocol over Wi-Fi on port 60000. Wi-Fi must be enabled separately.
* **Bluetooth** - Bluetooth LE mode: Off (default), [Ad hoc](remote.md#ad-hoc-protocol), [CAT TS-2000](remote.md#kenwood-ts-2000-cat-protocol), [FM-DX](remote.md#fm-dx-protocol), HID, or Unpair All. Ad hoc, CAT TS-2000, and FM-DX expose the selected [remote control](remote.md) protocol over BLE. HID makes the receiver act as a BLE HID central and connect to supported Bluetooth remotes/keyboards so their buttons can control tuning and menu actions. Unpair All clears all saved Bluetooth bonds and then switches Bluetooth to Off. WARNING: it is not recommended to enable both Bluetooth and Wi-Fi at the same time (the receiver might become unstable).
* **Wi-Fi** - Wi-Fi mode: Off (default), Access Point, Access Point + Connect, Connect, Sync Only. More details on that below.
* **About** - Informational screens (Help, Authors, System).

## SSTV reception

Open **Decoders → SSTV**. **AUTO DEEP** can recognize weak VIS headers and recover missing or uncertain image data while reception continues. Set **SSTV without VIS** to **AUTO** to start receiving a partial image after several consistent lines. If Robot or PD color information is unreliable, **Gray** indicates that some blocks show the received brightness with neutral color. The panel shows the applied frequency correction and counts missing, uncertain and repaired rows. **NORMAL (PSRAM)** appears if there is insufficient memory for AUTO DEEP.

## WEFAX tuning

Tune to the transmitter’s nominal frequency and open **Decoders → WEFAX**. **WEFAX Auto offset** moves the dial down 1,900 Hz in USB or up 1,900 Hz in LSB during reception and restores the original tuning afterward. Use **OFF** if you have already tuned for a 1,900 Hz audio center. **Auto** polarity reverses the image tones in LSB. You can also select the polarity manually.

## Internet radio catalog

Open the **Internet radio** screen and hold the encoder while turning it to browse the Radio Browser catalog. During playback, use a short press. Browse all stations or open a list by country, genre or language. Turn past the edge of a list to change pages. Choose **Play** or **Save preset**. The authenticated web page has separate catalog navigation, playlist import and export, playback diagnostics and a **Load station logo** button for the playing station.

In the Radio Browser, **Settings** opens Local FM deviation, channel and a three-second **1 kHz test tone**. You can also reach this screen through **Settings → Internet radio settings**. In the context panel, turn to select a setting and click to open it. **FM channel** lists Auto and compatible frequencies. Select the tone, click once to arm and again within 15 seconds to start. Click during playback to stop. The test uses the selected channel or searches for a free channel in **Auto**.

## Wi-Fi

There are a couple of modes (2.4GHz only):

* **Off** (default)
* **AP Only** - Access Point mode. The receiver creates its own access point (default name `ATS-Mini`) and starts the web server on <http://10.1.1.1>.
* **AP+Connect** - Access Point mode + try to connect to one of the three configured access points. If the connection succeeds, the receiver will synchronize the time every 4 hours and start the web server on both <http://10.1.1.1> and a dynamic IP address it got from the configured access point.
* **Connect** - try to connect to one of the three configured access points, start the web server on a dynamic IP, then synchronize the time every 4 hours.
* **Sync Only** - connect to synchronize the clock, then disable Wi-Fi. Wi-Fi is also disabled if connection or time synchronization times out.

### Initial configuration

These steps use the default receiver name. If you renamed the receiver under **Config → Connectivity**, use its configured Wi-Fi name and mDNS address.

1. Enable the **AP Only** mode (the receiver will briefly display its 10.1.1.1 IP address).
2. Connect to the `ATS-Mini` access point from your phone or computer. There is no internet connection available on this access point. When connecting from a phone, it might be necessary to switch off the mobile data connection and any VPN/firewall software.
3. Open a browser and visit the following URL: <http://10.1.1.1>. The status web page should open. Alternatively, you can try the mDNS address <http://ats-mini.local> in your browser.
4. Click the `Wi-Fi` link, enter the network name and password for your access point, and press `Save`.
5. Switch the Wi-Fi mode to **AP+Connect** or **Connect** (the receiver will briefly show its new dynamic IP address it got from a configured access point).
6. Connect your phone/computer to the same access point and open the receiver’s new IP address or <http://ats-mini.local> in your browser.

From now on you can switch the modes as you want and connect to your receiver either via the receiver’s internal access point (if enabled, mostly useful when there are no access points around), or via an external access point and a dynamic IP address. The default mDNS address is `ats-mini.local`.

```{hint}
When on the go, you can set up a mobile Wi-Fi hotspot on your smartphone and use it to connect the receiver to the internet.
```

### Web pages and settings

#### Status page

The `Status` page shows the network addresses, firmware version, date/time, band, frequency and mode, signal strength, signal-to-noise ratio, and battery voltage. Click `Download screenshot` to save an image of the receiver's display.

#### Memory page

The `Memory` page lets you edit slot names, bands, frequencies (in Hz), and modes. Use the up/down buttons to reorder slots, and press `Save` to apply changes to the receiver. `Export` downloads the current table as JSON; `Import` loads a previously exported file, including files from the legacy USB editor.

#### Config page

The `Config` page lets you set the UTC date/time manually or from the browser, and adjust display, radio, power, hardware, and USB/TCP/Bluetooth modes. See the [Settings menu](#settings-menu) for descriptions of shared settings.

##### Wi-Fi-only settings

* `Receiver Name` under **Connectivity** sets the Wi-Fi access point and Bluetooth name. The mDNS address uses the lowercase name with each space replaced by a hyphen, followed by `.local` (for example, `Shack Radio` becomes `shack-radio.local`). Enter up to 16 ASCII letters, digits, spaces or hyphens, starting and ending with a letter or digit. Clear the field to restore `ATS-Mini`. Save and restart the receiver to apply the name.
* `Half-step Encoder`: leave it off for the original EC11 20C20P encoder (20 clicks, 20 pulses), and enable it for an EC11 30C15P encoder (30 clicks, 15 pulses). Half-step mode is also required for the LILYGO T-Embed SI4732 hardware variant. See [discussion #87](https://github.com/esp32-si4732/ats-mini/discussions/87) for more information.
* `Audio Clamp`: disable it on receivers without an audio clamp circuit to help suppress clicks when changing bands or modes. Leave it enabled for receivers with the circuit. On LILYGO T-Embed SI4732 it defaults to disabled; the receiver uses amplifier muting regardless of this setting.
* `Splash Screen`: upload or delete an optional [splash image](_static/splash-outdoor.png) shown when the receiver starts.
* `Wi-Fi TX Power` defaults to 17 dBm and `Bluetooth LE TX Power` defaults to 0 dBm. Changes apply immediately and are saved across restarts. Lower power reduces range and may disconnect remote controls or the web interface.
* `Measured Battery Voltage` calibrates the battery ADC. Unplug USB and measure across the battery terminals with the receiver running. Under **Config → Power**, enter the reading (3.00–4.20 V) and click **Save**. Leave the field blank for other settings changes. To restore the default calibration, enter `0` and save.

#### Wi-Fi page

The `Wi-Fi` page lets you select the Wi-Fi mode, configure up to three access points the receiver will try to connect to and add optional login and password to protect the memory, settings, Wi-Fi, and firmware update pages. Enable `Scan Hidden SSIDs` only if one of the configured access points does not broadcast its network name; leaving it off makes Wi-Fi connection faster. Changing Wi-Fi mode may disconnect the browser; Off and Sync Only disable the web interface.

#### Update page

Firmware updates are available through **Settings → Update FW** or the web interface's **Update** page. See [updating over Wi-Fi](flash.md#update-over-wi-fi) for instructions.

#### Patches page

On the **Patches** page, upload and select experimental AM/SSB patches (see [discussion #377](https://github.com/esp32-si4732/ats-mini/discussions/377)):

1. Find the section for **Custom 1**, **Custom 2**, or **Custom 3** where you want to upload the patches.
2. Select **AM** or **SSB**, choose the matching `.bin` patch file (up to 32 KiB), and click **Save**. Repeat for the other mode if needed.
3. Activate the patch set on the web page or through **Settings → DSP Patches** on the receiver. Only sets with uploaded patches are selectable.

Missing modes use Default; FM is unaffected. To replace patches in the active set, activate another set or **Default** first.

To remove a patch set, check **Delete set** and click **Save**. Deletion takes priority over any selected upload.

## Schedule

The receiver can download the [EiBi](http://eibispace.de/dx/eibi.txt) shortwave schedule and use it to display broadcasting stations, allowing you to quickly tune to them. Here’s how it works:

* The schedule only needs to be downloaded once via [Wi-Fi](#wi-fi). It will be stored in the receiver's flash memory so it doesn't need to be fetched every time the device powers on.
* To display scheduled stations correctly, the receiver’s clock must be set. You can set the UTC date/time from the Settings menu or the configuration web page, or configure a Wi-Fi internet connection and use Sync Only mode for NTP synchronization. The UTC offset setting doesn’t affect the schedule. A less reliable alternative is to use RDS CT, but this requires finding a station that broadcasts UTC time (not local time).
* Once set up, the receiver will display station names currently broadcasting on specific frequencies (only scheduled times are considered; days of the week are ignored for now).
* You can quickly jump between stations using the Seek mode (marked by a clock icon). To switch between modes, short press the encoder while in Seek mode.

## Reset

To reset the receiver settings (current band, frequency, favorite stations, downloaded schedule, etc):

1. Switch off the receiver
2. Press and hold the encoder
3. Turn on the receiver
4. Release the encoder after the `Resetting Preferences` message appears


## Bands table

| Name | Min frequency | Max frequency | Default mode |
|------|---------------|---------------|--------------|
| VHF  | 64 MHz        | 108 MHz       | FM           |
| ALL  | 150 kHz       | 30000 kHz     | AM           |
| 11M  | 25600 kHz     | 26100 kHz     | AM           |
| 13M  | 21500 kHz     | 21900 kHz     | AM           |
| 15M  | 18900 kHz     | 19100 kHz     | AM           |
| 16M  | 17400 kHz     | 18100 kHz     | AM           |
| 19M  | 15100 kHz     | 15900 kHz     | AM           |
| 22M  | 13500 kHz     | 13900 kHz     | AM           |
| 25M  | 11000 kHz     | 13000 kHz     | AM           |
| 31M  | 9000 kHz      | 11000 kHz     | AM           |
| 41M  | 7000 kHz      | 9000 kHz      | AM           |
| 49M  | 5000 kHz      | 7000 kHz      | AM           |
| 60M  | 4000 kHz      | 5100 kHz      | AM           |
| 75M  | 3500 kHz      | 4000 kHz      | AM           |
| 90M  | 3000 kHz      | 3500 kHz      | AM           |
| MW3  | 1700 kHz      | 3500 kHz      | AM           |
| MW2  | 495 kHz       | 1701 kHz      | AM           |
| MW1  | 150 kHz       | 1800 kHz      | AM           |
| 160M | 1800 kHz      | 2000 kHz      | LSB          |
| 80M  | 3500 kHz      | 4000 kHz      | LSB          |
| 40M  | 7000 kHz      | 7300 kHz      | LSB          |
| 30M  | 10000 kHz     | 10200 kHz     | LSB          |
| 20M  | 14000 kHz     | 14400 kHz     | USB          |
| 17M  | 18000 kHz     | 18200 kHz     | USB          |
| 15M  | 21000 kHz     | 21500 kHz     | USB          |
| 12M  | 24800 kHz     | 25000 kHz     | USB          |
| 10M  | 28000 kHz     | 29700 kHz     | USB          |
| CB   | 25000 kHz     | 28000 kHz     | AM           |

## Remote control

Various remote control options are documented on the dedicated [Remote control](remote.md) page.
