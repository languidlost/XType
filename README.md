# XType

A bare-bones, distraction-free writing firmware for the **Xteink X3**
(ESP32-C3, 792×528), **Xteink X4** (ESP32-C3, 800×480), and **Xteink X4 Pro**
(ESP32-S3, 800×480), verified on physical hardware, with an experimental build
target for the **Seeed reTerminal Sticky** (ESP32-S3, 800×480). Install it in your
browser over USB alongside
[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), as
the sole firmware, or launch it on the X4 v1 (USB-C) through
[Launcher-X4](https://github.com/juicecultus/Launcher-X4).

- **[Web Flasher & Browser Emulator (USB in Chrome / Edge / Brave / Opera)](https://xtype.aboutrussell.com/)** — try the live Landscape WASM emulator or flash **XType Only** or **Dual Boot (XType + CrossPoint)** with SHA-256 & MD5 verification
- **[User Guide, Architecture & CrossPoint Dual-Boot Manual (PDF)](docs/XType-Guide.pdf)** — how to use XType (with Landscape screen captures), how it was built, and switching between XType and CrossPoint
- **[Privacy Policy](https://xtype.aboutrussell.com/privacy.html)** · **[Terms of Service](https://xtype.aboutrussell.com/terms.html)** · **[App Branding Logo (512×512 PNG)](docs/xtype-logo.png)**

Pair a Bluetooth LE keyboard and write. Bold, italic, underline, headings,
quotes, inline code, lists, and horizontal rules are a key command away — or
typed live in Markdown (`# `, `**bold**`, `*italic*`, `__underline__`, `> `,
`` `code` ``, `- `, `1. `, `---`) with one clean Rich Text view — the page
scrolls in half-pages, and notes back up to Google Drive over your phone's
hotspot.

## Status

Running on an **Xteink X4 v1 (USB-C)** side by side with patched CrossPoint Reader
(`dist/XType.bin` in `ota_0`; `dist/CrossPoint-XType.bin` in `ota_1`); before
that it ran standalone and under Launcher-X4. Checked on the device over its USB
console, by reading back what the firmware drew and serial logs, and confirmed
on hardware by the owner: starting at power-on and after sleep, new note,
typing, word wrap, editing, the menus, font and orientation settings, renaming a
note, autosave and reopening after a reset, an SD-card write/verify self-test,
switching from XType's menu into CrossPoint, and switching back from
CrossPoint's home screen into XType. A Bluetooth keyboard has been paired and
typed on, Wi-Fi joined, the Google sign-in completed, and a sync run: both
notes on the test device then showed a sync time, and the clock it set survived
a restart.

That was with earlier builds. The current build has been flashed and verified
on both the X4 v1 (USB-C) and X4 Pro (see [Not yet verified](#not-yet-verified)
for the remaining untested edge cases).

**Xteink X3 (ESP32-C3, 792×528)** images (`dist/XType-x3.bin`)
are verified on physical X3 (`UC8253`) hardware: BQ27220 fuel gauge, GPIO13
SD rail gating, `PTIN` narrow partial-window typing at 16 MHz SPI and max PLL (`0x0F`, 11 frames, ~89 ms warm / ~153 ms every 16th full-panel `TypeHold`),
clean-refresh rail reset (`~2.1 s`), BLE keyboard typing, and full two-way
**Dual Boot (`XType + CrossPoint`)** using `partitions_dual.csv` (`XType-x3.bin`
in `ota_0`, `CrossPoint-XType.bin` in `ota_1`), switching cleanly from XType into
CrossPoint and back while keeping NVS Wi-Fi and BLE pairings intact.

**Xteink X4 v2 ("Classic") (ESP32-S3, 800×480 — Beta, not device tested)**
images (`dist/XType-x4c.bin` and `dist/CrossPoint-XType-x4c.bin`) are built from
FreeInk SDK's `XTEINK_X4_CLASSIC` board profile (buttons-only navigation with 2
side keys + 4 front bottom keys, no touch or frontlight, 1-bit SDMMC, CW2017
gauge, BM8563 RTC, 256 KB PSRAM undo history, and runtime panel-controller
detection for `SSD1677`, `UC8179`, and `UC8279`). **These images have not yet
been tested on physical X4 v2 ("Classic") hardware** and are labeled **Beta** on
the Web Flasher.

**Xteink X4 Pro (ESP32-S3)** images (`dist/XType-x4pro.bin` and
`dist/CrossPoint-XType-x4pro.bin`) are verified on physical X4 Pro hardware:
native SDMMC storage, CW2017 battery gauge, UC8179 quick partial-window
updates, GT911 touch menus, touch cursor placement and swipe
half-page scrolling, on-screen touch keyboard, capacitive Home short/long-press
navigation, BLE keyboard typing, Google Drive sync, Time zone picker, and
dual-booting with CrossPoint. See [Not yet verified](#not-yet-verified) for the
few edge cases not yet exercised.

The reTerminal Sticky has a build target using the FreeInk SDK's board profile.
On the tested SSD1677 (V1) unit, Sticky uses windowed updates for small
page-mode changes; XType's X4-specific SSD1677 typing waveform is not used.
The Sticky-specific differential LUT measures 190–191 ms for panel refresh and
197–199 ms end-to-end for small windows on the tested unit; the user reports no
noticeable ghosting or fading at this setting. The rails power down after 5
seconds idle, and a clean refresh is scheduled after 120 partial updates once
typing pauses. See the
[Sticky SSD1677 tuning guide](docs/reterminal-sticky-ssd1677.md) for the driver
changes, measured timings, waveform settings, and a roadmap for porting the
approach to another application. SSD2677 (V2) is not validated.

## Install

### Web Flasher (easiest — Chrome, Edge, Brave or Opera)

Open **[https://xtype.aboutrussell.com/](https://xtype.aboutrussell.com/)**:

1. Choose **Xteink X3**, **Xteink X4 v1 (USB-C)**, **Xteink X4 v2 ("Classic")** *(Beta — not device tested)*, or **Xteink X4 Pro**. *(Before flashing
   an X3, X4 v2 ("Classic"), or X4 Pro for the first time, expand **More tools** and download
   a **16 MB flash backup** first.)*
2. Choose **Dual Boot: XType + CrossPoint** (recommended) or **XType Only**.
3. Plug your device in via USB (USB-C, or the magnetic pogo adapter on X4 v2 ("Classic"); hold power ~1 s if asleep), click **Connect via
   USB**, verify the detected chip (`ESP32-C3` or `ESP32-S3`) and layout, and
   click **Flash**.

All firmware binaries are verified with SHA-256 before flashing and checked by
on-chip MD5 after writing; existing SD card files and NVS settings (Wi-Fi,
keyboard pairing, Google sign-in, and panel calibration) are preserved.

Prefer manual `esptool` USB flashing, Launcher-X4 SD installation, or offline
local-file flashing? See **[Direct download bin files](https://xtype.aboutrussell.com/#direct-downloads)**
on the flasher site for ready-to-flash `.bin` images (`XType-x3.bin`, `XType.bin`,
`XType-x4c.bin`, `XType-x4pro.bin`, patched CrossPoint dual-boot partners,
bootloaders, and partition tables) with per-file instructions and SHA-256 checksums.

### From the command line (X3, X4 v1, X4 v2 & X4 Pro)

Build `dist/XType.bin` (X4 v1 (USB-C)), `dist/XType-x3.bin` (X3),
`dist/XType-x4c.bin` (X4 v2 ("Classic")), or `dist/XType-x4pro.bin` (X4 Pro)
first (see [Building](#building); binaries are not kept on `main`). Then choose
one of the following (on X3 you can also update a legacy stock two-slot `ota_1`
install via `scripts/flash_app.sh --bin dist/XType-x3.bin --start-xtype`):

### Side by side with CrossPoint

```sh
crosspoint/build.sh --target all
scripts/flash_dual.sh --replace-firmware dist/CrossPoint-XType.bin               # X4 v1 (USB-C)
scripts/flash_dual.sh --x3 --replace-firmware dist/CrossPoint-XType.bin          # X3
scripts/flash_dual.sh --x4c --replace-firmware dist/CrossPoint-XType-x4c.bin     # X4 v2 ("Classic")
scripts/flash_dual.sh --x4pro --replace-firmware dist/CrossPoint-XType-x4pro.bin # X4 Pro
```

with the device awake and connected over USB. This puts XType and a patched build
of CrossPoint Reader (`crosspoint/switch-to-xtype.patch`) in separate app
slots (`partitions_dual.csv`):

- XType's menu gets **Switch to CrossPoint**; CrossPoint gets **Switch to
  XType** in all five UI themes (on the home menu in Classic, Lyra, Lyra 3
  Covers, and RoundedRaff, as an `XT` tab in Cover Grid's bottom bar, and at
  the bottom of CrossPoint's top-level Settings menu).
- Whichever firmware you chose last keeps starting across sleep and power-off.
- CrossPoint's in-app OTA and SD-card firmware updates are refused in this
  build so they cannot overwrite XType; rebuild with `crosspoint/build.sh`
  and re-flash to update CrossPoint.
- Both firmwares share the chip's `nvs` storage (including Bluetooth bond
  records, so a CrossPoint BLE page-turner and XType's keyboard share the
  paired-device list).
- To force the device back into XType over USB at any time, run
  `scripts/flash_app.sh --start-xtype` (pass `--bin dist/XType-x4c.bin` or
  `--bin dist/XType-x4pro.bin` for ESP32-S3 targets; blanks `otadata` at `0xE000`).

The SD card is not touched, and existing XType or CrossPoint settings in `nvs`
(keyboard pairing, Wi-Fi passwords, Google sign-in, CrossPoint settings) are
kept.

### As the only firmware

```sh
scripts/flash_standalone.sh --replace-launcher
```

with the X4 v1 (USB-C) (or pass `--x3`, `--x4c`, or `--x4pro` before
`--replace-launcher`) awake and connected over USB. This writes a bootloader, a
partition table with a single app, and XType; it replaces Launcher-X4 and
whatever was installed through it. The device then starts XType directly at
power-on and when it wakes. The SD card is not touched, and a keyboard
pairing, Wi-Fi passwords and Google sign-in made under Launcher are kept.

### Through Launcher-X4 (X4 v1 only)

1. Copy `dist/XType.bin` to the X4 v1 (USB-C)'s SD card (any folder).
2. Wake the X4 v1 and press **OK** on Launcher's start screen.
3. In Launcher: **SD**, select `XType.bin`, **Install**. Launcher writes it to
   its app slot and starts it.

Launcher-X4 has a single app slot, so XType and CrossPoint take turns in it:
keep both `.bin` files on the card, and install whichever you want to use from
Launcher's SD menu. Notes, settings and the keyboard pairing survive the swap
(notes and settings are on the SD card under `/XType`; pairing, Wi-Fi passwords
and the Google sign-in are in the chip's settings storage, which Launcher's
installer does not touch: it writes only the app slot).

Under Launcher, every power-on and wake shows Launcher's start screen for
about five seconds before XType starts. Pressing **OK** during it opens
Launcher instead; restarting from Launcher's settings should start XType again
(not tried). XType's menu then has an **Exit to Launcher** item.

## Using it

On first start the menu opens. Pair a keyboard first (**Keyboard >
Pair a new keyboard**, with the keyboard in pairing mode); after that it
reconnects by itself. The device buttons work in every menu, so no keyboard is
needed to get that far.

In every orientation on the X3, X4 v1 (USB-C), and X4 v2 ("Classic"), each screen draws icon boxes (`↩` Back, `✓` OK, `▲` Up, `▼` Down) directly along the edge closest to the four front buttons, and both the front and side rocker buttons follow the active screen orientation automatically. The touch-enabled X4 Pro shows the same plain lists without the button boxes: tap a row to choose it, tap the square Back button beside the title to go back, and tap the square `<` / `>` buttons to turn the page of a long list. An on-screen touch keyboard with letters (`Shift` / `Caps`), numbers (`123`), and full special characters (`#+=`) is available inside every note and text prompt; the keyboard button in the top bar opens and closes it, in all four orientations.

Menus can also be worked from the keyboard: Up and Down move, Enter or the Right arrow opens an item or steps a setting to its next value, and Esc or the Left arrow goes back. On inner screens, Up from the first row (or Down from the last) reaches the Back arrow/button, and Enter goes back.

The home screen is a list: New note, the three most recent notes (each in an outline with a folded corner), All notes, then Settings, Keyboard, Wi-Fi, Sync / Save and, on the X4 Pro, Backlight.

**Keyboard**, **Wi-Fi**, and **Sync / Save** share one layout: the active keyboard, network, or service appears with a checkmark in the upper-right header. On **Sync / Save**, **Sync now** renders as a rounded Google Drive logo card displaying `Last synced:` plus a 3rd `Wi-Fi:` row for the active network that will be used to sync (highlighted with CrossPoint's 25% stipple fill when selected), followed by **Disconnect Google Drive** below a hairline rule. Completing a sync cleanly refreshes both the QR sign-in and result screens and lands focus on the Back arrow.

An earlier, rounded look for the X4 Pro (round buttons with drop shadows, note cards) is kept in the source as the "Bubble UI": the git tag `bubble-ui` is a snapshot of it, and one line in `App::begin()` (`ui::setPlainUi(...)`) switches it back on.

| Menu item | What it does |
| --- | --- |
| New note | Asks for a name (leave it empty for "Untitled N"), then opens the note |
| *(three notes, with a note icon)* | The most recently opened notes. Under each name: its word count, when it was last saved, and when it was last synced, as `11/28/26 9:02 PM` (or "not synced"). The text takes a further line when it does not fit on one |
| All notes | Lists every note in `/XType/notes` |
| Settings | Font (Serif or Sans), Font size (XS to XXL), Orientation (defaults to **Landscape**), and **Time zone** (23 global zones saved to `/XType/config.json`) |
| Keyboard | Upper-right connection status badge, **Switch to** saved keyboards, **Pair a new keyboard**, and **Forget** rows |
| Wi-Fi | Upper-right active network badge, **Switch to** saved networks, **Find a network** (up to four remembered for syncing), and **Forget** rows |
| Sync / Save | Upper-right Google Drive status badge, rounded Google Drive **Sync now** card (showing `Last synced:` and a 3rd `Wi-Fi:` active network row, with 3× clock handshake retries), and **Disconnect Google Drive** (forgets the sign-in without removing existing Drive files). If no saved network is in range, offers **Wi-Fi settings**, **Try again** or **Cancel** |
| Backlight (X4 Pro) | On/off, brightness and warmth. By keyboard: Up/Down choose a row, Left/Right change it, and **Done** closes the panel |
| Exit to Launcher | Only when installed through Launcher: saves and returns to it |
| Switch to CrossPoint | Only when installed side by side with CrossPoint: saves, disconnects Bluetooth, and restarts into CrossPoint |

The fonts are Literata (serif) and Atkinson Hyperlegible (sans). The text of a
note is set a little lighter than the fonts' regular weight (about 7% less
ink); menus, bars and dialogs use the full regular weight, and bold is
unchanged. Orientation defaults to Landscape (`800×480`) and cycles portrait,
landscape and their flipped versions.

### Power button

- **Quick press**, on any screen: redraws the screen with a clean-up refresh,
  clearing ghosting (`Cmd/Ctrl+R` triggers the same clean refresh from any
  screen).
- **Hold** (about 0.7 s): saves and goes to sleep, showing the XType mark.
- **Asleep, hold** (a little under a second): wakes. A short press, or a knock
  in a bag, does nothing: the device goes straight back to sleep with the
  screen untouched. The power button stays disarmed until you let go of it
  completely, so holding past wake will not trigger sleep again right away.
  (When XType runs under Launcher, Launcher wakes first and a short press is
  enough.)

### In a note

| Key | Action |
| --- | --- |
| Esc, or the Back button | X3 / X4 v1 / X4 v2 ("Classic"): Menu · X4 Pro: short press bottom Home opens/closes Note settings, long press goes straight to Home menu |
| Cmd/Ctrl+B / I / U, Cmd/Ctrl+Shift+1 / 2 / 3 / 7 / 8 | Formatting (see [Formatting](#formatting)) |
| Shift + arrows, Home, End, Page Up/Down | Highlight text |
| Cmd/Ctrl+A | Highlight the whole note |
| Cmd/Ctrl+C / Cmd/Ctrl+X / Cmd/Ctrl+V | Copy / cut / paste (formatting included) |
| Cmd/Ctrl+Z / Cmd/Ctrl+Shift+Z | Undo / redo (see below) |
| Cmd/Ctrl+F | Toggle full-screen mode (hide or show the top bar; the text moves up into its room). A touch on the screen, or leaving and re-entering the note, also brings it back |
| Cmd/Ctrl+H | Hide or show the text cursor (caret). While hidden, arrow/navigation keys or tapping temporarily reveal it until you resume typing |
| Cmd/Ctrl+, or the OK button | Note settings (see below) |
| Tap / swipe note (X4 Pro) | Tap to move the cursor, double-tap to highlight a word, triple-tap a paragraph, press and hold then drag to highlight a stretch; swipe up/down or left/right to scroll half a page |
| Cmd/Ctrl+S | Save now (saving is otherwise automatic) |
| Cmd/Ctrl+= / Cmd/Ctrl+- | Larger / smaller text |
| Cmd/Ctrl+L / Cmd/Ctrl+R | Redraw the screen cleanly, clearing ghosting (`Cmd/Ctrl+R` works on every screen like a quick Power press) |
| Cmd/Ctrl+O | Rotate orientation 90° (Portrait → Landscape → flipped) and save |
| Arrows, Home, End, Page Up/Down | Move |
| Cmd/Ctrl+Left/Right, Cmd/Ctrl+Backspace | Move / delete by word (Alt works too) |
| Cmd/Ctrl+Home / Cmd/Ctrl+End | Start / end of the note |
| Side and Left/Right buttons | Half a page up / down |

`Cmd` and `Ctrl` work identically for every keyboard shortcut across multi-OS BLE keyboards (including keyboards whose physical `⌘ / Alt` key emits HID `Alt` or modifier usages in key slots).

A keyboard only says when a key goes down and when it comes up; the repeats in
between are generated by XType. Printable keys (`Char`, `Enter`, `Tab`) never
auto-repeat — so fast double letters like "Mississippi" work normally while a
dropped "key up" packet can never print runaway text. Only `Backspace`,
`Delete`, and navigation keys repeat (at most one queued repeat per tick, capped
at 5 s, and cleared on any report change, touch, or button press). While a
repeatable key is held, XType also polls the keyboard every 150 ms via GATT and
stops repeating if no answer arrives within 450 ms.

Some keyboards report a key that is not pressed when a modifier and an arrow
key go down together (one test keyboard sends L with Ctrl+Left and Page Up with
Ctrl+Right). When, with a modifier held, a single report brings an arrow key
and other new keys with it, XType takes only the arrow. A key already held
before the arrow arrived still counts.

Moving by a word (Ctrl+Left/Right) passes over a note's hidden formatting, so
it stops once at each word whether or not the text is bold, italic or
underlined.

Undo takes back typing a word at a time, a run of Backspace or Delete in one
step, and a formatting change, paste or cut in one step each; a new edit after
an undo discards what could have been redone. The history lasts while the note
stays open (it is cleared when the note is opened, and on returning from the
menu) and is limited in size: about 256 KB on the X4 Pro and X4 v2 ("Classic") (PSRAM) and 12 KB on the X3 and X4 v1 (USB-C),
oldest steps dropped first. An edit larger than the limit clears it.

The bar at the top of a note shows the note's name, the page, and on button
models the battery level. On the X4 Pro it also has the on-screen keyboard
button, `<` and `>` to turn half a page, and, when no Bluetooth keyboard is
connected, a **Keyboard not connected** button that opens the Keyboard screen
for pairing.

The text moves half a page at a time. When typing runs off the bottom of the
screen, the lower half of the page moves to the top and you carry on in the
middle, so the last half page stays in view; the bar then reads `Page 1-1/2`,
then `Page 2`, `Page 2-1/2`, and so on. Moving up off the top does the same in
the other direction, and Page Up / Page Down and the page buttons move half a
page too.

### Formatting

Formatting can be triggered either with **key commands** (`Cmd` or `Ctrl`) or by
**typing Markdown live** — both convert directly into Rich Text so the page always
reads cleanly as it will look (no second preview pane):

| Format | Key command (Cmd or Ctrl) | Live Markdown trigger |
| --- | --- | --- |
| **Bold** | `Cmd/Ctrl + B` | `**bold text**` |
| *Italic* | `Cmd/Ctrl + I` | `*italicized text*` or `_italic_` |
| ***Bold + Italic*** | `Cmd/Ctrl + B` + `I` | `***both***` |
| Underline | `Cmd/Ctrl + U` | `__underline__` or `<u>underline</u>` |
| Heading 1 / 2 / 3 | `Cmd/Ctrl + Shift + 1` / `2` / `3` | `# ` / `## ` / `### ` at start of line |
| Blockquote | — | `> ` at start of line (renders indented with a 3 px left bar) |
| Ordered list | `Cmd/Ctrl + Shift + 7` | `1. ` or `1) ` (up to 9 digits) at start of line |
| Bullet list | `Cmd/Ctrl + Shift + 8` | `- `, `* `, or `+ ` at start of line |
| Inline `code` | — | `` `code` `` (JetBrains Mono + subtle stipple pill) |
| Horizontal rule | — | `---` on a blank line (full-width 2 px divider + new line below) |
| Current date / time | — | `@today` (`MMM DD, YYYY`) · `@time` (`HH:MM AM/PM`, using Settings Time zone when clock is set) |

- **With text highlighted** (Shift + arrows, Home, End, Page Up/Down, or
  Cmd/Ctrl+A for the whole note), bold, italic and underline apply to the
  highlighted text; pressing the same keys again removes the format.
- **With nothing highlighted**, style keys apply to what you type next: press
  Cmd/Ctrl+B, type a word, press Cmd/Ctrl+B again. On all devices (X3, X4 v1,
  X4 v2 ("Classic"), and X4 Pro), the top bar shows `B`, `I`, and `U` badges
  while they are on (unless hidden in full-screen mode via Cmd/Ctrl+F).
- **Live Markdown**: `# `, `## `, `### `, `> `, `- `, `* `, `+ `, and `1. ` / `1) `
  convert on `Space`; `---` converts immediately on the third hyphen; inline spans
  convert when you type the closing delimiter (with `Cmd/Ctrl+Z` restoring the raw
  characters). Non-matching, escaped, or mid-line punctuation (`2 * 3 * 4`,
  `foo_bar_baz`, `\*literal\*`, `hello ---`) stays literal text, and `*` / `_` /
  `<u>` inside `` `backticks` `` stay literal. `@today` and `@time` expand on the
  final letter (case-insensitive) to `"Dec 05, 2026"` / `"09:11 PM"` in the
  configured **Time zone** once the clock is set (staying literal inside
  backticks, email addresses, or when escaped/unset).
- **Headings, blockquotes, lists & rules**: headings/lists toggle back to plain
  text with the same key command; `Enter` inside a blockquote or list continues
  the block (and `Enter` on an empty item exits to a plain paragraph);
  `Backspace` at the start of any formatted block returns it to plain text.

While text is highlighted, a bar along the bottom helps: on the X3, X4 v1 (USB-C),
and X4 v2 ("Classic") it lists the key commands; on the X4 Pro it has buttons
to tap for **B**, *I*, U, H1, H2, H3, Copy, Cut and Delete (Paste once
something has been copied). The text area ends above the bar, so it never
covers the line you are on.

Notes are saved as Rich Text (`.rtf`) files in `/XType/notes`, a standard format that
Word, Pages, Google Docs and TextEdit can open (preserving headings, bold, italic,
underline, inline `Courier New` code, left-bordered blockquotes, and horizontal
rules). Notes written with earlier versions of XType (Markdown `.md` files) are
converted once, the first time this version starts: each is rewritten as `.rtf`,
read back to check it, and only then is the old file removed.

### Note settings and times

In a note, press the OK button or `Cmd/Ctrl+,` or on X4 Pro short-press the
bottom capacitive Home button (short-pressing again returns to the note;
long-pressing exits straight to the Home menu). The screen shows the note's
name and a table of **Last saved** and **Last synced** (each with its word
count and time), then **Save / Sync** (starts a Google Drive sync directly from
the open note, with up to 3 handshake retries), **Rename** (the next sync
renames the Drive file instead of uploading a copy), **Delete note** (removes
the note from the device while keeping any copy already synced to Google
Drive), **Backlight** on the X4 Pro, and **Go home**.

The X3 and X4 v1 (USB-C) have no battery-backed clock (X4 Pro and X4 v2
("Classic") include a BM8563 RTC). XType sets its clock from the network at
each sync and carries it across sleep and restarts with the chip's low-power
timer, which is not precise: expect it to drift, probably by minutes a day
(not measured). If the clock has never been set, or power was lost since, times
show as "Time not known" until the next sync and the main menu leaves them out.
Times default to UTC unless configured under **Settings → Time zone** (23 global
zones saved to `/XType/config.json`) or via `xt tz <posix-tz>` over USB.

### Screen speed

The X3's, X4 v1's, X4 v2 ("Classic")'s, and X4 Pro's panels sit behind a controller chip, and every change to
the screen is one update that has to finish before the next can start. XType
splits non-flashing updates into two paths so typing stays fast while full page
changes stay crisp:

- **Typing, cursor movement, highlighting, and moving within a menu**: uses
  XType's short custom waveform over only the region that changed. On the X4 Pro
  (UC8179) a keystroke takes about 97 ms (measured); its panel is run at its
  fastest frame rate for these updates (12 frames). On the X4 v1 (USB-C) (SSD1677), the
  typing waveform runs 4 frames at 50 Hz (~86 ms measured) with zero white-hold
  blink per keystroke, alternating with a trailing 200 Hz `TypeHold` every 8th
  update (`~89 ms`) to keep menus and sustained typing crisp. On the X3
  (UC8253, 792×528), changed columns and rows are sent via `PTIN` narrow partial
  window at 16 MHz SPI and driven inside `PTIN` at max PLL (`0x0F`, 11 frames,
  `~89 ms` warm measured) alongside a `RISING`-edge `BUSY` interrupt wait,
  byte-blitted `Canvas::drawGlyph()` fast paths, 32-bit word-wise `rehash()`,
  and instant FreeRTOS input task notifications. On X4 v2 ("Classic") (Beta),
  `SSD1677` and `UC8179` panel batches use these same fast quick waveforms,
  while `UC8279` batches safely use FreeInk SDK partial refreshes until tuned
  on physical hardware.
- **Whole-screen page and menu transitions** (changes over 8 KB, such as
  switching menus, flipping menu pages, or half-page flips in a note): uses each
  panel's built-in factory partial waveform (`FAST_REFRESH`, the same method
  CrossPoint uses) with power rails kept up between updates (`0xFC`/`0x3C` on
  X4 v1 (USB-C) so internal temperature reloads cleanly, ~499 ms warm; ~636–640 ms warm on
  X4 Pro).
- **When you pause** after a quick update (about 0.6 s), a short settle pass
  darkens the new text. It does not flash the screen. The pause is long enough
  that the pass does not start between two words and hold up the next key.
- **Small changes far apart** (the cursor leaving one line for another) are
  sent on the X4 Pro as separate small windows rather than one large one.
- **A clean refresh**, the one that flashes the whole screen black and white
  and removes all ghosting, happens only: when you ask for it (a quick press
  of the power button, `Cmd/Ctrl+R` on any screen, or `Cmd/Ctrl+L` in a note),
  on message, sleep and hand-over
  screens, on the first screen after start-up, and at a change of the whole
  screen once 250 quick updates have gone by since the last one.

Button presses and keys made while the screen is updating are queued, so you
can type ahead of the display.

On X3 (`UC8253`), every 16th update resets `PTL` to the full panel inside `PTIN`
to give unchanged pixels a 5-frame hold (`~153 ms` warm); on X4 v1 (`SSD1677`), every 8th update runs a 10 ms
trailing hold at 200 Hz so normal typing has no background blink. Paired-keyboard
reconnect status stays steadily on `"Searching..."` so idle menus never redraw.

Some ghosting does build up between clean refreshes; that is the price of the
speed. Panel rails drop **1.5 s** after the last update, and on X4 v1 (USB-C) (`SSD1677`)
the controller enters **Deep Sleep Mode 2** (`0x10 = 0x03`) after **2.5 s**
idle so bright lighting never greys or speckles a static note or menu (waking on
the next keystroke in ~296 ms or page transition in ~378 ms). On X3 (`UC8253`),
idle settle runs inside `PTIN` at 600 ms and `POF` at max PLL (`~21 ms`) + full-window reset
drop the rails after 1.5 s (`~127 ms` PON / `~2.1 s` clean on the next wake). On X4 Pro, the first keystroke after a rail drop takes
about 125 ms longer while rails power up again.

### Saving

A note is written to the SD card 2.5 seconds after you stop typing, at least
every 20 seconds while you keep typing, and whenever you leave the note, sleep,
sync or exit. Each save writes a temporary file and then swaps it in, so a
power cut leaves either the previous version or the new one. If a save fails,
a message says so, the status bar shows **NOT SAVED**, XType keeps retrying,
and it will not sleep, switch notes or exit over the unsaved text without
telling you.

The device sleeps after 10 minutes without input. On waking, XType reopens the
note at the cursor.

## Limits

- **Keyboards**: Bluetooth LE only (the ESP32-C3 has no Bluetooth Classic
  radio), US QWERTY layout, standard 6-key reports.
- **Note size**: a note is held in memory while open, up to 48 KB (roughly
  8,000 words). That is what still fits once Wi-Fi has been used, which keeps
  about 22 KB of memory for good.
- **Characters**: typing produces ASCII. Notes that already contain accented
  Latin letters or typographic punctuation display correctly; other scripts
  show as boxes (and are preserved in the file).
- **Sync** is one-way, device to Drive.
- **Files**: notes are Rich Text (`.rtf`). In other apps a list item appears
  as its bullet or number, a tab, and the text, rather than as that app's own
  list. Fonts and sizes other than XType's headings, colours, tables and
  pictures in a `.rtf` file put on the card by hand are not kept.
- **Clock**: set only by a sync, approximate between syncs (see
  [Note settings and times](#note-settings-and-times)).

## Not yet verified

- reTerminal Sticky SSD1677 speed and image quality were tested on one V1 unit;
  results may vary across panels and temperatures. SSD2677 (V2) and
  deep-sleep/wake remain unverified. The V1 unit has also been exercised with
  buttons, touch, Bluetooth, SD, and ordinary display updates.
- Keyboards that ask for a passkey when pairing (one keyboard has been paired,
  used for typing, and reconnected by itself after restarts).
- The guard on auto-repeat doing its job in a real stall. The test keyboard
  answers the question it relies on in about 45 ms, and the decoder's part is
  covered by host tests, but a stalled link could not be produced on demand.
- Renaming a note that is already on Drive (the next sync should rename the
  Drive file), and a second sync after editing a note. One sync has completed
  on the device; the files it put on Drive were not inspected by the author.
- How far the clock drifts between syncs.
- Holding the physical power button to sleep, and holding the physical OK
  button for note settings (both were triggered over the USB console only).
- Waking by a long press. Nothing but the button can wake the device, so this
  could not be run from the console at all. In case the button should read
  wrongly, the fourth press in a row wakes the device however short it is.
- Installing through Launcher's SD menu (development used USB; the result is the
  same image in the same slot).
- Sleep/wake in each dual-boot firmware keeping that firmware selected, and
  CrossPoint's refusal of in-app OTA/SD firmware updates while XType is in
  and X4 Pro (both XType -> CrossPoint and CrossPoint -> XType switching have been
  verified on both X4 v1 (USB-C) and X4 Pro).
- X4 Pro `EXT1` long-press wake from deep sleep, non-UC8179 X4 Pro panel
  batches (physical verification used a UC8179 X4 Pro unit; SSD1677 X4 Pro builds
  remain untested in hardware), and the latest UI/display updates on X4 Pro.
- X3 `UC8279d` panel batch (physical verification used a `UC8253` X3 unit).
- Flashing via the Web Serial browser UI against physical hardware (checked in
  host `node:test` suites and Chromium UI load against `manifest.json`).
- X4 v1 (USB-C) battery sampling through a full discharge (verified plugged in and full at
  4.17–4.19 V reading 100%, not yet watched down through lower charge levels).
- Undo and redo on a device: covered by host tests (including random edits
  undone and redone in full), not yet used for real writing.
- Disconnecting Google Drive and signing in to a second account, and the
  Wi-Fi page's Forget: written and compiled, not exercised on a device by the
  author.
- Whether text drawn at the X4 Pro's fastest frame rate is as dark and even as
  before. It was timed, not judged by eye by the author.
- Opening a note's `.rtf` file in Word, Google Docs or Pages. The files were
  checked with macOS `textutil`, which read the text, bold, italic, underline
  and heading sizes back correctly.
- A Google Drive sync from this build (the first one uploads every note again
  as a `.rtf` file).
- The touch Copy and Cut buttons, and the "No keyboard" pill in portrait: drawn
  and covered by host tests, not pressed on the device by the author.
- How often the screen wants a clean refresh in long sessions. Quick updates
  are used for everything now; the waveforms were written from the
  controllers' documentation and timed on the device.

On its first ever start on the test device, creating the `/XType` folder failed
partway and left an empty file of that name. The cause was not found: it has
not recurred, and a 25-round write/verify self-test passes. XType now removes
such a leftover and retries, verifies every save by reading it back before the
previous version is replaced, and builds SdFat with CrossPoint's fixes for the
X4 v1 (USB-C)'s shared display/SD bus.

## Building

```sh
.tools/venv/bin/pio run                       # builds dist/XType.bin (ESP32-C3 X4 v1 (USB-C))
.tools/venv/bin/pio run -e x3                 # builds dist/XType-x3.bin (ESP32-C3 X3)
.tools/venv/bin/pio run -e x4c                # builds dist/XType-x4c.bin (ESP32-S3 X4 v2 ("Classic"), Beta)
.tools/venv/bin/pio run -e x4pro              # builds dist/XType-x4pro.bin (ESP32-S3 X4 Pro)
.tools/venv/bin/pio run -e sticky             # builds dist/XType-sticky.bin (Seeed reTerminal Sticky)
crosspoint/build.sh --target all              # builds dist/CrossPoint-XType.bin and CrossPoint-XType-x4pro.bin
scripts/build_guide_pdf.sh                    # regenerates docs/XType-Guide.pdf
scripts/build_web.sh                          # assembles web/firmware/ + web/emu/ + manifest.json
scripts/deploy_web.sh                         # publishes web/ to orphan gh-pages branch
node --test web/test.mjs                      # Web Flasher unit & manifest checks
tests/host/run.sh                             # host tests (AddressSanitizer + UBSan)
tests/host/render.sh out/                     # renders sample screens to PNG
.tools/venv/bin/python tools/fontgen.py       # regenerates the bitmap fonts
scripts/flash_app.sh [--start-xtype]          # write dist/XType.bin over USB (or --bin dist/XType-x3.bin / -x4c.bin / -x4pro.bin)
scripts/flash_standalone.sh [--x3|--x4c|--x4pro] --replace-launcher
                                              # make XType the only firmware on the device
scripts/flash_dual.sh [--x3|--x4c|--x4pro] --replace-firmware dist/CrossPoint-XType.bin
                                              # install XType and CrossPoint side by side
.tools/venv/bin/python tools/x4.py            # USB console: logs, screen dumps, test keys
```

The USB console (`src/Console.h`) accepts `xt` commands for provisioning and
testing: `xt config <id> <secret>` writes `/XType/config.json`, `xt type` and
`xt key` inject input, `xt screen` dumps the display contents, `xt sdtest N`
runs the card self-test, `xt info` reports memory, battery percentage/voltage (mV), and Bluetooth state, `xt tz`
sets the time zone, `xt time` shows the clock, `xt lut N` tries a frame count
for the quick screen updates, `xt pll N` tries a frame-rate setting for them on
the X4 Pro, `xt keylog 1` logs every report the keyboard sends and the key it
becomes (off by default: it puts what is typed in the log), `xt epd` reads the display controller's status
and factory settings, `xt replay` / `xt replaystat` measure how promptly keys reach the app, `xt kb`
asks the keyboard whether it is there and dumps recent raw HID reports/decoder
state, and `xt kbreconnect` drops and re-establishes the BLE link.
On the reTerminal Sticky, `xt buttons` also reports raw Up/Down levels and
whether GT911 is initialized or currently tracking a touch; its serial log
includes the GT911 probe result. Run `xt btnlog 1` to trace GPIO levels, button
events, touch contact edges, and touch events queued for the app; use `xt btnlog
0` to stop the trace. Sticky builds also log when the app consumes a queued
touch or key event.

Log lines are never waited for: if nothing is reading the USB port they are
dropped. (Waiting for room in the port's buffer, which is the Arduino default,
froze the app for two seconds at every log line whenever a device was plugged
into a computer with no program reading the port. `xt txwait 100` brings that
back for testing, and `xt replay` types by itself so the port can be closed.)

`scripts/flash_app.sh` reads the device's partition table first and refuses to
write unless it finds Launcher-X4's layout, XType's own standalone layout, or
the two-slot XType + CrossPoint layout (`partitions_dual.csv`); it only writes
the app (unless `--start-xtype` is passed on a dual-boot device, which also
blanks `otadata` at `0xE000` so the device restarts into XType).

The `sticky` image is an app binary only; the X4-specific flashing scripts and
browser flasher do not support the reTerminal Sticky. Preserve the device's
bootloader and partition layout when installing it. The tested SSD1677 unit
boots and operates with SD, touch, buttons, Bluetooth, and display updates;
deep-sleep/wake and SSD2677 (V2) remain unverified.

The toolchain lives in `.tools/` (a standalone Python with PlatformIO) and
PlatformIO's packages in `~/.platformio`.

## Layout

| Path | Contents |
| --- | --- |
| `lib/xcore` | Portable core, no Arduino dependencies, host-tested |
| `src` | Device code: hardware, keyboard, storage, Wi-Fi, Drive, screens |
| `lib/BleKeyboardHost` | FreeInk's BLE HID host with one addition (see its README) |
| `freeink-sdk` | FreeInk SDK (submodule): display, buttons, SD card, power |
| `crosspoint` | Reproducible CrossPoint Reader dual-boot patch and isolated build script |
| `web` | Browser Web Serial flasher (`index.html`, `app.js`, `partitions.js`, `md5.js`, `test.mjs`) |
| `partitions_dual.csv` | Two-slot partition table for XType (`ota_0`) + CrossPoint (`ota_1`) |
| `tools`, `tests`, `scripts`, `docs` | Font generator, tests, build/deploy helpers, PDF manual (`docs/XType-Guide.pdf`) |

## Credits and licences
XType is licensed under the [MIT License](https://github.com/arussellturner/XType?tab=readme-ov-file#:~:text=licensed%20under%20the-,MIT%20License.,-FreeInk%20SDK%20(MIT)).

XType is licensed under the [MIT License](LICENSE).

- [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) (MIT) for the X3 / X4 v1 (USB-C) / X4 v2 ("Classic") / X4 Pro
  display, input, storage and Bluetooth host drivers, and
  [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)
  (MIT) as the reference for bringing the board up and for its direct
  `otadata` slot-switching logic (`src/network/OtaBootSwitch.cpp`, used in
  `src/Hw.cpp`).
- [esptool-js](https://github.com/espressif/esptool-js) (Apache-2.0) for in-browser
  Web Serial flashing in `web/`.
- Fonts: [Literata](https://github.com/googlefonts/literata),
  [Atkinson Hyperlegible](https://www.brailleinstitute.org/freefont/) and
  [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), all under the
  SIL Open Font License 1.1 (texts in `tools/fonts/`).
- NimBLE-Arduino, SdFat, ArduinoJson and QRCode under their own licences.
