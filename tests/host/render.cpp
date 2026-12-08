// Renders representative screens to PBM files so layout can be checked by eye
// without a device. Usage: tests/host/render.sh <output-dir>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "xcore/Canvas.h"
#include "xcore/Editor.h"
#include "xcore/FontData.h"
#include "xcore/TextBuffer.h"
#include "xcore/TouchKeyboard.h"
#include "xcore/Ui.h"

using namespace xcore;

static std::vector<uint8_t> g_fb(Canvas::kBufferBytes);

// Writes the canvas as the user would see it (logical orientation).
static void save(Canvas& c, const std::string& path) {
  // Read pixels back through the same mapping the canvas draws with: plot a
  // probe canvas would be circular, so decode the panel buffer directly.
  const int w = c.width();
  const int h = c.height();
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) {
    std::perror(path.c_str());
    return;
  }
  std::fprintf(f, "P1\n%d %d\n", w, h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int px = x;
      int py = y;
      switch (c.orientation()) {
        case Orientation::Portrait:
          px = y;
          py = Canvas::kPanelH - 1 - x;
          break;
        case Orientation::Landscape:
          break;
        case Orientation::PortraitFlipped:
          px = Canvas::kPanelW - 1 - y;
          py = x;
          break;
        case Orientation::LandscapeFlipped:
          px = Canvas::kPanelW - 1 - x;
          py = Canvas::kPanelH - 1 - y;
          break;
      }
      const bool white = g_fb[py * Canvas::kPanelStride + (px >> 3)] & (0x80u >> (px & 7));
      std::fputc(white ? '0' : '1', f);
    }
    std::fputc('\n', f);
  }
  std::fclose(f);
}

// A formatted note. Formatting is held as hidden one-byte codes (RichText.h):
// \x01..\x05 at the start of a paragraph make it H1, H2, H3, a bullet or a
// numbered item; \x10..\x17 switch bold (1), italic (2) and underline (4).
static const char* kSample =
    "\x01Morning pages\n"
    "The ferry left at \x11six\x10, and nobody on the dock seemed to mind the \x12" "cold\x10. I had a thermos, a "
    "notebook, and the \x14vague idea\x10 that I would finally finish the chapter.\n"
    "\n"
    "\x02Things to fix\n"
    "\x04The opening is too slow\n"
    "\x04" "Cut the second flashback\n"
    "\x04Rename the dog\n"
    "\n"
    "\x03The plan\n"
    "\x05" "Draft\n"
    "\x05Rest\n"
    "\x05Revise\n"
    "\n"
    "Last line, with the cursor after it.";

static void pageLabel(const Editor& ed, bool touch, char* out, size_t n) {
  const int hp = ed.halfPage();
  if (touch) {
    std::snprintf(out, n, "%d%s", hp / 2 + 1, hp % 2 ? ".5" : "");
  } else {
    std::snprintf(out, n, "Page %d%s", hp / 2 + 1, hp % 2 ? "-1/2" : "");
  }
}

