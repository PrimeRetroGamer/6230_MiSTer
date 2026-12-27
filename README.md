# 6230\_MiSTer

Play Java phone games on a MiSTer, on the **Nokia 6230**'s own firmware.

<p align="center">
  <img src="preview.png" width="400" alt="The 6230's menu on a CRT monitor">
</p>

**The phone:** 128×128 screen, 65,536 colours; Java ME with MIDP 2.0 and CLDC 1.1; Series 40.

6230\_MiSTer is a DE10-Nano core that boots the stock 6230 firmware:

* the phone's ARM code runs natively on the second Cortex-A9 core, under a small bare-metal monitor;
* the FPGA and Linux programs on the first core stand in for the phone's hardware.

The approach follows [NGage-MiSTer](https://github.com/nortido/NGage-MiSTer).

> **A hobby project, shared as it is.** It runs well on a real MiSTer, but
> there's no warranty and no promise of support, fixes or new features. **Feel
> free to fork it** and take it in any direction you like. Built with AI.

## Features

**Phone**

* Boots the stock 05.50 firmware to the home screen, with the phone's own first-start setup and Nokia's gallery content.
* Installs Java games and applications straight from the MiSTer menu.
* Runs at the real handset's speed, up to +200%, or unlimited.
* Signal bars that follow the MiSTer's network link.

**Screen, controls and sound**

* The FPGA shows the phone's screen on HDMI through MiSTer's scaler, and on analog video at 15 kHz (NTSC or PAL).
* Gamepads and USB keyboards.
* Vibration, on gamepads that have it.
* Ringtones, MIDI, key tones, MP3, AAC, and 3GP video clips.

**Storage and network**

* The memory card is an ordinary MiSTer folder.
* A virtual SIM on a virtual GSM network, with packet data: the phone's browser goes online over the MiSTer's connection.
  The browser dates from 2004, so few of today's sites load, and it shouldn't be trusted with anything private.

## Required firmware

No Nokia firmware is included or distributed. You need the package files for **RH-12 V 05.50**:

|File|What it is|
|-|-|
|`rh12_28_11005.500`|the phone's program (9,090,998 bytes)|
|`rh12_28_11005.50X`|a language pack, with its letter for X|
|`rh12_28_11005.50.ucp_X`|the gallery's pictures, tones and applications for the same pack (optional)|

SHA-256 of the program:
`296a69cc311503deed55a5e5672635bf3ba801642957d539f774f87377ce29aa`

Every pack has English, plus:

|Pack|Languages|
|-|-|
|a|Finnish, Swedish, Danish, Norwegian, German, Icelandic|
|b|French, German, Polish, Romanian, Hungarian|
|c|German, French, Italian, Dutch, Spanish, Turkish, Portuguese|
|d|German, Slovak, Slovenian, Serbian, Hungarian, Czech, Croatian|
|e|German, Lithuanian, Latvian, Russian, Estonian, Ukrainian, Romanian|
|f|German, Hebrew, Arabic, Russian|
|g|French, German, Spanish, Arabic|
|h|Greek, French, German|
|i|Portuguese, Spanish, French|
|j|Bulgarian, Romanian, German, French, Italian, Spanish, Hungarian|
|o|French, German, Italian, Spanish, Turkish|
|p, q, r|Chinese|
|s|Chinese, Malay|
|t|Filipino, Chinese, Vietnamese|
|u|Thai, Chinese|
|v|Chinese, Vietnamese|
|w|Chinese, Hindi|
|x|Chinese, Indonesian|

Put the files, with **one** language pack, in `/media/fat/games/6230/firmware/`. On the first start the core converts them in a
few seconds, starts the phone, and the phone unpacks its gallery. After that you can delete the package files, but keep
`nor.bin` and `content.bin`, which were made from them. To change the language pack, delete `nor.bin` and put the package
files back.

`firmware` and `memcard` can also be on a USB drive, in `games/6230/`. If both drives have firmware, the USB drive is used.

## Installing

1. Copy everything in `releases/` to the root of the SD card (`/media/fat/`), or unpack the release archive there.
2. Add these lines to the end of `/media/fat/MiSTer.ini`:

   ```ini
   [6230]
   main=MiSTer_6230
   ```

3. Put the firmware files in `/media/fat/games/6230/firmware/`.
4. Start 6230 from the Phone menu.
5. Set the phone's date and time when it asks. The browser needs them.

`MiSTer_6230` is the stock MiSTer main program with small additions: when the 6230 core loads, it starts the 6230 controller,
which boots the phone and serves the menu options. Other cores keep using the stock `MiSTer`. It is built from a fixed
[Main\_MiSTer](https://github.com/MiSTer-devel/Main_MiSTer) commit (`hps/main/`), so MiSTer updates don't change it. This is an
unofficial build: please report problems to this project, not to MiSTer.

If something goes wrong, attach `/tmp/n6230watch.log` and `/media/fat/games/6230/fault.log` to your report. Copy the first one
before you power off, because `/tmp` is cleared.

## OSD options

|Option|Values (default first)|What it does|
|-|-|-|
|Install Java app||Pick a `.jar` or `.jad`. The phone restarts and installs it; it is then in Applications.|
|Aspect ratio|Original, Full screen|How the picture is shaped on screen.|
|Scale|Normal, Integer|HDMI integer scaling.|
|TV system|NTSC, PAL|Analog video.|
|TV scale|1x, 1.65x (NTSC) or 2x (PAL)|Analog video: the size of the phone's picture.|
|CPU speed|Limited, +50%, +100%, +200%, Unlimited|**Limited** is a real 6230. Applies live. The phone starts uncapped; the limit applies a little later.|
|Restart phone||Reboots the phone.|
|Shutdown and exit||Switches the phone off, finishes all saves and returns to the MiSTer menu.|

## Controls

Gamepad buttons can be remapped with MiSTer's **Define buttons**.

|Phone key|Default button|Keyboard|
|-|-|-|
|D-pad / Select|D-pad / A|Arrows / Enter|
|Left soft key, right soft key|X, B|F1, F2 (or Backspace)|
|Call, End|L, R|F5, Esc|
|`*`, `#`|Select, Start|`-`, `=`|
|0–9|none; assign them in **Define buttons**|0–9 (top row or numeric keypad)|
|Volume|none|Page Up, Page Down|

Many Java games use the number keys, so assign the ones your game needs. F12 opens the MiSTer menu.

## Saves and the memory card

**Saves** are in `/media/fat/saves/6230/` and are written while the phone runs. Keep the files together: they belong to one
phone. Choose **Shutdown and exit**, or leave the core from the menu, before you cut the power.

|File|What it holds|
|-|-|
|`flash.raw`|settings, contacts, messages|
|`nand.raw`|the gallery and installed applications|
|`sim.raw`|the SIM card|
|`clock.txt`, `settings.txt`|the phone's clock and alarm; whether the Internet settings were sent|

**The memory card** is the folder `/media/fat/games/6230/memcard`, up to 1 GB. The real phone's card sits under its battery, so
it is only read when the phone starts: after you add files, choose **Restart phone**. What the phone writes reaches the folder
when the phone stops or you leave the core. Java programs are not installed from the card, but from the MiSTer menu.

## What it does not do

* No calls, text messages or picture messages. The virtual network only sends the Internet settings, once.
* No camera, Bluetooth, infrared or FM radio.
* Ringtones play without reverb.

## Building

You need Quartus Prime 17.0, devkitARM, the [Arm GNU toolchain](https://developer.arm.com/downloads/-/gnu-a) 10.2
(`arm-none-linux-gnueabihf`), and Linux or WSL (Ubuntu 24.04) with `gcc-arm-linux-gnueabihf`, git, curl, make, meson, ninja,
pkg-config, dpkg and Python 3. The Arm GNU toolchain builds `MiSTer_6230`, to match stock Main; Ubuntu's compiler builds the other
Linux programs.

1. Run `fpga/build.sh` with `QUARTUS` set to Quartus's `bin64` folder, or compile `fpga/6230.qpf` in Quartus.
2. Set `N6230_MAIN_TC` to the Arm GNU toolchain's `bin` folder, and `N6230_WORK` to a Linux directory without spaces in its
   path. Run `hps/release.sh` (on Windows from Git Bash, which runs the Linux steps in WSL). It downloads the other sources at
   pinned versions, builds everything, assembles the SD card's files in `releases/` and packs them into a zip there.

## Repository layout

|Path||
|-|-|
|`fpga/`|MiSTer FPGA core|
|`hps/`|monitor (`mon/`), Linux controller (`ctl/`), decoder (`dec/`), Internet link (`net/`), what they share (`common/`), MiSTer\_6230 (`main/`)|
|`releases/`|the files to copy to the SD card|
|`LICENSES/`, `NOTICE.md`|third-party components and their licenses|

## License

6230\_MiSTer is licensed under the GNU General Public License v3.0 or later ([LICENSE](LICENSE)). Code taken from other projects
keeps its original license; see [NOTICE.md](NOTICE.md) for the third-party components, the firmware disclaimer and trademarks.

Nokia is a trademark of Nokia Corporation; Java and J2ME are trademarks of Oracle; other names belong to their owners. This
project is not affiliated with or endorsed by any of them.
