// Editing view over a TextBuffer: cursor movement, word wrap, formatting and
// e-paper-friendly scrolling. The note is laid out with its formatting
// (headings, bold, italic, underline, lists; see RichText.h), which is applied
// with the editor's commands and never typed.
//
// Scrolling is page-like on purpose: every scroll is a whole-screen change on
// e-paper. When the cursor leaves the screen the view moves by half a page, so
// half a screenful of typing follows before the next move and the half that
// stays gives the context.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "xcore/Canvas.h"
#include "xcore/Font.h"
#include "xcore/RichText.h"
#include "xcore/TextBuffer.h"

namespace xcore {

// One visual (wrapped) line: text bytes [start, end).
struct Line {
  size_t start = 0;
  size_t end = 0;
  bool hard = false;  // ends at a '\n' located at `end`
  bool last = false;  // final line of the document
  size_t next() const { return hard ? end + 1 : end; }
};

struct SelectionFormat {
  bool bold = false;
  bool italic = false;
  bool underline = false;
  uint8_t headingLevel = 0;  // 0 = none, 1..3 = H1..H3
};

class Editor {
 public:
  explicit Editor(TextBuffer& buffer) : buf_(buffer), parser_(buffer) {}

  // Layout parameters; call one of these before use and whenever the font or
  // the screen changes.
  //
  // Plain: the text as typed, in one font, `rows` lines to a screen.
  void setLayout(const Font* font, int width, int rows);
  // Formatted: headings, bold, lists and the rest drawn as they read, in a text
  // area `height` px tall. sizeIndex is the body size (0 = XS .. 5 = XXL).
  void setLiveLayout(int sizeIndex, int width, int height);
  bool live() const { return live_; }
  const Font* font() const { return font_; }
  int lineAdvance() const;  // pixels between baselines
  int rows() const { return rows_; }

  // Resets the view for newly loaded text; the cursor is clamped to the text and
  // snapped back to a character boundary.
  void reset(size_t cursor = 0);

  size_t cursor() const { return cursor_; }
  size_t top() const { return top_; }
  bool hasSelection() const { return anchor_ != cursor_; }
  size_t selStart() const { return anchor_ < cursor_ ? anchor_ : cursor_; }
  size_t selEnd() const { return anchor_ < cursor_ ? cursor_ : anchor_; }
  bool clearSelection();
  // The selected text with its formatting codes, for paste().
  std::string selectedText() const;
  SelectionFormat selectionFormat() const;

  // --- Formatting ------------------------------------------------------------
  // Bold, italic or underline (an rt:: style bit). With a selection: on for all
  // of it, or off if all of it has it already. Without one: on or off for what
  // is typed next.
  bool toggleStyle(uint8_t bit);
  // Heading 1..3, a bullet list or a numbered list, for the paragraphs the
  // selection touches or else the cursor's: on, or off if all of them are
  // that already.
  bool toggleHeading(int level);
  bool toggleList(bool numbered);
  // The style the next typed character will have.
  SelectionFormat typingFormat() const;
  // Typed text. Like insert(), but it takes the style chosen with toggleStyle(),
  // and a line break carries the style and a list on to the new paragraph (on
  // an empty list item it ends the list instead).
  bool type(const char* text, size_t len);
  using ClockTextFn = std::string (*)(bool wantTime, void* ctx);
  void setClockProvider(ClockTextFn fn, void* ctx = nullptr) {
    clockFn_ = fn;
    clockCtx_ = ctx;
  }
  // Text from selectedText(): inserted with its formatting.
  bool paste(const char* text, size_t len);

  // Undo and redo. Each edit is one step, except that a run of typing is undone
  // a word at a time and a run of Backspace or Delete all at once. A new edit
  // after an undo drops what could have been redone. The history holds at most
  // setUndoLimit() bytes (oldest steps go first; one edit larger than the limit
  // clears it), and reset() empties it. True if the text changed.
  bool undo();
  bool redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  void setUndoLimit(size_t bytes);
  void clearUndo();

