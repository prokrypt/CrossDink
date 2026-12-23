---
title: EPUB Indexing
nav_order: 8.5
---

# EPUB Indexing

Before CrossDink can display an EPUB chapter, it lays out the chapter into
pages and saves that layout in the book's cache.

CrossDink uses one method, IncreMENTAL: it builds enough pages to show your
current position, then keeps building the rest of the chapter in small
background steps while you read, until the chapter cache is complete. Think of
it like loading the first screen of a long web page first, then preparing the
rest while you read. The background work yields to page turns and other input.

CrossDink saves the pages it has already built, so leaving the book does not
discard that readable progress, and reopening a partly built chapter resumes
the background build right away.

When the current chapter is complete and you reach its last two pages, the
next chapter is built the same way in the background (after the page has been
on screen for 1.5 s), so turning into it does not wait for indexing (chapters big enough to
show the Indexing popup are built when opened instead). If you
leave or jump elsewhere first, its pages built so far are kept and resume when
you get there.

Some books split one chapter over several files. Once the file you are in is
complete, CrossDink lays out the chapter's other files the same way, one after
another, so the chapter's page count becomes exact (it loses its `~`) and later
page turns between its files do not wait. The new count shows from the next page
turn; files big enough for the Indexing popup are left out here too. This work
waits while you turn pages. A chapter with more than 512 KB of text files, or
more than 64 files, is not laid out ahead: that is usually a whole book with a
single contents entry, and its page count keeps the `~`.

Expect a visible **Indexing** popup if you jump far ahead, follow a link to an
unbuilt part of the chapter, or turn pages faster than the background work can
stay ahead. That is normal: CrossDink is building just enough additional pages
to make the requested position readable.

KOReader Sync uses the same content location rather than the other device's
page number. If a synced location is beyond this device's built pages,
CrossDink indexes forward until that location is available.

## Prepare Books While Charging

Choose a folder in **Settings > System > Prepare Books While Charging** to have
whole books indexed ahead of time. It runs only while the reader is asleep and
plugged in, behind the sleep screen: first the book you are reading, then your
recent books, then the EPUBs in the folder and its subfolders. Finished books
are skipped. It starts when the reader goes to sleep plugged in, or when you
plug it in while it sleeps (on readers that can sense the charger in sleep).

The Power button wakes the reader as usual and stops the indexing; unplugging
also stops it, after a few seconds. Finished chapters and pages are kept, and
the next charge goes on from there. With a wall charger it also stops when the
battery is full. It stops when the card has less than 32 MB free. On the X4 Pro
holding Up and Down still shows the clock, and the indexing goes on afterwards.

A book that crashed or hung the reader while being indexed this way is passed
over until the reader loses power. It still opens normally.

Books are indexed with your current reader settings (or their own, when a book
has custom ones). After changing the font, size, or margins, the next charge
indexes them again.

## If A Book Is Still Slow Or Cannot Index

Indexing does not simplify the publisher's CSS, images, or tables. If a
difficult EPUB is still slow or runs out of memory, try a lighter
[EPUB Render Mode](./epub-render-modes.md) or
[optimize](https://inky.crossink.dev) the EPUB before copying it to the device.
