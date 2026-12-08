#include "xcore/Editor.h"

#include <cstring>
#include <string>
#include <vector>

namespace xcore {

namespace {
constexpr int kTabSpaces = 4;
constexpr int kCursorWidth = 2;

bool isWordByte(char c) {
  // Bytes >= 0x80 are parts of non-ASCII letters; treat them as word characters.
  const auto u = static_cast<unsigned char>(c);
  return u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '\'' ||
         u == '_';
}

bool isAsciiAlnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
}  // namespace

// One visual line of the rendered layout (see "Rendered layout" below).
struct Editor::VLine {
  size_t start = 0;  // text bytes [start, end); a block's first line starts where the block does
  size_t end = 0;
  bool hard = false;    // ends at the '\n' located at `end`
  bool last = false;    // final line of the document
  bool first = false;   // first visual line of its block
  bool tail = false;    // last visual line of its block
  rt::Pos from;         // where its tokens start
  rt::Pos drawEnd;      // end of what is drawn
  rt::Pos after;        // where the block's next line starts
  rt::Block block;
  const Font* font = nullptr;  // the block's font: line height and cursor size
  int height = 0;  // px the line takes, `lead` included
  int lead = 0;    // px of space above the text (before a heading)
  int indent = 0;  // px from the left edge to the text
};

void Editor::setLayout(const Font* font, int width, int rows) {
  live_ = false;
  font_ = font;
  width_ = width;
  rows_ = rows < 1 ? 1 : rows;
  preferredX_ = -1;
  snapTop();  // line breaks moved, so the old top may no longer start a line
  realign_ = true;
}

void Editor::setLiveLayout(int sizeIndex, int width, int height) {
  live_ = true;
  parser_.setSize(sizeIndex);
  font_ = &face(Face::Regular, parser_.size());
  width_ = width;
  height_ = height;
  rows_ = height / lineAdvance() < 1 ? 1 : height / lineAdvance();
  preferredX_ = -1;
  snapTop();
  realign_ = true;
}

void Editor::snapTop() {
  // The layout can be set after new text is loaded and before reset(), so
  // neither the top nor the cursor is known to lie inside the text yet.
  const size_t size = buf_.size();
  const size_t t = top_ > size ? size : top_;
  top_ = live_ ? liveLineContaining(t).start : lineContaining(t).start;
}

int Editor::lineAdvance() const { return font_->lineHeight + font_->px / 8; }

void Editor::reset(size_t cursor) {
  clearUndo();
  cursor_ = cursor > buf_.size() ? buf_.size() : cursor;
  // A saved cursor can land inside a multi-byte character if the file changed
  // underneath it; back up to the start of that character.
  int guard = 0;
  while (cursor_ > 0 && cursor_ < buf_.size() && (static_cast<unsigned char>(buf_.at(cursor_)) & 0xC0) == 0x80 &&
         guard++ < 3) {
    --cursor_;
  }
  cursor_ = canon(cursor_);
  anchor_ = cursor_;
  hasPending_ = false;
  holdWordStart_ = holdWordEnd_ = cursor_;
  keepView_ = false;
  top_ = 0;
  halfPage_ = 0;
  viewMoved_ = false;
  realign_ = true;
  preferredX_ = -1;
  ensureVisible();
}

uint32_t Editor::codepointAt(size_t offset, size_t* len) const {
  char tmp[4];
  const size_t n = buf_.copy(offset, sizeof(tmp), tmp);
  size_t i = 0;
  const uint32_t cp = utf8Next(tmp, n, i);
  *len = i;
  return cp;
}

int Editor::advanceOf(uint32_t cp) const {
  if (cp == '\t') return kTabSpaces * font_->advance(' ');
  if (cp < 0x20) return 0;
  return font_->advance(cp);
}

size_t Editor::prevChar(size_t offset) const {
  size_t j = offset - 1;
  int steps = 0;
  while (j > 0 && steps < 3 && (static_cast<unsigned char>(buf_.at(j)) & 0xC0) == 0x80) {
    --j;
    ++steps;
  }
  size_t len = 0;
  codepointAt(j, &len);
  return (j + len == offset) ? j : offset - 1;
}

size_t Editor::nextChar(size_t offset) const {
  size_t len = 0;
  codepointAt(offset, &len);
  return offset + len;
}

size_t Editor::paraStart(size_t offset) const {
  while (offset > 0 && buf_.at(offset - 1) != '\n') --offset;
  return offset;
}

Line Editor::lineAt(size_t lineStart) const {
  Line line;
  line.start = lineStart;
  const size_t size = buf_.size();
  size_t i = lineStart;
  int x = 0;
  size_t breakAt = 0;  // offset just past the last run of spaces; 0 = none yet
  while (i < size) {
    if (buf_.at(i) == '\n') {
      line.end = i;
      line.hard = true;
      return line;
    }
    size_t len = 0;
    const uint32_t cp = codepointAt(i, &len);
    const int adv = advanceOf(cp);
    if (cp == ' ') {
      // Spaces never force a wrap: they hang past the margin, and the line may
      // break after them.
      x += adv;
      i += len;
      breakAt = i;
      continue;
    }
    if (x + adv > width_ && i > lineStart) {
      line.end = (breakAt > lineStart) ? breakAt : i;  // no space on the line: break mid-word
      return line;
    }
    x += adv;
    i += len;
  }
  line.end = size;
  line.last = true;
  return line;
}

bool Editor::nextLine(Line& line) const {
  if (line.last) return false;
  line = lineAt(line.next());
  return true;
}

bool Editor::prevLine(Line& line) const {
  if (line.start == 0) return false;
  Line cur = lineAt(paraStart(line.start - 1));
  while (cur.next() != line.start) {
    if (cur.last) break;  // defensive: line.start was not a real line start
    cur = lineAt(cur.next());
  }
  line = cur;
  return true;
}

Line Editor::lineContaining(size_t offset) const {
  Line line = lineAt(paraStart(offset));
  for (;;) {
    if (line.last) return line;
    // The newline position belongs to a hard line; the wrap position of a soft
    // line belongs to the line after it.
    if (line.hard ? offset <= line.end : offset < line.end) return line;
    line = lineAt(line.next());
  }
}

size_t Editor::lastCursorSlot(const Line& line) const {
  if (line.hard || line.last || line.end == line.start) return line.end;
  return prevChar(line.end);
}

int Editor::xOfOffset(const Line& line, size_t offset) const {
  int x = 0;
  size_t i = line.start;
  while (i < offset && i < line.end) {
    size_t len = 0;
    x += advanceOf(codepointAt(i, &len));
    i += len;
  }
  return x;
}

size_t Editor::offsetAtX(const Line& line, int x) const {
  const size_t limit = lastCursorSlot(line);
  int cx = 0;
  size_t i = line.start;
  while (i < limit) {
    size_t len = 0;
    const int adv = advanceOf(codepointAt(i, &len));
    if (cx + adv / 2 >= x) break;  // nearer to the left edge of this character
    cx += adv;
    i += len;
  }
  return i;
}

// --- Editing ----------------------------------------------------------------

// --- Undo ---------------------------------------------------------------------------

struct Editor::UndoScope {
  Editor& ed;
  UndoScope(Editor& e, UndoKind kind) : ed(e) { ed.undoBegin(kind); }
  ~UndoScope() { ed.undoEnd(); }
};

namespace {
constexpr uint32_t kUndoStepCost = 40;  // rough bookkeeping bytes per step and per change
constexpr size_t kUndoMergeMax = 4096;  // a run of typing or deleting is not merged beyond this
}  // namespace

bool Editor::bufInsert(size_t pos, const char* text, size_t len) {
  if (!buf_.insert(pos, text, len)) return false;
  if (!undoReplaying_) {
    const bool own = undoDepth_ == 0;  // a change outside any action: a step of its own
    if (own) undoBegin(UndoKind::Other);
    undoNote(true, pos, text, len);
    if (own) undoEnd();
  }
  return true;
}

void Editor::bufErase(size_t pos, size_t len) {
  const size_t size = buf_.size();
  if (pos > size) pos = size;
  if (len > size - pos) len = size - pos;
  if (len == 0) return;
  if (!undoReplaying_) {
    const bool own = undoDepth_ == 0;
    if (own) undoBegin(UndoKind::Other);
    if (undoTooBig_ || len + open_.bytes > undoLimit_) {
      undoTooBig_ = true;  // too much to keep a copy of
    } else {
      std::string gone(len, '\0');
      buf_.copy(pos, len, gone.data());
      undoNote(false, pos, gone.data(), len);
    }
    buf_.erase(pos, len);
    if (own) undoEnd();
    return;
  }
  buf_.erase(pos, len);
}

void Editor::undoBegin(UndoKind kind) {
  if (undoDepth_++ > 0) return;
  open_ = UndoStep{};
  open_.kind = kind;
  open_.cursorBefore = static_cast<uint32_t>(cursor_);
  open_.bytes = kUndoStepCost;
  undoTooBig_ = false;
}

void Editor::undoNote(bool insert, size_t pos, const char* text, size_t len) {
  if (undoTooBig_ || len == 0) return;
  if (len + open_.bytes > undoLimit_) {
    undoTooBig_ = true;
    return;
  }
  // Text typed on after the last insert, or removed just before the last
  // removal (Backspace), extends that change instead of adding one.
  if (!open_.ops.empty()) {
    UndoOp& last = open_.ops.back();
    if (insert && last.insert && pos == last.pos + last.text.size()) {
      last.text.append(text, len);
      open_.bytes += static_cast<uint32_t>(len);
      return;
    }
    if (!insert && !last.insert && pos + len == last.pos) {
      last.text.insert(0, text, len);
      last.pos = static_cast<uint32_t>(pos);
      open_.bytes += static_cast<uint32_t>(len);
      return;
    }
    if (!insert && !last.insert && pos == last.pos) {  // Delete: the next text along
      last.text.append(text, len);
      open_.bytes += static_cast<uint32_t>(len);
      return;
    }
  }
  open_.ops.push_back(UndoOp{insert, static_cast<uint32_t>(pos), std::string(text, len)});
  open_.bytes += kUndoStepCost + static_cast<uint32_t>(len);
}

void Editor::undoEnd() {
  if (--undoDepth_ > 0) return;
  if (undoTooBig_) {
    // The text changed in a way the history could not record, so nothing in it
    // can be replayed any more.
    clearUndo();
    return;
  }
  if (open_.ops.empty()) return;
  open_.cursorAfter = static_cast<uint32_t>(cursor_);
  redo_.clear();
  const bool runBroken = undoRunBroken_;
  undoRunBroken_ = false;
  // A run of typing joins the step before it up to the end of a word (and the
  // spaces after it); a run of Backspace or Delete joins into one step.
  if (!undo_.empty()) {
    UndoStep& prev = undo_.back();
    const bool contiguous = !runBroken && prev.cursorAfter == open_.cursorBefore &&
                            prev.bytes + open_.bytes < kUndoMergeMax;
    bool join = false;
    if (contiguous) {
      if (open_.kind == UndoKind::Typing) join = prev.kind == UndoKind::Typing;
      if (open_.kind == UndoKind::TypingSpace) join = prev.kind == UndoKind::Typing || prev.kind == UndoKind::TypingSpace;
      if (open_.kind == UndoKind::Backspace) join = prev.kind == UndoKind::Backspace;
      if (open_.kind == UndoKind::Delete) join = prev.kind == UndoKind::Delete;
    }
    if (join) {
      for (UndoOp& op : open_.ops) {
        UndoOp& last = prev.ops.back();
        uint32_t added = static_cast<uint32_t>(op.text.size());
        if (op.insert && last.insert && op.pos == last.pos + last.text.size()) {
          last.text += op.text;
        } else if (!op.insert && !last.insert && op.pos + op.text.size() == last.pos) {
          last.text.insert(0, op.text);
          last.pos = op.pos;
        } else if (!op.insert && !last.insert && op.pos == last.pos) {
          last.text += op.text;
        } else {
          prev.ops.push_back(std::move(op));
          added += kUndoStepCost;
        }
        prev.bytes += added;
        undoBytes_ += added;
      }
      prev.cursorAfter = open_.cursorAfter;
      prev.kind = open_.kind;
      open_ = UndoStep{};
      undoTrim();
      return;
    }
  }
  undoBytes_ += open_.bytes;
  undo_.push_back(std::move(open_));
  open_ = UndoStep{};
  undoTrim();
}

void Editor::undoTrim() {
  size_t drop = 0;
  while (undoBytes_ > undoLimit_ && drop < undo_.size()) {
    undoBytes_ -= undo_[drop].bytes;
    ++drop;
  }
  if (drop > 0) undo_.erase(undo_.begin(), undo_.begin() + static_cast<std::ptrdiff_t>(drop));
}

void Editor::setUndoLimit(size_t bytes) {
  undoLimit_ = bytes;
  undoTrim();
}

void Editor::clearUndo() {
  undo_.clear();
  redo_.clear();
  undoBytes_ = 0;
  open_ = UndoStep{};
  undoTooBig_ = false;
}

// Replays a step backwards (undo) or forwards (redo). False if the text could
// not be put back (no memory for it), in which case the history is dropped.
bool Editor::undoApply(UndoStep& step, bool forward) {
  undoReplaying_ = true;
  bool ok = true;
  const size_t n = step.ops.size();
  for (size_t k = 0; k < n && ok; ++k) {
    const UndoOp& op = step.ops[forward ? k : n - 1 - k];
    if (op.insert == forward) {
      ok = buf_.insert(op.pos, op.text.data(), op.text.size());
    } else {
      buf_.erase(op.pos, op.text.size());
    }
  }
  undoReplaying_ = false;
  undoRunBroken_ = true;  // typing after an undo or redo starts a step of its own
  size_t at = forward ? step.cursorAfter : step.cursorBefore;
  if (at > buf_.size()) at = buf_.size();
  cursor_ = anchor_ = canon(at);
  hasPending_ = false;
  keepView_ = false;
  afterEdit();
  return ok;
}

bool Editor::undo() {
  if (undo_.empty()) return false;
  UndoStep step = std::move(undo_.back());
  undo_.pop_back();
  undoBytes_ -= step.bytes;
  if (!undoApply(step, false)) {
    clearUndo();
    return true;
  }
  redo_.push_back(std::move(step));
  return true;
}

bool Editor::redo() {
  if (redo_.empty()) return false;
  UndoStep step = std::move(redo_.back());
  redo_.pop_back();
  if (!undoApply(step, true)) {
    clearUndo();
    return true;
  }
  undoBytes_ += step.bytes;
  undo_.push_back(std::move(step));
  return true;
}

void Editor::afterEdit() {
  preferredX_ = -1;
  // An edit can pull a word up onto the line above the top of the screen, so
  // the stored top may no longer begin a line. If so, the lines above the view
  // are no longer a whole number of half pages either.
  const size_t before = top_;
  snapTop();
  if (top_ != before) realign_ = true;
}

bool Editor::deleteSelection() {
  if (!hasSelection()) return false;
  eraseRange(selStart(), selEnd());
  return true;
}

// Removes [a, b) and leaves the caret there. The text after the gap keeps the
// style it had: where the style in force before the gap differs, a style code
// is put in to say so.
void Editor::eraseRange(size_t a, size_t b) {
  const size_t size = buf_.size();
  if (b > size) b = size;
  if (a >= b) return;
  const uint8_t after = styleAt(b);
  bufErase(a, b - a);
  if (a < buf_.size() && buf_.at(a) != '\n' && styleAt(a) != after) {
    const char code = rt::styleCode(after);
    bufInsert(a, &code, 1);  // one byte where more than one was just removed: it fits
  }
  cursor_ = anchor_ = a;
  hasPending_ = false;
  normalizePara(a);
  cursor_ = anchor_ = canon(cursor_);
  keepView_ = false;
  afterEdit();
}

bool Editor::insert(const char* text, size_t len) {
  UndoScope undoScope(*this, UndoKind::Other);
  if (len == 0) return false;
  if (hasSelection()) {
    const size_t selLen = selEnd() - selStart();
    if (len > selLen && buf_.size() - selLen + len > buf_.capacity()) return false;
    eraseRange(selStart(), selEnd());
  }
  if (!bufInsert(cursor_, text, len)) return false;
  cursor_ += len;
  anchor_ = cursor_;
  hasPending_ = false;
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::backspace() {
  UndoScope undoScope(*this, hasSelection() ? UndoKind::Other : UndoKind::Backspace);
  if (hasSelection()) return deleteSelection();
  const size_t ps = paraStart(cursor_);
  size_t lead = ps;  // end of the codes the paragraph starts with
  while (lead < buf_.size() && rt::isCode(buf_.at(lead))) ++lead;
  if (cursor_ <= lead) {
    // At the start of the paragraph's text. A heading or list item becomes a
    // plain paragraph first; a plain one joins the paragraph above.
    if (kindAt(ps) != rt::Kind::Para) {
      bufErase(ps, 1);
      cursor_ = anchor_ = canon(cursor_ > ps ? cursor_ - 1 : ps);
      hasPending_ = false;
      keepView_ = false;
      afterEdit();
      return true;
    }
    if (ps == 0) return false;
    eraseRange(ps - 1, cursor_);
    return true;
  }
  eraseRange(prevChar(cursor_), cursor_);
  return true;
}

bool Editor::del() {
  UndoScope undoScope(*this, hasSelection() ? UndoKind::Other : UndoKind::Delete);
  if (hasSelection()) return deleteSelection();
  const size_t size = buf_.size();
  size_t i = cursor_;
  while (i < size && rt::isCode(buf_.at(i))) ++i;
  if (i >= size) return false;
  size_t end = nextChar(i);
  // A line break goes together with the kind of the paragraph it joined on.
  if (buf_.at(i) == '\n' && end < size && rt::isKindCode(buf_.at(end))) ++end;
  const size_t at = cursor_;
  eraseRange(i, end);
  cursor_ = anchor_ = canon(at < buf_.size() ? at : buf_.size());
  return true;
}

bool Editor::deleteWordBack() {
  UndoScope undoScope(*this, UndoKind::Other);
  if (hasSelection()) return deleteSelection();
  if (cursor_ == 0) return false;
  const size_t from = cursor_;
  wordLeft();
  if (cursor_ >= from) return false;
  eraseRange(cursor_, from);
  return true;
}

// --- Movement ---------------------------------------------------------------

void Editor::left(bool select) {
  keepView_ = false;
  preferredX_ = -1;
  if (!select && hasSelection()) {
    cursor_ = canon(selStart());
    anchor_ = cursor_;
    return;
  }
  // Back over one character that shows (or a line break), and any codes on the way.
  size_t p = cursor_;
  while (p > 0) {
    p = prevChar(p);
    if (!rt::isCode(buf_.at(p))) break;
  }
  cursor_ = p;
  settle(select);
}

void Editor::right(bool select) {
  keepView_ = false;
  preferredX_ = -1;
  if (!select && hasSelection()) {
    cursor_ = canon(selEnd());
    anchor_ = cursor_;
    return;
  }
  size_t p = cursor_;
  const size_t size = buf_.size();
  while (p < size) {
    const bool code = rt::isCode(buf_.at(p));
    p = nextChar(p);
    if (!code) break;
  }
  cursor_ = p;
  settle(select);
}

// Formatting codes take no room on the screen, so a move by a word passes over
// them as if they were not there: a code between two letters does not end a
// word, and one before a word is not a stop. (The cursor's resting place is
// before the codes in front of a word; stopping the walk at a code would leave
// it where it started.)
void Editor::wordLeft(bool select) {
  while (cursor_ > 0 && !isWordByte(buf_.at(cursor_ - 1))) --cursor_;
  while (cursor_ > 0 && (isWordByte(buf_.at(cursor_ - 1)) || rt::isCode(buf_.at(cursor_ - 1)))) --cursor_;
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

void Editor::wordRight(bool select) {
  const size_t size = buf_.size();
  while (cursor_ < size && (isWordByte(buf_.at(cursor_)) || rt::isCode(buf_.at(cursor_)))) ++cursor_;
  while (cursor_ < size && !isWordByte(buf_.at(cursor_))) ++cursor_;
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

void Editor::moveVertical(int lines, bool select) {
  keepView_ = false;
  if (live_) {
    liveMoveVertical(lines, select);
    return;
  }
  Line line = lineContaining(cursor_);
  if (preferredX_ < 0) preferredX_ = xOfOffset(line, cursor_);
  bool moved = false;
  for (int n = lines; n > 0 && nextLine(line); --n) moved = true;
  for (int n = lines; n < 0 && prevLine(line); ++n) moved = true;
  if (moved) cursor_ = offsetAtX(line, preferredX_);
  settle(select);
}

void Editor::up(bool select) { moveVertical(-1, select); }
void Editor::down(bool select) { moveVertical(1, select); }
void Editor::pageUp(bool select) { movePage(-1, select); }
void Editor::pageDown(bool select) { movePage(1, select); }

void Editor::movePage(int dir, bool select) {
  keepView_ = false;
  ensureVisible();  // settle the view the move starts from
  if (live_) {
    liveMovePage(dir, select);
    return;
  }
  const long half = rows_ / 2 > 0 ? rows_ / 2 : 1;
  // The cursor's line and the last line, counted from the start of the note.
  const Line cur = lineContaining(cursor_);
  if (preferredX_ < 0) preferredX_ = xOfOffset(cur, cursor_);
  long index = 0;
  long last = 0;
  for (Line line = lineAt(0);; ++last) {
    if (line.start == cur.start) index = last;
    if (!nextLine(line)) break;
  }
  // The view goes no further than the first one that shows the end of the note.
  const long maxK = last < rows_ ? 0 : (last - rows_ + half) / half;
  long k = halfPage_ + dir;
  if (k > maxK) k = maxK;
  if (k < 0) k = 0;
  // The cursor moves as far as the view does; where the view cannot move, the
  // cursor still moves half a page, towards the start or the end of the note.
  long target = index + (k != halfPage_ ? (k - halfPage_) * half : dir * half);
  if (target < k * half) target = k * half;
  if (target > k * half + rows_ - 1) target = k * half + rows_ - 1;
  if (target > last) target = last;
  if (target < 0) target = 0;
  Line line = lineAt(0);
  Line topLine = line;
  for (long i = 0; i < target || i < k * half; ++i) {
    if (!nextLine(line)) break;
    if (i + 1 == k * half) topLine = line;
    if (i + 1 == target) cursor_ = offsetAtX(line, preferredX_);
  }
  if (target == 0) cursor_ = offsetAtX(lineAt(0), preferredX_);
  if (topLine.start != top_) viewMoved_ = true;
  top_ = topLine.start;
  halfPage_ = static_cast<int>(k);
  settle(select);
}

void Editor::lineStart(bool select) {
  cursor_ = live_ ? liveLineContaining(cursor_).start : lineContaining(cursor_).start;
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

void Editor::lineEnd(bool select) {
  if (live_) {
    const VLine line = liveLineContaining(cursor_);
    cursor_ = line.tail ? line.end : prevChar(line.end);
  } else {
    cursor_ = lastCursorSlot(lineContaining(cursor_));
  }
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

void Editor::docStart(bool select) {
  cursor_ = 0;
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

void Editor::docEnd(bool select) {
  cursor_ = buf_.size();
  settle(select);
  keepView_ = false;
  preferredX_ = -1;
}

// --- View -------------------------------------------------------------------

bool Editor::ensureVisible() {
  if (keepView_) return false;
  if (live_) return liveEnsureVisible();
  const Line target = lineContaining(cursor_);
  const bool pageMoved = viewMoved_;
  viewMoved_ = false;
  if (!realign_ && target.start >= top_) {
    Line line = lineAt(top_);
    for (int row = 0; row < rows_; ++row) {
      if (line.start == target.start) return pageMoved;  // already on screen
      if (!nextLine(line)) break;
    }
  }
  // The view has to move. It goes to a half-page boundary, counted in lines from
  // the start of the note, so this walks the note from its start: fine for the
  // rare move, too slow to do at every keystroke, which is why the check above
  // looks no further than the screen.
  const long half = rows_ / 2 > 0 ? rows_ / 2 : 1;
  long index = 0;  // the cursor's line, counted from the start of the note
  for (Line line = lineAt(0); line.start != target.start; ++index) {
    if (!nextLine(line)) break;
  }
  long k;
  if (!realign_ && target.start < top_) {
    k = index / half;  // moved up off the screen: the nearest view above
  } else {
    // Moved down off the screen, or arrived from elsewhere: the first view that
    // shows the cursor, which leaves it in the lower half with the text that
    // leads up to it above.
    k = index < rows_ ? 0 : (index - rows_ + half) / half;
  }
  realign_ = false;
  Line line = lineAt(0);
  for (long i = 0; i < k * half; ++i) {
    if (!nextLine(line)) break;
  }
  const bool moved = line.start != top_;
  top_ = line.start;
  halfPage_ = static_cast<int>(k);
  return moved || pageMoved;
}

size_t Editor::offsetAt(int relX, int relY) const {
  const int x = relX < 0 ? 0 : relX;
  if (live_) {
    VLine line = liveLineContaining(top_);
    VLine hit = line;
    bool pastEnd = false;
    int y = 0;
    for (;;) {
      if (relY < y + line.height) {
        hit = line;
        pastEnd = false;
        break;
      }
      hit = line;
      y += line.height;
      if (!liveNext(line)) {
        pastEnd = true;
        break;
      }
      if (y + line.height > height_) break;
    }
    return pastEnd ? hit.end : liveOffsetAtX(hit, x);
  }
  const int step = lineAdvance();
  int targetRow = relY < 0 ? 0 : relY / step;
  if (targetRow >= rows_) targetRow = rows_ - 1;
  Line line = lineAt(top_);
  bool pastEnd = false;
  for (int r = 0; r < targetRow; ++r) {
    if (!nextLine(line)) {
      pastEnd = true;
      break;
    }
  }
  return pastEnd ? line.end : offsetAtX(line, x);
}

void Editor::wordBoundsAt(size_t pos, size_t& start, size_t& end) const {
  const size_t size = buf_.size();
  if (size == 0) {
    start = end = 0;
    return;
  }
  if (pos < size && isWordByte(buf_.at(pos))) {
    start = end = pos;
    while (start > 0 && isWordByte(buf_.at(start - 1))) --start;
    while (end < size && isWordByte(buf_.at(end))) ++end;
    return;
  }
  if (pos > 0 && isWordByte(buf_.at(pos - 1))) {
    start = end = pos - 1;
    while (start > 0 && isWordByte(buf_.at(start - 1))) --start;
    while (end < size && isWordByte(buf_.at(end))) ++end;
    return;
  }
  if (pos < size && buf_.at(pos) != '\n') {
    start = pos;
    end = nextChar(pos);
    return;
  }
  start = end = pos;
}

// --- Formatting -----------------------------------------------------------------
//
// See RichText.h for the codes. Two rules keep them out of the writer's way:
//
//   The caret has one resting place for each spot on the screen (canon): right
//   after the character before it, ahead of any codes there, so that typing
//   takes that character's style; or, at the start of a paragraph, after the
//   codes the paragraph starts with.
//
//   A paragraph holds no style code that changes nothing (normalizePara).

size_t Editor::canon(size_t pos) const {
  const size_t size = buf_.size();
  if (pos > size) pos = size;
  const size_t ps = paraStart(pos);
  size_t back = pos;
  while (back > ps && rt::isCode(buf_.at(back - 1))) --back;
  if (back > ps) return back;
  size_t fwd = ps;
  while (fwd < size && rt::isCode(buf_.at(fwd))) ++fwd;
  return fwd;
}

void Editor::settle(bool select) {
  if (undoDepth_ == 0) undoRunBroken_ = true;
  cursor_ = canon(cursor_);
  if (!select) anchor_ = cursor_;
}

void Editor::canonCaret() {
  if (anchor_ == cursor_) cursor_ = anchor_ = canon(cursor_);
}

uint8_t Editor::styleAt(size_t pos) const {
  uint8_t style = 0;
  for (size_t i = paraStart(pos); i < pos; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) style = rt::styleBits(c);
  }
  return style;
}

rt::Kind Editor::kindAt(size_t para) const {
  return para < buf_.size() && rt::isKindCode(buf_.at(para)) ? static_cast<rt::Kind>(buf_.at(para)) : rt::Kind::Para;
}

bool Editor::paraEmpty(size_t para) const {
  for (size_t i = para; i < buf_.size() && buf_.at(i) != '\n'; ++i) {
    if (!rt::isCode(buf_.at(i))) return false;
  }
  return true;
}

void Editor::normalizePara(size_t pos) {
  const size_t ps = paraStart(pos);
  size_t i = ps;
  if (i < buf_.size() && rt::isKindCode(buf_.at(i))) ++i;
  uint8_t style = 0;
  while (i < buf_.size() && buf_.at(i) != '\n') {
    const char c = buf_.at(i);
    bool drop = rt::isKindCode(c);  // a kind code belongs only at the start
    if (rt::isStyleCode(c)) {
      const bool last = i + 1 >= buf_.size() || buf_.at(i + 1) == '\n';
      const bool superseded = !last && rt::isStyleCode(buf_.at(i + 1));
      drop = last || superseded || rt::styleBits(c) == style;
      if (!drop) style = rt::styleBits(c);
    }
    if (!drop) {
      ++i;
      continue;
    }
    bufErase(i, 1);
    if (cursor_ > i) --cursor_;
    if (anchor_ > i) --anchor_;
    if (pendingAt_ > i) --pendingAt_;
  }
}

std::string Editor::selectedText() const {
  if (!hasSelection()) return {};
  const size_t a = selStart();
  const size_t b = selEnd();
  std::string out;
  const uint8_t style = styleAt(a);
  if (style) out.push_back(rt::styleCode(style));  // so that it pastes as it looks
  const size_t head = out.size();
  out.resize(head + (b - a));
  buf_.copy(a, b - a, &out[head]);
  return out;
}

SelectionFormat Editor::selectionFormat() const {
  SelectionFormat fmt;
  if (!hasSelection()) return fmt;
  const size_t a = selStart();
  const size_t b = selEnd();
  // A style counts when every character that shows has it.
  uint8_t all = rt::kBold | rt::kItalic | rt::kUnderline;
  uint8_t style = styleAt(a);
  bool any = false;
  for (size_t i = a; i < b; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) {
      style = rt::styleBits(c);
    } else if (c == '\n') {
      style = 0;
    } else if (!rt::isCode(c)) {
      all &= style;
      any = true;
    }
  }
  if (any) {
    fmt.bold = all & rt::kBold;
    fmt.italic = all & rt::kItalic;
    fmt.underline = all & rt::kUnderline;
  }
  // The heading level the paragraphs share, if they do.
  rt::Kind common = kindAt(paraStart(a));
  for (size_t i = a; i < b; ++i) {
    if (buf_.at(i) == '\n' && i + 1 < b && kindAt(i + 1) != common) common = rt::Kind::Para;
  }
  if (common >= rt::Kind::Heading1 && common <= rt::Kind::Heading3) fmt.headingLevel = static_cast<uint8_t>(common);
  return fmt;
}

SelectionFormat Editor::typingFormat() const {
  SelectionFormat fmt;
  if (hasSelection()) return fmt;
  const uint8_t style = pendingValid() ? pending_ : styleAt(cursor_);
  fmt.bold = style & rt::kBold;
  fmt.italic = style & rt::kItalic;
  fmt.underline = style & rt::kUnderline;
  return fmt;
}

// Sets or clears one style bit over [a, b), which stays selected.
bool Editor::applyStyle(size_t a, size_t b, uint8_t bit, bool on) {
  const bool forward = anchor_ <= cursor_;
  std::string out;
  out.reserve(b - a + 8);
  uint8_t was = styleAt(a);  // the style the text has now, as the walk goes
  uint8_t now = was;         // the style in force in what has been written out
  for (size_t i = a; i < b; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) {
      was = rt::styleBits(c);
    } else if (c == '\n') {
      out.push_back(c);
      was = now = 0;
    } else if (rt::isKindCode(c)) {
      out.push_back(c);
    } else {
      const uint8_t want = on ? static_cast<uint8_t>(was | bit) : static_cast<uint8_t>(was & ~bit);
      if (want != now) {
        out.push_back(rt::styleCode(want));
        now = want;
      }
      out.push_back(c);
    }
  }
  // What follows the selection keeps the style it had.
  size_t selLen = out.size();
  if (b < buf_.size() && buf_.at(b) != '\n' && now != was) out.push_back(rt::styleCode(was));
  if (out.size() > b - a && buf_.size() + (out.size() - (b - a)) > buf_.capacity()) return false;
  bufErase(a, b - a);
  if (!bufInsert(a, out.data(), out.size())) {
    afterEdit();  // out of memory part-way: the text is intact but for its styles
    return false;
  }
  anchor_ = forward ? a : a + selLen;
  cursor_ = forward ? a + selLen : a;
  hasPending_ = false;
  // Tidy every paragraph touched, last first so the offsets above stay good.
  for (size_t p = paraStart(a + out.size());;) {
    normalizePara(p);
    if (p <= a || p == 0) break;
    p = paraStart(p - 1);
  }
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::toggleStyle(uint8_t bit) {
  UndoScope undoScope(*this, UndoKind::Other);
  if (bit != rt::kBold && bit != rt::kItalic && bit != rt::kUnderline && bit != rt::kCode) return false;
  if (!hasSelection()) {
    // For what is typed next. Nothing is written until then.
    const uint8_t here = styleAt(cursor_);
    pending_ = static_cast<uint8_t>((pendingValid() ? pending_ : here) ^ bit);
    pendingAt_ = cursor_;
    hasPending_ = pending_ != here;
    return true;
  }
  const size_t a = selStart();
  const size_t b = selEnd();
  bool any = false;
  bool all = true;
  uint8_t style = styleAt(a);
  for (size_t i = a; i < b; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) {
      style = rt::styleBits(c);
    } else if (c == '\n') {
      style = 0;
    } else if (!rt::isCode(c)) {
      any = true;
      if (!(style & bit)) all = false;
    }
  }
  if (!any) return false;
  return applyStyle(a, b, bit, !all);
}

bool Editor::toggleKind(rt::Kind kind) {
  UndoScope undoScope(*this, UndoKind::Other);
  // The paragraphs to change: those the selection touches (one that it only
  // reaches the start of does not count), or the cursor's.
  const size_t a = selStart();
  const size_t b = selEnd();
  std::vector<size_t> paras;
  bool allMatch = true;
  for (size_t ps = paraStart(a);;) {
    paras.push_back(ps);
    if (kindAt(ps) != kind) allMatch = false;
    size_t nl = ps;
    while (nl < buf_.size() && buf_.at(nl) != '\n') ++nl;
    if (nl >= buf_.size() || nl + 1 >= b) break;
    ps = nl + 1;
  }
  size_t grow = 0;
  if (!allMatch) {
    for (size_t ps : paras) {
      if (kindAt(ps) == rt::Kind::Para) ++grow;
    }
  }
  if (grow > 0 && buf_.size() + grow > buf_.capacity()) return false;

  const char code = rt::kindCode(kind);
  bool changed = false;
  for (size_t idx = paras.size(); idx > 0; --idx) {  // last first: earlier offsets stay good
    const size_t ps = paras[idx - 1];
    const bool has = kindAt(ps) != rt::Kind::Para;
    int delta = 0;
    if (allMatch) {
      bufErase(ps, 1);
      delta = -1;
    } else if (has) {
      if (buf_.at(ps) == code) continue;
      bufErase(ps, 1);
      bufInsert(ps, &code, 1);
    } else {
      if (!bufInsert(ps, &code, 1)) continue;
      delta = 1;
    }
    changed = true;
    if (delta > 0) {
      if (cursor_ >= ps) ++cursor_;
      if (anchor_ >= ps) ++anchor_;
    } else if (delta < 0) {
      if (cursor_ > ps) --cursor_;
      if (anchor_ > ps) --anchor_;
    }
  }
  if (!changed) return false;
  hasPending_ = false;
  canonCaret();
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::toggleHeading(int level) {
  if (level < 1 || level > 3) return false;
  return toggleKind(static_cast<rt::Kind>(level));
}

bool Editor::toggleList(bool numbered) { return toggleKind(numbered ? rt::Kind::Numbered : rt::Kind::Bullet); }

bool Editor::tryMarkdownBlock() {
  const size_t ps = paraStart(cursor_);
  if (kindAt(ps) != rt::Kind::Para) return false;
  char pre[12];
  size_t len = 0;
  for (size_t i = ps; i < cursor_; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) continue;
    if (len >= sizeof(pre)) return false;
    pre[len++] = c;
  }
  if (len == 0) return false;
  rt::Kind kind = rt::Kind::Para;
  if (len <= 3) {
    bool allHash = true;
    for (size_t k = 0; k < len; ++k) {
      if (pre[k] != '#') {
        allHash = false;
        break;
      }
    }
    if (allHash) kind = static_cast<rt::Kind>(len);
  }
  if (kind == rt::Kind::Para && len == 1) {
    if (pre[0] == '>') {
      kind = rt::Kind::Quote;
    } else if (pre[0] == '-' || pre[0] == '*' || pre[0] == '+') {
      kind = rt::Kind::Bullet;
    }
  }
  if (kind == rt::Kind::Para && len >= 2 && len <= 10 && (pre[len - 1] == '.' || pre[len - 1] == ')')) {
    bool allDigits = true;
    for (size_t k = 0; k < len - 1; ++k) {
      if (pre[k] < '0' || pre[k] > '9') {
        allDigits = false;
        break;
      }
    }
    if (allDigits) kind = rt::Kind::Numbered;
  }
  if (kind == rt::Kind::Para) return false;
  UndoScope undoScope(*this, UndoKind::Other);
  eraseRange(ps, cursor_);
  const char code = rt::kindCode(kind);
  if (!bufInsert(ps, &code, 1)) return false;
  cursor_ = anchor_ = canon(ps + 1);
  normalizePara(ps);
  cursor_ = anchor_ = canon(cursor_);
  hasPending_ = false;
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::tryMarkdownRule() {
  const size_t ps = paraStart(cursor_);
  if (kindAt(ps) != rt::Kind::Para) return false;
  size_t dashes = 0;
  for (size_t i = ps; i < cursor_; ++i) {
    const char c = buf_.at(i);
    if (rt::isStyleCode(c)) continue;
    if (c != '-') return false;
    ++dashes;
  }
  if (dashes != 2) return false;
  size_t le = cursor_;
  while (le < buf_.size() && buf_.at(le) != '\n') {
    if (!rt::isCode(buf_.at(le))) return false;
    ++le;
  }
  UndoScope undoScope(*this, UndoKind::Other);
  eraseRange(ps, le);
  const char rule[2] = {rt::kindCode(rt::Kind::Rule), '\n'};
  if (!bufInsert(ps, rule, 2)) return false;
  cursor_ = anchor_ = canon(ps + 2);
  normalizePara(ps);
  normalizePara(ps + 2);
  cursor_ = anchor_ = canon(cursor_);
  hasPending_ = false;
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::tryClockMacro(char ch) {
  if (!clockFn_) return false;
  const bool wantTime = (ch == 'e' || ch == 'E');
  if (!wantTime && ch != 'y' && ch != 'Y') return false;
  const char* prefix = wantTime ? "@tim" : "@toda";
  const size_t prefixLen = wantTime ? 4 : 5;

  const size_t ps = paraStart(cursor_);
  auto isEscaped = [&](size_t pos) {
    size_t k = pos;
    size_t bs = 0;
    while (k > ps && buf_.at(k - 1) == '\\') {
      --k;
      ++bs;
    }
    return (bs & 1u) != 0;
  };
  {
    size_t ticks = 0;
    for (size_t k = ps; k < cursor_; ++k) {
      if (buf_.at(k) == '`' && !isEscaped(k)) ++ticks;
    }
    if ((styleAt(cursor_) & rt::kCode) != 0 || (ticks & 1u) != 0) return false;
  }

  size_t pos = cursor_;
  for (size_t idx = prefixLen; idx > 0; --idx) {
    while (pos > ps && rt::isStyleCode(buf_.at(pos - 1))) --pos;
    if (pos <= ps) return false;
    char c = buf_.at(pos - 1);
    if (rt::isKindCode(c)) return false;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != prefix[idx - 1]) return false;
    --pos;
  }

  const size_t atPos = pos;
  if (isEscaped(atPos)) return false;

  size_t prev = atPos;
  while (prev > ps && rt::isStyleCode(buf_.at(prev - 1))) --prev;
  if (prev > ps && !rt::isKindCode(buf_.at(prev - 1))) {
    const char bc = buf_.at(prev - 1);
    if (isAsciiAlnum(bc) || bc == '.' || bc == '_' || bc == '-' || bc == '+' || bc == '@') return false;
  }

  const std::string repl = clockFn_(wantTime, clockCtx_);
  if (repl.empty()) return false;

  const uint8_t targetStyle = styleAt(atPos);
  const uint8_t afterStyle = styleAt(cursor_);
  const size_t removed = cursor_ - atPos;
  const size_t extra = (afterStyle != targetStyle && cursor_ < buf_.size() && buf_.at(cursor_) != '\n') ? 1 : 0;
  if (buf_.size() + repl.size() + extra > buf_.capacity() + removed) return false;

  UndoScope undoScope(*this, UndoKind::Other);
  bufErase(atPos, removed);
  if (!bufInsert(atPos, repl.data(), repl.size())) return false;
  const size_t end = atPos + repl.size();
  if (end < buf_.size() && buf_.at(end) != '\n' && styleAt(end) != afterStyle) {
    const char code = rt::styleCode(afterStyle);
    bufInsert(end, &code, 1);
  }
  cursor_ = anchor_ = end;
  normalizePara(atPos);
  cursor_ = anchor_ = canon(cursor_);
  hasPending_ = false;
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::findInlineMarkdown(char ch, InlineMdMatch& out) const {
  const size_t ps = paraStart(cursor_);
  auto hasVisibleContent = [&](size_t a, size_t b) {
    for (size_t k = a; k < b; ++k) {
      if (!rt::isCode(buf_.at(k))) return true;
    }
    return false;
  };
  auto isEscaped = [&](size_t pos) {
    size_t k = pos;
    size_t bs = 0;
    while (k > ps && buf_.at(k - 1) == '\\') {
      --k;
      ++bs;
    }
    return (bs & 1u) != 0;
  };
  auto hasUnclosedBacktick = [&](size_t upTo) {
    size_t ticks = 0;
    for (size_t k = ps; k < upTo; ++k) {
      if (buf_.at(k) == '`' && !isEscaped(k)) ++ticks;
    }
    return (ticks & 1u) != 0;
  };

  if (ch == '`') {
    if ((styleAt(cursor_) & rt::kCode) != 0 || isEscaped(cursor_)) return false;
    for (size_t i = cursor_; i > ps;) {
      --i;
      if (buf_.at(i) == '`' && !isEscaped(i)) {
        if (hasVisibleContent(i + 1, cursor_)) {
          out = {i, i + 1, cursor_, rt::kCode};
          return true;
        }
        return false;
      }
    }
    return false;
  }

  if ((styleAt(cursor_) & rt::kCode) != 0 || hasUnclosedBacktick(cursor_)) return false;

  if (ch == '>') {
    if (cursor_ < ps + 3) return false;
    const size_t closeStart = cursor_ - 3;
    const char u = buf_.at(closeStart + 2);
    if (buf_.at(closeStart) != '<' || buf_.at(closeStart + 1) != '/' || (u != 'u' && u != 'U')) return false;
    if (closeStart < ps + 4) return false;
    for (size_t i = closeStart - 3;; --i) {
      const char ou = buf_.at(i + 1);
      if (buf_.at(i) == '<' && (ou == 'u' || ou == 'U') && buf_.at(i + 2) == '>') {
        if (hasVisibleContent(i + 3, closeStart)) {
          out = {i, i + 3, closeStart, rt::kUnderline};
          return true;
        }
        return false;
      }
      if (i == ps) break;
    }
    return false;
  }

  if (ch != '*' && ch != '_') return false;
  const size_t maxRun = (ch == '*') ? 3 : 2;
  size_t closeStart = cursor_;
  while (closeStart > ps && buf_.at(closeStart - 1) == ch) --closeStart;
  const size_t closeRun = (cursor_ - closeStart) + 1;
  if (closeRun > maxRun) return false;

  size_t prev = closeStart;
  while (prev > ps && rt::isStyleCode(buf_.at(prev - 1))) --prev;
  if (prev == ps || rt::isKindCode(buf_.at(prev - 1))) return false;
  const char bc = buf_.at(prev - 1);
  if (bc == ' ' || bc == '\t' || bc == ch || isEscaped(closeStart)) return false;

  for (size_t i = prev; i > ps;) {
    --i;
    if (buf_.at(i) != ch) continue;
    const size_t openEnd = i + 1;
    size_t openStart = i;
    while (openStart > ps && buf_.at(openStart - 1) == ch) --openStart;

    bool valid = !isEscaped(openStart);
    if (valid && ch == '_' && openStart > ps && isAsciiAlnum(buf_.at(openStart - 1))) valid = false;
    if (valid) {
      size_t after = openEnd;
      while (after < closeStart && rt::isStyleCode(buf_.at(after))) ++after;
      if (after >= closeStart || buf_.at(after) == ' ' || buf_.at(after) == '\t' || buf_.at(after) == ch ||
          !hasVisibleContent(openEnd, closeStart)) {
        valid = false;
      }
    }
    if (valid) {
      const size_t openRun = openEnd - openStart;
      if (openRun == closeRun) {
        uint8_t bits = 0;
        if (ch == '*') {
          bits = closeRun == 1 ? rt::kItalic : closeRun == 2 ? rt::kBold : (rt::kBold | rt::kItalic);
        } else {
          bits = closeRun == 1 ? rt::kItalic : rt::kUnderline;
        }
        out = {openStart, openEnd, closeStart, bits};
        return true;
      }
      if (openRun > closeRun) return false;
    }
    i = openStart;
  }
  return false;
}

bool Editor::applyInlineMarkdown(const InlineMdMatch& m) {
  const size_t removed = (m.openEnd - m.openStart) + (cursor_ - m.closeStart);
  if (buf_.size() + 4 > buf_.capacity() + removed) return false;
  const uint8_t outerStyle = styleAt(m.openStart);
  UndoScope undoScope(*this, UndoKind::Other);
  bufErase(m.closeStart, cursor_ - m.closeStart);
  bufErase(m.openStart, m.openEnd - m.openStart);
  size_t a = m.openStart;
  size_t b = m.closeStart - (m.openEnd - m.openStart);
  anchor_ = cursor_ = a;
  for (uint8_t bit : {rt::kBold, rt::kItalic, rt::kUnderline, rt::kCode}) {
    if (!(m.bits & bit)) continue;
    applyStyle(a, b, bit, true);
    a = selStart();
    b = selEnd();
  }
  cursor_ = anchor_ = canon(selEnd());
  const uint8_t curStyle = styleAt(cursor_);
  hasPending_ = curStyle != outerStyle;
  pending_ = outerStyle;
  pendingAt_ = cursor_;
  return true;
}

bool Editor::typeNewline() {
  const size_t ps = paraStart(cursor_);
  const rt::Kind kind = kindAt(ps);
  const bool cont = kind == rt::Kind::Bullet || kind == rt::Kind::Numbered || kind == rt::Kind::Quote;
  if (cont && paraEmpty(ps)) {
    // Enter on an empty list/quote line returns to a plain paragraph.
    bufErase(ps, 1);
    cursor_ = anchor_ = canon(ps);
    keepView_ = false;
    afterEdit();
    return true;
  }
  const uint8_t style = pendingValid() ? pending_ : styleAt(cursor_);
  bool rest = false;  // text follows the cursor in this paragraph
  for (size_t i = cursor_; i < buf_.size() && buf_.at(i) != '\n'; ++i) {
    if (!rt::isCode(buf_.at(i))) {
      rest = true;
      break;
    }
  }
  std::string s = "\n";
  if (cont) s.push_back(rt::kindCode(kind));
  if (rest && style) s.push_back(rt::styleCode(style));  // the rest keeps the style it had
  if (!bufInsert(cursor_, s.data(), s.size())) return false;
  const size_t brk = cursor_;
  cursor_ += s.size();
  anchor_ = cursor_;
  normalizePara(cursor_);
  normalizePara(brk);
  cursor_ = anchor_ = canon(cursor_);
  // The style carries on in the new paragraph.
  hasPending_ = style != 0 && styleAt(cursor_) != style;
  pending_ = style;
  pendingAt_ = cursor_;
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::type(const char* text, size_t len) {
  if (len == 0) return false;
  if (live_ && len == 1 && !hasSelection()) {
    if (text[0] == ' ' && tryMarkdownBlock()) return true;
    if (text[0] == '-' && tryMarkdownRule()) return true;
    if ((text[0] == 'y' || text[0] == 'Y' || text[0] == 'e' || text[0] == 'E') && tryClockMacro(text[0])) return true;
    if (text[0] == '*' || text[0] == '_' || text[0] == '>' || text[0] == '`') {
      InlineMdMatch m;
      if (findInlineMarkdown(text[0], m)) return applyInlineMarkdown(m);
    }
  }
  const bool onRule =
      live_ && !hasSelection() && kindAt(paraStart(cursor_)) == rt::Kind::Rule && !(len == 1 && text[0] == '\n');
  UndoScope undoScope(*this, (len != 1 || hasSelection() || text[0] == '\n' || onRule) ? UndoKind::Other
                                    : text[0] == ' '                                  ? UndoKind::TypingSpace
                                                                                      : UndoKind::Typing);
  if (hasSelection()) {
    const size_t selLen = selEnd() - selStart();
    if (len > selLen && buf_.size() - selLen + len > buf_.capacity()) return false;
    eraseRange(selStart(), selEnd());
  }
  if (len == 1 && text[0] == '\n') return typeNewline();
  const uint8_t here = styleAt(cursor_);
  const uint8_t want = pendingValid() ? pending_ : here;
  if (live_) {
    const size_t ps = paraStart(cursor_);
    if (kindAt(ps) == rt::Kind::Rule) {
      const size_t need = (want == here) ? len : (len + 2);
      if (buf_.size() - 1 + need > buf_.capacity()) return false;
      bufErase(ps, 1);
      if (cursor_ > ps) --cursor_;
      if (pendingAt_ > ps) --pendingAt_;
      anchor_ = cursor_;
    }
  }
  if (want == here) return insert(text, len);
  // The chosen style, the text, and the style that was there for what follows.
  std::string s;
  s.reserve(len + 2);
  s.push_back(rt::styleCode(want));
  s.append(text, len);
  s.push_back(rt::styleCode(here));
  if (!bufInsert(cursor_, s.data(), s.size())) return false;
  cursor_ += 1 + len;
  anchor_ = cursor_;
  hasPending_ = false;
  normalizePara(cursor_);
  keepView_ = false;
  afterEdit();
  return true;
}

bool Editor::paste(const char* text, size_t len) {
  UndoScope undoScope(*this, UndoKind::Other);
  if (len == 0) return false;
  if (hasSelection()) {
    const size_t selLen = selEnd() - selStart();
    if (len > selLen && buf_.size() - selLen + len > buf_.capacity()) return false;
    eraseRange(selStart(), selEnd());
  }
  // A kind code is kept only where it would start a paragraph; other control
  // characters are dropped.
  const size_t ps = paraStart(cursor_);
  const bool atStart = cursor_ == ps && kindAt(ps) == rt::Kind::Para;
  std::string s;
  s.reserve(len);
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    if (rt::isKindCode(c)) {
      if ((i == 0 && atStart) || (i > 0 && text[i - 1] == '\n')) s.push_back(c);
    } else if (rt::isStyleCode(c) || c == '\n' || c == '\t' || static_cast<unsigned char>(c) >= 0x20) {
      s.push_back(c);
    }
  }
  if (s.empty()) return false;
  const uint8_t before = styleAt(cursor_);
  const size_t first = cursor_;
  if (!bufInsert(cursor_, s.data(), s.size())) return false;
  cursor_ += s.size();
  // What follows keeps the style it had.
  if (cursor_ < buf_.size() && buf_.at(cursor_) != '\n' && styleAt(cursor_) != before) {
    const char code = rt::styleCode(before);
    bufInsert(cursor_, &code, 1);
  }
  anchor_ = cursor_;
  hasPending_ = false;
  for (size_t p = paraStart(cursor_);;) {
    normalizePara(p);
    if (p <= first || p == 0) break;
    p = paraStart(p - 1);
  }
  cursor_ = anchor_ = canon(cursor_);
  keepView_ = false;
  afterEdit();
  return true;
}

void Editor::resizeView(int rows, int height) {
  rows_ = rows < 1 ? 1 : rows;
  if (live_) {
    height_ = height;
    rows_ = height / lineAdvance() < 1 ? 1 : height / lineAdvance();
  }
}

bool Editor::clearSelection() {
  if (anchor_ == cursor_) return false;
  anchor_ = cursor_;
  keepView_ = false;
  return true;
}

bool Editor::tap(int relX, int relY) {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  cursor_ = offsetAt(relX, relY);
  anchor_ = cursor_;
  keepView_ = false;
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::selectWordAt(int relX, int relY) {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  const size_t pos = offsetAt(relX, relY);
  size_t s = pos, e = pos;
  wordBoundsAt(pos, s, e);
  anchor_ = s;
  cursor_ = e;
  keepView_ = false;
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::selectParagraphAt(int relX, int relY) {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  const size_t pos = offsetAt(relX, relY);
  const size_t s = paraStart(pos);
  size_t e = pos;
  const size_t size = buf_.size();
  while (e < size && buf_.at(e) != '\n') ++e;
  anchor_ = s;
  cursor_ = e;
  keepView_ = false;
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::selectAll() {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  if (buf_.empty()) {
    anchor_ = cursor_ = 0;
    keepView_ = false;
  } else {
    anchor_ = 0;
    cursor_ = buf_.size();
    keepView_ = true;
  }
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::beginHoldSelect(int relX, int relY) {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  const size_t pos = offsetAt(relX, relY);
  size_t s = pos, e = pos;
  wordBoundsAt(pos, s, e);
  holdWordStart_ = s;
  holdWordEnd_ = e;
  anchor_ = s;
  cursor_ = e;
  keepView_ = false;
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::updateHoldSelect(int relX, int relY) {
  const size_t oldCursor = cursor_;
  const size_t oldAnchor = anchor_;
  const size_t pos = offsetAt(relX, relY);
  if (pos >= holdWordEnd_) {
    anchor_ = holdWordStart_;
    cursor_ = pos;
  } else if (pos < holdWordStart_) {
    anchor_ = holdWordEnd_;
    cursor_ = pos;
  } else {
    anchor_ = holdWordStart_;
    cursor_ = holdWordEnd_;
  }
  keepView_ = false;
  preferredX_ = -1;
  canonCaret();
  return cursor_ != oldCursor || anchor_ != oldAnchor;
}

bool Editor::draw(Canvas& canvas, int x0, int y0, bool showCursor) {
  if (live_) return liveDraw(canvas, x0, y0, showCursor);
  const bool scrolled = ensureVisible();
  const bool sel = hasSelection();
  const size_t selS = sel ? selStart() : 0;
  const size_t selE = sel ? selEnd() : 0;
  const int advance = lineAdvance();
  Line line = lineAt(top_);
  for (int row = 0; row < rows_; ++row) {
    const int top = y0 + row * advance;
    const int baseline = top + font_->ascent;
    int x = 0;
    int cursorX = -1;
    size_t i = line.start;
    while (i < line.end) {
      if (i == cursor_) cursorX = x;
      size_t len = 0;
      const uint32_t cp = codepointAt(i, &len);
      if (cp >= 0x20 && cp != ' ' && x < width_) canvas.drawGlyph(*font_, x0 + x, baseline, cp);
      x += advanceOf(cp);
      i += len;
    }
    if (sel) {
      const size_t s0 = selS > line.start ? selS : line.start;
      const size_t s1 = selE < line.end ? selE : line.end;
      const bool nlSel = line.hard && selS <= line.end && selE > line.end;
      if (s0 < s1 || nlSel) {
        int hx0 = xOfOffset(line, s0 < s1 ? s0 : line.end);
        int hx1 = xOfOffset(line, s0 < s1 ? s1 : line.end);
        if (nlSel) hx1 += font_->advance(' ');
        if (hx0 < 0) hx0 = 0;
        if (hx1 > width_) hx1 = width_;
        if (hx1 > hx0) canvas.invertRect(x0 + hx0, top, hx1 - hx0, font_->lineHeight);
      }
    }
    const bool cursorHere = cursor_ == line.end ? (line.hard || line.last) : cursorX >= 0;
    if (cursor_ == line.end && cursorHere) cursorX = x;
    if (showCursor && !sel && cursorHere) {
      // Spaces can hang past the right margin; keep the cursor on screen there.
      if (cursorX > width_ - kCursorWidth) cursorX = width_ - kCursorWidth;
      // One pixel left of the pen position, so the bar sits between characters
      // instead of on the next glyph's left edge.
      canvas.fillRect(x0 + cursorX - 1, top, kCursorWidth, font_->lineHeight);
    }
    if (!nextLine(line)) break;
  }
  return scrolled;
}

// --- Formatted layout -------------------------------------------------------------
//
// Each paragraph is one block (rt::Block), wrapped into visual lines. An empty
// paragraph is a full line high, and a heading has space above it.

void Editor::liveFill(VLine& l) const {
  const rt::Block& b = l.block;
  const int bodyLine = lineAdvance();
  const Font& bf = face(b.bold ? Face::Bold : Face::Regular, b.sizeIdx);
  l.font = &bf;
  l.lead = (l.first && b.level > 0 && b.lineStart > 0) ? bodyLine / 2 : 0;
  l.height = l.lead + bf.lineHeight + bf.px / 8;
  l.indent = b.indent;
  l.after = parser_.breakLine(l.from, b, width_ - l.indent, &l.drawEnd);
  l.tail = l.after.off >= b.contentEnd;
  l.start = l.first ? b.lineStart : l.from.off;
  if (l.tail) {
    l.end = b.lineEnd;
    l.hard = b.lineEnd < buf_.size();
    l.last = !l.hard;
  } else {
    l.end = l.after.off;
    l.hard = false;
    l.last = false;
  }
}

Editor::VLine Editor::liveFirst(size_t para) const {
  VLine l;
  l.block = parser_.parseBlock(para);
  l.first = true;
  l.from = parser_.start(l.block);
  liveFill(l);
  return l;
}

bool Editor::liveNextInBlock(VLine& l) const {
  if (l.tail) return false;
  l.from = l.after;
  l.first = false;
  liveFill(l);
  return true;
}

bool Editor::liveNext(VLine& l) const {
  if (liveNextInBlock(l)) return true;
  if (l.last) return false;
  l = liveFirst(l.end + 1);
  return true;
}

bool Editor::livePrev(VLine& l) const {
  if (!l.first) {
    // The line of the same block whose successor is this one.
    const size_t target = l.start;
    VLine cur = liveFirst(l.block.lineStart);
    for (;;) {
      VLine next = cur;
      if (!liveNextInBlock(next) || next.start >= target) break;
      cur = next;
    }
    l = cur;
    return true;
  }
  if (l.start == 0) return false;
  VLine cur = liveFirst(paraStart(l.start - 1));
  while (liveNextInBlock(cur)) {
  }
  l = cur;
  return true;
}

Editor::VLine Editor::liveLineContaining(size_t offset) const {
  VLine l = liveFirst(paraStart(offset));
  // A wrap position belongs to the line after it; a block's last line takes
  // everything that is left, its newline included.
  while (!l.tail && offset >= l.end) liveNextInBlock(l);
  return l;
}

int Editor::liveXOf(const VLine& l, size_t offset) const {
  int x = l.indent;
  rt::Pos p = l.from;
  while (p.off < l.drawEnd.off) {
    const rt::Token t = parser_.nextToken(p, l.block);
    if (t.eol || offset < p.off) break;
    x += parser_.advanceOf(l.block, t);
  }
  return x;
}

size_t Editor::liveOffsetAtX(const VLine& l, int x) const {
  const size_t limit = l.tail ? l.end : prevChar(l.end);
  int cx = l.indent;
  rt::Pos p = l.from;
  while (p.off < l.drawEnd.off && p.off < limit) {
    const rt::Token t = parser_.nextToken(p, l.block);
    if (t.eol) return limit;
    const size_t at = p.off > l.start ? prevChar(p.off) : l.start;
    const int adv = parser_.advanceOf(l.block, t);
    if (cx + adv / 2 >= x) return at;  // nearer to the left edge of this character
    cx += adv;
  }
  return limit;
}

void Editor::liveMoveVertical(int lines, bool select) {
  for (int n = lines < 0 ? -lines : lines; n > 0; --n) {
    VLine line = liveLineContaining(cursor_);
    if (preferredX_ < 0) preferredX_ = liveXOf(line, cursor_);
    if (lines > 0) {
      if (!liveNextInBlock(line)) {
        if (line.last) break;
        // Into the next block, laid out as it will be with the cursor in it.
        line = liveFirst(line.end + 1);
      }
    } else if (!line.first) {
      livePrev(line);
    } else {
      if (line.start == 0) break;
      line = liveFirst(paraStart(line.start - 1));
      while (liveNextInBlock(line)) {
      }
    }
    cursor_ = liveOffsetAtX(line, preferredX_);
  }
  settle(select);
  keepView_ = false;
}

bool Editor::liveEnsureVisible() {
  if (keepView_) return false;
  const VLine target = liveLineContaining(cursor_);
  const bool pageMoved = viewMoved_;
  viewMoved_ = false;
  if (!realign_ && target.start >= top_) {
    VLine line = liveLineContaining(top_);
    int y = 0;
    for (;;) {
      if (y > 0 && y + line.height > height_) break;      // `line` is the first that does not fit
      if (line.start == target.start) return pageMoved;  // already on screen
      y += line.height;
      if (!liveNext(line)) break;
    }
  }
  // The view has to move: as in the plain layout, to a half-page boundary
  // measured from the start of the note. Here a half page is half the height of
  // the text area, and the view starts with the first line at or below it.
  const long half = height_ / 2 > 0 ? height_ / 2 : 1;
  long cursorY = 0;  // top of the cursor's line, from the start of the note
  for (VLine line = liveFirst(0); line.start != target.start;) {
    cursorY += line.height;
    if (!liveNext(line)) break;
  }
  // The view for half page k; false if the cursor's line is not wholly in it.
  size_t start = 0;
  auto holds = [&](long k) {
    VLine line = liveFirst(0);
    long y = 0;
    while (y < k * half) {
      const long h = line.height;
      if (!liveNext(line)) return false;  // the note ends before half page k begins
      y += h;
    }
    start = line.start;
    return y <= cursorY && cursorY + target.height <= y + height_;
  };
  long k = -1;
  if (!realign_ && target.start < top_) {
    k = cursorY / half;  // moved up off the screen: the nearest view above
    if (!holds(k)) k = -1;
  } else {
    // Moved down off the screen, or arrived from elsewhere: the first view that
    // shows the cursor.
    const long first = cursorY + target.height <= height_ ? 0 : (cursorY + target.height - height_ + half - 1) / half;
    for (k = first; k <= cursorY / half && !holds(k); ++k) {
    }
    if (k > cursorY / half) k = -1;
  }
  realign_ = false;
  if (k < 0) {
    // A line taller than the space left for it: start the view at the line itself.
    k = (cursorY + half / 2) / half;
    start = target.start;
  }
  const bool moved = start != top_;
  top_ = start;
  halfPage_ = static_cast<int>(k);
  return moved || pageMoved;
}

void Editor::liveMovePage(int dir, bool select) {
  const long half = height_ / 2 > 0 ? height_ / 2 : 1;
  const VLine cur = liveLineContaining(cursor_);
  if (preferredX_ < 0) preferredX_ = liveXOf(cur, cursor_);
  // Where the cursor's line and the last line are, from the start of the note.
  long cursorY = 0;
  long lastY = 0;
  long lastH = 0;
  {
    long y = 0;
    for (VLine line = liveFirst(0);;) {
      if (line.start == cur.start) cursorY = y;
      lastY = y;
      lastH = line.height;
      y += line.height;
      if (!liveNext(line)) break;
    }
  }
  // The view for half page k starts with the first line at or below k * half.
  // Finds it; false if the note ends before it.
  size_t viewStart = 0;
  long viewY = 0;
  auto viewOf = [&](long k) {
    VLine line = liveFirst(0);
    long y = 0;
    while (y < k * half) {
      const long h = line.height;
      if (!liveNext(line)) return false;
      y += h;
    }
    viewStart = line.start;
    viewY = y;
    return true;
  };
  // The view goes no further than the first one that shows the end of the note.
  long maxK = lastY + lastH <= height_ ? 0 : (lastY + lastH - height_ + half - 1) / half;
  while (maxK < lastY / half && viewOf(maxK) && lastY + lastH > viewY + height_) ++maxK;
  long k = halfPage_ + dir;
  if (k > maxK) k = maxK;
  if (k < 0) k = 0;
  long oldY = 0;
  if (viewOf(halfPage_)) oldY = viewY;
  if (!viewOf(k)) {  // cannot happen for k <= maxK; leave the view where it is
    k = halfPage_;
    if (!viewOf(k)) {
      settle(select);
      return;
    }
  }
  // The cursor moves as far as the view does; where the view cannot move, the
  // cursor still moves half a page. It goes to the line in the new view nearest
  // to that.
  const long wantY = cursorY + (k != halfPage_ ? viewY - oldY : dir * half);
  size_t best = cur.start;
  long bestDistance = -1;
  {
    long y = 0;
    for (VLine line = liveFirst(0);;) {
      if (y >= viewY && y + line.height <= viewY + height_) {
        const long distance = y > wantY ? y - wantY : wantY - y;
        if (bestDistance < 0 || distance < bestDistance) {
          bestDistance = distance;
          best = line.start;
        }
      }
      y += line.height;
      if (y > viewY + height_ || !liveNext(line)) break;
    }
  }
  if (bestDistance >= 0) {
    // Laid out as it will be with the cursor in it: its marks showing.
    const VLine line = liveLineContaining(best);
    cursor_ = liveOffsetAtX(line, preferredX_);
  }
  if (viewStart != top_) viewMoved_ = true;
  top_ = viewStart;
  halfPage_ = static_cast<int>(k);
  settle(select);
}

void Editor::liveDrawLine(Canvas& canvas, const VLine& l, int x0, int y, bool showCursor) const {
  const rt::Block& b = l.block;
  const Font& bf = *l.font;
  const int top = y + l.lead;
  const int baseline = top + bf.ascent;
  if (l.first) parser_.drawMarker(canvas, b, x0, baseline);
  if (b.kind == rt::Kind::Quote) {
    const int barTop = l.first ? (top + 2) : y;
    const int barBot = l.tail ? (top + bf.lineHeight - 2) : (y + l.height);
    if (barBot > barTop) canvas.fillRect(x0 + 4, barTop, 3, barBot - barTop);
  } else if (b.kind == rt::Kind::Rule && l.first) {
    canvas.fillRect(x0, top + bf.lineHeight / 2, width_, 2);
  }
  const bool sel = hasSelection();
  const size_t selS = sel ? selStart() : 0;
  const size_t selE = sel ? selEnd() : 0;
  int hlStart = -1;
  int hlEnd = -1;
  int x = l.indent;
  int cursorX = -1;
  rt::Pos p = l.from;
  while (p.off < l.drawEnd.off) {
    const rt::Token t = parser_.nextToken(p, b);
    if (t.eol) break;
    if (cursorX < 0 && cursor_ < p.off) cursorX = x;
    const size_t charStart = p.off > l.start ? prevChar(p.off) : l.start;
    const int adv = parser_.drawToken(canvas, b, t, x0 + x, baseline, x0 + width_);
    if (sel && p.off > selS && charStart < selE) {
      const int tx0 = x < 0 ? 0 : x;
      int tx1 = x + adv;
      if (tx1 > width_) tx1 = width_;
      if (tx1 > tx0) {
        if (hlStart < 0 || tx0 < hlStart) hlStart = tx0;
        if (tx1 > hlEnd) hlEnd = tx1;
      }
    }
    x += adv;
  }
  if (sel && l.hard && selS <= l.end && selE > l.end) {
    const int tx0 = x < 0 ? 0 : x;
    int tx1 = x + bf.advance(' ');
    if (tx1 > width_) tx1 = width_;
    if (tx1 > tx0) {
      if (hlStart < 0 || tx0 < hlStart) hlStart = tx0;
      if (tx1 > hlEnd) hlEnd = tx1;
    }
  }
  if (sel && hlStart >= 0 && hlEnd > hlStart) {
    canvas.invertRect(x0 + hlStart, top, hlEnd - hlStart, bf.lineHeight);
  }
  const bool cursorHere = cursor_ >= l.start && (l.tail ? cursor_ <= l.end : cursor_ < l.end);
  if (showCursor && !sel && cursorHere) {
    if (cursorX < 0) cursorX = x;  // after the last character
    // Spaces can hang past the right margin; keep the cursor on screen there.
    if (cursorX > width_ - kCursorWidth) cursorX = width_ - kCursorWidth;
    canvas.fillRect(x0 + cursorX - 1, top, kCursorWidth, bf.lineHeight);
  }
}

bool Editor::liveDraw(Canvas& canvas, int x0, int y0, bool showCursor) {
  snapTop();  // the cursor may have moved to or from the block at the top, re-wrapping it
  const bool scrolled = liveEnsureVisible();
  VLine line = liveLineContaining(top_);
  int y = 0;
  for (;;) {
    if (y > 0 && y + line.height > height_) break;
    liveDrawLine(canvas, line, x0, y0 + y, showCursor);
    y += line.height;
    if (!liveNext(line)) break;
  }
  return scrolled;
}

size_t Editor::wordCount() const {
  size_t words = 0;
  bool inWord = false;
  const size_t size = buf_.size();
  for (size_t i = 0; i < size; ++i) {
    const char c = buf_.at(i);
    if (rt::isCode(c)) continue;  // formatting, not text
    const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
    if (!space && !inWord) ++words;
    inWord = !space;
  }
  return words;
}

}  // namespace xcore
