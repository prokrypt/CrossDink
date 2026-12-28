---
title: Controls
nav_order: 6
---

# Controls

The Controls menu lets you customize front buttons, side buttons, and reader shortcuts.

## Settings Menu Layout

### Power Button

- Short-press action
- Long-press action
- Power + Up action

### Front Buttons (button-only devices such as the X4 Classic)

- Remap front buttons
- Remap front buttons while reading
- Orientation aware
- Page Turn Directions (while Orientation aware is on)
- Long-Press Left (in-reader only)
- Long-Press Right (in-reader only)
- Long-Press Back (in-reader only)
- Long-Press Menu (in-reader only)

Note: Even though some actions assigned to the front buttons could be used globally, they are restricted to apply within the reader only due to the dynamic nature of the front buttons (they can mean different things based on the screen you're on).

### Side Buttons

- Layout
- Orientation aware
- Page Turn Directions (while Orientation aware is on)
- Long-Press Duration and Double-Press Threshold
- Short-Press, Long-Press and Double-Press for each button

### Taps & Gestures

- Next Page
- Previous Page
- Pinch to Resize Font (on supported multi-touch devices)
- Two-finger Screen Rotation (on supported multi-touch devices)
- Tap to Hide Status Bar
- Two-finger Swipe (on supported multi-touch devices)
- Edge Gestures (touchscreen devices)

### Tilt Page Turn (devices with a motion sensor)

- Tilt Page Turn
- Tilt Direction
- Tilt: Next Page Only: every tilt, in either direction, turns to the next page

The three rows are hidden while the motion sensor is unavailable; their saved
values are kept.

### Next Page and Previous Page Gestures

On touchscreen devices, **Next Page** and **Previous Page** are in
**Settings > Controls > Taps & Gestures**. They change page-turn gestures while
reading and can be configured independently. **Next Page** controls taps and
left swipes; **Previous Page** controls taps and right swipes.

Both settings offer the same options:

| Option | Taps | Swipes |
| ------ | ---- | ------ |
| **Tap & Swipe** (default) | Enabled | Enabled |
| **Tap Only** | Enabled | Disabled |
| **Swipe Only** | Disabled | Enabled |
| **Inverted Tap** | Enabled, with reversed tap zones | Disabled |
| **Disabled** | Disabled | Disabled |

When both directions allow taps, the normal zones are the left third for the
previous page and the right two-thirds for the next page. If either of those
settings is **Inverted Tap**, the shared zones become the left two-thirds for
the next page and the right third for the previous page. If only one direction
allows taps, taps across the page turn in that direction. The top and bottom
gesture bands are reserved for vertical gestures, so taps there do not turn
pages. A **Previous Page** setting that does not allow swipes also prevents a
rightward edge swipe from being treated as Back/Home while reading.

## Pinch to Resize Font

On touchscreen devices with multi-touch support, enable **Pinch to Resize Font**
in **Settings > Controls > Taps & Gestures**. While reading an EPUB or TXT
book, move two fingers apart to increase the font or together to decrease it.
Each completed pinch changes one available font-size step. Pinch resizing is
unavailable while **Disable Touchscreen** is on. XTC pages are pre-rendered,
so this option cannot resize them.

## Two-finger Screen Rotation

On touchscreen devices with multi-touch support, **Two-finger Screen Rotation**
is enabled by default in **Settings > Controls > Taps & Gestures**. While
reading an EPUB or TXT book, place two fingers on the page and twist them to
rotate the reading orientation one step, the same as changing **Reading
Orientation** by hand. The page turns as soon as the twist passes about 20
degrees, while your fingers are still down; lifting them afterwards does
nothing else. The gap between your fingers may change by about a third while
you twist. The new orientation is saved, so it survives sleep and
restart. Turn the toggle off if accidental twists rotate the page while you
read; the four-way **Reading Orientation** setting still works.

### Rotation shortcuts

Assign **Rotate Page CCW** or **Rotate Page CW** in **Quick Actions** or any
reader shortcut picker except the Power button. On touch devices, you can also assign either action to
a two-finger swipe or an edge gesture without enabling the two-finger twist.
The shortcuts turn EPUB and TXT pages by 90°; they don’t rotate fixed-layout
XTC pages. Existing assignments stay as they are.

## Tap to Hide Status Bar

**Tap to Hide Status Bar** is enabled by default. When it is enabled, tap the
visible status-bar area while reading to show or hide the entire bar for the
current reading session. The toggle does not change page layout or page breaks;
tap the same status-bar region again to restore a hidden bar. Use **Customize
Status Bar** to choose which items the bar contains. The tap is unavailable
while **Disable Touchscreen** is on. For XTC books, when an XTC status bar is
enabled, tap its configured top or bottom edge both to hide and to restore it.

## Two-finger Swipe Actions

On touchscreen devices with multi-touch support, open **Settings > Controls >
Taps & Gestures > Two-finger Swipe** to assign actions to the four swipe
directions. During reading, place two fingers on the page and move them
together in the configured direction. Use **Not Set** to leave a direction
unassigned.

Each action can be assigned to only one direction. If you assign an action to a
new direction, CrossDink clears its previous direction automatically.

Available actions depend on the device and reader:

| Action | Availability |
| --- | --- |
| Increase Brightness / Decrease Brightness | Devices with a frontlight |
| Increase Warmth / Decrease Warmth | Devices with an adjustable warm/cool frontlight |
| Select Chapter | EPUB and XTC books with a chapter list |
| Search Book | EPUB books |
| Zoom Image | EPUB pages with a picture |
| Next Chapter / Previous Chapter | EPUB readers |
| Increase Font Size / Decrease Font Size | EPUB and TXT readers |
| Disable Page Turn Gestures | All readers on touchscreen devices |
| Rotate Page CCW / Rotate Page CW | EPUB and TXT readers |

Use a clear, mostly straight motion so both contacts are recognized as one
gesture. Configured two-finger swipes are handled separately from the ordinary
one-finger page-turn mapping. Select Chapter opens the chapter list in EPUB and XTC books. On image-based XTC books, Next/Previous Chapter and font-size
actions are consumed but cannot change the pre-rendered pages.

## Page Turn Directions

On the X4 Pro and X4 Classic, enable **Orientation Aware**
under **Controls > Front Buttons** or **Side Buttons** to show **Page Turn Directions**.
Both menus share the same preferences. Choose what Left, Right, Up and Down mean
to you. By default, Left and Up mean **Previous Page**, and Right and Down
mean **Next Page**. CrossDink uses those preferences to order your existing
short-press Previous/Next pair when the display rotates and **Orientation Aware**
is enabled for that pair. It doesn't remap buttons or replace actions. A
Next/Next pair, custom shortcuts, and your portrait assignments are unchanged.
In either landscape orientation, a front or side navigation button keeps the
long-press shortcut assigned to that physical key in portrait. Dictionary and
clipping selection both use the front navigation buttons to move between words
and the side buttons to move between lines.
The front **All Buttons** mode continues to move Back and Confirm in inverted
portrait.

## Front Button Long-press Actions

On button-only devices, **Long-Press Left** and **Long-Press Right** in
**Settings > Controls > Front Buttons** (also in web settings) set what holding
each front page-turn button does while reading. They offer the same actions as
the side buttons, including **Previous/Next Chapter**, font size, rotation,
**Quick Actions**, and **Quick Lock**. A front button with no long-press action
turns the page as soon as it is pressed. The older shared long-press setting
(Chapter Skip, Font Size, Rotate, Flip) migrates automatically.

## Disable Page Turn Gestures

**Disable Page Turn Gestures** can be assigned to the Power button, button
chords, long-press Back or Menu, Quick Actions, or a two-finger swipe. It
pauses page-turn taps and swipes while reading without changing menu gestures
or the saved **Next Page** / **Previous Page** choices; while it is on, those
rows show **Disabled**. Trigger it again to turn page-turn gestures back on.

## Side Button Double Press and Timing

- **Double-Press** runs an action when a side button is pressed twice while
  reading. It is `Ignore` by default. While a button has a double-press action,
  its single press waits for the **Double-Press Threshold** before it acts. A
  button without one acts as fast as before.
- **Double-Press Threshold** (150 to 500 ms, 220 ms by default) is the longest
  pause between the two presses.
- **Long-Press Duration** (250 to 1200 ms, 700 ms by default) is how long to
  hold a side button for its long-press action.

These settings apply to the side buttons only. The Power button and the front
buttons keep their own timing.

## Side Button Long-press Action

When set to `Change Font Size`, hold a side button for the Long-Press Duration:

- Up increases font size
- Down decreases font size

When set to `Orientation Change`, hold a side button for the Long-Press Duration:

- Up cycles through the orientations in the following order: `Landscape CCW` -> `Inverted` -> `Landscape CW` -> `Portrait`
- Down cycles through the orientations in the following order: `Landscape CW` -> `Inverted` -> `Landscape CCW` -> `Portrait`

## Power, Back, and Menu Button Actions

Defaults:

- Short-press Power Button Action: Ignore
- Long-press Power Button Action: Sleep
- Long-press Back Button Action: Browse Files
- Long Press Menu Button Action: Ignore

Available actions include:

- Ignore
- Sleep
- Page Turn
- Refresh Screen
- Change Font
- Guide Dots
- Focus Reading
- Toggle Bookmark
- Sync Progress
- Mark as Finished
- Reading Stats
- Take Screenshot
- Auto Page Turn Interval
- File Transfer
- Calibre Wireless
- Join a Network
- Create Hotspot
- Tilt Page Turn (X4 Classic and Sticky)
- Footnotes
- Dark Mode
- Browse Files
- Create Clipping
- Look Up Word
- Quick Lock
- Quick Actions
- Toggle Frontlight (on supported devices)
- Toggle Touchscreen (on supported devices)
- Disable Page Turn Gestures (on supported devices)

## Power + Up Shortcut

The **Power + Up** shortcut runs the action selected in **Settings > Controls >
Power + Up**. It is disabled by default. Press the **Power** and **Volume Up**
buttons together to trigger it, then release both buttons before using another
shortcut.

The shortcut can run many of the same actions available for the Power button,
including **Quick Lock**. The existing **Power + Volume Down** screenshot
shortcut is unchanged.

## Quick Actions Triggers

In **Settings > Quick Actions**, assign the menu to one shortcut. Available
triggers include short- or long-press Power, **Power + Up**, and on X4 Pro,
**Tap Home**, **Long-Press Home**, or **Double Tap Home**. Selecting a trigger
there replaces any previous Quick Actions trigger; it does not change the five
actions in the menu.

## Quick Lock

**Quick Lock** temporarily disables normal button and touchscreen input while
leaving the current screen visible. A lock badge appears on the display while
the device is locked. It is useful when carrying the reader or setting it down
while reading.

Quick Lock can be assigned to **Power + Up**, short- or long-press **Power**,
or long-press **Back** or **Menu**. Trigger the assigned action to toggle the
lock. While locked, repeat that same shortcut to unlock; all other buttons,
including **Power + Volume Down** screenshots, and touchscreen input stay
locked.

Quick Lock still follows the regular **Time to Auto-Sleep** setting. If the timeout
expires, the device sleeps and restores the lock when it wakes. Reading timers
pause while Quick Lock is active.

## Footnote Shortcut

When a shortcut is mapped to Footnotes, the shortcut opens the footnotes submenu while reading. If the current page has only one footnote, CrossDink opens that referenced page directly. Links to a chapter or to the book's contents page are not listed there; tap them on the page.

The **Quick-return from Footnotes** setting controls whether the Power button acts like Back after opening a footnote page, making it faster to return to the original reading position.