int main(int argc, char** argv) {
  ui::setPlainUi(true);  // the list UI, as shipped on both devices
  const std::string out = argc > 1 ? argv[1] : ".";
  Canvas c(g_fb.data());
  TextBuffer buf;
  buf.allocate(8192);
  buf.insert(0, kSample, std::strlen(kSample));
  const std::string text(kSample);

  const struct {
    Orientation o;
    const char* tag;
  } orients[] = {{Orientation::Portrait, "portrait"}, {Orientation::Landscape, "landscape"}};

  for (int family = 0; family < fontFamilyCount(); ++family)
    for (const auto& oc : orients) {
      setFontFamily(family);
      const std::string famTag = family == 0 ? "" : std::string("_") + fontFamilyName(family);
      c.setOrientation(oc.o);

      // The note as it reads on the X4 (buttons, status bar).
      ui::setPlainUi(true);
      for (int size : {0, 2, 4}) {
        const ui::TextArea area = ui::noteTextArea(c, false);
        Editor ed(buf);
        ed.setLiveLayout(size, area.width, area.height);
        ed.reset(buf.size());
        c.clear();
        ed.draw(c, area.x, area.y);
        char page[24];
        pageLabel(ed, false, page, sizeof(page));
        ui::drawStatusBar(c, "Morning pages", "87%", nullptr, page);
        save(c, out + "/note" + famTag + "_" + oc.tag + "_size" + std::to_string(size) + ".pbm");
      }

      ui::setPlainUi(true);

      // A selection on the X4: the key commands along the bottom.
      // The same on the X4 Pro: top bar and tappable buttons.
      for (int touch = 0; touch < 2; ++touch) {
        ui::setPlainUi(true);
        ui::TextArea area = ui::noteTextArea(c, touch != 0);
        area.height -= ui::selectionBarHeight(c, touch == 0);
        Editor ed(buf);
        ed.setLiveLayout(2, area.width, area.height);
        ed.reset(text.find("thermos"));
        for (int i = 0; i < 3; ++i) ed.wordRight(true);
        ed.toggleStyle(rt::kBold);
        c.clear();
        ed.draw(c, area.x, area.y);
        const SelectionFormat fmt = ed.selectionFormat();
        ui::SelectionMenuState st;
        st.hasSelection = true;
        st.helpOnly = touch == 0;
        st.bold = fmt.bold;
        st.italic = fmt.italic;
        st.underline = fmt.underline;
        st.headingLevel = fmt.headingLevel;
        ui::drawSelectionMenu(c, st, c.height());
        char page[24];
        pageLabel(ed, touch != 0, page, sizeof(page));
        if (touch) {
          ui::drawNoteTopBar(c, "Morning pages", page, false, nullptr, family == 1);
        } else {
          ui::drawStatusBar(c, "Morning pages", "87%", nullptr, page);
        }
        save(c, out + "/select" + famTag + "_" + oc.tag + (touch ? "_touch" : "") + ".pbm");
        ed.toggleStyle(rt::kBold);  // leave the shared text as it was
      }
      ui::setPlainUi(true);

      c.clear();
      ui::drawSleepScreen(c);
      save(c, out + "/sleep" + famTag + "_" + oc.tag + ".pbm");
      c.clear();
      ui::drawSleepScreen(c, "The last changes could not be saved.");
      save(c, out + "/sleep_warning" + famTag + "_" + oc.tag + ".pbm");

      // Home on the X4: a plain list worked with the buttons. The same look
      // serves its settings and note settings.
      {
        ui::setPlainUi(true);
        const bool swap = oc.o == Orientation::Landscape;
        const ui::ButtonIcon icons[4] = {
            ui::ButtonIcon::Back,
            ui::ButtonIcon::Confirm,
            swap ? ui::ButtonIcon::Down : ui::ButtonIcon::Up,
            swap ? ui::ButtonIcon::Up : ui::ButtonIcon::Down,
        };
        ui::Menu menu;
        menu.title = "XType";
        menu.add("New note");
        menu.items.back().plus = true;
        menu.add("Morning pages", "", true, "64 words \xC2\xB7 saved 11/30/26 9:02 AM \xC2\xB7 synced 11/30/26 9:05 AM");
        menu.add("Chapter seven", "", true, "1204 words \xC2\xB7 saved 11/29/26 8:14 PM \xC2\xB7 not synced");
        menu.add("Shopping list", "", true, "8 words \xC2\xB7 not synced");
        menu.add("All notes", ">");
        menu.add("Settings", ">");
        menu.items.back().ruleAbove = true;
        menu.add("Keyboard", "Connected");
        menu.add("Wi-Fi", "Not set up");
        menu.add("Sync / Save", ">");
        menu.add("Exit to Launcher");
        menu.selected = 2;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        menu.draw(c);
        ui::drawButtonBar(c, icons);
        save(c, out + "/menu" + famTag + "_" + oc.tag + ".pbm");

        ui::Menu set;
        set.title = "Settings";
        set.add("Font", fontFamilyName(family));
        set.add("Font size", "M");
        set.add("Orientation", orientationName(oc.o));
        set.add("Time zone", "Pacific");
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        set.draw(c, true, true);
        ui::drawButtonBar(c, icons);
        save(c, out + "/settings" + famTag + "_" + oc.tag + ".pbm");

        ui::Menu note;
        note.title = "Morning pages";
        note.addStat("Last saved", "64 words", "11/30/26 9:02 AM");
        note.addStat("Last synced", "61 words", "11/29/26 9:05 PM");
        note.add("Save / Sync", "");
        note.add("Rename");
        note.add("Delete note");
        note.add("Go home", {}, false, {}, false, true);
        note.backFocused = true;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        note.draw(c, true, true);
        ui::drawButtonBar(c, icons);
        save(c, out + "/note_settings" + famTag + "_" + oc.tag + ".pbm");

        ui::TextField field;
        field.text = "Chapter seven";
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        ui::drawTextEntry(c, "New note", "Type a name, then press Enter.", field, nullptr);
        ui::drawHintBar(c, "Enter: create   Esc: cancel");
        save(c, out + "/entry" + famTag + "_" + oc.tag + ".pbm");

        ui::Menu kbMenu;
        kbMenu.title = "Keyboard";
        kbMenu.badge = "Keychron K3";
        kbMenu.badgeCheck = true;
        kbMenu.add("Switch to Cardputer BLE");
        kbMenu.add("Pair a new keyboard", {}, false, {}, true);
        kbMenu.items.back().ruleAbove = true;
        kbMenu.add("Forget Keychron K3");
        kbMenu.items.back().ruleAbove = true;
        kbMenu.add("Forget Cardputer BLE");
        kbMenu.selected = 1;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        kbMenu.draw(c, true, true);
        ui::drawButtonBar(c, icons);
        save(c, out + "/keyboard" + famTag + "_" + oc.tag + ".pbm");
        ui::setPlainUi(true);
      }

      // The same lists on the X4 Pro: worked by touch, so no button bar, a Back
      // button on inner pages, and square buttons to turn the page.
      {
        ui::Menu menu;
        menu.title = "XType";
        menu.add("New note");
        menu.items.back().plus = true;
        menu.add("Morning pages", "", true, "64 words \xC2\xB7 saved 11/30/26 9:02 AM \xC2\xB7 synced 11/30/26 9:05 AM");
        menu.add("Chapter seven", "", true, "1204 words \xC2\xB7 saved 11/29/26 8:14 PM \xC2\xB7 not synced");
        menu.add("Shopping list", "", true, "8 words \xC2\xB7 not synced");
        menu.add("All notes", ">");
        menu.add("Settings", ">");
        menu.items.back().ruleAbove = true;
        menu.add("Keyboard", "Connected");
        menu.add("Wi-Fi", "Not set up");
        menu.add("Sync / Save", ">");
        menu.add("Backlight", "Off");
        menu.add("Switch to CrossPoint");
        menu.selected = 2;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        menu.draw(c, false, false);
        save(c, out + "/menu" + famTag + "_" + oc.tag + "_touch.pbm");

        ui::Menu set;
        set.title = "Settings";
        set.add("Font", fontFamilyName(family));
        set.add("Font size", "M");
        set.add("Orientation", orientationName(oc.o));
        set.add("Time zone", "Pacific");
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        set.draw(c, false, true);
        save(c, out + "/settings" + famTag + "_" + oc.tag + "_touch.pbm");

        ui::Menu pnote;
        pnote.title = "Morning pages";
        pnote.addStat("Last saved", "64 words", "11/30/26 9:02 AM");
        pnote.addStat("Last synced", "Not synced", " ");
        pnote.add("Save / Sync", "");
        pnote.add("Rename");
        pnote.add("Delete note");
        pnote.add("Backlight", "Off");
        pnote.add("Go home", {}, false, {}, false, true);
        pnote.backFocused = true;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        pnote.draw(c, false, true);
        save(c, out + "/note_settings" + famTag + "_" + oc.tag + "_touch.pbm");

        ui::Menu zones;
        zones.title = "Time zone";
        for (int k = 0; k < 23; ++k) zones.add("Zone " + std::to_string(k + 1), k == 3 ? "Active" : "");
        zones.selected = 3;
        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        zones.draw(c, false, true);
        save(c, out + "/zones" + famTag + "_" + oc.tag + "_touch.pbm");

        c.clear();
        ui::drawStatusBar(c, "XType", "87%");
        ui::drawBacklightPanel(c, true, 60, 40, true, 3);
        save(c, out + "/backlight" + famTag + "_" + oc.tag + "_touch.pbm");
      }

      c.clear();
      ui::drawStatusBar(c, "XType", "87%");
      ui::drawQr(c, "Sign in to Google", "Scan with your phone, sign in, and enter this code:", "HJKL-QWRT", 33,
                 [](void*, int x, int y) { return ((x * 31 + y * 17 + x * y) % 5) < 2; }, nullptr);
      ui::drawHintBar(c, "Waiting for approval...   Back: cancel");
      save(c, out + "/qr" + famTag + "_" + oc.tag + ".pbm");
    }

  // The on-screen keyboard (X4 Pro) in every orientation, and its other layers.
  setFontFamily(0);
  const struct {
    Orientation o;
    const char* tag;
  } oskOrientations[] = {
      {Orientation::Portrait, "portrait"},
      {Orientation::Landscape, "landscape"},
      {Orientation::PortraitFlipped, "portrait_flipped"},
      {Orientation::LandscapeFlipped, "landscape_flipped"},
  };
  for (const auto& oc : oskOrientations) {
    c.setOrientation(oc.o);
    ui::TouchKeyboard kb;
    TextBuffer tb;
    tb.allocate(4096);
    const char* hello = "\x02Hello X4 Pro\nTesting the \x11on-screen\x10 keyboard.";
    tb.insert(0, hello, std::strlen(hello));
    Editor ed(tb);
    ui::TextArea ta = ui::noteTextArea(c, true);
    ta.height = kb.top(c) - ta.y - 4;
    ed.setLiveLayout(1, ta.width, ta.height);
    ed.reset(tb.size());
    c.clear();
    ed.draw(c, ta.x, ta.y);
    kb.draw(c);
    ui::drawNoteTopBar(c, "Notes", "1", true, nullptr, true);
    save(c, out + "/osk_editor_" + oc.tag + ".pbm");
  }
  {
    c.setOrientation(Orientation::Portrait);
    ui::TouchKeyboard kb;
    kb.setLayer(ui::TouchKeyboard::Layer::Numbers);
    c.clear();
    ui::drawStatusBar(c, "XType", "94%", nullptr, nullptr, true, true);
    ui::TextField field;
    field.text = "MyWiFiPassword!";
    ui::drawTextEntry(c, "Wi-Fi password", "Network: HomeWiFi", field, nullptr);
    kb.draw(c);
    save(c, out + "/osk_entry_portrait.pbm");

    kb.setLayer(ui::TouchKeyboard::Layer::Symbols);
    c.clear();
    ui::drawNoteTopBar(c, "Note", "1", true);
    kb.draw(c);
    save(c, out + "/osk_symbols_portrait.pbm");

    c.setOrientation(Orientation::Landscape);
    c.clear();
    ui::drawNoteTopBar(c, "Note", "1", true);
    kb.draw(c);
    save(c, out + "/osk_symbols_landscape.pbm");
  }
  return 0;
}
