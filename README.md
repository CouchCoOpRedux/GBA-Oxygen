# Oxygen

**A new menu for the EZ-Flash Air GBA flash cart.** Oxygen replaces the Air's kernel (the
menu you see at power-on) with a cart-shelf Library, a full SD card browser, and tools that
look after the cart's flash memory. It's built to breathe more life into the Air. Other carts
come next.

> **Beta 1.** It has been used daily on one cart (Rev.Air, firmware V03, kernel 1.04). The
> build for firmware 5 / kernel 1.06 hasn't been tried on a real cart yet.

| Library | Installed |
|---|---|
| ![Library](docs/images/1-library.png) | ![Installed](docs/images/2-installed.png) |
| **Browser** | **Settings** |
| ![Browser](docs/images/3-browser.png) | ![Settings](docs/images/4-settings.png) |

![Launching a game](docs/images/launch.gif)

## Features

**Library and games**
- Your games as cartridges on a shelf, with label art from `.lbl` files on the SD card
  (made by `tools/make_lbl.py`; no art is built into the menu).
- Install with or without add-ons: in-game soft reset (L+R+Start) and cheats (L+R+Select).
- **Install anywhere:** a game goes into the first gap it fits, lowest address first, and
  skips blocks known to be bad.
- **Delete any game,** not just the last one.
- A launch animation every time a game starts from the menu.

**SD card browser**
- Cut, copy, paste, rename, new folder and delete, with a keyboard for names.
- Pasting over a file asks whether to replace it or keep both.
- A reader for `.txt` and `.cht` (cheat) files.

**Saves**
- At power-on, the last game's save is copied to `SD:/SAVER/` (Settings > Save backup:
  On boot or Ask first).
- Back up or load any game's save by hand from Installed.

**Looking after the flash**
- **Cart health:** reads every game back and compares it with its ROM and with the record
  of exactly how it was written (add-ons included). Finds blocks that differ or read
  unsteadily, marks bad blocks, and can repair them from the SD card.
- **Surface test:** writes and re-reads every empty block to grade a new cart's flash
  (and catch cells that forget). Writes a map to `OxygenUI/surface.txt`.
- **Avoid memory:** keep new installs off a weak 64 MB chip.
- **Gentle writes:** the game list and save note move around their flash sectors
  (wear-levelling) instead of erasing the same spot every time, and only words that
  changed are written. Writes that read back wrong get a second pulse before anything is
  marked bad.

**Compatible with the official kernel**
- The game list stays in the official layout's order. Settings > Official kernel > Prepare
  puts the list and save note where the official menu looks, so you can switch back at any
  time. Prepare warns you when gaps between games would hide some of them from the official
  menu.

**And**
- Themes, accent colors, date and time (the cart's clock), a nine-page Help, a `boot.txt`
  log, and safe mode (hold L+B+A at power-on).

## Safety

- Oxygen never writes the cart's FPGA firmware. `tools/link_kernel.py` refuses to link a
  build containing the firmware-write command.
- Flash writes are limited in code to the game area and the three small info sectors the
  official kernel also uses.
- Oxygen writes only to `SD:/OxygenUI/` and `SD:/SAVER/`, except for Browser file
  operations you start yourself.
- The surface test wears the flash a little each run. It's meant for checking a new cart,
  not for regular use.

## Installing

Not sure which firmware your cart has? Open your SD card in the SD prep page (below): it
reads the kernel file on the card and tells you.

**Firmware 5 (kernel 1.06):** download `oxygen-beta1-firmware5-ezairkernel.bin` from
Releases and rename it to `ezairkernel.bin`. It's Oxygen linked with EZ-Flash's published
`image.bin`, ready to flash. (Not yet tried on a firmware 5 cart.)

**Firmware 3 (kernel 1.04):** make it from the official 1.04 `ezairkernel.bin` you already
have. The easy way is the SD prep page: on the Card tab, under Your cart, pick firmware 3 and
press Make ezairkernel.bin. Or download `oxygen-beta1.gba` from Releases and run:

    python3 tools/link_kernel.py oxygen-beta1.gba official-ezairkernel.bin ezairkernel.bin

Both make the same file. Firmware 3 users make their own because the 1.04 file's image half
holds the firmware 3 image, which EZ-Flash took out of its open-source repository as not
theirs to share, so Oxygen can't ship it either.

Then install `ezairkernel.bin` the same way as an official kernel update (see EZ-Flash's
Air FAQ). Use the build for your firmware: never the other one.

**Going back:** run Settings > Official kernel > Prepare first, then install the official
`ezairkernel.bin`. Your games and saves stay.

## SD card prep

`sdprep/index.html` is a web page that sets up an SD card for Oxygen, entirely in your
browser (nothing is uploaded). It makes labels from your label images, adds English copies
of cheat files whose names are in Chinese, and makes the Oxygen kernel for your cart's
firmware (it carries the Oxygen program for its version). Its source is `sdprep/app.html`;
`python3 sdprep/build.py oxygen.gba "beta 1"` rebuilds `index.html` for a new Oxygen release. Chrome or Edge on a computer write straight
to the card; other browsers give you a zip to unzip onto it.

## Building

You need devkitARM with libgba and Python 3 (`tools/setup-toolchain-ubuntu.sh` sets
them up on Ubuntu).

    make
    python3 tools/link_kernel.py oxygen.gba official-ezairkernel.bin ezairkernel.bin   # firmware 3
    python3 tools/link_kernel.py oxygen.gba image.bin ezairkernel.bin                  # firmware 5

`make assets` rebuilds `source/assets.c` from `tools/build_assets.py`. Tests are in `test/`.

## SD card

| Path | What |
|---|---|
| `OxygenUI/settings.txt` | Settings |
| `OxygenUI/library.txt` | The Library's games and folders |
| `OxygenUI/labels/` | Label art (`.lbl`) |
| `OxygenUI/cheats/` | English cheat files, read before `SD:/CHEAT` |
| `OxygenUI/installed/` | How each game was written, for Cart health |
| `OxygenUI/nor-health.txt` | Bad flash blocks |
| `OxygenUI/surface.txt` | The last surface test's report |
| `OxygenUI/boot.txt` | The log |
| `SAVER/` | Save backups (shared with the official kernel) |

## Roadmap

- Ports to the SuperCard and SuperChis carts.

## Credits and license

Oxygen is built on EZ-Flash's open-source
[Air kernel](https://github.com/ezflash-team/air-kernel) (Apache-2.0) and uses FatFs by
ChaN and the Silkscreen font. See [NOTICE](NOTICE).

Licensed under the [Apache License 2.0](LICENSE). Not affiliated with EZ-Flash or Nintendo.
Use at your own risk: flash memory wears, and a cart's chips vary.
