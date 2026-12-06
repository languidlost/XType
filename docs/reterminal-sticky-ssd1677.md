# reTerminal Sticky SSD1677 V1: tuning notes and porting roadmap

This guide records the XType changes physically tested on one Seeed reTerminal
Sticky with the SSD1677 V1 controller, and gives a future coding agent a
hardware-specific path for adapting the approach to Draftling or another app.
It does not certify the SSD2677 V2 or other SSD1677 modules.

## Result on the tested unit

The latest typing waveform produced these serial timings during sustained
editing:

| Update | Panel `refresh` wait | End-to-end | Data |
| --- | ---: | ---: | ---: |
| Small fast window | 190–191 ms | 197–199 ms | 168–504 bytes in the supplied log |
| Fast full-frame update | 190–191 ms | 262 ms | 48,000 bytes |
| Idle clean refresh | 1,691 ms | 1,778 ms | Full cleanup |

The end-to-end figures are the `[epd] fast window` / `[epd] fast frame` logs;
`refresh` is the SSD1677 BUSY wait. Small windows are therefore dominated by
the panel waveform, while a full frame adds transfer and setup time. The user
reports no noticeable ghosting or fading at the final setting. Treat these as
measurements from one panel, not a guaranteed timing or image-quality spec.

## What changed in XType

### Application update routing and power policy

[`src/Hw.cpp`](../src/Hw.cpp) is the app-level path from the canvas to the
display:

- Sticky page-mode changes with a small dirty rectangle use
  `EInkDisplay::displayWindow()` instead of sending the full framebuffer.
  Windows are limited to 8,192 bytes and require spare heap; display-window
  x-coordinates and widths must be byte-aligned (multiples of 8 pixels).
- The Sticky path uses the SDK's panel-specific SSD1677 driver. It does not use
  XType's X4-specific typing waveform.
- The rails stay up during active typing. The app powers them down after 5
  seconds without an update.
- After 120 partial updates, a clean refresh is pending; it runs after a
  600-ms pause. This periodic cleanup is distinct from the short fast waveform.

The thresholds are app policy, not controller requirements. A different app
should choose them based on its input rate, acceptable recovery interval, idle
power, and observed image quality.

### Sticky SSD1677 driver path

The board-specific SSD1677 configuration is in
[`Ssd1677Driver.cpp`](../freeink-sdk/libs/display/FreeInkDisplay/src/driver/Ssd1677Driver.cpp):

- `ssd1677StickyTextConfig()` attaches the Sticky fast LUT without changing the
  shared X4 LUT.
- The regular Sticky config retains Seeed's booster startup values and vendor
  full-refresh sequence (`0xF7`). Its fast fallback sequence is `0xFC`, with
  shutdown bits cleared so the caller can keep the rails on.
- For the custom fast LUT path, `setCustomLut()` uploads the LUT and the driver
  activates it with `CTRL2=0xCC`. This is not the X4 `0x1C` shortcut. The X4
  shortcut is not a safe substitute: on Sticky it can select the OTP full
  waveform instead of the partial waveform.
- The fast update writes the new image to BW RAM and uses RED RAM as the prior
  image for differential transitions. Keep that old/new plane contract intact
  when porting to a different display API.

### Final custom LUT

[`Ssd1677Luts.h`](../freeink-sdk/libs/display/FreeInkDisplay/src/lut/Ssd1677Luts.h)
defines `lut_fast_sticky_burst`, a 110-byte SSD1677 table. `setCustomLut()`
writes the first 105 bytes as the waveform/timing table, then applies the final
five bytes to the gate, source, and VCOM voltage registers.

| LUT field | Final value | Purpose |
| --- | --- | --- |
| LUT0 and LUT3 transition classes | All `0x00` | Leave unchanged classes at VSS to avoid repeatedly driving static pixels |
| LUT1 / LUT2 first transition slot | `0xA8` / `0x54` | Retain the changed-pixel drive pattern |
| Active phase timing | `[3, 6, 1, 1, 0]` | 11-frame schedule at the configured 100-Hz group |
| Frame-rate bytes | `[0x42, 0x22, 0x22, 0x22, 0x22]` | Keep the measured frame-rate configuration |
| Sticky voltage tail | `[0x17, 0x41, 0xA8, 0x32, 0x30]` | Keep the panel-specific VGH, VSH1, VSH2, VSL, and VCOM values |