  // Changes how much of the text area is in view (rows in the plain layout,
  // px in the rendered one) without moving the view unless the cursor would
  // be hidden: for something that covers the bottom of the area for a while.
  void resizeView(int rows, int height);

  // --- Editing. Each returns true if the text changed. -----------------------
  bool insert(const char* text, size_t len);  // false when the note is full
  bool backspace();
  bool del();
  bool deleteWordBack();

  // --- Movement --------------------------------------------------------------
  void left(bool select = false);
  void right(bool select = false);
  void wordLeft(bool select = false);
  void wordRight(bool select = false);
  void up(bool select = false);
  void down(bool select = false);
  void lineStart(bool select = false);
  void lineEnd(bool select = false);
  // Half a page: the view moves, as far as the note goes, and the cursor moves
  // with it, keeping its place on the screen. Once the start or the end of the
  // note is in view, only the cursor moves.
  void pageUp(bool select = false);
  void pageDown(bool select = false);
  void docStart(bool select = false);
  void docEnd(bool select = false);
  // Moves the cursor to the character nearest to `(relX, relY)` relative to
  // the text area origin (clearing any selection). Returns true if the cursor
  // or selection changed.
  bool tap(int relX, int relY);
  bool selectWordAt(int relX, int relY);
  bool selectParagraphAt(int relX, int relY);
  bool selectAll();
  bool beginHoldSelect(int relX, int relY);
  bool updateHoldSelect(int relX, int relY);

  // Draws the visible lines with the top-left of the text area at (x, y), and
  // the cursor unless showCursor is false. Returns true if this draw scrolled
  // the view (the caller may prefer a cleaner refresh for a whole-screen change).
  bool draw(Canvas& canvas, int x, int y, bool showCursor = true);

  size_t wordCount() const;

  // The view moves half a page at a time, and always sits a whole number of
  // half pages below the start of the note (a page is one screen: `rows` lines
  // in the plain layout, the height of the text area in the rendered one).
  // This is that number: 0 at the start, 1 after the first move down, and so
  // on, so page 1 is 0, page 1 1/2 is 1, page 2 is 2.
  int halfPage() const { return halfPage_; }

  // --- Line model of the plain layout (public for tests) ---------------------
  Line lineAt(size_t lineStart) const;         // lineStart must begin a visual line
  Line lineContaining(size_t offset) const;
  bool nextLine(Line& line) const;
  bool prevLine(Line& line) const;

 private:
  size_t paraStart(size_t offset) const;
  size_t prevChar(size_t offset) const;  // offset > 0
  size_t nextChar(size_t offset) const;  // offset < size
  uint32_t codepointAt(size_t offset, size_t* len) const;
  int advanceOf(uint32_t cp) const;
  int xOfOffset(const Line& line, size_t offset) const;
  size_t offsetAtX(const Line& line, int x) const;
  size_t lastCursorSlot(const Line& line) const;
  void moveVertical(int lines, bool select);
  void movePage(int dir, bool select);
  void liveMovePage(int dir, bool select);
  void afterEdit();
  bool ensureVisible();
  void snapTop();
  size_t offsetAt(int relX, int relY) const;
  void wordBoundsAt(size_t pos, size_t& start, size_t& end) const;
  bool deleteSelection();
  // Formatting codes sit in the text (RichText.h). The cursor never rests among
  // them: canon() gives the one place it may be for a spot on the screen.
  size_t canon(size_t pos) const;
  void settle(bool select);  // after a move: canon(), and drop the selection unless extending it
  void canonCaret();
  uint8_t styleAt(size_t pos) const;  // style in force at pos
  rt::Kind kindAt(size_t para) const;
  bool paraEmpty(size_t para) const;  // nothing to see in it
  void normalizePara(size_t pos);     // drops style codes that change nothing
  void eraseRange(size_t a, size_t b);
  bool applyStyle(size_t a, size_t b, uint8_t bit, bool on);
  bool toggleKind(rt::Kind kind);
  struct InlineMdMatch {
    size_t openStart = 0;
    size_t openEnd = 0;
    size_t closeStart = 0;
    uint8_t bits = 0;
  };
  bool tryMarkdownBlock();
  bool tryMarkdownRule();
  bool tryClockMacro(char ch);
  bool findInlineMarkdown(char ch, InlineMdMatch& out) const;
  bool applyInlineMarkdown(const InlineMdMatch& m);
  bool typeNewline();
  bool pendingValid() const { return hasPending_ && anchor_ == cursor_ && pendingAt_ == cursor_; }

