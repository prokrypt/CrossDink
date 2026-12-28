---
title: Reader Features
nav_order: 5
---

# Reader Features

This page covers a subset of CrossDink reader features that go beyond basic page turning. It is not a complete list of every reader setting or action. For a more complete list of features as they were released, see the [releases page](https://github.com/uxjulia/CrossInk/releases).

The sections here focus on larger CrossDink-specific reader features. Small fixes, implementation details, and features that only arrived from upstream CrossPoint are intentionally left out.

## In-book Reader Options

Reader settings are available directly from the in-book menu without leaving the book.

Open the reader menu and select **Book Options** to adjust settings such as:

- Font family
- Font size
- Line spacing
- Word spacing (EPUB)
- Margins
- Alignment
- Image rendering
- [Publisher Page Numbers](#publisher-page-numbers)
- [Stable Page Numbers](#stable-page-numbers), when the book includes CrossDink reference metadata
- [Focus Reading](#focus-reading) / Guide Dots
- Dark Reader Mode

Changes take effect immediately.

EPUB layout choices such as font size and margins can be saved for that book
and take precedence over matching global defaults. Status bar settings are global. See [Global settings and individual
books](./user-guide.md#362-reader) for how to restore a book's layout choices
to the global defaults.

For books that are slow to index or fail because of complex publisher styling,
see [EPUB Indexing](./epub-indexing.md) and
[EPUB Render Modes](./epub-render-modes.md).

## Focus Reading

Focus Reading is a reading aid that bolds the first portion of each word,
guiding your eyes to natural fixation points and helping you read faster with
less effort. Some readers, particularly those with ADHD, find it helps them
stay engaged with the text and reduces mind-wandering.

### Enabling Focus Reading

1. Open **Settings > Reader**.
2. Toggle **Focus Reading** on.

Toggling the setting triggers a re-index of the current book, just like changing
font settings. Once indexing is complete, page turns proceed as normal. No
changes are made to the EPUB file.

### Examples

<img src="./images/focus-reading/focus-reading.jpg" height="500" alt="Comparison of the same page with and without Focus Reading enabled" />

_Left: Focus Reading off. Right: Focus Reading on. Both using Literata._

<img src="./images/focus-reading/focus-reading-notoserif.jpg" height="500" alt="Focus Reading with Noto Serif font" />

_Focus Reading with Noto Serif font._

<img src="./images/focus-reading/focus-reading-merriweather.jpg" height="500" alt="Focus Reading with Merriweather font" />

_Focus Reading with Merriweather font._

<img src="./images/focus-reading/focus-reading-atkinson.jpg" height="500" alt="Focus Reading with Atkinson Hyperlegible Next font" />

_Focus Reading with Atkinson Hyperlegible Next font._

### Notes

Focus Reading only applies to regular body text. Already-bold text, including
headings and emphasis, is left unchanged.

## Font Sizes And Downloadable Font Ranges

CrossDink adds a wider range of reader font-sizes, including smaller and larger point sizes for users who want denser pages or much larger text.

The reader can also use SD-card font packs with selectable font-size ranges. This lets you keep the installed firmware smaller while still using extra sizes or custom fonts from the SD card.

Related docs:

- [SD Card Fonts](./sd-card-fonts.md)

## Custom Scalable Fonts

On ESP32-S3 readers, you can use static TrueType (`.ttf`) or OpenType CFF (`.otf`) fonts. Copy
the files into `/fonts` on the SD card, either together or in a folder named
after the font family. Restart the reader or refresh its font list, then choose
the family from the font picker.

For the full range of text styles, include all four faces: regular, bold,
italic, and bold italic. A family with fewer faces can still be used, but some
styles will fall back to another face. Variable fonts are not supported.

See [Scalable Fonts](./scalable-fonts.md) for installation details and limits.

## Dark Reader Mode

Dark Reader Mode reverses the reader colors so text is shown light-on-dark.

Toggle it from **Reader settings**.

Dark Reader Mode can also be assigned to shortcut actions, so it can be switched without opening the full settings menu.

## Line Spacing

CrossDink supports adjustable reader line spacing from compact to wide spacing.

Use this when a book feels visually cramped, or when larger fonts need more vertical room to stay comfortable.

## Word Spacing

EPUB readers can choose from five word-spacing levels: **Normal** and levels
**1** through **4**. Higher levels add more space between words, which can make
text easier to scan without changing the font size or line height.

Open the reader menu, then select **Reader Options > Font Options > Word
Spacing**. The current EPUB is laid out again when you change this setting, so
the number and positions of pages may change. Word Spacing is not available for
TXT books.

## Publisher Page Numbers

Publisher Page Numbers show page labels supplied by the EPUB, such as the
printed page numbers from a physical edition. When the book includes labeled
page-break markers, CrossDink displays those labels in the reader margin beside
the matching content.

To enable them, open the reader menu and select **Reader Options > Publisher
Page Numbers**. If an EPUB does not contain labeled page-break markers, there
are no publisher page numbers for CrossDink to display.

Publisher page markers are preserved by **CrossDink Default** and **Balanced**
render modes. **Light** and **Safe Mode** omit them when simplifying a difficult
book's layout.

## Stable Page Numbers

Stable Page Numbers show a consistent reference page number in the reader's
status bar, such as `120/540`. They are calculated from fixed reference-page
metadata in the EPUB instead of the current screen layout, so they remain
consistent when you change fonts, spacing, or orientation.

To enable them:

1. Open the reader menu and select **Reader Options**.
2. Select **Status Bars**.
3. Toggle **Stable Page Numbers** on.

The option appears only when the current EPUB contains valid CrossDink reference
metadata. To create that metadata, optimize the EPUB in the CrossDink web
interface or with [Inky](https://inky.crossink.dev) before uploading it to the reader.
In the optimizer's settings, the **Characters per Page** controls the reference-page size; the default
is 1,500 characters. Lower values create more reference pages, while higher
values create fewer.

Stable Page Numbers are not publisher or printed-edition page numbers. Use
[Publisher Page Numbers](#publisher-page-numbers) when you want the page labels
provided by the book itself.

## Guide Dots

Guide Dots adds small dots between words. The idea comes from speed-reading guidance where focusing on the space between words can help peripheral vision pick up more of the surrounding text.

Toggle it from **Reader settings**.

## Paragraph Indentation

**Settings > Reader > Page Layout > Paragraph Indentation** sets how the first line of a paragraph starts in EPUBs.
The reader menu's **Layout** tab sets it for one book.

| Setting | First line of a paragraph |
| --- | --- |
| **Book's Style** | Follows the book. Without a book indent, or with **Embedded Style** off, it starts at the margin. |
| **Auto** | Keeps the book's indents and adds one em where the indent is missing or zero. This was **Force Paragraph Indents**. |
| **0** | Starts at the margin, even when the book asks for an indent. |
| **1-5** | Indents by that many spaces instead of the book's indent. The width follows the font and **Word Spacing**. |

**Extra Paragraph Spacing** only sets the vertical gap and works with every choice. Centered text stays centered, and
hanging indents (later lines inset farther than the first) stay as the book has them.

## Auto Page Turn

Auto Page Turn can advance pages on a timer while reading.

CrossDink adds a custom interval picker, so the interval is not limited to the built-in presets. The reader can also remember a different Auto Page Turn interval per book.

Open the reader menu and select **Auto Page Turn** to configure it. It starts **OFF**. Select **OFF** to stop
automatic page turns without losing your last interval.

## Time Left

CrossDink can show estimated time left in the current chapter or book.

The estimate is based on your reading pace, which blends the stored pace with the current session's page turns. For books with stable page numbers, book time left follows the book's text progress, so incremental indexing and font or layout changes do not inflate it; other books use a chapter-length estimate. While a fresh session is still learning, the previous estimate stays visible. Non-linear jumps such as chapter skips, bookmark jumps, and footnote navigation are handled separately so they do not immediately distort the normal reading estimate.

Use **Reset Reading Pace** if the estimate was trained by unusual reading behavior and you want it to learn again from fresh page turns.

## Reading Speed (WPM)

For EPUBs, CrossDink estimates your reading speed in words per minute. **Est. WPM** replaces **Pages/Min** in the book's Reading Stats and on the Dashboard once you have read at least three pages and 300 words. **Session WPM** (since you opened the book) and **Book WPM** (all your reading of the book) can be placed in either reader status bar; they show `-- WPM` until there is enough to go on.

Only pages you turn forward yourself count. Auto Page Turn, pages left open past the reading idle limit, the first page after opening a menu or jumping, pages with tables, very short pages, and languages written without spaces between words are left out. **Reset Reading Pace** also clears both WPM values. The estimate stays on the device; it is not synced.

## Bookmarks

CrossDink supports EPUB bookmarks from the reader.

You can:

- Add a bookmark while reading
- See bookmark indicators in the reader
- Open a bookmark list
- Jump back to saved locations
- Delete individual bookmarks

## Clippings And Highlights

CrossDink supports EPUB text clippings from the reader. Use **Create Clipping**
from the reader menu or a configured shortcut, select text, and save it.

On button devices, move the cursor with the direction buttons, press **Select**
at the first word, move to the last word, then press **Done**. On touchscreen
devices, a tap saves the single word you touch. To save a range, touch and hold
the first word until range selection begins, drag to the last word, then lift
your finger; CrossDink saves the clipping immediately. A touch drag does not
turn pages, so use the direction buttons if a clipping must extend to another
page.

You can also touch and hold text directly on the EPUB reading page. Drag to
select a phrase if needed, then lift your finger and choose **Clip** or **Look
Up** from the floating toolbar. Clipping is available even without a
dictionary; **Look Up** appears only while a dictionary is active.

A saved clipping is used in three ways:

- It appears as a highlight in the reader
- It appears in the in-app clipping list for that book
- It is appended to `/My Clippings.txt` on the SD card in a Kindle-style text format

The in-app clipping list is stored separately from the text export. Deleting a
clipping from CrossDink removes the saved clipping and highlight from the device
UI, but it does not rewrite old entries that were already appended to
`/My Clippings.txt`.

Open **Clippings** from the reader menu's bookmarks tab after saving a
clipping. On touchscreen devices, tap a clipping to read its full text, swipe
up or down to move through a long clipping, and tap **Open** to return to its
location in the book. Touch and hold a clipping in the list, or its text in
the detail view, to open the delete action. Deleting removes the in-app
clipping and its highlight, not an entry already exported to
`/My Clippings.txt`.

## Reading Stats

CrossDink tracks per-book reading stats automatically and aggregates them into global stats for EPUB and XTC files.

### Turn tracking on or off

The device-wide switch is in **Settings > System > Reading Stats > Track Reading Stats**. When it is off, CrossDink stops recording new per-book and all-time stats. It does not delete saved stats or saved Time Left pace estimates. Turning tracking back on makes the saved history available again and resumes recording for books whose own tracking is enabled. Reading time and pages from the period when tracking was off are not added later.

While device-wide tracking is off, recorded-stat actions and displays are hidden from the menus and home themes that normally show them. The Dashboard can still show a saved Time Left estimate when one is available. The **Reading Stats** and **Minimal Stats** sleep screens fall back to the regular Minimal sleep screen when tracking is off device-wide or for the recent book. The tracking switch remains available in Settings so it can be turned back on.

You can also pause stats for one EPUB or XTC book while device-wide tracking is on. For an EPUB, use **Track Reading Stats** in the Reader Menu's **Settings** tab; for an XTC book, use **Track Reading Stats** in its Reader Menu. You can also use the book's Library/File Browser action menu when available. This preserves the book's saved stats and stops adding stats for that book, including its contribution to all-time totals. While paused, that book's **Reading Stats** view and book-specific theme display are hidden; its saved Time Left estimate may still appear in the Dashboard. Re-enable tracking to show the saved book history and resume recording.

Tracked stats include:

- Total reading time
- Number of sessions
- Pages turned
- Average session time
- All-time reading stats, including total books read

Recent CrossDink versions expanded this into a larger stats system, including synced totals, richer stats screens, reading-streak and time charts, editable stat dates, idle-time filtering, reset controls, and all-time stats backup options.

**Note**: Date-related stats require a device with a real-time clock (RTC) module. The X4 Pro, X4 Classic, and Sticky all have one.

Reading stats can also be used as a sleep screen, including the Minimal Stats sleep screen on supported builds.

For two-device syncing, see [Reading Stats Sync](./reading-stats-sync.md).

## Nearby Position Sync

CrossDink can copy the current EPUB position from one nearby CrossDink reader to
another over ESP-NOW. Open the same EPUB on both readers, choose **Nearby
Position Sync** from the in-book menu on both devices, and press **Share** on
the reader that is already at the correct page.

The receiving reader shows the incoming position and only applies it after you
confirm it.

For details and troubleshooting, see [Nearby Position Sync](./nearby-position-sync.md).

## Finished Books And Read Folder

You can manually mark a book as finished from the in-book menu.

At 99% book progress, CrossDink also shows a popup asking whether to mark the book as finished.

If **Move finished books to Read folder** is enabled, books marked as finished are moved to `/Read/` on the SD card.

Marking books as finished also contributes to the total **Books Read** reading stat.

The file browser can also mark books as finished without opening them first.

## Reader Controls And Shortcuts

CrossDink adds reader-focused control options beyond the default button mappings.

Examples include:

- Reader-only front-button actions
- Front and side button mappings that respect the current orientation
- Tilt page turns on the X4 Classic and Sticky
- Power-button reader shortcut actions
- Quick access to Controls from the in-reader menu
- Side-button shortcuts for changing font size or font family

For the full controls reference, see [Controls](./controls.md).
