---
title: User Guide
nav_order: 1.5
---

# CrossDink User Guide

This guide covers day-to-day device use. For focused reference material, see [Reader Features](./reader-features.md), [Controls](./controls.md), [SD Card Fonts](./sd-card-fonts.md), [File Transfer](./webserver.md), and [Troubleshooting](./troubleshooting.md). For Dashboard and Minimal Home-screen gestures, see [Touch Navigation](./touch-navigation.md).

- [CrossDink User Guide](#crossdink-user-guide)
  - [1. Hardware Overview](#1-hardware-overview)
    - [Button Layout](#button-layout)
    - [Taking a Screenshot](#taking-a-screenshot)
  - [2. Power \& Startup](#2-power--startup)
    - [Power On / Off](#power-on--off)
    - [First Launch](#first-launch)
  - [3. Screens](#3-screens)
    - [3.1 Home Screen](#31-home-screen)
    - [3.2 Reading Mode](#32-reading-mode)
    - [3.3 Browse Files Screen](#33-browse-files-screen)
    - [3.4 Recent Books Screen](#34-recent-books-screen)
    - [3.5 File Transfer Screen](#35-file-transfer-screen)
    - [3.5.1 Calibre Wireless Transfers](#351-calibre-wireless-transfers)
    - [3.6 Settings](#36-settings)
      - [3.6.1 Display](#361-display)
      - [3.6.2 Reader](#362-reader)
      - [3.6.3 Controls](#363-controls)
      - [3.6.4 System](#364-system)
      - [3.6.5 OPDS Servers (Multiple Libraries)](#365-opds-servers-multiple-libraries)
      - [3.6.6 Web Settings (Wi-Fi + OPDS)](#366-web-settings-wi-fi--opds)
      - [3.6.7 KOReader Sync Quick Setup](#367-koreader-sync-quick-setup)
        - [Option A: CrossPoint Sync Server (`sync.crosspointreader.com`, default)](#option-a-crosspoint-sync-server-synccrosspointreadercom-default)
        - [Option B: Legacy Public KOReader Server (`sync.koreader.rocks`)](#option-b-legacy-public-koreader-server-synckoreaderrocks)
        - [Option C: Self-Hosted Server (Docker Compose)](#option-c-self-hosted-server-docker-compose)
    - [3.7 Sleep Screen](#37-sleep-screen)
      - [Cover settings](#cover-settings)
      - [Custom images](#custom-images)
    - [3.8 Boot Screen](#38-boot-screen)
    - [3.9 Custom Fonts (SD Card)](#39-custom-fonts-sd-card)
  - [4. Reading Mode](#4-reading-mode)
    - [Page Turning](#page-turning)
    - [Chapter Navigation](#chapter-navigation)
    - [Auto Page Turn](#auto-page-turn)
    - [Tilt Page Turn (X4 Classic and Sticky)](#tilt-page-turn-x4-classic-and-sticky)
    - [Touch Controls](#touch-controls)
    - [Footnote Navigation](#footnote-navigation)
    - [System Navigation](#system-navigation)
    - [Supported Languages](#supported-languages)
  - [5. Reader Menu](#5-reader-menu)
    - [5.1 Chapter Selection](#51-chapter-selection)
    - [5.2 Bookmarks](#52-bookmarks)
  - [6. Current Limitations & Roadmap](#6-current-limitations--roadmap)
  - [7. Troubleshooting Issues & Escaping Bootloop](#7-troubleshooting-issues--escaping-bootloop)

## 1. Hardware Overview

CrossDink supports many devices with various button layouts. On the X4 Classic, the front buttons will by default use the following layout from left to right, and this guide will refer to them by those names.

<table>
  <thead>
    <tr>
      <th colspan="4"><center>Default Front Button Mapping</center></th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td>Back</td>
      <td>Confirm</td>
      <td>Left</td>
      <td>Right</td>
    </tr>
  </tbody>
</table>

For devices with buttons on either side of the device, this guide may refer to the buttons as follows:

| Location       | Button Mapping     |
| -------------- | ------------------ |
| **Left Side**  | **Left**/**Up**    |
| **Right Side** | **Right**/**Down** |

Button layout can be customized in **Settings > Controls**.

### Taking a Screenshot

When the Power Button and Down button are pressed at the same time, it will take a screenshot (PNG) and save it in the folder `screenshots/`.

Alternatively, while reading a book, press the **Confirm** button to open the reader menu and select **Take screenshot**.

---

## 2. Power & Startup

### Power On / Off

By default, **press and hold the Power button for approximately half a second** to put the device to sleep or wake it. In **Settings > Controls > Power Button**, you can configure the short-press and long-press actions separately. A short press wakes the device only when **Short-press Action** is set to **Sleep/Wake** or **Wake**; otherwise, hold Power for about half a second to wake it. See [Controls](#363-controls) for details.

To reboot the device (for example after a firmware update or if it's frozen), press and release the Reset button, and then quickly press and hold the Power button for a few seconds.

### First Launch

Upon turning the device on for the first time, you will be placed on the **[Home](#31-home-screen)** screen.

> [!NOTE]
> On subsequent restarts, the firmware will automatically reopen the last book you were reading.

---

## 3. Screens

### 3.1 Home Screen

The Home screen is the main entry point to the firmware. From here you can navigate to **[Reading Mode](#4-reading-mode)** with the most recently read book, the **[Browse Files](#33-browse-files-screen)** screen, the **[Recent Books](#34-recent-books-screen)** screen, the **[File Transfer](#35-file-transfer-screen)** screen, or **[Settings](#36-settings)**.

### 3.2 Reading Mode

See [Reading Mode](#4-reading-mode) below for more information.

### 3.3 Browse Files Screen

The Browse Files screen acts as a file and folder browser. The full path to the current directory is shown at the top of the screen. File extensions are displayed alongside each filename, and directories are shown with brackets (e.g. `[folder-name]`). Hidden directories can be shown from settings.

- **Navigate List:** Use **Left** (or **Up**), or **Right** (or **Down**) to move the selection cursor up and down through folders and books. You can also long-press these buttons to scroll a full page up or down.
- **Open Selection:** Press **Confirm** to open a folder or start reading a selected book. Selecting a `.bmp` file will open the image viewer.
- **Delete Files or Folders:** Hold and release **Confirm** to open the selected file or folder action menu, then choose **Delete**. You will be given an option to either confirm or cancel. Folder deletion is limited to empty folders.
- **Book Actions:** EPUB and XTC files can also show options such as **Delete Cache**, **Mark Finished**, and **Track Reading Stats** from the same action menu. Turning tracking off for a book keeps its saved stats; it only stops new tracking for that book.

### 3.4 Recent Books Screen

The Recent Books screen lists the most recently opened books in a chronological view, displaying title and author.

### 3.5 File Transfer Screen

The File Transfer screen allows you to upload and manage files on the device.
Choose **Join a Network**, **Calibre Wireless**, or **Create Hotspot** to start
the web server for the selected mode.

See the [File Transfer guide](./webserver.md) for connection and upload details.

The web file manager can upload, download, rename, move, and delete files on the device.

The web interface also supports **WebDAV**, allowing you to mount the device as a network drive and manage files directly from your computer's file manager.

Download links for files already on the device are available in the web interface, so you can retrieve books or screenshots over Wi-Fi without connecting a cable.

A **Wi-Fi signal strength indicator** (dBm) is displayed on-screen during joined-network web server sessions.

The same screen also has **Receive File**, which receives a supported
book or image directly from another nearby CrossDink reader without joining a
Wi-Fi network. See [Nearby File Transfer](./nearby-file-transfer.md) for the
complete sender and receiver workflow.

On X4 Pro and X4 Classic, the screen also includes **USB Drive**. This exposes the reader's SD
card to a computer over USB for direct file management. See the
[USB Drive instructions](./installation.md#usb-drive) for the safe-eject and
disconnect behavior.

> [!TIP]
> Advanced users can manage files programmatically with the same HTTP endpoints
> used by the web interface. The browser interface is the supported path for
> normal file management.

### 3.5.1 Calibre Wireless Transfers

CrossDink supports sending books from Calibre using the CrossPoint Reader device plugin.

1. Download the current `crosspoint_reader` plugin ZIP from the
   [CrossPoint Reader plugin releases](https://github.com/crosspoint-reader/calibre-plugins/releases).
2. In Calibre, open **Preferences > Plugins > Load plugin from file** and select
   that ZIP. Restart Calibre if it asks you to.
3. On the device, open **File Transfer > Calibre Wireless** and join the same
   2.4 GHz Wi-Fi network as the computer.
4. Keep the Calibre Wireless screen open, then use Calibre's **Send to device**
   action. The device screen shows the transfer progress and completion notice.

### 3.6 Settings

The Settings screen groups options by purpose. The exact choices can vary by
device model and build.

#### 3.6.1 Display

- **Sleep Screen**: Which sleep screen to display when the device sleeps:
  - "Dark" - The dark CrossDink logo sleep screen
  - "Light" - The same default sleep screen, on a white background
  - "Custom" - Custom images from the SD card; see [Sleep Screen](#37-sleep-screen) below for more information
  - "Cover" (default on a new install) - The cover of the last opened book; "Dark" if there is no book or cover
  - "None" - A blank screen
  - "Cover + Custom" - The book cover image while actively reading, falls back to "Custom" behavior otherwise
  - "Page Overlay" - Uses an image to overlay on top of the current page. Best used with transparent `.png` files or black and white `.bmp` files.
  - "Reading Stats" - Recent reading stats on the sleep screen; falls back to **Minimal** while tracking is off for the device or recent book
  - "Minimal" - A minimal sleep screen
  - "Minimal Stats" - A minimal stats sleep screen on supported devices; falls back to **Minimal** while tracking is off for the device or recent book
  - "Dashboard" - A dashboard-style sleep screen based on the Dashboard theme
  - "Quick Resume" - Keeps the current content visible while sleeping

- **Sleep Screen Cover Mode**: How to display the book cover when "Cover" sleep screen is selected:
  - "Fit" (default) - Scale the image down to fit centered on the screen, padding with white borders as necessary
  - "Crop" - Scale the image down and crop as necessary to try to fill the screen (Note: this is experimental and may not work as expected)
  - "Extend" - Fit the image, then fill the empty margins by repeating the cover's edge pixels
  - "Extend Mirror" - Fit the image, then fill the empty margins by reflecting the cover's edge content

- **Sleep Screen Cover Filter**: What filter will be applied to the book cover when "Cover" sleep screen is selected:
  - "None" (default) - The cover image will be converted to a grayscale image and displayed as it is
  - "Contrast" - The image will be displayed as a black & white image without grayscale conversion
  - "Inverted" - The image will be inverted as in white & black and will be displayed without grayscale conversion

- **Quick Resume on Auto-Sleep**: Whether to enable the "Quick Resume" sleep screen when the device goes to sleep due to inactivity (System > Time to Auto-Sleep). This is useful for quickly resuming reading without waiting for the device to fully wake up and load the book. This overwrites the Sleep Screen Cover Mode when enabled.

- **Hide Battery %**: Configure where to suppress the battery percentage display in the status bar; the battery icon will still be shown:
  - "Never" (default) - Always show battery percentage
  - "In Reader" - Show battery percentage everywhere except in reading mode
  - "Always" - Always hide battery percentage

- **Hide Clock**: On devices with a real-time clock, choose whether the clock is
  shown everywhere, hidden only in the reader, or always hidden.

- **Refresh Frequency**: Set how often the screen does a full refresh while reading to reduce ghosting; options are every 1, 5, 10, 15, or 30 pages.

- **Dark Mode Schedule** (on devices with a real-time clock): Turn **Dark Mode**
  on and off at set times. Pick **Turn On At** and **Turn Off At** in local time;
  the window can cross midnight, and equal times switch nothing. A manual change
  lasts until the next set time. A change that falls during sleep is applied when
  the device wakes.

- **UI Theme**: Set which UI theme to use:
  - "Classic" - The original CrossDink theme
  - "Minimal" - A minimal theme with a large book cover
  - "Dashboard" - A dashboard-style home layout. Touch readers show the book's
    progress as a bar, with the title, author and chapter below it
  - "Lyra" - A theme with simple icons featuring your current book
  - "Lyra Extended" - Lyra, but displays 3 books instead of 1 on the **[Home Screen](#31-home-screen)**
  - "Lyra Carousel" - A carousel-based Lyra home layout
  - "RoundedRaff" - A rounded theme with additional visual styling

  Themes that show reading stats hide those stats while **Track Reading Stats** is off.

- **Recent Books View**: Choose whether the Recent Books screen uses a list or grid layout.

- **Screen Calibration**: Adjust each screen edge until the border is fully
  visible. Home, menus, popups, keyboards, themes, and the boot and sleep
  screens keep their content inside the calibrated area. **Reset to Defaults**
  restores the device's default insets.

- **Sunlight Fading Fix**: Configure whether to enable a software-fix for the issue where white X4 models may fade when used in direct sunlight:
  - "OFF" (default) - Disable the fix
  - "ON" - Enable the fix

- **Frontlight and wake schedule** (on supported devices with a frontlight and
  real-time clock): Open **Settings > Display > Frontlight**.
  - **Restore Light on Wake**: When enabled, a frontlight that was on before
    sleep is turned back on when the device wakes. If the light was off before
    sleep, a complete schedule can still decide whether it should turn on.
  - **Frontlight Schedule**: Enable the daily wake schedule, then set **Start**
    and **End** in local time. Times use one-minute increments. The schedule
    includes the Start time and excludes the End time, and it can cross
    midnight (for example, 9:00 PM to 7:00 AM). Start and End must both be set
    and different; otherwise the schedule is inactive.
  - The schedule is checked when the device boots or wakes, not continuously
    while it is already awake. Restore on Wake takes precedence when the light
    was on before sleep. Set the device's local time and UTC offset under
    **Settings > System > Device** so the schedule uses the expected clock.
    When the schedule is disabled or an endpoint is unset, the endpoint value
    is shown as `--`; saved endpoint times are retained for later re-enabling.

> [!NOTE]
> A battery charging indicator is shown on the battery icon whenever the device is actively charging.

#### 3.6.2 Reader

**Global settings and individual books:** Choices under **Settings > Reader**
are the defaults for your EPUB books. Layout choices such as font family, font
size, and margins can be saved for one book from its **Reader Options** menu.
A saved book choice takes precedence over the matching global setting; layout
choices you have not changed for that book still follow the global defaults.
For example, a book with its own font size can still pick up a later change to
your global margins. **Dark Reader Mode** and **Stable Page Numbers** remain
global even when changed from inside a book.

If a global change does not affect one EPUB, find it in **Browse Files**, open
its book actions, and choose **Reset Book Reader Settings**. This removes
that book's saved reader choices so it follows the current global defaults
again; it does not reset your other books or global settings. Older saved books
may need this reset before they can inherit individual global changes. **Delete
Book Cache** does not reset these choices.

To go the other way, open the book's reader menu and choose **Settings > Set as
Default Reader Settings**. The choices saved for this book become the global
defaults, and the book follows them from then on. Other books keep their own
saved choices.

- **Reader Font Family**: Choose the font used for reading:
  - "Lexend Deca" (default)
  - "Bitter"

- **Reader Font Size**: Adjust the text size for reading, built-in font sizes include: 10, 12, 14, and 16 pt.

- **Reader Line Spacing**: Adjust the line height as a percentage.

- **Word Spacing**: In EPUB books, choose **Normal** or one of four wider
  spacing levels between words. Open the reader menu, then select **Reader
  Options > Font Options > Word Spacing**. Changing it reflows the current
  book, so page positions may change; it is not available for TXT books.

- **Reader Screen Margin**: Controls the screen margins in Reading Mode between 5 and 40 pixels in 5-pixel increments.

- **Reader Paragraph Alignment**: Set the alignment of paragraphs; options are "Justified", "Left", "Center", "Right", or "Book's Style" (default).

- **Publisher Page Numbers**: Show page numbers supplied by the EPUB when the
  book includes them.

  Note: This reserves 5px of left margin to your screen to provide space for the page numbers. This is only noticeable if your `Left/Right` margins are set to `5`. If the page has no publisher page number, your margins may appear uneven.

- **Hyphenation**: Whether to hyphenate text in Reading Mode; options are "ON" or "OFF". Korean text wraps at spaces when "OFF"; when "ON", a Korean word may also split at a line end without drawing a hyphen.

- **Auto-fit Line Spacing**: Spreads the small gap below the last line of a full EPUB or TXT page over its lines, so the text ends at the bottom margin; options are "ON" or "OFF" (default). Page breaks stay the same. An EPUB can have its own setting in the reader menu under **Font**; for a TXT book, open the book menu with the Confirm button or hold the middle of the screen.

- **Ruled Lines**: Draws notebook-style lines under EPUB and TXT text; options are "Off", "Light", "Medium" and "Dark".

- **Reading Orientation**: Set the screen orientation for reading EPUB files:
  - "Portrait" (default) - Standard portrait orientation
  - "Landscape CW" - Landscape, rotated clockwise
  - "Portrait 180" - Portrait, upside down
  - "Landscape CCW" - Landscape, rotated counter-clockwise

- **Extra Paragraph Spacing**: Set how to handle paragraph breaks:
  - "ON" - Vertical space will be added between paragraphs in Reading Mode
  - "OFF" (default) - Paragraphs will not have vertical space added
- **Paragraph Indentation**: "Book's Style" (default), "Auto" (adds missing indents), or 0 to 5 spaces. See
  [Paragraph Indentation](./reader-features.md#paragraph-indentation)

- **Reader Dark Mode**, **Embedded Style**, **Images**, **Focus Reading**, and
  **Guide Dots** are directly available from the Reader settings. See
  [Reader Features](./reader-features.md) for their behavior, including the
  [Focus Reading](./reader-features.md#focus-reading) guide.

- **Disable Touchscreen**: Blocks touch input while a book is open, while
  leaving touch available in reader menus so you can turn it back on. To pause
  only page-turn taps and swipes, assign **Disable Page Turn Gestures** to a
  shortcut; see [Touch Controls](#touch-controls).

- **Status Bars**: Configure the status bars displayed while reading:
  - Top and bottom bars each have three left slots, one center slot, and three right slots.
  - Chapter Page Count - Show/Hide the current page in the chapter (ex: 5/25). Page count may change based on the font size and margins set.
  - Book Progress Percentage - Show/Hide the current percent progress in the book.
  - Percentage Format - Show book progress as `10%` (default), `10.1%`, or `10.12%`.
  - Progress Bar - Show/Hide a progress bar for either the book or chapter.
  - Progress Bar Thickness - Set the thickness of the progress bar
  - Title - Display the chapter or book title
  - Time Left - Display the estimated reading time left for the book or chapter
  - Session WPM / Book WPM - Display your words per minute since you opened the book, or over all your reading of it (EPUB only)
  - Battery - Show/Hide the battery indicator
  - XTC Status Bar - Show/Hide a status bar for XTC files
  - Center Status Bar - Under **Options**, draw the bar's items as one centered
    row joined by the chosen **Separator** (bullet, dash, pipe, or middle dot);
    when the row does not fit, the widest items are trimmed first. Set per bar
    on the device and in web settings.
  - Separator - A bar that is not centered can draw the same glyphs between
    neighboring left items and neighboring right items, or none (**Off**, the
    default). Centered and aligned bars remember their own choice.

On touchscreen readers, when **Tap to Hide Status Bar** is enabled (the default
in **Settings > Controls > Taps & Gestures**), tap the status-bar area while
reading to show or hide the entire status bar for the current reading session.
This tap is unavailable while **Disable Touchscreen** is on. The quick
toggle does not change the page layout or page breaks; tap the same status-bar
region again to restore a hidden bar. Use **Status Bars** to choose
which status-bar items are shown.

#### 3.6.3 Controls

- **Power Button**: Configure short-press and long-press actions independently. On supported devices, you can also configure the **Power + Up** shortcut.

- **Front Buttons** (button-only devices): Configure front-button remapping,
  orientation awareness, and the reader-only **Long-Press Left**, **Long-Press
  Right**, **Long-Press Back**, and **Long-Press Menu** actions.

- **Side Buttons**: Configure side-button layout, orientation awareness, the short, long, and double press of each button, and the long-press and double-press times. See [Side Button Double Press and Timing](./controls.md#side-button-double-press-and-timing).

- **Side Button Layout (reader)**: Swap the order of the up and down buttons from "Prev/Next" (default) to "Next/Prev" or "Next/Next". You can also disable them entirely. This change is only in effect when reading.

- **Long-Press Left / Long-Press Right**: Choose what holding each front page-turn button does while reading, from the same actions as the side buttons (for example chapter skip, font size, rotation, Quick Actions, or Quick Lock). A button with no long-press action turns the page on the press. See [Front Button Long-press Actions](./controls.md#front-button-long-press-actions).

- **Side Button Long-press Action**: Set whether long-pressing side buttons does nothing, skips chapters, changes font size, or changes orientation.

- **Short-press Action / Long-press Action**: Choose what a short press or a hold of about 0.4 seconds does. Available actions include:
  - "Ignore" (default short-press action) - Do nothing for this press length
  - "Sleep/Wake" (default long-press action) - Put the awake device to sleep; when selected as **Short-press Action**, also allow a short press to wake it
  - "Sleep" - Put the awake device to sleep without enabling short-press wake
  - "Wake" - When selected as **Short-press Action**, allow a short press to wake the device; does nothing while the device is awake
  - "Page Turn" - Turn to the next page while reading
  - "Toggle Bookmark", "Reading Stats", "Mark Finished", "Refresh", "Change Font", "Guide Dots", "Focus Reading", "Auto Page Turn", "Sync Progress", "File Transfer", "Calibre Wireless", "Join a Network", "Create Hotspot", "Screenshot", "Dark Mode", "Browse Files", or "Save Clipping" - Run the matching action
  - "Footnotes" - A short press in reading mode opens the footnotes submenu; if only one footnote is present on the page, the referenced page is opened directly. The short press on the power button can be used to select the footnote in the submenu, and to go back to the original page after finish reading the footnote (like the back button).

- **Quick-return from Footnotes**: This setting appears under **Settings > Controls > Power Button** after you assign **Footnotes** to the short- or long-press Power action, or to the long-press Back or Menu action. When enabled, a short Power press returns from a footnote page to the original reading page.

- **Taps & Gestures** (touchscreen devices): Configure the touch interactions
  available while reading from **Settings > Controls > Taps & Gestures**. The
  submenu includes:
  - **Next Page** and **Previous Page**: Choose which taps and swipes advance or
    go back one page. Each direction can be set to **Tap & Swipe** (default),
    **Tap Only**, **Swipe Only**, **Inverted Tap**, or **Disabled** independently.
  - **Pinch to Resize Font** (multi-touch devices): Enable or disable changing
    the font size with a two-finger pinch in EPUB and TXT readers.
  - **Two-finger Screen Rotation** (multi-touch devices): Enable or disable
    twisting two fingers to rotate the reading orientation in EPUB and TXT
    readers.
  - **Tap to Hide Status Bar**: Enable or disable tapping the visible status-bar
    area to show or hide it for the current reading session.
  - **Two-finger Swipe** (multi-touch devices): Assign an action to each
    two-finger swipe direction. The available actions depend on the device and
    reader format.
    The submenu is not shown on devices without a touchscreen, and the
    multi-touch entries appear only when the hardware supports them. See [Touch
    Controls](#touch-controls) for the gesture details.

#### 3.6.4 System

- **Time to Auto-Sleep**: Set the duration of inactivity before the device automatically goes to sleep. Values are in minutes, with a "Never" option at the end of the range.

- **Custom Boot Screen**: Enable or disable custom boot screens (enabled by
  default). When disabled, CrossDink uses the standard logo on cold boot and keeps the current sleep
  screen visible on power-button wake, even if a custom image or boot-screen
  folder is configured. Disabling this does not remove the selected image or
  the folders; turn it back on to use them again.

- **Device**: Set the device name and time-to-sleep timeout. Devices with a
  real-time clock also expose clock format, UTC offset, and a sync action.

- **About**: Open **Settings → System → About** for the detected device profile,
  firmware/source revision, chip and display details, available input/sensors,
  SD transport/capacity, and memory diagnostics. Buttons or swipes scroll the
  pages; Back returns to Settings. Runtime figures are captured when the screen
  opens; reopen it for a new snapshot. See [Troubleshooting](./troubleshooting.md#device-information).

- **Files & Cache**: Configure hidden files, file extensions, file-browser view,
  finished-book behavior, and clear the reading cache.

- **Reading Stats**: Turn device-wide stats tracking on or off, configure
  idle-time filtering, and access all-time stats backup/reset actions. Turning
  tracking off pauses new per-book and all-time stats but keeps the history
  and Time Left pace estimates already saved on the device. Stats entries and
  recorded-stat displays in menus and themes are hidden while tracking is off;
  the Dashboard can still show a saved Time Left estimate. Turn tracking back
  on to see the saved history and resume recording. Time and pages from the off
  period are not added later. See [Reader Features](./reader-features.md#turn-tracking-on-or-off)
  for per-book controls.

- **Prepare Books While Charging**: Choose a folder, or Off (the default).
  While the reader is asleep and plugged in, it indexes the book you are
  reading, your recent books, and the EPUBs in that folder and its subfolders.
  See [EPUB Indexing](./epub-indexing.md#prepare-books-while-charging).

- **Wi-Fi Networks**: Connect to Wi-Fi networks for file transfers and firmware updates.

- **KOReader Sync**: Options for setting up KOReader for syncing book progress. **Smart sync** is the default for new configurations and auto-resolves simple push/pull decisions. Existing credential files retain **Ask every time** when migrated; you can switch Manual Sync Behavior at any time if you prefer manual confirmation. **Auto Sync** (Disabled / At open / At close / Both) syncs in the background, always as Smart sync: At close pushes your position when the book closes; At open fetches the remote position and asks before jumping to it when it is further on.

- **OPDS Servers**: Manage one or more OPDS [(Open Publication Distribution System)](https://en.wikipedia.org/wiki/Open_Publication_Distribution_System) libraries for browsing and downloading books. See [OPDS Servers (Multiple Libraries)](#365-opds-servers-multiple-libraries) below.

- **Check for Updates** and **SD Firmware Update**: Check for firmware updates
  over Wi-Fi or install a `firmware.bin` placed on the SD card.

- **Language**: Set the UI language. English is built in. The other 27
  languages (Spanish, French, German, Czech, Brazilian Portuguese, Russian,
  Swedish, Romanian, Catalan, Ukrainian, Belarusian, Italian, Polish, Finnish,
  Danish, Dutch, Turkish, Kazakh, Hungarian, Lithuanian, Slovenian, Valencian,
  Hebrew, Vietnamese, Slovak, Portuguese (Portugal), and Arabic) install over
  Wi-Fi from **Settings > System > Device > Download Languages**, or from YAML
  files copied to `/.crossdink/languages/`. See
  [Internationalization](./i18n.md#downloading-languages).

#### 3.6.5 OPDS Servers (Multiple Libraries)

CrossDink supports saving multiple OPDS servers and switching between them when browsing catalogs.

1. Open **Settings -> System -> OPDS Servers**.

2. Select **Add Server** to create a new entry, or select an existing server to edit it.

3. Configure these fields:
   - **Server Name**: Optional display name (for example, "Home Calibre" or "Public Catalog").

   - **OPDS Server URL**: Full catalog root URL (for Calibre Content Server, usually ends with `/opds`).

   - **Username / Password**: Optional credentials for authenticated servers.

4. Use **Delete Server** inside a server entry to remove it.

Behavior notes:

- You can store up to 8 OPDS servers.
- OPDS authentication supports HTTP Basic auth. If you use Calibre Content Server with authentication enabled, set it to Basic (not Digest).
- Catalogs may use Atom or OPDS 2 JSON. JSON navigation, groups, facets, search, pagination and indirect EPUB links are supported; purchase and LCP-licensed books are listed as not supported. OAuth sign-in is not included.

You can also manage OPDS servers from the web interface while in File Transfer mode:

1. Connect to the device web UI.
2. Open `http://<device-ip>/settings`.
3. Use the **OPDS Servers** card to add, edit, or delete entries.

For web-based Wi-Fi network management, see [File Transfer](./webserver.md).

#### 3.6.6 Web Settings (Wi-Fi + OPDS)

While in **File Transfer** mode, the web settings page includes management cards for both **Wi-Fi Networks** and **OPDS Servers**.

1. On device: open **File Transfer** and connect through **Join a Network** or **Create Hotspot**.
2. In a browser, open `http://<device-ip>/settings` or `http://crosspoint.local/settings`.
3. In **Wi-Fi Networks**, add, edit, or delete saved network entries (SSID + optional password).
4. In **OPDS Servers**, add, edit, or delete OPDS catalogs.

Behavior notes:

- Passwords are never shown back in the web UI after saving.
- Leaving Password blank while editing keeps the existing saved password unchanged.
- The web UI can save hidden-network SSIDs, but connecting to hidden networks still depends on the device-side Wi-Fi connection flow.

#### 3.6.7 KOReader Sync Quick Setup

CrossDink can sync reading progress with KOReader-compatible sync servers.
It also interoperates with KOReader apps/devices when they use the same server and credentials.

**Server Type** controls optional progress fields, independently of the server URL:

- **CrossPoint**: standard KOReader sync plus rich book positions, including self-hosted CrossPoint servers.
- **KOSync**: standard progress without rich positions or extended metadata. Use this for `sync.koreader.rocks` and standard KOSync servers.
- **Other**: rich positions plus ISBN, ASIN, series, and series number for custom servers that accept these fields. Book metadata is only sent when **Send Metadata** is on.

Upgrades preserve the previous behavior: the default hosted server uses CrossPoint; existing custom URLs use KOSync. Choose the matching type after changing the URL. Stats and clippings still require separately detected server support and their own opt-in.

Percentage-only positions from compatible servers are supported as an approximate position in the local book, including optimized EPUBs. XPath positions still use the source-document map.

**Custom Header 1/2** accept `Header-Name: value` for authentication proxies, such as Cloudflare Access. Values are masked in settings and obfuscated on the SD card like passwords. Clear a row to remove it. In the web portal, replace the masked value with the complete header when editing. HTTP framing headers and built-in sync authentication headers cannot be overridden.


**Over USB**: a computer that signs in to the sync server itself can sync reading positions through the cable, without Wi-Fi on the reader and without the reader's password. Keep the reader on Home or in an EPUB; an open book is saved, closed for the sync and reopened. Reading stats and clippings still sync over Wi-Fi only.

##### Option A: CrossPoint Sync Server (`sync.crosspointreader.com`, default)

When **Sync Server URL** is left empty, CrossDink uses the free CrossPoint sync server at `https://sync.crosspointreader.com`. It speaks the standard KOReader sync protocol (so KOReader apps can use it too) and additionally stores an exact spine/page position for lossless CrossDink-to-CrossDink sync.

1. On each CrossDink device:
   - Go to **Settings -> System -> KOReader Sync**.

   - Set **Username** and **Password** (enter the plain password; CrossDink computes MD5 internally, and use the same values on all devices).

   - Leave **Sync Server URL** empty (or set it to `https://sync.crosspointreader.com`).

   - On the first device, run **Sign Up** once to create the account directly from the device. On every other device, just run **Authenticate**.

Accounts are per server. Existing `sync.koreader.rocks` credentials do not exist on the CrossPoint server; either sign up again with the same username/password or use Option B to keep using the legacy server.

##### Option B: Legacy Public KOReader Server (`sync.koreader.rocks`)

Use this if you already sync KOReader devices against the official public server.

1. On each CrossDink device:
   - Go to **Settings -> System -> KOReader Sync**.

   - Set **Sync Server URL** to `https://sync.koreader.rocks` (required; an empty URL now points at the CrossPoint server instead).

   - Set **Username** and **Password** to your existing KOReader Sync credentials.

   - Run **Authenticate**.

2. If you do not have an account yet, run **Sign Up** on the device, or register once with curl:

```bash
USERNAME="user"
PASSWORD="pass"
PASSWORD_MD5="$(printf '%s' "$PASSWORD" | openssl md5 | awk '{print $2}')"

curl -i "https://sync.koreader.rocks/users/create" \
  -H "Accept: application/vnd.koreader.v1+json" \
  -H "Content-Type: application/json" \
  --data "{\"username\":\"$USERNAME\",\"password\":\"$PASSWORD_MD5\"}"
```

When this returns `HTTP 402` with `{"code":2002,"message":"Username is already registered."}`, pick a different username or use that existing account.

##### Option C: Self-Hosted Server (Docker Compose)

1. Start a sync server:

```bash
mkdir -p kosync-quickstart
cd kosync-quickstart

cat > compose.yaml <<'YAML'
services:
  kosync:
    image: koreader/kosync:latest
    ports:
      - "7200:7200"
      - "17200:17200"
    volumes:
      - ./data/redis:/var/lib/redis
    environment:
      - ENABLE_USER_REGISTRATION=true
    restart: unless-stopped
YAML

# Docker
docker compose up -d

# Podman (alternative)
podman compose up -d
```

> [!NOTE]
> `ENABLE_USER_REGISTRATION=true` is convenient for first setup. After creating your users, set it to `false` (or remove it) to avoid unexpected registrations.

2. Verify the server:

```bash
curl -H "Accept: application/vnd.koreader.v1+json" "http://<server-ip>:17200/healthcheck"
# Expected: {"state":"OK"}
```

3. Register a user once.
   CrossDink authenticates against KOReader Sync (`koreader/kosync`) using an MD5 key, so register using the MD5 of your password:

> [!WARNING]
> Sending a reusable MD5-derived password over plain HTTP is insecure.
> Create unique sync-only credentials and do not reuse main account passwords.
> Prefer `https://<server-ip>:7200` whenever traffic leaves a fully trusted LAN or when using untrusted networks.
> Use `curl -k` only for self-signed certificate testing.

```bash
USERNAME="user"
PASSWORD="pass"
PASSWORD_MD5="$(printf '%s' "$PASSWORD" | openssl md5 | awk '{print $2}')"

curl -i "http://<server-ip>:17200/users/create" \
  -H "Accept: application/vnd.koreader.v1+json" \
  -H "Content-Type: application/json" \
  --data "{\"username\":\"$USERNAME\",\"password\":\"$PASSWORD_MD5\"}"
```

If this returns `HTTP 402` with `{"code":2002,"message":"Username is already registered."}`, the account already exists.

4. On each device:
   - Go to **Settings -> System -> KOReader Sync**.

   - Set **Username** and **Password** (enter the plain password; CrossDink computes MD5 internally, and use the same values on all devices).

   - Set **Sync Server URL** to `http://<server-ip>:17200`.

   - Run **Authenticate**.

If you use the HTTPS listener, use `https://<server-ip>:7200` (`curl -k` only for self-signed certificate testing).

##### Syncing While Reading

Once any of the options above is set up, press **Confirm** while reading to open the reader menu, then select **Sync Progress**. Alternatively, set **Settings -> Controls -> Long-press Menu** to **KOSync** and hold Confirm to launch sync directly.

- With **Manual Sync Behavior** set to **Ask every time**, choose **Apply Remote** to jump to remote progress or **Upload Local** to push current progress.
- With **Manual Sync Behavior** set to **Smart sync**, CrossDink auto-resolves simple cases: upload when no remote progress exists, confirm and leave both unchanged when local and remote progress are already synchronized, upload when local progress is further ahead, or apply remote when remote progress is further ahead.

### 3.7 Sleep Screen

The **Sleep Screen** setting controls what is displayed when the device goes to sleep:

| Mode               | Behavior                                                                                                                                               |
| ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| **Dark**           | The CrossDink logo on a dark background.                                                                                                                |
| **Light**          | The CrossDink logo on a white background.                                                                                                               |
| **Custom**         | A custom image from the SD card (see below). Falls back to **Dark** if no custom image is found.                                                       |
| **Cover**          | The cover of the last opened book. Falls back to **Dark** if there is no book or it has no cover.                                                      |
| **Cover + Custom** | The cover of the currently open book, shown only while actively reading. Falls back to **Custom** behavior when not reading.                           |
| **Page Overlay**   | Keeps the current reader page visible and draws a sleep wallpaper over it. If no wallpaper is available, the page remains visible while reading.       |
| **Minimal**        | A compact sleep screen based on the Minimal home layout.                                                                                               |
| **Minimal Stats**  | A compact sleep screen with recent reading stats, on supported devices; falls back to **Minimal** while tracking is off for the device or recent book. |
| **None**           | A blank screen.                                                                                                                                        |

#### Cover settings

When using **Cover** or **Cover + Custom**, two additional settings apply:

- **Sleep Screen Cover Mode**: **Fit** (scale to fit, white borders), **Crop** (scale and crop to fill the screen), **Extend** (fit, then repeat the edge pixels into the margins), or **Extend Mirror** (fit, then reflect the edges into the margins).
- **Sleep Screen Cover Filter**: **None** (grayscale), **Contrast** (black & white), or **Inverted** (inverted black & white).

#### Custom images

To use custom sleep images, set the sleep screen mode to **Custom**, **Cover + Custom**, or **Page Overlay**, then place images on the SD card:

- **Multiple Images (recommended):** Create a `.sleep` directory in the root of the SD card and place any number of `.bmp` images inside. In **Page Overlay** mode, `.png` images are also supported. One image will be randomly selected each time the device sleeps. (A directory named `sleep` is also accepted as a fallback.)
- **Single Image:** Place a file named `sleep.bmp` in the root directory. In **Page Overlay** mode, `sleep.png` is also supported. These files are used as fallbacks if no valid image is found in the `.sleep`/`sleep` directory.

In **Page Overlay** mode, white BMP pixels and transparent PNG pixels let the current reader page show through; the remaining wallpaper pixels are drawn over the page. PNG wallpapers are supported only in this mode.

> [!TIP]
> For best results:
>
> - Use uncompressed BMP files with 24-bit color depth
> - X4 Pro, X4 Classic and Sticky: Use a resolution of 480x800 pixels to match the device's screen resolution.

> [!TIP]
> You can set an image as the sleep screen cover directly from the BMP image viewer in the **[Browse Files](#33-browse-files-screen)** screen.

---

### 3.8 Boot Screen

The **Custom Boot Screen** toggle is in **Settings -> System** and is enabled by
default. When it is on, you can replace the default CrossDink logo shown during
a cold boot with BMP images stored on the SD card. A configured custom boot
screen is also shown after a power-button wake. This is separate from the
sleep screen.

CrossDink supports two ways to choose a custom boot screen:

- **One fixed image:** In **[Browse Files](#33-browse-files-screen)**, open a
  BMP image from any folder, open its context menu, and choose **Set Boot
  Screen**. This selected image always takes priority over a boot-screen
  folder. To stop using it, open the same image and choose **Clear Boot Screen**.

- **Rotating images:** Create a `/.bootscreen` folder in the root of the SD card
  and place BMP files directly inside it. CrossDink randomly selects an image
  each time it starts and avoids recently used images where possible. A
  `/bootscreen` folder is also supported. Folder names are case-insensitive; if
  both folders exist, `/.bootscreen` takes priority.

CrossDink caches folder contents for faster startup. If you add BMP files
directly to an already-used folder while the device is off, the new files may
not be selected until the index is rebuilt. Upload them through the **File
Transfer** web file manager or **Nearby File Transfer** to invalidate the
index automatically.

The selection and fallback order is:

1. A selected BMP set with **Set Boot Screen**.
2. A usable BMP selected from the active root-level boot-screen folder.
3. The standard CrossDink logo.

On a cold boot, if a selected image or the active folder is missing, unreadable,
empty, or contains no usable BMP, CrossDink falls back to the next option in the
order above. If both folder names exist, `/.bootscreen` masks `/bootscreen`
even when the hidden folder is empty or unusable; remove or rename it to use
`/bootscreen` instead.

On a power-button wake, an existing selected BMP or boot-screen folder (even
an empty or unusable folder) runs the boot-screen flow and then falls back to
the standard logo if no image can be shown. If the selected file was removed
and no boot-screen folder exists, the wake is splashless and keeps the current
sleep screen visible. With no selected image or boot-screen folder, a
power-button wake is also splashless.

> [!TIP]
> Use an uncompressed BMP at your device's screen resolution for the best result: 480x800 pixels on the X4 Pro, X4 Classic and Sticky. Images with other dimensions are centered and scaled down as needed.

---

### 3.9 Custom Fonts (SD Card)

CrossDink supports loading additional fonts from the SD card, extending beyond the built-in Lexend Deca and Bitter families. Custom fonts can include extended Unicode coverage, enabling CJK (Chinese, Japanese, Korean) and other scripts.

There are three ways to install fonts:

1. **Manual SD card copy (recommended):** Download font files from [Inky](https://inky.crossink.dev/#downloads) and copy them to `/.fonts/` (preferred) or `/fonts/` on your SD card.
2. **Download from device:** Go to **Settings -> Reader -> Font Options -> Manage Fonts**, browse the available font families, and select one to download over Wi-Fi. Note that downloading over Wi-Fi can be unstable. If you experience download errors, please use one of the alternate methods.
3. **Upload via web interface:** While in **File Transfer** mode, open the web UI in a browser and navigate to the **Fonts** tab to upload `.cpfont` files. For supported devices, `.ttf` font files can also be uploaded.

Once installed, custom fonts appear in **Settings -> Reader -> Font Options -> Font Family** alongside the built-in fonts.

See [SD Card Fonts](./sd-card-fonts.md) for full installation details and SD card folder structure.

---

## 4. Reading Mode

Once you have opened a book, the button layout changes to facilitate reading.

### Page Turning

| Action            | Buttons                       |
| ----------------- | ----------------------------- |
| **Previous Page** | Press **Left** _or_ **Up**    |
| **Next Page**     | Press **Right** _or_ **Down** |

The role of the side buttons can be swapped in **Settings > Controls > Side Buttons**.

If the **Short-press Action** setting is set to "Page Turn", you can also turn to the next page by briefly pressing the Power button.

### Chapter Navigation

- **Next Chapter:** Press and **hold** the **Right** (or **Down**) button briefly, then release.
- **Previous Chapter:** Press and **hold** the **Left** (or **Up**) button briefly, then release.

Chapter skip is a **Long-Press Left / Long-Press Right** action in **Settings > Controls > Front Buttons**; choose another action, or none, to avoid changing chapters by mistake.

### Auto Page Turn

Auto Page Turn automatically advances pages at a set interval, useful for hands-free reading. This feature can be enabled and configured from the **[Reader Menu](#5-reader-menu)** while reading an EPUB.

### Tilt Page Turn (X4 Classic and Sticky)

On the **Xteink X4 Classic** and **Sticky**, the gyroscope can be used to turn pages by tilting the device. This feature and its left-right or forward-back direction are available in **Settings -> Controls**. Turn on **Tilt: Next Page Only** to make a tilt in either direction turn to the next page. The tilt rows are hidden while the motion sensor is unavailable.

### Touch Controls

On supported touchscreen devices, **Next Page** and **Previous Page**, in
**Settings > Controls > Taps & Gestures**, are
configured independently and both default to **Tap & Swipe**:

| Option           | Taps                             | Swipes   |
| ---------------- | -------------------------------- | -------- |
| **Tap & Swipe**  | Enabled                          | Enabled  |
| **Tap Only**     | Enabled                          | Disabled |
| **Swipe Only**   | Disabled                         | Enabled  |
| **Inverted Tap** | Enabled, with reversed tap zones | Disabled |
| **Disabled**     | Disabled                         | Disabled |

Swipe left for the next page when **Next Page** allows swipes, or swipe right
for the previous page when **Previous Page** allows swipes. When both directions
allow taps, the normal zones are the left third for the previous page and the
right two-thirds for the next page. If either of those settings is **Inverted
Tap**, the shared zones become the left two-thirds for the next page and the
right third for the previous page. If only one direction allows taps, taps
across the page turn in that direction. The top and bottom gesture bands are
reserved for vertical gestures, so taps in those bands do not turn pages.

For **EPUB readers**, vertical gestures depend on the device:

- On **Sticky**, swipe up to open the reader menu. Swipe down to open the
  reader-details/frontlight panel; use that panel's header to return Home.
- On **X4 Pro**, swipe up to open the reader menu and swipe down to open the
  frontlight panel. The capacitive Home key returns Home on a short press and
  opens the reader menu on a long press by default. Configure these actions, or
  disable the key while reading, in **Settings > Controls > Home Button**.
- On other touchscreen devices, swipe down to open the reader menu and swipe up
  to return Home.

**XTC** and **TXT** readers use narrower, format-specific vertical routing. For
example, Sticky TXT has the down-swipe reader-details/frontlight panel but no
swipe-to-menu or swipe-to-Home action; on X4 Pro, XTC keeps the swipe-up reader
menu while its down-swipe frontlight panel is top-edge only, and TXT has no
swipe-to-menu action. These vertical gestures are separate from the page-turn
settings above.

Choose **Disabled** in **Next Page** or **Previous Page** to stop touch page
turns in that direction without disabling the touchscreen's vertical reader-menu
or frontlight gestures. The **Disable Page Turn Gestures** shortcut (Power
button, chords, long-press menus, Quick Actions, or a two-finger swipe) pauses
page-turn taps and swipes in both directions without changing those saved
choices; the rows show **Disabled** while it is on. **Disable Touchscreen**
prevents screen-touch input while a book is open but keeps it available in
reader menus. For the different touch selection gestures used by [dictionary
lookup](./dictionary.md#looking-up-a-word) and [clippings](./reader-features.md#clippings-and-highlights), see those feature guides.

In an EPUB, a picture on the page opens full screen for a closer look. Hold it
for one second on a touchscreen, or hold Menu while **Long-Press Menu** is set
to **Ignore**. **Zoom Image** also comes first under **More** in the reader menu
on such a page, and can be assigned to Quick Actions, the long-press menus or a
two-finger swipe; these open the largest picture on the page.

- **Touch** – Tap to step through 2x, 3x, 4x and back to the whole picture. Drag
  to pan, or pinch on devices with multi-touch support. Press Back, or swipe
  from the left edge while the whole picture shows, to return to the book.
- **Buttons** – The picture opens at 2x. Confirm steps through 3x, 4x and the
  whole picture, the other buttons pan, and Back returns to the book.

While the picture moves it is drawn quickly in black and white; when it rests,
it is drawn again in full detail. Small ornaments and inline pictures keep the
usual reader controls.

On devices with multi-touch support, you can also assign actions to two-finger
swipes from **Settings > Controls > Taps & Gestures > Two-finger Swipe**. Set an
action for **Swipe Up**, **Swipe Down**, **Swipe Left**, or **Swipe Right**, then
move two fingers together in that direction while reading. Available actions
are **Not Set**, **Increase Brightness**, **Decrease Brightness**, **Increase
Warmth**, **Decrease Warmth**, **Select Chapter**, **Search Book**, **Zoom Image**, **Next Chapter**, **Previous Chapter**, **Increase
Font Size**, **Decrease Font Size**, and **Disable Page Turn Gestures**. Brightness and warmth options appear
only when the hardware supports them; Select Chapter opens the chapter list in EPUB and XTC books, Next/Previous Chapter apply to EPUBs, and font
size options apply to EPUB and TXT books. Each direction starts as **Not Set**,
and each action can be assigned to only one direction; choosing it again moves
it to the new direction. On image-based XTC books, Next/Previous Chapter and font-size actions
are consumed but cannot change the pre-rendered pages. See [Two-finger Swipe
Actions](./controls.md#two-finger-swipe-actions) for the complete list and
reader-specific limitations.

On supported multi-touch devices, enable **Pinch to Resize Font** in the same
menu, then move two fingers apart to increase the font or together to decrease
it. Each completed pinch changes one available font-size step. Pinch resizing
works in EPUB and TXT readers; XTC pages are pre-rendered and cannot be
resized. Pinch input is unavailable while **Disable Touchscreen** is on.

### Search in a Book

In an EPUB, choose **Search Book** under **More** in the reader menu, type a word
or phrase and confirm. It can also be assigned to Quick Actions, the long-press
menus, the **Up + Down Combo** or a two-finger swipe. The search ignores case and
finds whole words. Put `*` where any run of letters may stand (`rab*` finds
"rabbit" and "rabbits") and `^` for exactly one letter.

A bar shows how far the search is; press Back to stop it. The list then shows
each match with the words around it, its chapter and its place in the book, up to
200 matches. Choose one to open its page with the words outlined:

| | Buttons | Touch |
| --- | --- | --- |
| Next / previous match | Right or Down / Left or Up | the page-turn taps and swipes |
| Back to the list | Back | swipe from the left edge, or tap **Back** in the status bar |
| Keep reading here | Confirm | the reader menu gesture, or tap **Stay Here** in the status bar |

Until you choose **Stay Here**, your reading position stays where you opened the
search: Back from the list returns to that page, and closing the book or letting
the device sleep keeps it. The status bar names these controls while a match is
shown, if it has a text line and is not hidden. The buttons do only what the table
says while a match is shown: long-press and double-press shortcuts, such as holding
Back to go Home, work again after **Stay Here**.

Letters with accents and Greek, Cyrillic, Hebrew and Arabic letters are part of a
word, so `caf` does not find "café" (`caf*` does). Upper and lower case count as the
same letter only for A to Z: type `étude` to find "étude".

### Slider Controls

For sliders with five-unit increments in the Reader Menu and Settings, tapping
the slider track rounds the selected value to the nearest multiple of five.

### Footnote Navigation

When reading an EPUB that contains footnotes, you can navigate to the footnote text by selecting the footnote reference in the book. From the footnote, you can return to your original reading position.

After following an in-book link to a full chapter, sleeping or closing the book reopens on the last page read. Back retains the three most recent link origins across reopening and KOReader sync. If you close a transient footnote preview, the book resumes on the page that opened that preview, with any earlier link origins still available through Back.

### System Navigation

- **Return to Home:** Press the **Back** button to close the book and return to the **[Home](#31-home-screen)** screen.
- **Return to Browse Files:** Press and hold the **Back** button to close the book and return to the **[Browse Files](#33-browse-files-screen)** screen.
- **Reader Menu:** Press **Confirm** to open the **[Reader Menu](#5-reader-menu)**, which includes chapter navigation, reading options, and more.

### Supported Languages

CrossDink renders text using the following Unicode character blocks, enabling support for a wide range of languages:

- **Latin Script (Basic, Supplement, Extended-A/B):** Covers English, German, French, Spanish, Portuguese, Italian, Dutch, Swedish, Norwegian, Danish, Finnish, Polish, Czech, Hungarian, Romanian, Slovak, Slovenian, Turkish, Catalan, and others.
- **Cyrillic Script (Standard and Extended):** Covers Russian, Ukrainian, Belarusian, Bulgarian, Serbian, Macedonian, Kazakh, Kyrgyz, Mongolian, and others.
- **Vietnamese:** Supported via extended Latin glyph coverage in the built-in reader fonts.

What is not supported with built-in reader fonts: Chinese, Japanese, Korean, Arabic, Greek, Hebrew, and Farsi. However, **CJK, Hebrew, Greek, and other extended scripts can be enabled by installing custom SD card fonts** — see [Custom Fonts (SD Card)](#38-custom-fonts-sd-card).

---

## 5. Reader Menu

Press **Confirm** while reading to open the Reader Menu. From here you can access reading utilities and navigation options without leaving the book.

Available options include:

- **Zoom Image** – Open the largest picture on the page full screen; shown only when the page has one.
- **Select Chapter** – Open the table of contents to jump to a specific chapter (see [Chapter Selection](#51-chapter-selection) below).
- **Search Book** – Find a word or phrase anywhere in the book (see [Search in a Book](#search-in-a-book) below).
- **Footnotes** – Navigate to the footnotes for the current section _(only shown in books that contain footnotes)_.
- **Reader Options** – Open reader-specific options without leaving the book.
- **Controls** – Open reader control options without leaving the book.
- **Reading Orientation** – Cycle through screen orientations without leaving the reader.
- **Auto Turn Interval** – Configure automatic page turns for hands-free reading.
- **Go to %** – Jump to a specific position in the book by percentage (EPUB and XTC).
- **Add Bookmark / Remove Bookmark** – Toggle a bookmark on the current page.
- **View Bookmarks / Delete Bookmarks** – Manage existing bookmarks when the book has bookmarks.
- **Take screenshot** – Save a screenshot of the current page to the `screenshots/` folder.
- **Show page as QR** – Display a QR code encoding the current reading position.
- **Delete Book Cache** – Clear the cached layout data for the current book, forcing a re-index on next open.
- **Sync Progress** – Push or pull reading progress with a KOReader sync server (see [KOReader Sync Quick Setup](#367-koreader-sync-quick-setup)).
- **Reading Stats** – Open the current book's reading stats on supported devices
  when tracking is enabled for both the device and this book. Use the Reader
  Menu's **Settings** tab in EPUB, or the Reader Menu in XTC, to pause or resume
  tracking for this book; saved stats are kept while paused.
- **Mark Finished / Mark Unfinished** – Toggle whether the current book is marked as finished.
- **Look Up Word / Lookup History** – Select words on the page and revisit recent per-book lookups when a dictionary is active.
- **Book Dictionary** – Choose a per-book dictionary override from the reader menu's settings tab.

Press **Back** at any time to close the menu and return to your current page.

### 5.1 Chapter Selection

Accessible by selecting **Chapters** from the Reader Menu.

1. Use **Left** (or **Up**), or **Right** (or **Down**) to highlight the desired chapter.
2. Press **Confirm** to jump to that chapter.
3. _Alternatively, press **Back** to cancel and return to your current page._

---

### 5.2 Bookmarks

Bookmarks can be created to quickly save and restore your place in a book.

To create a bookmark, hold **Confirm** for 1 second while inside a book. A popup will appear letting you know a bookmark was created. The popup message will automatically disappear in a couple of seconds.

To open bookmarks, press **Confirm** while inside a book. Then navigate to the **Bookmarks** menu. Bookmarks can be opened by navigating to them and pressing **Confirm**, which will redirect you to that place in the book. You can delete bookmarks by holding **Confirm** for 1 second, and then pressing **Confirm** again to confirm deletion, or **Back** to cancel.

Bookmarks are stored as per-book `.bin` files in the `.crossdink/bookmarks` folder.

### 5.3 Dictionary

Dictionary lookup supports word selection, recent per-book history, chained lookups from definitions, and per-book dictionary overrides. See the [Dictionary guide](./dictionary.md) for installation and preparation instructions.

## 6. Current Limitations & Roadmap

Please note that this firmware is currently in active development. The following features are **not yet supported** but are planned for future updates:

- **Cover Images:** Large cover images embedded into EPUB can take several
  seconds to convert for the sleep screen and home-screen thumbnail. Use the
  built-in [EPUB optimization](./webserver.md#epub-optimization) before upload
  if a book is slow or memory-sensitive.
- **Unsupported Image Formats:** Most JPG, PNG and non-interlaced GIF images in EPUBs render correctly (animated GIFs show their first frame). Interlaced GIFs are not supported and fall back to an `[Image]` placeholder. A progressive JPEG appears coarse at first and in full detail from the next time its page is drawn.

---

## 7. Troubleshooting Issues & Escaping Bootloop

If an issue or crash is encountered while using CrossDink, feel free to raise an issue ticket and attach the logs.

**Crash reports on SD card:** After a crash, CrossDink automatically saves a crash report to the SD card (no USB connection needed). Check the root of the SD card for a crash log file and include it with any bug report.

**Debug log across sleep:** Bug reports carry the log since the last deep sleep. For a problem that spans several sleeps, turn on **Settings → System → Files & Cache → Save Debug Log Before Sleep** (off by default): each deep sleep then appends the log to `crossdink-debug.log` in the root of the SD card, up to 1 MB plus one older file, `crossdink-debug.old.log`. Unlike a bug report it is not cleaned up, so read it before sharing: it can hold book titles, paths and network names.

**Serial monitor logs:** For more detailed debugging, connect the device to a computer and run the custom debugging monitor script (requires Python 3 with `pyserial`, `colorama`, and `matplotlib`; install via `pip3 install pyserial colorama matplotlib`):

```
python3 scripts/debugging_monitor.py
```

The script auto-detects the serial port. You can also specify one explicitly:

```
python3 scripts/debugging_monitor.py /dev/ttyACM0        # Linux
python3 scripts/debugging_monitor.py /dev/tty.usbmodem1  # macOS
python3 scripts/debugging_monitor.py COM7                # Windows
```

**Features:**

- Color-coded log output by category (errors, memory, display, EPUB parsing, etc.)
- Live memory usage graph (free RAM, total RAM, max contiguous allocation) updated every second
- Interactive command prompt — type a command and press Enter to send it to the device
- Screenshot capture — saves the current display to `screenshot.bmp` when triggered by the device

**Options:**

| Option               | Description                                               |
| -------------------- | --------------------------------------------------------- |
| `--baud RATE`        | Baud rate (default: 115200)                               |
| `--filter KEYWORD`   | Show only lines containing the keyword (case-insensitive) |
| `--suppress KEYWORD` | Hide lines containing the keyword (case-insensitive)      |

**Examples:**

```
# Show only memory-related log lines
python3 scripts/debugging_monitor.py --filter MEM

# Hide noisy SD card log lines
python3 scripts/debugging_monitor.py --suppress "[SD]"
```

Press **Ctrl-C** or close the graph window to exit.

If the device is stuck in a bootloop, press and release the Reset button. Then, press and hold on to the configured Back button and the Power Button to boot to the Home Screen.

There can be issues with broken cache or config. In this case, delete the `.crossdink` directory on your SD card (or consider deleting only `settings.json`, `state.json`, or `epub_*` cache directories in the `.crossdink/` folder).
