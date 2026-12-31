# BambuHelper

Dedicated Bambu Lab printer monitor for ESP32 boards with a small color display.

Connects to your printer via MQTT over TLS and displays a real-time dashboard with arc gauges, animations, live stats, and optional buzzer notifications.

> **Independent project:** BambuHelper is an independent, community-made open-source project. It is not affiliated with, endorsed by or supported by Bambu Lab. "Bambu Lab", "Bambu Studio" and "Bambu Handy" are names and trademarks of their respective owner, used here only to describe compatibility.

Runs on more than 20 boards: ready-made boards with screens from 1.28" to 7", or an ESP32 Super Mini with a small display you wire yourself. See [Supported Boards](#supported-boards) to pick one.

> **One-click setup:** as of v3.2, you can flash your board and configure WiFi entirely from the browser at **[keralots.github.io/BambuHelper](https://keralots.github.io/BambuHelper/)** - no PlatformIO, no esptool, no captive portal hopping.

### Supported Printers

| Connection Mode | Printers | How it connects |
|---|---|---|
| **LAN Direct** | P1P, P1S, X1, X1C, X1E, A1, A1 Mini, H2C, H2D, H2S | Local MQTT via printer IP + LAN access code |
| **Bambu Cloud (All printers)** | Any Bambu printer | Cloud MQTT - sign in to your Bambu account from the device, or paste an access token. No printer IP or access code needed |

> **LAN Direct needs no printer-side toggles:** you do **not** have to turn on LAN Only Mode or Developer Mode. Just enter the printer IP and LAN access code (Settings > Network). The printer stays connected to the cloud and Bambu Handy keeps working while you monitor it locally. Verified on a P1S and an H2C with current firmware. The exception is an H2 series printer that you deliberately run in **LAN Only Mode**: it needs **Developer Mode** as well. If a printer accepts the connection but shows no data, check the serial number first, then try enabling Developer Mode.

> **Tip:** Use "Bambu Cloud (All printers)" if your ESP32 is on a different network than the printer, if your printer is not on the LAN Direct list above, or if you prefer signing in to your Bambu account over entering the printer's IP and access code.

### Cloud Mode Security Notice

When using Bambu Cloud, BambuHelper gets printer status through Bambu Lab's cloud MQTT service, and uses Bambu's web API to sign in, list your printers and fetch print previews. There are **three ways to get it access**, and they differ in what your device ends up holding:

| Way in | What the device stores | Good to know |
|---|---|---|
| **Email code** | The token and your email address | No password is ever typed or sent. Bambu mails you a 6-digit code, you enter it once. |
| **Password** | The token, your email, and the password **only if you tick "Remember the password"** | Remembering it lets the device renew the token by itself when it expires. Accounts with two-factor authentication cannot do that, so the device **discards the password** as soon as it sees a 2FA prompt. |
| **Access token** | The token only | Copy the token out of your browser and paste it in, or let the [Companion Tool](tools/DIAGNOSTICS-HOWTO.md) sign in on your computer and send the token to the device. |

- **Whatever you choose, the token is what talks to Bambu. Treat it like a password:** it gives access to your account and is not limited to reading. It expires after about 3 months, sooner if you sign out everywhere or change your password. With a remembered password the device signs in again on its own; otherwise you sign in again or paste a fresh token.
- **A status monitor, not a remote control** - BambuHelper reads printer status and asks the printer to resend it. It never starts, pauses or stops prints and never controls motion, temperature, fans or the AMS. The only thing it can switch on the printer is the chamber light: by hand, or by the automatic rules you turn on. Smart plugs are switched locally, not through Bambu Lab.
- **The config portal runs over plain HTTP and is open by default.** You can set a PIN under **Security**, but a PIN does not encrypt anything: whatever you type into the portal, including a Bambu password, crosses your network unencrypted and is readable by anything else on that network. On a network you do not fully trust, use the **email code**: it works only once, and the token goes straight from Bambu to the device over an encrypted connection. A pasted token crosses your network unencrypted too, but it expires on its own; a password does not.
- **Not an officially documented interface** - we know of no published Bambu Lab cloud API for monitors like this one, so this access can change or stop working at any time. The token is the same kind of credential other community projects use, such as the [Home Assistant Bambu Lab integration](https://github.com/greghesp/ha-bambulab) and [OctoPrint-Bambu](https://github.com/jneilliii/OctoPrint-BambuPrinter). LAN mode needs no account and no cloud.
- **Signing out removes all of it from the device** - token, email and any stored password. It does not cancel the token at Bambu: if you think someone got hold of it, sign out everywhere in your Bambu account or change your password.
- **The device does not encrypt its storage.** Someone who has the device in hand can read the token and any stored password over USB. Before you sell it or give it away, erase the whole flash, not just the settings.

## Supported Boards

**Quick pick** - photos, product links and per-board notes are in the tables below.

| Board | Screen | Touch | Printers | Sound | Battery level | Firmware build |
|---|---|---|---|---|---|---|
| **Ready-made, tested by the maintainer** | | | | | | |
| Waveshare ESP32-S3-Touch-LCD-1.54 | 1.54" 240x240 | yes | 2 (4\*) | built-in | yes | `ws_lcd_154` |
| VIEWE UEDX46460015-MD50E | 1.5" 466x466 round AMOLED + knob | yes | 2 (4\*) | - | - | `viewe_knob_150` |
| Waveshare ESP32-S3-Touch-LCD-2 | 2" 240x320 | yes | 2 (4\*) | add a buzzer | yes | `ws_lcd_200` |
| Guition JC3248W535 | 3.5" 320x480 | yes | 2 (4\*) | built-in | yes | `jc3248w535` |
| VIEWE UEDX32480035E-WB-A | 3.5" 320x480 | yes | 2 (4\*) | built-in | - | `viewe_lcd_350` |
| VIEWE UES31S043H800V480C-U | 4.3" 800x480 | yes | 2 | add a speaker | - | `viewe_s31_43` \*\* |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-7B | 7" 1024x600 | yes | 2 (4\*) | built-in | - | `ws_p4_7b` |
| VIEWE UEP4S070H1024V600C-WBA | 7" 1024x600 | yes | 2 (4\*) | add a speaker | - | `viewe_p4_7` \*\* |
| CYD ESP32-2432S028 | 2.8" 240x320 | resistive | 1 | add a speaker | - | `cyd` |
| **Ready-made, community-supported** | | | | | | |
| FYSETC ESP32-C3-Touch-LCD-1.28-16 | 1.28" 240x240 round | yes | 1 | - | - | `fysetc_c3_128` |
| Waveshare ESP32-S3-LCD-1.28 | 1.28" 240x240 round | - | 2 (4\*) | - | idle screen | `ws_lcd_128_nt` |
| M5Stack StopWatch | 1.75" 466x466 round AMOLED | yes | 2 (4\*) | - | - | `m5_stopwatch` |
| Waveshare ESP32-S3-Touch-AMOLED-1.75 | 1.75" 466x466 round AMOLED | yes | 2 (4\*) | built-in | idle screen | `ws_amoled_175` |
| CYD / TZT L1435-2.4 | 2.4" 240x320 | resistive | 1 | add a buzzer | - | `tzt_2432` |
| CYD 2.4" ESP32-2432S024 | 2.4" 240x320 | resistive | 1 | add a buzzer | - | `cyd_2432s024` |
| Waveshare ESP32-S3-Touch-LCD-2.8 | 2.8" 240x320 | yes | 2 (4\*) | add a buzzer | - | `ws_lcd_280` |
| QD ES3N28P | 2.8" 240x320 | yes | 2 (4\*) | - | yes | `es3n28p` |
| Panlee SC05_X | 2.8" 240x320 | yes | 2 (4\*) | - | - | `sc05_x` |
| Waveshare ESP32-S3-Touch-LCD-2.8C | 2.8" 480x480 round | yes | 2 (4\*) | built-in, rhythm only | idle screen | `ws_lcd_28c` |
| Waveshare ESP32-S3-Touch-LCD-3.5 | 3.5" 320x480 | yes | 2 (4\*) | - | - | `ws_lcd_350` |
| Panlee WT32-SC01 Plus | 3.5" 320x480 | yes | 2 (4\*) | - | - | `wt32_sc01_plus` |
| LCDwiki ES3C35P | 3.5" 320x480 | yes | 2 (4\*) | - | yes | `es3c35p` \*\* |
| Freenove FNK0104S | 4" 320x480 | yes | 2 (4\*) | - | - | `freenove_fnk0104s` |
| Seeed SenseCAP Indicator | 4" 480x480 | yes | 2 (4\*) | - | - | `sensecap_indicator` \*\* |
| **DIY, you wire the display yourself** | | | | | | |
| ESP32-S3 Super Mini | 1.54" 240x240 | - | 2 (4\*) | add a buzzer | - | `esp32s3` |
| ESP32-S3 Super Mini | 1.28" 240x240 round | - | 2 (4\*) | add a buzzer | - | `esp32s3_round` |
| ESP32-C3 Super Mini | 1.54" 240x240 | - | 1 | add a buzzer | - | `esp32c3` |
| ESP32-C3 Super Mini | 1.28" 240x240 round | - | 1 | add a buzzer | - | `esp32c3_round` |
| Waveshare ESP32-S3-Zero | 1.54" 240x240 | - | 2 (4\*) | add a buzzer | - | `esp32s3_zero` |
| Waveshare ESP32-S3-Zero | 2" 240x320 | - | 2 (4\*) | add a buzzer | - | `esp32s3_zero_320` |

\* Up to 4 printers with an experimental opt-in, see [Multi-Printer Monitoring](#multi-printer-monitoring). On the ESP32-S3 Super Mini this needs a module with PSRAM.<br>
\*\* Not in the web flasher, [build it from source](#building-from-source). Every other board can be flashed from the browser.

### Board Details

| Preview | Board | Notes |
|---|---|---|
| ![ESP32-S3 Super Mini dashboard](img/interface1.jpg) | **ESP32-S3 Super Mini + 1.54" ST7789** | Base implementation this project started from. Uses an ESP32-S3 Super Mini with a `1.54"` TFT SPI ST7789 (`240x240`) display. Use the `esp32s3` firmware build. Supports **up to 2 printers**. Pick a module with PSRAM (`ESP32-S3FH4R2`) if you want the [Cards print screen](#cards-print-screen). |
| ![Guition JC3248W535](img/jc3248w535.jpg) | **Guition JC3248W535** | `320x480` IPS all-in-one board with **AXS15231B QSPI** display driver, ESP32-S3-N16R8 (`16MB` flash / `8MB` PSRAM), and capacitive touch (AXS15231B touch controller on I2C). Use the `jc3248w535` firmware build. Supports **up to 2 printers**. Includes an onboard **NS4168 I2S speaker** for notifications and a **battery indicator** (GPIO5 BAT divider), and supports portrait and landscape (480x320) layouts. Initial port contributed by Niels ([@theNailz](https://github.com/theNailz)). AliExpress: [aliexpress.com/item/1005007566315926.html](https://www.aliexpress.com/item/1005007566315926.html) |
| ![VIEWE 3.5 inch](img/viewe_lcd_350.jpg) | **VIEWE UEDX32480035E-WB-A** | `320x480` ST7365P IPS screen with ESP32-S3-N16R8 (`16MB` flash / `8MB` PSRAM) and capacitive touch. Use the `viewe_lcd_350` firmware build. Supports **up to 2 printers**. Sounds play through the onboard buzzer, with a volume slider. The onboard RGB LED, RS485 and microSD are not supported. Product page: [viewedisplay.com](https://viewedisplay.com/product/esp32-3-5-inch-320x480-mcu-ips-tft-display-touch-screen-arduino-lvgl-wifi-ble-uart-smart-module/). Vendor files: [VIEWESMART on GitHub](https://github.com/VIEWESMART/UEDX24320028ESP32-3.5inch-320_480-Display) |
| ![VIEWE 1.5 inch knob](img/viewe_knob_150.jpg) | **VIEWE UEDX46460015-MD50E** | `466x466` **round** AMOLED with a turning metal ring around it, ESP32-S3R8 (`16MB` flash / `8MB` PSRAM) and capacitive touch. Use the `viewe_knob_150` firmware build. Runs the round dashboard (Rim / Speedo / Rings skins). Supports **up to 2 printers**. Turning the ring sets the screen brightness or switches printers, your choice under **Hardware > Button & touch gestures**; pressing it works like a tap. The board has no speaker or buzzer and cannot measure a battery. Product page: [viewedisplay.com](https://viewedisplay.com/product/esp32-1-5-inch-466x466-round-amoled-knob-display-touch-screen-arduino-lvgl/). Vendor files: [VIEWESMART on GitHub](https://github.com/VIEWESMART/UEDX46460015-MD50ESP32-1.5inch-Touch-Knob-Display) |
| ![Waveshare 7 inch](img/ws_p4_7b.jpg) | **Waveshare ESP32-P4-WIFI6-Touch-LCD-7B** | 7" `1024x600` MIPI-DSI panel (EK79007) with ESP32-P4 (`32MB` flash / `32MB` PSRAM), WiFi through an onboard ESP32-C6, and **GT911** touch. Has its own large-screen interface: six gauges, every AMS unit with its spools, a preview of the plate being printed or a temperature chart, error details, and a clock with the state of each printer. Sound through the **ES8311** codec with a volume setting. Supports **up to 2 printers**. Use the `ws_p4_7b` firmware build. Needs ESP32-P4 chip revision 3.x. 3D-printable case, shown in the photo: [MakerWorld](https://makerworld.com/en/models/3622177). Product page: [waveshare.com/esp32-p4-wifi6-touch-lcd-7b.htm](https://www.waveshare.com/esp32-p4-wifi6-touch-lcd-7b.htm). Documentation: [docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-7B](https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-7B) |
| ![VIEWE 7 inch](img/viewe_p4_7.jpg) | **VIEWE UEP4S070H1024V600C-WBA** | 7" `1024x600` MIPI-DSI panel (JD9165) with ESP32-P4 (`16MB` flash / `32MB` PSRAM), WiFi through an onboard ESP32-C6, and **GT911** touch. Same large-screen interface as the Waveshare 7B. Firmware: `viewe_p4_7`, build it from source - it is not in the web flasher yet. Supports **up to 2 printers**. Sounds play through a speaker on connector `J6`. **Made for ESP32-P4 chip revision 1.x**, which this board comes with; the `ws_p4_7b` build needs revision 3.x and does not run here. A new board has old firmware on its WiFi chip and cannot join your network with it: tap **Update** when the screen offers it. The onboard RGB LED, microphone, RS485, camera connector and microSD are not used. Product page: [viewedisplay.com](https://viewedisplay.com/product/7-inch-1024x600-esp32-p4-wifi6-touch-smart-hmi-uart-display/). Vendor files: [VIEWESMART on GitHub](https://github.com/VIEWESMART/7-1024X600-ESP32-P4-C6-TOUCH-DISPLAY) |
| ![VIEWE 4.3 inch](img/viewe_s31_43.jpg) | **VIEWE UES31S043H800V480C-U** | 4.3" `800x480` RGB panel (ST7262) with ESP32-S31 (`16MB` flash / `16MB` PSRAM, WiFi 6 on the chip) and **GT911** touch. Same interface as the 7" boards, laid out for this screen. Firmware: `viewe_s31_43`, build it from source - it is not in the web flasher yet. Supports **up to 2 printers**; more than two have not been tested and may run out of memory. Sounds play through a speaker you connect to the board (**ES8389** codec, volume setting); the pads for a buzzer are empty. The onboard RGB LED, the four keys, microphones, RS485, CAN and microSD are not used. Product page: [viewedisplay.com](https://viewedisplay.com/product/4-3-inch-800x480-esp32-s31-wifi6-touch-smart-hmi-uart-display/). Vendor files: [VIEWESMART on GitHub](https://github.com/VIEWESMART/PLCM-UES31S043H800V480C-U) |
| ![Waveshare 2 inch](img/waveshare2inch.png) | **Waveshare ESP32-S3-Touch-LCD-2** | `240x320` ST7789 version with ESP32-S3R8 (`16MB` flash / `8MB` PSRAM), sold as a more plug-and-play option. Use the `ws_lcd_200` firmware build. Supports **up to 2 printers** and shows the battery level. Product page: [waveshare.com/esp32-s3-touch-lcd-2.htm](https://www.waveshare.com/esp32-s3-touch-lcd-2.htm) Case (Horizontal and vertical): [MakerWorld model](https://makerworld.com/en/models/2773835) |
| ![Waveshare 1.54 inch](img/waveshare1.54inch.png) | **Waveshare ESP32-S3-Touch-LCD-1.54** | `240x240` ST7789 with ESP32-S3R8 (`16MB` flash / `8MB` PSRAM), touchscreen, battery holder, built-in speaker (ES8311), and 3 built-in buttons. Use the `ws_lcd_154` firmware build. Supports **up to 2 printers**. The left button (BOOT) works as a screen switcher alongside the touchscreen. **Battery power:** press and hold the center PWR button to power on. To power off, hold the left (BOOT) and right buttons simultaneously for 1.5 seconds. Product page: [waveshare.com/esp32-s3-touch-lcd-1.54.htm](https://www.waveshare.com/esp32-s3-touch-lcd-1.54.htm) |
| ![ESP32-C3 board](img/ESP32c3Board.png) | **ESP32-C3 Super Mini** | DIY version, just like the main ESP32-S3 build, using the same `240x240` ST7789 display. Use the `esp32c3` firmware build. Due to RAM limits it runs **1 printer** by default. |
| ![Round GC9A01 display](img/roundDisplay.jpg) | **ESP32-S3 / ESP32-C3 Super Mini + 1.28" GC9A01 round** | DIY variant with a round `1.28"` **GC9A01** (`240x240`) 7-pin SPI module and a dedicated round dashboard with three selectable print skins (Rim / Speedo / Rings, chosen in the web UI). Use the `esp32s3_round` build on an ESP32-S3 Super Mini (**up to 2 printers**) or the `esp32c3_round` build on an ESP32-C3 Super Mini (**1 printer** by default). Wiring uses the same SPI pins as the square ST7789 builds - see the wiring table below. The 7-pin module has no backlight pin, so brightness control and night dimming are not available; 8-pin modules with a **BLK** pin can wire it to a free GPIO and set it in the web UI (see the wiring section below). Display module (AliExpress, pick the **Type Y** variant): [aliexpress.com/item/1005007702290129.html](https://aliexpress.com/item/1005007702290129.html) Case (ESP32-S3 and ESP32-C3 variants): [MakerWorld model](https://makerworld.com/en/models/3037776) |
| ![Waveshare ESP32-S3-Zero](img/es32s3zero.png) | **Waveshare ESP32-S3-Zero + 1.54" ST7789** | DIY version for the ESP32-S3FH4R2 module with `4MB` flash and `2MB` PSRAM. Use the `esp32s3_zero` firmware build. It uses the same external ST7789 wiring as the ESP32-S3 Super Mini build and supports **up to 2 printers**. GPIO21 is occupied by the onboard WS2812 RGB LED. Product page: [waveshare.com/esp32-s3-zero.htm](https://www.waveshare.com/esp32-s3-zero.htm) |
| ![ESP32-S3-Zero with 2" 240x320 panel](img/esp32s3_zero_320.jpg) | **Waveshare ESP32-S3-Zero + 2.0" ST7789V (240x320)** | DIY variant of the ESP32-S3-Zero build using a larger `240x320` **ST7789V** panel module instead of the 1.54" 240x240. Same pinout as the standard `esp32s3_zero` build - only the panel differs (driven through the existing 240x320 layout). Use the `esp32s3_zero_320` firmware build. Supports **up to 2 printers**. Display module (AliExpress): [aliexpress.com/item/1005007523612119.html](https://www.aliexpress.com/item/1005007523612119.html) Case: [MakerWorld model](https://makerworld.com/en/models/3617981) |
| ![CYD display](img/CYD.png) | **CYD / ESP32-2432S028** (ILI9341) | `240x320` **ILI9341** all-in-one board. Use the `cyd` firmware build. Due to RAM limits it runs **1 printer** by default. Flash it from the [web flasher](https://keralots.github.io/BambuHelper/); if the first attempt fails, try again without unplugging the USB cable. If colors look reversed (white background instead of dark), enable **Invert display colors (fix white background)** in the web UI under **Hardware**. Case shown in the photo: [MakerWorld model](https://makerworld.com/models/2721746). |

### Additional Boards (Hardware Not Owned by Maintainer)

> I do not own these boards, so I cannot test every release on them, and some features may still be experimental. For problems specific to a board, please mention its maintainer / tester from the last column in your issue.

| Preview | Board | Notes | Maintainer / Tester |
|---|---|---|---|
| ![SenseCAP Indicator](img/sensecapBoard.png) | **Seeed SenseCAP Indicator** | `480x480` screen in a ready-made enclosure. Firmware: `sensecap_indicator`, build it from source - it is not in the web flasher. It needs custom forks of `arduino-esp32` and `LovyanGFX`, which the build downloads by itself. No sound: the onboard buzzer is not connected to the ESP32-S3. [Product page](https://www.seeedstudio.com/SenseCAP-Indicator-D1-p-5695.html) | [@kjames2001](https://github.com/kjames2001) |
| ![Waveshare 2.8 inch](img/ws_lcd_280.png) | **Waveshare ESP32-S3-Touch-LCD-2.8** | `240x320` ST7789 screen. Firmware: `ws_lcd_280`. **Do not use `ws_lcd_200`:** this board has a different touch chip (CST328), so that build boots but the screen stays black. Battery, IMU and onboard audio are not supported. [Product page](https://www.waveshare.com/esp32-s3-touch-lcd-2.8.htm), [pinout](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-2.8) | [@FranciscoSaoMarcos](https://github.com/FranciscoSaoMarcos) |
| ![QD ES3N28P 2.8 inch](img/es3n28p-2.8.png) | **QD ES3N28P 2.8"** (ILI9341V) | `240x320` ILI9341V screen, sold as the QD electronic 2.8" IPS ESP32-S3 module (board codes ES3C28P / ES3N28P). Firmware: `es3n28p`. The onboard RGB LED works as a status LED. The battery level is shown, but has not been calibrated on real hardware yet. The onboard audio is not supported. Details in issue [#125](https://github.com/Keralots/BambuHelper/issues/125). | [@gwbuss](https://github.com/gwbuss) |
| ![Waveshare 3.5 inch](img/ws_lcd_350.png) | **Waveshare ESP32-S3-Touch-LCD-3.5** | `320x480` ST7796 screen. Firmware: `ws_lcd_350`. The board has no buzzer. [Product page](https://www.waveshare.com/product/esp32-s3-touch-lcd-3.5.htm), [pinout](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-3.5) | _community_ |
| ![Freenove FNK0104S](img/freenove_fnk0104s.jpg) | **Freenove FNK0104S 4.0"** | `320x480` ST7796 screen. Firmware: `freenove_fnk0104s`. The onboard audio, microSD slot and battery input are not supported. | [@catpamallorca-prog](https://github.com/catpamallorca-prog) |
| ![Panlee SC05_X](img/sc05_x.jpg) | **Panlee SC05_X / ZX2D80CE02S 2.8"** | `240x320` ST7789 screen. Firmware: `sc05_x`. **Do not use `wt32_sc01_plus`:** that is the 3.5" board, and its build leaves this screen black. Flash it through the onboard USB-C connector; the separate 7-pin header is for the vendor's own flashing adapter. | [@nunnypern](https://github.com/nunnypern) |
| _(no photo yet)_ | **LCDwiki ES3C35P 3.5"** | `320x480` ST77922 screen. Firmware: `es3c35p`, build it from source - it is not in the web flasher yet. Shows the battery level, and the onboard RGB LED works as a status LED. The onboard audio is not supported. Tested on a single unit. | [@EnygmaINC](https://github.com/EnygmaINC) |
| ![Panlee WT32-SC01 Plus](img/SC01Plus3.5.png) | **Panlee WT32-SC01 Plus 3.5"** | `320x480` ST7796 screen, ESP32-S3-N16R2 (`16MB` flash / `2MB` PSRAM). Firmware: `wt32_sc01_plus`. The onboard audio is not supported, and the buzzer is disabled by default because its usual pin belongs to the touch chip. Details in issue [#123](https://github.com/Keralots/BambuHelper/issues/123). | [@cliomjh](https://github.com/cliomjh) |
| ![Waveshare 1.28 round](img/ws_lcd_128_nt.jpg) | **Waveshare ESP32-S3-LCD-1.28** (no touch) | `240x240` **round** GC9A01 screen. Firmware: `ws_lcd_128_nt`. Runs the round dashboard with its three print skins. **Check the name on the back of the board:** the **Touch**-LCD-1.28 has different pins and stays black with this build. Backlight dimming and the battery level work, the IMU is not used. Hardware-confirmed in issue [#196](https://github.com/Keralots/BambuHelper/issues/196). [Product page](https://www.waveshare.com/esp32-s3-lcd-1.28.htm) | _community_ |
| ![Waveshare 2.8C round](img/ws_lcd_28c.jpg) | **Waveshare ESP32-S3-Touch-LCD-2.8C** | `480x480` **round** screen. Firmware: `ws_lcd_28c`. Runs the round dashboard at twice the size of the 1.28" version, with larger fonts. The onboard buzzer can only be switched on and off, so melodies play as rhythm without pitch. IMU, RTC and microSD are not supported. Hardware-confirmed in issue [#171](https://github.com/Keralots/BambuHelper/issues/171). [Product page](https://www.waveshare.com/esp32-s3-touch-lcd-2.8c.htm) | _community_ |
| ![Waveshare AMOLED 1.75 round](img/ws_amoled_175.jpg) | **Waveshare ESP32-S3-Touch-AMOLED-1.75** | `466x466` **round** AMOLED screen. Firmware: `ws_amoled_175`. Runs the round dashboard (Rim / Speedo / Rings skins) with larger fonts. Sounds play through the onboard speaker. IMU, RTC, microphones and microSD are not supported. Hardware-confirmed by the requester. [Product page](https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm) | _community_ |
| ![M5Stack StopWatch](img/m5_stopwatch.jpg) | **M5Stack StopWatch** | `466x466` **round** AMOLED screen. Firmware: `m5_stopwatch`. Runs the round dashboard (Rim / Speedo / Rings skins) with larger fonts, touch zones and swipe gestures. **Key A** (yellow) is the main button; **Key B** (blue) toggles the clock on a short press and blanks the screen on hold. Battery level, onboard audio, vibration motor, IMU and RTC are not supported yet. Hardware-confirmed on a unit with the CST820B touch chip; units with the CST9217 are detected automatically. [Product page](https://shop.m5stack.com/products/m5stack-stopwatch-dev-kit-esp32-s3) | [@konstantint](https://github.com/konstantint) |
| ![FYSETC ESP32-C3-Touch-LCD-1.28-16](img/fysetc_esp32_c3_touch_lcd_128.jpg) | **FYSETC ESP32-C3-Touch-LCD-1.28-16** | `240x240` **round** GC9A01 screen with an ESP32-C3. Firmware: `fysetc_c3_128`. **Do not use `esp32c3_round`:** that build is for a Super Mini with a separate display and uses different pins. Due to RAM limits it runs **1 printer** by default. [Product repository](https://github.com/FYSETC/ESP32-C3-Touch-LCD-1.28-16) | [@eliwong](https://github.com/eliwong) |
| ![CYD TZT variant](img/CYD_tzt.png) | **CYD / TZT L1435-2.4** (ST7789) | Looks almost identical to the standard CYD, but has a `240x320` ST7789V screen. Firmware: `tzt_2432`. **Do not use `cyd`:** it gives a black screen on this board. Due to RAM limits it runs **1 printer** by default. Often sold on AliExpress as *"TZT ESP32 LVGL 2.4 inch LCD TFT 240\*320 With Touch"*. | _community_ |
| ![CYD 2.4 ESP32-2432S024](img/cyd_2432s024.jpg) | **CYD 2.4" / ESP32-2432S024** (ILI9341) | The 2.4" sibling of the classic CYD with a `240x320` ILI9341 screen; `ESP32-2432S024` is printed on the back. Firmware: `cyd_2432s024`. **Do not use `cyd` or `tzt_2432`:** the first gives a black screen with dead touch, the second a white screen. Due to RAM limits it runs **1 printer** by default. Hardware-confirmed in issue [#186](https://github.com/Keralots/BambuHelper/issues/186). | _community_ |

### Community Forks

Some boards need a UI or toolchain that is too different to live in this firmware, so they are maintained as separate forks. They are not built, tested or supported here.

| Preview | Display | Fork | Maintainer |
|---|---|---|---|
| ![SH1106 OLED fork](img/fork_sh1106_oled.jpg) | **ESP32-C3 SuperMini + SH1106 1.3" OLED** (`128x64` monochrome, I2C) | [alejandrosnz/BambuHelper-OLED](https://github.com/alejandrosnz/BambuHelper-OLED) - monochrome UI with idle clock, print progress and optional weather. 3D-printed case on [MakerWorld](https://makerworld.com/en/models/3424957-terminal-case-for-ssd1106-1-3-oled-and-esp32). | [@alejandrosnz](https://github.com/alejandrosnz) |
| ![Waveshare 4.3B fork](img/fork_ws_lcd_43b.png) | **Waveshare ESP32-S3-Touch-LCD-4.3B** (`800x480` RGB, touch) | [honzo90/BambuHelper](https://github.com/honzo90/BambuHelper/tree/waveshare-43b) - full-size dashboard with AMS, clock and weather views, Polish or English UI. **Experimental** - see the fork's README for known issues. | [@honzo90](https://github.com/honzo90) |
| ![NM-CYD-C5 fork](img/fork_nm_cyd_c5.jpg) | **RockBase NM-CYD-C5 2.8"** (ESP32-C5, ST7789 `240x320` + XPT2046) | [jamtur01/BambuHelper](https://github.com/jamtur01/BambuHelper/tree/nmc5) - needs the pioarduino platform for ESP32-C5 support. | [@jamtur01](https://github.com/jamtur01) |
| | **RAKwireless WisBlock RAK3312 + RAK14014** | [beegee-tokyo/BambuHelper-WisBlock](https://github.com/beegee-tokyo/BambuHelper-WisBlock) - prebuilt binaries in the fork's [Releases](https://github.com/beegee-tokyo/BambuHelper-WisBlock/releases); based on an older BambuHelper version. | [@beegee-tokyo](https://github.com/beegee-tokyo) |

### Custom-Wired Displays (generic DIY env)

Wired your own SPI display to a bare ESP32 and it doesn't match any board above? Instead of editing C++, there is a **generic DIY build** whose display driver and pins come from build flags in a `boards/*.ini` file. Set your wiring once and build - no source changes.

**Supported drivers:** `GC9A01` (round 240x240), `ST7789` (240x240 or 240x320), `ILI9341` (240x320), `ST7796` (320x480).

**Three starter files** live in [`boards/`](boards/):

- **`boards/diy_round240.ini`** - a ready-to-use example for a GC9A01 round module on an ESP32-C3 Super Mini. Edit the five `DIY_PIN_*` lines to match your wiring and build with `pio run -e diy_round240`.
- **`boards/diy_round240_esp32.ini`** - the same round module on a **classic ESP32** (DevKitC / WROOM). Build with `pio run -e diy_round240_esp32`.
- **`boards/diy_spi_template.ini`** - a fully commented template (a working ST7789 240x320 example). Copy it to a new `boards/<yourname>.ini`, rename the `[env:...]`, and edit the flags.

**Required flags** in the env's `build_flags`:

```ini
-D BOARD_IS_DIY=1
-D DIY_PANEL_GC9A01=1        ; pick ONE panel driver
-D DISPLAY_ROUND_240=1       ; the layout that MATCHES the driver (see table)
-D DIY_PIN_SCLK=4            ; SPI clock
-D DIY_PIN_MOSI=3            ; SPI data (SDA)
-D DIY_PIN_DC=10             ; data/command
-D DIY_PIN_CS=1              ; chip select
-D BACKLIGHT_PIN=-1          ; a GPIO, or -1 if the backlight is hardwired on
```

**Driver &harr; layout pairing** (the build refuses to compile if they disagree, so you can't silently ship the wrong layout - which is what makes text fall off a round screen):

| Panel driver | Layout flag to set |
|---|---|
| `DIY_PANEL_GC9A01` | `DISPLAY_ROUND_240` |
| `DIY_PANEL_ST7789` (240x240) | *(none)* |
| `DIY_PANEL_ST7789` (240x320) | `DISPLAY_240x320` **+** `DIY_PANEL_H=320` |
| `DIY_PANEL_ILI9341` | `DISPLAY_240x320` |
| `DIY_PANEL_ST7796` | `DISPLAY_320x480` |

**Optional flags:** `DIY_PIN_MISO` / `DIY_PIN_RST` (default `-1`), `DIY_FREQ_WRITE` (default 40 MHz), `DIY_INVERT` (flip if colours are wrong), `DIY_RGB_ORDER=1` (if red/blue are swapped), `DIY_OFFSET_ROTATION` (0-7, if the image is mirrored/rotated), `DIY_OFFSET_X` / `DIY_OFFSET_Y` (default `0` - where the glass starts inside the controller's GRAM; set these if the image is *shifted* by a fixed number of pixels with a noisy or blank strip along one edge, e.g. `DIY_OFFSET_Y=80` on a 240x240 ST7789 bonded to the far end of its 240x320 die).

**Classic ESP32 (DevKitC / WROOM)** rather than S3/C3: add `board = esp32dev`, `board_build.partitions = min_spiffs.csv`, `-D BOARD_LOW_RAM=1` and `-D DIY_SPI_HOST=VSPI_HOST` (drop the `ARDUINO_USB_CDC_ON_BOOT` flag - classic ESP32 has no native USB). See the commented block in `diy_spi_template.ini`.

The button, buzzer, and status-LED pins default to *disabled* on a DIY build (their normal defaults often collide with a custom display's SPI pins), and the firmware refuses to assign any of them to a pin that's already driving the display. Configure them in the web UI once the device boots. These envs are user-compiled and are **not** part of the web flasher / release set.

## Features

### On the screen

- **Live dashboard** - progress, time left and finish time, layers, nozzle, bed and chamber temperatures, fan speeds, AMS and power, in a gauge grid you arrange yourself for each printer. Printers with two nozzles can have a gauge for each. Round screens and the 7" board have their own dashboards instead
- **Cards print screen** - a calmer alternative to the gauges: a big progress percentage, time left, finish time and one row of temperatures - see [Cards print screen](#cards-print-screen)
- **AMS view** - the color of every tray, the active one, humidity and drying status
- **Plate preview** - the picture of the plate being printed, in a gauge slot or in Cards. Needs the [account sign-in on the device](#connecting-to-bambu-cloud), a job sent through the cloud and a board with PSRAM (not on round screens or the SenseCAP)
- **Camera live view** - the chamber camera of a P1P, P1S, A1 or A1 Mini connected over LAN, on the Guition JC3248W535 and Waveshare 3.5". Add **Camera (P1/A1 LAN)** to a gauge slot and tap to enlarge it
- **Clock** - shown after a print, with an optional Breakout game as the screensaver

### Your own look

- **Colors** - theme presets, a color for every gauge, and accent colors for the finish time, headline, status, printer name and text. Warning, pause and error colors stay fixed on purpose
- **Gauges** - rename any label, set the full-scale range, the smoothing speed and an optional warning color
- **Status bar** - layer count, live watts, both in turn, or nothing
- **European characters** - file names, printer names and labels show accented letters (German, Polish, Czech, Hungarian, Turkish, French, Spanish, Nordic and more)

### Several printers

- **2 printers at once** on ESP32-S3 and ESP32-P4 boards, up to 4 with an experimental opt-in on boards with PSRAM - see [Multi-Printer Monitoring](#multi-printer-monitoring)
- **Smart rotation** - shows the printer that is printing, and takes turns when more than one is
- **Split screen** - two printers next to each other or one above the other

### Alerts

- **Printer errors (HMS)** - a red `ERR` badge and a screen with Bambu Lab's own description of the error - see [Printer Errors](#printer-errors-hms)
- **Sound** - print finished, error, printer connected, and bed cooled down, with a volume slider and quiet hours. Uses the built-in speaker or buzzer where the board has one, otherwise a passive buzzer you add
- **Edge glow** - an animated light around the screen when a print completes or fails
- **Status LED** - a single LED, a 3-pin RGB LED or a WS2812, with a color for each printer state

### Control

- **Button or touchscreen** - switch printers, wake the screen and open details; choose what tap, double tap and hold do. Some boards also support swipes - see [Physical Button](#physical-button)
- **Chamber light** - on and off by hand, or automatically when a print starts or ends - see [Chamber Light Control](#chamber-light-control)
- **Smart plugs** - Tasmota, Shelly or TP-Link Kasa: live watts, energy and cost of each print, switching the plug from the device, and automatic power-off after a print - see [Power Monitoring](#power-monitoring)

### Setup and upkeep

- **Install from the browser** - the [web flasher](https://keralots.github.io/BambuHelper/) installs the firmware and sets up WiFi over USB, in desktop Chrome or Edge
- **Bambu account sign-in on the device** - with an emailed code, a password or an authenticator app, then pick your printer from a list
- **Web portal** - every setting in one place, with an optional PIN and a settings backup you can export and import
- **Updates over WiFi** - install the newest or an earlier release from GitHub, or upload a file. A release downloaded from GitHub is checked against its SHA-256 before it is used
- **Screen saving** - clock or screen off after a print, and scheduled night dimming
- **WiFi help** - DHCP or static IP. If the saved network fails, the device opens its own hotspot and tells you why it could not connect
- **Battery level** - on some of the boards, see the table in [Supported Boards](#supported-boards). The Waveshare 1.54" can also be switched off with its buttons

<a id="cards-print-screen-beta"></a>

## Cards print screen

A calmer alternative to the gauge dashboard, readable from across the room: a big progress percentage, the time left and the finish time, a progress bar, and a row of temperatures (on 320x240 landscape, four or more temperatures become a grid with bigger values). The Ready and Print Complete screens follow the same style.

The same print at the same moment, on the same 320x240 screen:

<table>
<tr>
<td align="center"><img src="img/cards/print-gauges-ws_lcd_200-landscape.png" alt="Gauges print screen, 320x240 landscape"><br><sub>Gauges (default)</sub></td>
<td align="center"><img src="img/cards/print-cards-ws_lcd_200-landscape.png" alt="Cards print screen, 320x240 landscape"><br><sub>Cards</sub></td>
</tr>
</table>

<table>
<tr>
<td align="center"><img src="img/cards/cards-ws_lcd_200-landscape-night.png" alt="Cards, 320x240 landscape"><br><sub>320x240 landscape</sub></td>
<td align="center"><img src="img/cards/cards-ws_lcd_200-portrait.png" alt="Cards, 240x320 portrait"><br><sub>240x320 portrait</sub></td>
<td align="center"><img src="img/cards/cards-esp32s3-240x240.png" alt="Cards, 240x240"><br><sub>240x240</sub></td>
</tr>
<tr>
<td align="center" colspan="2"><img src="img/cards/cards-jc3248w535-landscape.png" alt="Cards, 480x320 landscape"><br><sub>480x320 landscape</sub></td>
<td align="center"><img src="img/cards/cards-jc3248w535-portrait.png" alt="Cards, 320x480 portrait"><br><sub>320x480 portrait</sub></td>
</tr>
</table>

Screenshots are taken from the device at native resolution.

- **Left column** - the AMS slots with the feeding slot highlighted, a **plate preview** of the running job (from Bambu Cloud - needs the [account sign-in on the device](#connecting-to-bambu-cloud); works for LAN and Cloud printers bound to that account, for jobs sent through the cloud, on boards with PSRAM), or nothing. Without a preview for the current job it shows the AMS slots
- **Bottom row** - the temperatures your printer actually has (both nozzles on H2 printers, chamber only where there is a sensor, AMS temperature and humidity), or the **filaments of this print** with how much is left on each spool
- **AMS page** - how much filament is left in every tray, Bambu Studio style (a remain bar over a tile in the filament color, spools at 10% or less in orange, `--` where the printer does not know). Pick it for the Ready screen under **Card: Ready screen** (`Status`, `AMS filament left`, or `Alternate status / AMS`), or tap the button / screen on Ready or Print Complete to switch to the other view for 30 seconds (the AMS page, or the status when the Ready screen already shows the AMS page)
- **Header** - printer name, plug power, door state and the status badge; long job names scroll; the finish time gets a "+1" when the print ends tomorrow, "+2" the day after, and so on
- **Colors** come from the existing Colors section (Background, Track, Progress Bar, Finish time, the accents, Door, and each gauge's value color for its temperature); temperatures switch to the warning color under the same **Warning threshold** as the gauges. The **Warm paper** preset suits it well

Turn it on in the web interface under **Print screen**: **Print screen style** -> `Cards`, then pick **Card: left column** and **Card: bottom row**. While Cards is selected, the portal hides the settings that only apply to the gauges. Split view (two printers at once) keeps the classic gauges.

Cards runs on every 240x320 and 320x480 board and on the square 240x240 boards with PSRAM (ESP32-S3 Super Mini, ESP32-S3-Zero, Waveshare 1.54"). The 240x320 boards without PSRAM (CYD, TZT, CYD 2.4") draw it in strips, so a full screen change takes about a tenth of a second, and they cannot show the plate preview, which needs PSRAM. Tested on the CYD; the TZT and the CYD 2.4" use the same code but have not been tried yet. The ESP32-C3 boards, the round displays and the 480x480 SenseCAP keep the gauges. The 7" board has its own print screen.

## Multi-Printer Monitoring

BambuHelper keeps a separate connection to every printer, so all of them stay up to date while one is on the screen. How many it can handle depends on the memory of the board - the **Printers** column in [Supported Boards](#supported-boards) shows it for each one:

| Boards | Printers |
|---|---|
| ESP32-S3 and ESP32-P4 | **2**, or up to **4** with the experimental 4-printer mode, which needs PSRAM |
| CYD family and ESP32-C3 | **1**, with an experimental 2-printer mode |

Both experimental modes are switched on under **WiFi & System -> Danger zone**:

- **4-printer mode** - not yet validated with 3-4 live printers, so expect the occasional disconnect.
- **2-printer mode** on the CYD family and ESP32-C3 - these boards have very little memory for a second encrypted connection. Expect disconnects, or a crash under load. If you need two printers, an ESP32-S3 board is the better choice.

### Rotation Modes

Set under **Printer -> Printer rotation**. A printer counts as active while it prints or while its AMS is drying filament.

| Mode | Behavior |
|---|---|
| **Smart** (default) | Shows the active printer. If more than one is active, takes turns between them. If none is, takes turns between all connected printers. |
| **Auto-rotate** | Takes turns between all connected printers. |
| **Off** | Stays on one printer. Switch with the button or touchscreen. |

The rotation interval (10 seconds to 10 minutes, 1 minute by default) applies to Smart and Auto-rotate.

### Split-Screen Mode

Instead of taking turns, two printers can share the screen. Enable **Split screen when two printers are printing** under **Printer -> Printer rotation**. While two printers are active, the screen divides into two bands - one above the other in portrait, side by side in landscape - each with its own progress bar, status, ETA and drying view. With one active printer it goes back to the normal full screen. **Always show split screen (testing)** forces the split so you can see it without two live prints.

With 3-4 printers, the split shows the first two that are active. Round screens, the SenseCAP Indicator and the 7" board have no split screen.

### Physical Button

An optional physical button can be connected to cycle between printers and wake the display from sleep.

| Type | Wiring | How it works |
|---|---|---|
| **Push button** | One pin to configured GPIO, other pin to GND | Active LOW with internal pull-up |
| **TTP223 touch sensor** | VCC->3.3V, GND->GND, SIG->configured GPIO | Active HIGH |

The button type and GPIO pin are set under **Hardware -> External button** - no recompilation needed.

The same button (or the built-in touchscreen) can also switch the printer's smart plug on and off - set **Double tap** to plug power (details under **Button Power Control** below).

What each gesture does is set under **Screen -> Button & touch gestures** (the card appears once a button type is picked under **Hardware**):

| Gesture | Choices |
|---|---|
| **Tap** | Smart cycle (default: error details, camera, drying view, the Cards AMS page, then the next printer), next printer only, switch status / AMS page, or wake the screen only |
| **Double tap** | Nothing (default), smart-plug power on/off, switch status / AMS page, or next printer |
| **Hold** | Status LED brightness (default), switch status / AMS page, or nothing |

A wake tap always wakes, and any double-tap action makes a single tap wait about half a second for a possible second one. The status / AMS choices appear only on boards with the Cards style, while Cards is the print screen style.

The touchscreens of the **Waveshare 2"**, **Waveshare 1.54"**, **Guition JC3248W535**, **Freenove FNK0104S** and **M5Stack StopWatch** also know where you touch (nothing to set up):

| Touch | What it does |
|---|---|
| **Tap an AMS unit** | Opens its details: every tray with colour, full filament type, % left and grams, plus temperature, humidity and drying time. Tap again, swipe down or wait 30 seconds to close. Works on the AMS strip, AMS column and AMS gauge tiles |
| **Swipe left / right** | Next printer (with more than one printer set up) |
| **Swipe up** | AMS: the Cards AMS page where there is one, otherwise the details of the unit feeding the print |
| **Swipe down** | Closes the AMS view; from the print, idle, finish or split screen it shows the clock. Tap to leave the clock |

These taps act when the finger lifts, so a swipe is never also a tap. The fifth and later AMS units have no tray details. To check the touch alignment, use **Touch test** under **Hardware -> External button** (shown while Button type is Touchscreen).

### MQTT Reconnect Backoff

When a connection fails, BambuHelper waits longer and longer before it tries again.

**LAN**, when the printer answers but the connection fails:

| Phase | Attempts | Interval |
|---|---|---|
| Normal | First 5 | Every 10 seconds |
| Phase 2 | Next 10 | Every 60 seconds |
| Phase 3 | Beyond 15 | Every 120 seconds |

A printer that is switched off or not on the network is simply checked every 20 seconds, so it shows up soon after you turn it on.

**Bambu Cloud:** 30 seconds, doubling up to 5 minutes. Each wait is varied by up to a quarter, and a lost connection is picked up after a random moment of up to 15 seconds, so that devices do not all return at the same second after an outage. When Bambu refuses the access token three times in a row, it is tried every 30 minutes until you sign in again.

The pace returns to normal once a connection has held for 30 seconds. A cloud session that drops sooner counts as another failure, so a broker that accepts and immediately ends the session is not asked again at full speed. Waking the screen with the button tries again right away, except with a token that Bambu keeps refusing.

## Power Monitoring

<img src="img/PowerMonitoring.png" width="560" alt="Power Monitoring">

BambuHelper can read a smart plug that powers your printer. It shows the live watts on the idle and print screens, and the energy used by the print on the Print Complete screen - with its cost, if you enter your tariff. Everything stays on your local network, no plug account or cloud is needed.

**Supported plugs**

| Plug | Notes |
|---|---|
| **[Tasmota](https://tasmota.github.io/docs/)** | Any plug with energy monitoring, for example Sonoff S31, BlitzWolf BW-SHP6 or Nous A1 |
| **Shelly Gen2 / Gen3** | Plus Plug S, Plug S Gen3 and similar. Must not be password-protected |
| **Shelly Power Strip Gen4** | Pick the outlet the printer uses. Must not be password-protected |
| **TP-Link Kasa** (older local protocol) | Tested with the KP115; the HS110 uses the same protocol. Newer KLAP / Matter models are not supported |

Shelly and Kasa plugs report only a running total, so the web interface has no *Today* value for them.

**Setup:** open **Power** in the web interface, enable the plug, pick its type and enter its IP address. Reserve that address in your router so it does not change. You can also set how often the plug is read (10 to 60 seconds), whether the status bar shows layers, watts or both in turn, and your price per kWh.

On the Shelly Power Strip Gen4, **Also count these outlets** adds the energy of other outlets to the totals, for example an external AMS supply. Switching and auto power-off still act on the printer's outlet only.

### Auto Power-Off

The plug can switch itself off 1 to 240 minutes after a successful print. It waits until the nozzle is below 50&nbsp;°C and no AMS is drying filament. It never does this after a calibration print, because Bambu Studio may still need the printer. On printers with a door sensor, opening the door can cancel it for that print.

### Button Power Control

<img src="img/ButtonPowerControl.png" width="480" alt="Button and touch gestures card in the web interface">

You can switch the plug from the device, without a browser. Set **Double tap** to *Plug power on/off* under **Screen -> Button & touch gestures** (off by default), then:

1. Double-tap the button or the touchscreen while the printer is on the screen.
2. A confirmation screen opens. **Hold for about 1.5 seconds** until the ring fills to switch the plug. A short tap, or 10 seconds without a touch, cancels.

The confirmation screen is **red** while that printer is printing, because confirming would cut its power.

When the plug reports that it is off, the device shows **Printer Off**. With the same **Double tap** setting, hold the button or the touchscreen there to turn the printer back on.

### Tasmota: Block Accidental Switching

This optional rule makes a Tasmota plug refuse to switch while the printer draws 30 W or more, whatever sends the command (plug button, MQTT, web interface, BambuHelper). Set the threshold above the idle consumption of your printer.

```
Rule1 on Energy#Power>=30 do Backlog Powerlock 1 endon on Energy#Power<30 do Backlog Powerlock 0 endon
```

Then switch it on with `Rule1 1`.

## Chamber Light Control

<img src="img/ChamberLight.png" width="360" alt="Chamber light">

BambuHelper can switch the printer's **chamber light**, over LAN and over the cloud (X1, P and H2 series). In the web interface, open **Printer -> Chamber light**. There are **Light On** and **Light Off** buttons, and rules for each printer:

- **Turn off after a successful print**
- **Turn off after a failed or cancelled print**
- **Turn on when a print starts**

The two off rules share a **delay** of 0 to 60 minutes (5 by default, 0 = right away), so you have time to look at the print. A new print that starts during the delay cancels it. On printers with two light bars (H2C, H2D) both switch together.

## Printer Errors (HMS)

When a printer reports a problem, it publishes an **HMS code** (hardware/maintenance system) or a **print error**. BambuHelper turns both into the same sentence Bambu Studio shows for your printer model.

**On the display:** the status badge turns into a red **`ERR`**. Press the button or touchscreen to open the error screen, which lists each active code as a coloured severity bar, a `MODULE SEVERITY` line (for example `AMS SERIOUS`), the code on the line below it (`0701-2000-0002-0021`), and Bambu Lab's description underneath. Long descriptions wrap and end in `...` when they run out of room; entries that do not fit are counted as `+N more`. Round screens have room for the worst entry only, plus the count. The screen closes on the next tap or after 30 seconds.

**In the web interface**, the **Printer Errors** section lists everything the printers are reporting right now, per printer, with a `wiki` link on each HMS code. Codes are written the way Bambu writes them - `HMS_0701-2000-0002-0021` - so they can be pasted straight into the wiki or a search engine. Codes that were already active when the device connected are tagged `standing` - they are the printer's normal state, not news, so they never raise an alert.

**Codes Bambu does not describe are not shown.** Bambu's error feed registers some code numbers without publishing any wording for them, and its own printer screen and Bambu Studio stay silent about those - an X2D, for instance, stands permanently on `HMS_0500-0100-0002-000B` and `HMS_0503-0000-0003-0027` while reporting nothing wrong. BambuHelper drops them the same way, so they never reach the badge, the error screen or the web interface. An open door is hidden too, on printers that show it in the door indicator instead. Two exceptions, both deliberate: a **fatal** code is always shown even if nothing describes it, because a stopped machine reporting nothing is worse than a stopped machine reporting a bare number; and print errors are never hidden, because they mean the job actually stopped. If a printer reports a code and BambuHelper shows nothing, `GET /debug` lists the dropped ones under `hms_suppressed_codes`, and the serial log names every one of them with **MQTT debug logging** on.

### Settings

| Setting | What it does |
|---|---|
| **Report printer errors** | Master switch. Off hides the badge, the error screen and every alert. Codes keep being read, so switching it back on takes effect immediately. |
| **Include low-priority codes** | Off shows only fatal and serious codes. On adds the common ones - advisories the printer expects you to notice but not to act on immediately. |
| **Show the error screen automatically** | *Never - badge only* / *Briefly, then go back* / *Until dismissed*. |
| **Alert on a new error** | Any combination of edge glow, buzzer, status LED, and waking a sleeping screen. Alerts fire once per new code, never repeatedly. |
| **Look up error text on this page** | Only appears on boards that do not store the HMS sentences - see below. |

### Where the text comes from

The full error table has more than 4000 HMS codes and takes about 700 KB, so it is compiled in only on boards with at least 8 MB of flash. Boards with 4 MB carry a smaller table with the print errors only, and the ESP32-C3 has no room for either:

| Boards | Error text on the display | Error text in the web interface |
|---|---|---|
| Every ready-made board except the CYD family, the FYSETC and the Waveshare S3-LCD-1.28 | Print errors **and** HMS codes | From the device, no internet needed |
| ESP32-S3 Super Mini, ESP32-S3-Zero, the CYD family, Waveshare S3-LCD-1.28, your own DIY builds | Print errors only. HMS codes show the code, severity and module | Fetched by **your browser**, once per visit, from `keralots.github.io` |
| ESP32-C3 boards, including the FYSETC | Code, severity and module | Fetched by **your browser**, once per visit, from `keralots.github.io` |

On the last two groups, **the device itself never goes online for this** - the config page you are looking at does the lookup, so an isolated printer network changes nothing. Untick **Look up error text on this page** to stop even that; every row keeps its code, severity, module and wiki link.

> **About the wiki links:** on the boards that look the text up in your browser, each row links straight to the page of that code on Bambu's wiki when there is one. On the other boards, and for codes without a page, the link opens the [HMS index](https://wiki.bambulab.com/en/hms/home), where you can search. The device screen always shows the full code, so you can look it up anywhere.

## Hardware Assembly for the DIY Version (ESP32-S3 Super Mini)

> **If you bought a ready-made board, skip this section** - everything is already wired. It applies to the **DIY** builds in [Supported Boards](#supported-boards): an ESP32-S3 Super Mini, ESP32-S3-Zero or ESP32-C3 Super Mini with a separate display.

AliExpress links (DIY parts):
- Display 1.54" ST7789: https://a.aliexpress.com/_EG9y7wc
- Display 1.28" GC9A01 round: https://aliexpress.com/item/1005007702290129.html (pick the **Type Y** variant)
- ESP32-S3 SuperMini: https://a.aliexpress.com/_Eyk9GdA (the **S3** is the better choice: it handles 2 printers, the **C3** handles 1 and is wired differently)
- Case for the 1.54" DIY build: https://makerworld.com/en/models/2501721

Optional accessories - all configurable from the web interface, none required:
- **Touch / push button** (TTP223 or standard push button) for cycling printers and waking the display
- **Passive buzzer / mini speaker** for sound alerts
- **Status LED** (any common LED with a series resistor, an RGB LED or a WS2812 pixel) that shows the state of the printer

Links for optional accessories:
- TTP223 touch button: https://aliexpress.com/item/1005006246380749.html
- LD06AJSA LED driver: https://aliexpress.com/item/1005005344841325.html
- Filament LED 3V 39 mm: https://aliexpress.com/item/1005007883702652.html
- Passive buzzer: https://aliexpress.com/item/1005010400627387.html

### Default Wiring

| Display Pin ST7789 (240x240) | ESP32-S3 GPIO | ESP32-S3-Zero GPIO | ESP32-C3 GPIO |
|---|---|---|---|
| MOSI (SDA) | 11 | 11 | 20 |
| SCLK (SCL) | 12 | 12 | 21 |
| CS | 10 | 10 | 6 |
| DC | 9 | 9 | 7 |
| RST | 8 | 8 | 10 |
| BL | 13 | 13 | 5 |
| GND | GND | GND | GND |
| VCC | 3.3V | 3.3V | 3.3V |

**Round 1.28" GC9A01 display** (`esp32s3_round` / `esp32c3_round` builds) - same SPI pins as the ST7789 table above, but the 7-pin module has **no BL pin** (backlight is hardwired on, so brightness control is not available). On an 8-pin module, wire **BLK** to a free GPIO (suggested: `GPIO 13` on the S3, `GPIO 5` on the C3) and enter it under **Hardware > Display panel > Backlight (BLK) GPIO pin**; after the reboot the brightness, night mode and screensaver brightness controls appear:

| Display Pin GC9A01 (1.28" round) | ESP32-S3 GPIO | ESP32-C3 GPIO |
|---|---|---|
| SDA (MOSI) | 11 | 20 |
| SCL | 12 | 21 |
| CS | 10 | 6 |
| DC | 9 | 7 |
| RST | 8 | 10 |
| GND | GND | GND |
| VCC | 3.3V | 3.3V |

Adjust pin assignments in `platformio.ini` `build_flags` to match your wiring (only needed if you are flashing from source; the prebuilt binaries use the defaults above).

> **ESP32-S3-Zero:** GPIO21 is connected to the onboard WS2812 RGB LED. It cannot be reused as a plain status-LED GPIO, but the status LED can drive that pixel directly - pick the WS2812 wiring under **Status LED**.

### Optional Input: Button, Touch Sensor, or Touchscreen

Cycles between printers, wakes the display and more - see [Physical Button](#physical-button) for what each gesture does.

**Boards with a touchscreen** need no wiring. **DIY builds** can use one of these:

**TTP223 touch sensor:**

| TTP223 Pin | ESP32-S3 GPIO | ESP32-S3-Zero GPIO | ESP32-C3 GPIO |
|---|---|---|---|
| `VCC` | `3.3V` | `3.3V` | `3.3V` |
| `GND` | `GND` | `GND` | `GND` |
| `SIG` | `GPIO 4` | `GPIO 4` | `GPIO 4` |

**Push button:** connect one leg to `GPIO 4` and the other to `GND`. No resistor is needed.

Then pick the type and the pin in the web interface under **Hardware -> External button**.

### Optional Buzzer Wiring

Use a **passive buzzer** or a small speaker, connect it like this, and enable it in the web interface under **Hardware -> Buzzer**:

| Buzzer Pin | ESP32-S3 GPIO | ESP32-C3 GPIO | CYD GPIO |
|---|---|---|---|
| `+` / `SIG` | `GPIO 5` | `GPIO 3` | `GPIO 26` |
| `-` / `GND` | `GND` | `GND` | `GND` |

These are the default pins, you can change them on the same page. Some boards differ:

| Board | Sound |
|---|---|
| **CYD** (ESP32-2432S028) | Plug a small speaker into the speaker connector on the board, the pin is already set |
| **Waveshare 1.54"**, **Waveshare AMOLED 1.75"**, **Guition JC3248W535**, **Waveshare 7"**, **Waveshare 2.8C**, **VIEWE 3.5"** | Built in, nothing to connect |
| **VIEWE 4.3"**, **VIEWE 7"** | Plug a small speaker into the speaker connector on the board |
| **Waveshare 2"** | Use `GPIO 4`, which is the default here. `GPIO 5` measures the battery |
| **Waveshare 2.8"** | No default pin, pick a free one. Not `GPIO 4` or `GPIO 5`, the board uses both |

### Optional Status LED Wiring

A status LED shows the state of the printer at a glance: idle, printing, paused, finished or error. Connect it to any free GPIO and set it up under **Hardware -> Status LED**. Every board supports these three wirings:

| Wiring | Pins | Colour |
|---|---|---|
| **Single colour** | one GPIO | brightness only |
| **RGB LED** | three GPIOs, one per channel | full colour per printer state |
| **WS2812 pixel** | one data GPIO | full colour per printer state |

For a single-colour LED filament, use the LD06AJSA constant current driver from the list above. A small LED needs only a series resistor.

Things to know:

- The LED starts **disabled**, and you set its pin yourself. Only the CYD has a suggested pin: `GPIO 22` on its P3 connector.
- The firmware refuses to attach the LED to the configured buzzer pin or the configured button pin (it will silently disable LED output to avoid a conflict).
- On the **Waveshare ESP32-S3-Touch-LCD-2.0**, `GPIO 2` is free and is a good choice for the LED driver's control input. The firmware rejects the pins this board already uses: `1` (backlight), `5` (battery ADC), `19`/`20` (USB), `26`-`37` (flash/PSRAM), `38`/`39`/`40`/`42`/`45` (display SPI) and `47`/`48` (touch I2C).
- **Hold the button or touchscreen** to dim the LED or make it brighter. The device remembers the level. This works while the **Hold** gesture is set to *Status LED brightness*, which is the default.
- For a **single-colour** LED, inverted-logic wiring (LED to VCC instead of GND) is not supported - the firmware always drives the pin active-HIGH. An **RGB** LED has a *Common anode* tick for exactly this, because most RGB packages are wired that way.

#### Colour per printer state

With the RGB or WS2812 wiring selected, the card grows a colour picker for each printer state. Defaults are white idle, blue printing, amber paused, green finished, red error. The brightness slider still sets the overall level, and every existing effect - pause breathing, finish pulse, error strobe, hold-to-dim - keeps working, just in colour.

Colours preview live on the LED as you pick them, even when the panel has gone to sleep.

#### Onboard RGB LEDs

Several supported boards already have an RGB LED soldered on, and the card offers a **Use this board's onboard RGB LED** button that fills in the right pins:

| Board | Type | Pins |
|---|---|---|
| **CYD** (ESP32-2432S028), **CYD 2.4"** and **TZT L1435-2.4** | 3-pin, common anode | `4` (red, or `22` on the ESP32-32E clone), `16`, `17` |
| **ESP32-S3-Zero** | WS2812 | `21` |
| **QD ES3N28P** | WS2812 | `42` |
| **LCDwiki ES3C35P** | WS2812 | `40` |

These pins are otherwise reserved and cannot be picked for a single-colour LED - the colour driver is the only thing allowed to claim them. While the LED feature is not using them, the firmware keeps them dark.

### Complete wiring example for ESP32-S3 Super Mini and ST7789 (240x240) display.

![wiring](img/wiring.png)

### Assembly Video

[![Assembly Video](https://img.youtube.com/vi/hsyamsU5UZE/maxresdefault.jpg)](https://youtu.be/hsyamsU5UZE)

## Requirements

- For flashing: a desktop browser (Chrome or Edge) is enough - use the [web flasher](https://keralots.github.io/BambuHelper/). [PlatformIO](https://platformio.org/) is only needed if you want to modify the firmware yourself, see [Building From Source](#building-from-source).
- **LAN mode:** the printer's IP address, serial number and LAN access code, with the printer and ESP32 on the same local network
- **Cloud mode:** Bambu Lab account, ESP32 with internet access

## Flashing

### Easy: BambuHelper Web Flasher (recommended for first-time setup)

Open **[keralots.github.io/BambuHelper](https://keralots.github.io/BambuHelper/)** in Chrome or Edge on a desktop or laptop, pick your board, plug it in over USB, and click **Install**. That's it - no downloads, no offsets, no baudrate dialogs.

After the flash, the install dialog asks for your WiFi name and password and sends them to the device over USB. You have 3 minutes for this step. If you skip it, the device opens its own hotspot instead - see [Configuration Guide](#configuration-guide).

It supports every board in the [Supported Boards](#supported-boards) table except the ones marked \*\*.

> **Installing this way erases the settings on the device.** To keep them, update over WiFi instead (see below), or export them first under **WiFi & System -> Settings backup**. The backup does not contain the WiFi password or the Bambu Cloud token, so you enter those again.

### Manual: Generic ESP Web Flasher

1. Download the file for your board from [Releases](../../releases). For a new device, or to recover a broken one, take the file ending with **-Full** - see [Build Files](#build-files)
2. Open [ESP Web Flasher](https://espressif.github.io/esptool-js/) in Chrome or Edge
3. For the CYD family (**CYD**, **CYD 2.4"** and **TZT L1435-2.4**), set **Baudrate** to **115200** before clicking **Connect**. The first attempt often fails, just try again
4. Connect your ESP32 via USB
5. Click **Connect** and select your device
6. Set flash address to **0x0**
7. Select the downloaded `.bin` file
8. Click **Program**

Like the web flasher, the `-Full` file erases the settings on the device.

### Updating an Existing Device (OTA)

Once you have BambuHelper running, you do not need to re-flash over USB to update. From the device's web interface:

1. Open the device's IP in a browser
2. Go to **WiFi & System** -> **Firmware update**
3. Click **Check for updates**, pick a version and click **Install**. The newest one is offered first, and you can also go back to an earlier one. Beta versions are listed only if you turn them on
4. Or upload a file yourself: take the one ending with **-ota.bin**, not `-Full`

The device reboots automatically once the update is written; the web page reloads when it comes back online. Your settings stay.

> **"Does not fit the update slot":** a board with 16 MB of flash that was first installed before v3.7.5 still has the old, smaller update slot. Export your settings, install once with the web flasher, and import them again. After that, updates over WiFi work normally.

### Build Files

Each release has two files per board. Replace `<firmware build>` with the name from the last column of the [Supported Boards](#supported-boards) table, for example `BambuHelper-ws_lcd_200-v3.9.6-Full.bin`:

| File | Use it for |
|---|---|
| `BambuHelper-<firmware build>-v3.9.6-Full.bin` | First install or recovery over USB, at address `0x0`. Erases the settings |
| `BambuHelper-<firmware build>-v3.9.6-ota.bin` | Updating a device that already runs BambuHelper. Keeps the settings |

> The boards marked \*\* in that table have no ready files. See [Building From Source](#building-from-source).

## Building From Source

Install [PlatformIO](https://platformio.org/) (the VS Code extension is enough) and clone this repository. The firmware is built with **two different toolchains**, and each board (PlatformIO calls it an *env*) belongs to one of them:

| Toolchain | Boards (`-e` name) | Output |
|---|---|---|
| **core4** - Arduino 4.0 / ESP-IDF 6.1 | `ws_lcd_200`, `ws_lcd_154`, `ws_lcd_280`, `ws_lcd_350`, `ws_lcd_28c`, `ws_amoled_175`, `ws_p4_7b`, `viewe_p4_7`, `viewe_s31_43`, `viewe_knob_150`, `viewe_lcd_350`, `jc3248w535`, `es3n28p`, `es3c35p`, `sc05_x`, `freenove_fnk0104s`, `wt32_sc01_plus` | see below |
| **core2** - Arduino 2.0.17 / ESP-IDF 4.4 | all others, including the DIY envs | `.pio/build/<env>/firmware.bin` |

> **Do not use the PlatformIO Build / Upload buttons in VS Code, or a plain `pio run -e <env>`, for a core4 board.** Both toolchains would then share one package folder and break each other. The commands below keep them apart. For core2 boards the buttons work as usual. If you see `IncompatiblePlatform ... depends on PlatformIO Core >=6.2.0`, upgrading PlatformIO alone is not the fix - use the commands below.

**Windows** - one script for every board. It picks the toolchain and installs what is missing on first use. Run it in the project folder:

```powershell
# build
powershell -ExecutionPolicy Bypass -File tools\pio.ps1 -e ws_lcd_200

# build and upload over USB, settings are kept
powershell -ExecutionPolicy Bypass -File tools\pio.ps1 -e ws_lcd_200 -t upload
```

core4 firmware lands in `.pio-core4\build\<env>\firmware.bin`.

**Linux / macOS** - core4 boards need PlatformIO Core 6.2 or newer (`pip install platformio==6.2.0`) and their own config file:

```bash
pio run -e esp32s3                               # core2 board
pio run -c platformio-core4.ini -e ws_lcd_200    # core4 board
```

core4 firmware lands in `.pio/core4/build/<env>/firmware.bin`.

Build one env at a time. The first build of a toolchain downloads several hundred MB.

To update a running device over WiFi, upload `firmware.bin` under **WiFi & System** -> **Firmware update**, or:

```bash
curl -F "firmware=@<path to firmware.bin>" http://<device-ip>/ota/upload
```

**Adding a board:** put its env in a new `boards/<name>.ini` and name the toolchain with exactly one line, otherwise the automatic build of your pull request fails:

- `platform = ${core4.platform}` for boards with 8 MB of flash or more, and for every ESP32-P4.
- `platform = ${core2.platform}` for 4 MB boards. A core4 image does not fit their update partition.

Code that differs between the two toolchains goes through `include/core_compat*.h`. Every pull request is built for all boards, and the finished firmware files can be downloaded from its **Actions** run for 14 days.

## Setup

### Configuration Guide

[![Configuration Guide](https://img.youtube.com/vi/n2RdbeHTMz0/maxresdefault.jpg)](https://youtu.be/n2RdbeHTMz0)

> **If you entered your WiFi in the web flasher**, skip steps 2-4. The dialog also gives you a link to the device.

1. **Flash** the firmware (see above)
2. **Connect** your phone or computer to the `BambuHelper-XXXX` WiFi network (password: `bambu1234`)
3. **Open** `192.168.4.1` in your browser
4. **Enter** your home WiFi credentials and **Save** - the device restarts and connects to your WiFi
5. **Note the IP address** the display shows for a moment after it connects. If you missed it, look for the device in your router, or restart it
6. **Open** that IP address in your browser to access the full web interface
7. **Configure your printer:**

   **LAN Direct** (P1P, P1S, X1, X1C, X1E, A1, A1 Mini, H2C, H2D, H2S):
   - Click **Scan local network** and pick your printer to fill in its IP address and serial number, or enter them by hand (see note below)
   - LAN access code: 8 characters, on the printer under Settings > Network. Some printers show it on the **LAN Only Mode** page - only read it there, you do not have to turn the mode on

   **Bambu Cloud (All printers)**:
   - Under **Account access**, either **sign in with your Bambu account** or paste an access token (see [Connecting to Bambu Cloud](#connecting-to-bambu-cloud) below)
   - Click **My printers** and pick yours from the list, or enter the serial number by hand (see note below)

   > **Important: Serial number is NOT the printer name.** The serial number is a 15-character code (for example `01P00A000000000`) found on the printer LCD under **Settings > Device > Serial Number**, or on the physical label on the back or bottom of the printer. Do not confuse it with the printer name shown in Bambu Studio (for example `3DP-01P-110`), which is a shortened version and will not work.

8. **Save Printer Settings** - the device connects to your printer

### Connecting to Bambu Cloud

Cloud mode runs on an access token from your Bambu Lab account. There are three ways to put one on the device - all of them end in the same stored token, so pick whichever suits you. Read the [Cloud Mode Security Notice](#cloud-mode-security-notice) first if you plan to type your password into the portal.

#### 1. Sign in on the device (no copying anything)

In the web interface, open **Printer**, set the connection mode to **Bambu Cloud**, and under **Account access** choose **Sign in with your Bambu account**. Then either:

- **Email code** (suggested, and the default) - enter your account email and press **Email me a code**. Bambu sends a 6-digit code; type it in. No password is involved at any point.
- **Password** - enter your email and password. If your account uses two-factor authentication, the device asks for the code next: either the 6 digits from your authenticator app, or a code Bambu emails you, depending on how your account is set up. A wrong code can simply be retyped.

Tick **Remember the password** only if you want the device to renew the token by itself every ~3 months. That works only on accounts **without** two-factor authentication - with 2FA the device deletes the password as soon as it sees the prompt, because it could never complete the sign-in unattended anyway.

Once signed in, press **My printers** to pick your printer from the account's own list instead of transcribing a serial number.

#### 2. Companion Tool (sign in on your PC, push to the device)

The [Companion Tool](tools/DIAGNOSTICS-HOWTO.md) (`tools/BambuHelper-CompanionTool.exe` on Windows, `python tools/companion/bambu_companion.py` on Mac/Linux) signs in on your computer with a code Bambu emails you, fetches your printer list, and pushes the token + serial to BambuHelper over your LAN. It is a normal app window, not a terminal: open **Set up a device**, sign in, pick your printer, and let it scan your network for the device rather than typing its IP. Useful when you would rather not type your password into the device's portal at all.

#### 3. Paste an access token (the original method)

Copy the token from your browser cookies on https://bambulab.com (you must be logged in), then paste it into **Account access -> Paste an access token**.

**Using browser DevTools (Chrome / Edge):**
1. Open https://bambulab.com and log in to your account
2. Press **F12** to open DevTools
3. Go to the **Application** tab (click `>>` if you do not see it)
4. In the left sidebar, expand **Cookies** -> click `https://bambulab.com`
5. Find the row named `token` in the cookie list
6. Double-click the **Value** cell to select it, then **Ctrl+C** to copy
7. Paste the value into BambuHelper's "Access Token" field in the web interface

**Using browser DevTools (Firefox):**
1. Open https://bambulab.com and log in to your account
2. Press **F12** to open DevTools
3. Go to the **Storage** tab
4. In the left sidebar, expand **Cookies** -> click `https://bambulab.com`
5. Find the row named `token`
6. Double-click the **Value** cell to select it, then **Ctrl+C** to copy
7. Paste the value into BambuHelper's "Access Token" field

**Using browser DevTools (Safari):**
1. Open https://bambulab.com and log in to your account
2. Open **Develop** -> **Show Web Inspector** (enable the Develop menu first in Safari Preferences -> Advanced)
3. Go to the **Storage** tab -> **Cookies** -> `bambulab.com`
4. Find and copy the `token` value
5. Paste it into BambuHelper's "Access Token" field

> **Note:** The token is valid for approximately 3 months. When it expires, the ESP32 will fail to connect - sign in again on the device, or repeat the process above and paste a fresh token. Make sure the **Server region** matches your Bambu account (Europe / Americas share one setting; China is separate).

> **Browser cookie token expires very quickly (after one session, on next reboot, etc.)?** Sign in on the device or use the Companion Tool instead - tokens obtained that way tend to be more stable than browser cookies that get invalidated unexpectedly soon after extraction.

## Web Interface

The built-in configuration portal (open the device's IP in any browser) covers everything - no recompiling, no config files. Every setting has inline help text, so the summary below only maps out where things live:

<img src="img/WebInterface.png" width="760" alt="Web interface">

| Sidebar section | What's inside |
|---|---|
| **Printer** | One tab per printer slot: LAN or Cloud connection (serial, access code, or a Bambu account sign-in / pasted token), the account's printer list and a LAN scan to fill the serial in, live status readout, per-printer gauge layout for the print screen plus the Ready / Print complete pair, AMS view, chamber light control; printer rotation and split-screen mode |
| **Printer Errors** | Live list of every HMS code and print error the printers report, plus the badge / error-screen / alert settings - see Printer Errors |
| **Screen** | Orientation, brightness, night mode, screensaver brightness, button & touch gestures |
| **Print screen** | Gauges or Cards style and its options, time display, extended grid modes, gauge full-scale ranges and behavior (smoothing, warning color) |
| **After print** | Finish screen duration, what follows it (clock or display off), door wait, edge glow |
| **Clock** | Timezone, time / date format, colors and sizes, Breakout clock, printer name & IP footer |
| **Colors** | Theme presets, per-gauge colors, accent colors (finish time, print complete, status OK, printer name, text, muted text), custom labels (accented European characters supported) |
| **Hardware** | Display panel fixes (on boards that need them), external button / TTP223, buzzer with quiet hours, status LED, detected-hardware readout |
| **Power** | Smart-plug power monitoring: Tasmota / Shelly / TP-Link Kasa plug slots, tariff and currency, auto power-off, button power control, live plug stats |
| **WiFi & System** | WiFi credentials, DHCP / static IP, mDNS hostname, settings backup (JSON export / import), firmware update - from GitHub Releases or a `.bin` file, an optional PIN for this page, and the Danger zone: reboot, factory reset, experimental multi-printer opt-ins |
| **Diagnostics** | Live connection state per printer and a verbose serial-logging toggle |

## Dashboard Screens

| Screen | When |
|---|---|
| Splash | At startup, for 2 seconds |
| AP Mode | No WiFi set up yet, or the saved network failed |
| Connecting WiFi | Joining your network |
| WiFi Connected | Shows the IP address for 1.5 seconds (can be turned off) |
| Connecting Printer | Waiting for the printer |
| Idle | Connected, not printing |
| Printing | A print is running |
| Split | Two printers at once, see [Split-Screen Mode](#split-screen-mode) |
| Drying | An AMS is drying filament |
| Camera | Tap while a camera gauge is on the print screen |
| Printer error | Tap while the `ERR` badge is shown, or automatically if you set it so - see [Printer Errors](#printer-errors-hms) |
| Printer Off | The smart plug reports that it is off |
| Finished | The print is complete |
| Clock | After the finish screen, or after a while without a print |
| Display Off | Instead of the clock, if you choose so |

## Display Power Management

The display is managed from the **Screen** and **After print** sections of the web interface (see above for the full list of fields). In short:

- After a print, the finish screen stays for the set number of minutes (3 by default). Then comes the clock (default), or the **display and status LED turn off**. Turning off needs a button or touchscreen to wake the device; without one the clock is shown.
- The same happens after that time when no printer is printing.
- When the printer goes offline, the device shows the connecting screen for a minute and then the clock (or turns off after the set time, if you chose that). If the clock is already on or the display is off, nothing changes.
- A new print or AMS drying wakes the display by itself. A printer that only comes back online does not - tap to wake it.
- **Keep display always on** turns all of this off.
- For a dark-but-alive alternative to full off, set **Screensaver brightness** to 0 - the clock keeps running with the backlight dark.

## Custom Smooth Fonts

BambuHelper embeds smooth fonts directly in the firmware as VLW tables in `PROGMEM`. The default font is **Inter** (Regular for small/body, Bold for large headings), shipped as TTF in `fonts/` and pre-converted to C headers in `include/fonts/`. Swapping the font means regenerating those headers and reflashing - there is no runtime upload, because the font lives in flash next to the code.

Steps:

1. Drop your `.ttf` files into `fonts/` (e.g. `MyFont-Regular.ttf`, `MyFont-Bold.ttf`).
2. Edit the `FONTS` list in [`scripts/generate_vlw_fonts.py`](scripts/generate_vlw_fonts.py) - each entry is `(output_name, ttf_filename, pixel_size)`. Keep the output names unless you also rename the includes in `src/fonts.cpp`.
3. Install the converter dependency once: `pip install freetype-py`.
4. Regenerate the headers:
   ```bash
   python scripts/generate_vlw_fonts.py
   ```
5. Rebuild the firmware for your target:
   ```bash
   pio run -e cyd
   ```
   Boards on the newer toolchain need a different command, see [Building From Source](#building-from-source).
6. Flash the new `firmware.bin` over USB or push it OTA via the web UI's firmware update page.

Tips:

- Pick a font that renders well at small pixel sizes - thin or highly stylised faces will look smudged at 10-14 px. Sans-serif faces designed for UI work best.
- Each VLW table grows roughly linearly with pixel size and glyph count; the default Inter set is ~150 KiB (three sizes). The Cards print screen and the bigger screens add their own sizes. Watch the flash usage line at the end of the build if you push to bigger sizes.
- The baked-in character set covers printable ASCII, Latin-1 Supplement, Latin Extended-A, and the euro sign (322 glyphs) - enough for most European languages. Add codepoints by editing `CHARSET` in the generator; keep it sorted ascending (the glyph lookup is a binary search). CJK and emoji are out of scope - they would need megabytes of glyphs.

## Troubleshooting

### WiFi won't connect / drops frequently

**SPI display cables near the ESP32 antenna can cause WiFi interference.** The ESP32-S3 Super Mini has a PCB antenna at one end of the board. If the SPI wires to the display run close to or over this antenna area, RF interference can prevent WiFi from connecting or cause frequent disconnections.

**Fix:** Route the display cables away from the antenna end of the ESP32-S3. Even 1-2 cm of separation can make a significant difference. If using a breadboard, ensure the wires do not loop back over the ESP32 module.

**Symptoms:**
- "Connecting to WiFi" screen appears briefly, then falls back to AP mode (the AP screen title shows why, e.g. `Weak WiFi -88 dBm` - join the hotspot for the full explanation)
- WiFi connects sometimes but drops after a few seconds
- Works fine when display is disconnected

**If WiFi issues persist:**
Perform an antenna mod by soldering two individual goldpins to the antenna pads, as shown in the picture.

![wiring](img/antenamod.png)

> **Check your external antenna orientation first.** On boards with a detachable IPEX/U.FL antenna (e.g. ESP32-C3), the antenna is often mounted the wrong way around. The white mark on the antenna is the input - simply rotating it to the correct orientation can fix poor WiFi reception, often better than soldering wires to the pads. See [issue #106](https://github.com/Keralots/BambuHelper/issues/106) - it may help as well.

### Printer shows "Connecting" but never connects

- **LAN Direct:** Make sure the printer and ESP32 are on the same network. Check the printer IP, the serial number and the access code. LAN Only Mode is not required on current firmware; on older firmware, update the printer first.
- **Too many LAN connections:** Bambu printers accept only about 3 at once, counting other BambuHelper devices, Panda Touch, Home Assistant and Bambu Studio. When they are used up, the printer looks offline. Close one of them, or use Bambu Cloud for this device.
- **Bambu Cloud:** Verify the access token has not expired (about 3 months validity). Sign in again from the device's **Account access** section, or re-extract the token from your browser and paste it again. Check the server region matches your Bambu account.
- A printer that is switched off reconnects by itself when it comes back. Over LAN it is checked every 20 seconds; over the cloud the wait between attempts can grow to about 5 minutes.

### Display shows wrong printer / does not switch

- Check the rotation mode under **Printer -> Printer rotation**. Smart mode stays on the printer that is printing or drying, and takes turns between all connected printers when none is. To stay on one printer, choose **Off**.
- Press the physical button (if configured) to manually cycle between printers.

## License

MIT, except for the third-party material listed in [NOTICE.md](NOTICE.md) - among it the printer error descriptions, which belong to Bambu Lab.
