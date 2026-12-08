// The formatting a note can have, and how it is laid out and drawn.
//
// A note is UTF-8 text with a few one-byte codes in it. The codes are control
// characters that no keyboard types, so everything a writer types is shown
// exactly as typed; formatting comes only from the editor's commands.
//
//   Style code (0x10..0x1F): the low four bits are bold, italic, underline
//   and inline code in force from there to the next style code or the end of
//   the paragraph. Every paragraph starts plain.
//
//   Kind code (0x01..0x07), only as the first byte of a paragraph: heading 1,
//   2 or 3, a bullet item, a numbered item, a blockquote, or a horizontal
//   rule. A numbered item's number is not stored: it counts the numbered items
//   directly above it.
//
// A paragraph is a line of the text (a newline always ends one). The parser
// streams straight from the TextBuffer and allocates nothing: a position in a
// paragraph is a byte offset plus the style in force there.
#pragma once
#include <cstddef>
#include <cstdint>

#include "xcore/Canvas.h"
#include "xcore/Font.h"
#include "xcore/TextBuffer.h"

namespace xcore::rt {

// Style bits, in style codes and in Token::style / Pos::style.
enum : uint8_t { kBold = 1, kItalic = 2, kUnderline = 4, kCode = 8 };

enum class Kind : uint8_t { Para = 0, Heading1 = 1, Heading2 = 2, Heading3 = 3, Bullet = 4, Numbered = 5, Quote = 6, Rule = 7 };

inline bool isStyleCode(char c) {
  const auto u = static_cast<unsigned char>(c);
  return u >= 0x10 && u <= 0x1F;
}
inline uint8_t styleBits(char c) { return static_cast<uint8_t>(c & 0x0F); }
inline char styleCode(uint8_t bits) { return static_cast<char>(0x10 | (bits & 0x0F)); }
inline bool isKindCode(char c) {
  const auto u = static_cast<unsigned char>(c);
  return u >= 1 && u <= 7;
}
inline char kindCode(Kind k) { return static_cast<char>(k); }
inline bool isCode(char c) { return isStyleCode(c) || isKindCode(c); }

struct Pos {
  uint32_t off = 0;
  uint8_t style = 0;  // style in force at `off`
};

struct Block {
  Kind kind = Kind::Para;
  uint8_t level = 0;  // heading level 1..3, or 0
  bool bold = false;  // headings are bold throughout
  int sizeIdx = 0;
  int indent = 0;        // px from the block's left edge to its text
  int number = 0;        // of a numbered item
  size_t lineStart = 0;
  size_t contentStart = 0;  // after the kind code
  size_t contentEnd = 0;    // end of text, excluding '\r' and '\n'
  size_t lineEnd = 0;       // offset of the terminating '\n', or the text size
};

struct Token {
  uint32_t cp = 0;
  uint8_t style = 0;
  bool eol = false;
};

class Parser {
 public:
  explicit Parser(const TextBuffer& buffer) : buf_(buffer) {}

  // Body size (0 = XS .. 5 = XXL); headings step up from it.
  void setSize(int sizeIndex);
  int size() const { return sizeIndex_; }

  Block parseBlock(size_t lineStart) const;
  // The position at which a block's tokens start.
  Pos start(const Block& b) const;
  // The next character to show; codes are stepped over.
  Token nextToken(Pos& p, const Block& b) const;
  const Font& fontFor(const Block& b, uint8_t style) const;
  int advanceOf(const Block& b, const Token& t) const;  // px the token takes
  // One visual line from `start`, at most `width` px wide. Returns where the
  // next line starts (at or past b.contentEnd when the block is finished) and
  // sets drawEnd to the end of what is drawn on this one.
  Pos breakLine(const Pos& start, const Block& b, int width, Pos* drawEnd) const;
  // Draws one token with its underline; returns its advance.
  int drawToken(Canvas& canvas, const Block& b, const Token& t, int x, int baseline, int maxX) const;
  // The bullet or number of a list item.
  void drawMarker(Canvas& canvas, const Block& b, int x0, int baseline) const;

 private:
  int numberOf(size_t lineStart) const;

  const TextBuffer& buf_;
  int sizeIndex_ = 2;

  // The number of the numbered item last asked about, so that walking down a
  // list costs one step per item rather than a count from its top each time.
  mutable uint32_t numRev_ = 0;
  mutable size_t numLine_ = static_cast<size_t>(-1);
  mutable int numValue_ = 0;
};

}  // namespace xcore::rt