  // Formatted layout. A VLine is one visual line of it.
  struct VLine;
  void liveFill(VLine& line) const;
  VLine liveFirst(size_t para) const;  // first visual line of the block starting at para
  bool liveNextInBlock(VLine& line) const;
  bool liveNext(VLine& line) const;
  bool livePrev(VLine& line) const;
  VLine liveLineContaining(size_t offset) const;
  int liveXOf(const VLine& line, size_t offset) const;
  size_t liveOffsetAtX(const VLine& line, int x) const;
  void liveMoveVertical(int lines, bool select);
  bool liveEnsureVisible();
  void liveDrawLine(Canvas& canvas, const VLine& line, int x0, int y, bool showCursor) const;
  bool liveDraw(Canvas& canvas, int x0, int y0, bool showCursor);

  // Every change to the text goes through these two, which note it for undo.
  bool bufInsert(size_t pos, const char* text, size_t len);
  void bufErase(size_t pos, size_t len);
  struct UndoOp {
    bool insert;       // text was put in at pos; otherwise it was taken out from there
    uint32_t pos;
    std::string text;
  };
  enum class UndoKind : uint8_t { Other, Typing, TypingSpace, Backspace, Delete };
  struct UndoStep {
    std::vector<UndoOp> ops;  // in the order they were made
    uint32_t cursorBefore = 0;
    uint32_t cursorAfter = 0;
    UndoKind kind = UndoKind::Other;
    uint32_t bytes = 0;
  };
  struct UndoScope;  // one user action: opens a step, closes it on the way out
  void undoBegin(UndoKind kind);
  void undoEnd();
  void undoNote(bool insert, size_t pos, const char* text, size_t len);
  void undoTrim();
  bool undoApply(UndoStep& step, bool forward);
  std::vector<UndoStep> undo_;
  std::vector<UndoStep> redo_;
  UndoStep open_;             // the step being recorded
  int undoDepth_ = 0;
  bool undoReplaying_ = false;
  bool undoTooBig_ = false;   // the open step outgrew the limit: the history cannot hold it
  bool undoRunBroken_ = false;  // the cursor was moved since the last step: a run of typing ends
  size_t undoBytes_ = 0;
  size_t undoLimit_ = 16 * 1024;

  TextBuffer& buf_;
  rt::Parser parser_;
  bool live_ = false;
  int height_ = 0;  // rendered layout: px of text area
  const Font* font_ = nullptr;
  int width_ = 0;
  int rows_ = 1;
  size_t cursor_ = 0;
  size_t anchor_ = 0;
  size_t holdWordStart_ = 0;
  size_t holdWordEnd_ = 0;
  bool hasPending_ = false;  // a style has been chosen for what is typed next
  uint8_t pending_ = 0;      // that style
  size_t pendingAt_ = 0;     // where the cursor was then; the choice lapses if it moves
  bool keepView_ = false;
  size_t top_ = 0;
  int halfPage_ = 0;       // how many half pages top_ is below the start of the note
  bool realign_ = false;   // top_ may be off the half-page grid (new layout, new text)
  bool viewMoved_ = false; // Page Up/Down moved the view; the next draw reports it as a scroll
  int preferredX_ = -1;  // remembered column for consecutive up/down moves
  ClockTextFn clockFn_ = nullptr;
  void* clockCtx_ = nullptr;
};

}  // namespace xcore