The static-class suppression follows the relevant idea in
[Fastwave-Eink-Driver](https://github.com/bootdsc/Fastwave-Eink-Driver), but
the Fastwave panel is not the Sticky panel. The final waveform is an
experimentally tuned, panel-specific combination: transition bytes informed
by the Metalio SSD1677 waveform, unchanged-class suppression, and the Sticky
voltage tail. Do not copy its voltages or timing to another panel without
validation. No voltage increase was needed.

### Tuning history

The original vendor partial waveform measured about 472 ms BUSY / 478 ms per
small window. A 13-frame `[3, 8, 1, 1]` schedule with the same frame-rate
configuration measured about 210–211 ms BUSY / 217–219 ms end-to-end. Suppressing
the unchanged classes resolved the reported fading and mottling. Shortening
only the long active phase from 8 to 6 cycles gave the final 190–191 ms BUSY /
197–199 ms window measurements while preserving the reported image quality.

An earlier, more aggressive five-frame attempt was faster (about 181 ms BUSY /
188 ms per window) but produced significant ghosting. This is why the final
tuning retains the longer transition schedule instead of minimizing BUSY time
at any cost.

## Roadmap for a future Draftling port

Use this sequence rather than transplanting XType's changes blindly:

1. **Confirm the exact display.** Verify that the board is a reTerminal Sticky
   with SSD1677 V1, 800×480 glass, and the expected SPI/control wiring. Detect
   SSD2677 V2 separately; this tuning is not validated for it. A matching
   resolution or controller name alone does not establish waveform
   compatibility.
2. **Trace the app-to-driver path.** Find how Draftling schedules drawing,
   computes dirty rectangles, stores the previous frame, selects the panel
   driver, and powers down the display. Keep the Sticky choice board-specific;
   do not alter a shared SSD1677/X4 waveform as a shortcut.
3. **Establish a baseline on hardware.** Log framebuffer bytes, window
   dimensions, controller BUSY time, and total update time separately. Record
   small typing windows, a full-frame fast update, a clean refresh, and the
   first update after power-down. The XType measurements above are comparison
   points, not acceptance criteria for a different app.
4. **Preserve differential-RAM semantics.** Confirm which controller plane
   holds the new image and which holds the old image, when RAM is synchronized,
   and what happens after a single-buffer update. Keep partial windows
   byte-aligned and ensure pixels outside a window are not accidentally
   refreshed or desynchronized.
5. **Add a Sticky-only LUT and activation path.** Start from the exact tested
   `lut_fast_sticky_burst` only if the target has the same panel/module. Upload
   all 105 waveform bytes and apply the five Sticky voltage bytes via the
   correct SSD1677 registers. Use the external-LUT activation path expected by
   the driver (`0xCC` in this implementation); do not substitute the X4
   `0x1C` shortcut or assume the OTP partial waveform has equivalent timing.
6. **Tune one variable at a time.** Keep the unchanged transition classes at
   VSS and retain the Sticky voltage tail. If speed needs adjustment, change
   the long active phase incrementally, then test sustained typing for contrast,
   mottling, ghosting, and fading. Avoid changing frame rate, voltage, activation
   command, and phase duration together.
7. **Choose app-level recovery policy.** Decide how long to retain analog rails,
   how many partial updates to allow, and when to run a clean pass. Validate the
   trade-offs for Draftling's idle power, writing cadence, and expected session
   length. A fast LUT does not eliminate the need for periodic cleanup.
8. **Test both software and glass.** Add a host assertion for the selected
   board config, uploaded LUT bytes, and activation command. Build the target,
   then test repeated small windows, full-screen transitions, clean recovery,
   idle power-down/wake, and long sessions on the actual device. Repeat at
   representative temperatures and check image quality, not just BUSY timing.

In this repository, the relevant host coverage is
[`test_sticky_ssd2677.cpp`](../freeink-sdk/libs/display/FreeInkDisplay/test/host/test_sticky_ssd2677.cpp)
(it covers both SSD2677 selection and Sticky SSD1677 LUT behavior), run with
[`run_picco.py`](../freeink-sdk/libs/display/FreeInkDisplay/test/host/run_picco.py).
The Sticky firmware build command is `pio run -e sticky`.
