Happy New Year!

## Warnings

- **An unlocked device is highly recommended.** On a USB-locked device you cannot flash firmware over USB, so USB cannot help you recover if an update goes wrong.
- **Only the X4 Pro is tested.** The X4 Classic and Sticky builds compile, but we have not run them on those devices.

## About

The first release of CrossDink, a fork of CrossInk for readers with the dual-core ESP32-S3. It has CrossInk's reader, fonts and stats, plus these changes since CrossInk 1.6.0.

## Highlights

**Speed**

- The next page is drawn ahead and the next chapter laid out on the second core, so most page turns and chapter changes do not wait.
- Buttons and touches made while the reader is busy are kept, not lost.
- Starting up, waking, sleeping and opening a book take less time.

**Reading**

- **Search Book** finds a word or phrase anywhere in an EPUB, and **Zoom Image** opens a picture full screen.
- EPUBs can show their own fonts, heading sizes and indents, while the main text keeps the size you choose.
- New reader settings: Text Darkness, Ruled Lines, Character Spacing, Paragraph Indentation, and a Dark Mode Schedule.

**Library and sync**

- **Sync Server** syncs reading positions, and with a CrossPoint Sync server also reading stats and clippings.
- OPDS catalogs scroll as one list, OPDS 2 works, and a broken download can continue where it stopped.
- **Prepare Books While Charging** indexes your books while the reader sleeps on the charger (off by default).

**Make it yours**

- Run user-made apps from the SD card, even as the Home screen. Turn on Plugins in `Settings > System` first. Apps can read, change and delete files on the card, so install only apps you trust.
- Theme packs, a double press for the side buttons, and 34 more languages in `Settings > System > Device > Download Languages`.

**Battery and safety**

- X4 Pro and Sticky go into light sleep between inputs, and all readers write to the SD card less.
- If a new firmware crashes before its first screen, the reader goes back to the previous one.

Books are laid out again the first time you open them. All changes are in the [changelog](https://github.com/prokrypt/CrossDink/blob/main/CHANGELOG.md).

## Downloads

| Device | File | Status |
| --- | --- | --- |
| Xteink X4 Pro | `firmware-x4-pro-v*.bin` | Main device; tested as a debug build of the same code |
| Xteink X4 Classic | `firmware-x4-classic-v*.bin` | **Untested** |
| Seeed Studio Sticky | `firmware-sticky-v*.bin` | **Untested** |

The Xteink X3 and X4 are not supported.

## Install

- **From CrossInk or an earlier CrossDink:** copy the file for your device to the SD card, then use `Settings > System > SD Card Firmware Update`.
- **From an earlier CrossDink over Wi-Fi:** `Settings > System > Check for Updates`.
- **Over USB:** see the [installation guide](https://github.com/prokrypt/CrossDink/blob/main/docs/installation.md#command-line).

CrossDink keeps its data in `/.crossdink` and does not change CrossInk's files on the SD card.
