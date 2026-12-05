#include "roo_windows/core/text_field_editor.h"

#include <algorithm>

#include "roo_io.h"
#include "roo_io/text/unicode.h"
#include "roo_windows/core/application.h"

namespace roo_windows {
namespace {
static constexpr roo_time::Duration kCursorBlinkInterval =
    roo_time::Millis(500);

static constexpr roo_time::Duration kShowLastGlyphInterval =
    roo_time::Millis(1500);

}  // namespace

using namespace roo_display;

TextFieldEditor::~TextFieldEditor() { cancel(); }

void TextFieldEditor::edit(internal::TextEditTarget* target,
                           bool show_software_keyboard) {
  if (target == nullptr) {
    finish(false);
    return;
  }
  if (target_ == target) {
    application_.activateTextInput(*this);
    if (target_ != target) return;
    application_.setTextEditorKeyboardVisibility(show_software_keyboard);
    restartCursor();
    return;
  }
  internal::TextEditTarget* old = target_;
  if (old != nullptr) stopCursor(*old);
  last_glyph_hider_.cancel();
  last_glyph_recently_entered_ = false;
  target_ = target;
  draw_xoffset_ = 0;
  if (old != nullptr) old->notifyEditVisualChange();
  measure();
  // Publish the new session before callbacks. Application activation can end
  // another task's session and that callback may detach this target.
  application_.activateTextInput(*this);
  if (target_ == target) {
    application_.setTextEditorKeyboardVisibility(show_software_keyboard);
    restartCursor();
  }
  // Completion is terminal: callbacks may destroy targets or start a session.
  if (old != nullptr) old->onEditFinished(false);
}

bool TextFieldEditor::isEdited(const internal::TextEditTarget* target) const {
  return (target_ == target);
}

bool TextFieldEditor::targetInSubtree(const Widget& subtree) const {
  for (const Widget* current = target_ == nullptr ? nullptr
                                                  : &target_->editWidget();
       current != nullptr; current = current->parent()) {
    if (current == &subtree) return true;
  }
  return false;
}

void TextFieldEditor::setSelection(int16_t selection_begin,
                                   int16_t selection_end) {
  if (target_ == nullptr) return;
  if (selection_end > (int)glyphs_.size()) {
    selection_end = (int)glyphs_.size();
  }
  if (selection_end < selection_begin) {
    selection_begin = selection_end;
  }
  if (selection_begin < 0) {
    selection_begin = 0;
  }
  if (selection_end < 0) {
    selection_end = 0;
  }
  selection_begin_ = selection_begin;
  selection_end_ = selection_end;
  selection_anchor_ = selection_begin;
  cursor_position_ = selection_end;
  target_->notifyEditVisualChange();
}

// Decode offsets independently of visual masking; retain byte-sized capacity
// so reveal/expiry never allocates for the active buffer.
void TextFieldEditor::measure() {
  roo::string_view value = target_->value();
  glyphs_.resize(value.size());
  offsets_.resize(value.size());
  roo_io::Utf8Decoder decoder(value);
  char32_t rune;
  size_t count = 0;
  while (true) {
    size_t offset = (const char*)decoder.data() - value.data();
    if (!decoder.next(rune)) break;
    offsets_[count++] = offset;
  }
  offsets_.resize(count);
  glyphs_.resize(count);
  if (count != 0 && !target_->obscureText()) {
    target_->textFont().getHorizontalStringGlyphMetrics(
        value, glyphs_.data(), 0, count, target_->textFontOptions());
  } else if (count != 0) {
    GlyphMetrics mask;
    target_->textFont().getGlyphMetrics('*', FontLayout::kHorizontal, &mask);
    int16_t x = 0;
    for (size_t i = 0; i < count; ++i) {
      GlyphMetrics glyph = mask;
      if (i + 1 == count && last_glyph_recently_entered_) {
        roo_io::Utf8Decoder last(value.substr(offsets_[i]));
        last.next(rune);
        target_->textFont().getGlyphMetrics(rune, FontLayout::kHorizontal,
                                            &glyph);
      }
      if (i != 0) x += target_->textFontOptions().trackingPx();
      glyphs_[i] = GlyphMetrics(glyph.glyphXMin() + x, glyph.glyphYMin(),
                                glyph.glyphXMax() + x, glyph.glyphYMax(),
                                glyph.advance() + x);
      x += glyph.advance();
    }
  }
  selection_begin_ = selection_end_ = selection_anchor_ = 0;
  cursor_position_ = count;
}

void TextFieldEditor::resetMetrics() {
  if (target_ == nullptr) return;
  last_glyph_recently_entered_ = false;
  last_glyph_hider_.cancel();
  draw_xoffset_ = 0;
  measure();
  target_->notifyEditVisualChange();
}

void TextFieldEditor::changed() {
  // No target access after the application hook, which can delete the field.
  target_->notifyEditVisualChange();
  target_->notifyTextChanged();
}

void TextFieldEditor::restartLastGlyphRecentlyEntered() {
  if (target_ == nullptr) return;
  // Note: need to check for empty as a special case, because we may
  // be showing the hint.
  if (target_->value().empty() ||
      static_cast<size_t>(cursor_position()) == glyphs_.size()) {
    last_glyph_recently_entered_ = true;
    last_glyph_hider_.scheduleAfter(kShowLastGlyphInterval);
  }
}

void TextFieldEditor::hideLastGlyph() {
  if (!last_glyph_recently_entered_) return;
  last_glyph_recently_entered_ = false;
  if (target_ != nullptr) refreshMetrics();
}

void TextFieldEditor::restartCursor() {
  if (target_ == nullptr) return;
  application_.context().animations().cancel(target_->editWidget(), 0);
  blinking_cursor_is_on_ = true;
  target_->notifyEditVisualChange();
  if (target_->editWidget().presentationState() !=
      PresentationState::kPresented)
    return;
  AnimationSpec spec = AnimationSpec::CustomTime();
  spec.minimum_interval = kCursorBlinkInterval;
  application_.context().animations().start(target_->editWidget(), 0, spec);
}

void TextFieldEditor::stopCursor(internal::TextEditTarget& target) {
  application_.context().animations().cancel(target.editWidget(), 0);
  blinking_cursor_is_on_ = false;
}

void TextFieldEditor::applyCursorFrame(internal::TextEditTarget& target,
                                       const AnimationSample& sample) {
  if (target_ != &target) return;
  bool cursor_on =
      (sample.elapsed.inMillis() / kCursorBlinkInterval.inMillis()) % 2 == 0;
  if (cursor_on == blinking_cursor_is_on_) return;
  blinking_cursor_is_on_ = cursor_on;
  target.notifyEditVisualChange();
}

void TextFieldEditor::rune(uint32_t rune) {
  if (target_ == nullptr || rune < 0x20 || (rune >= 0x7f && rune <= 0x9f) ||
      rune > 0x10ffff || (rune >= 0xd800 && rune <= 0xdfff) || rune == 0x2028 ||
      rune == 0x2029)
    return;
  restartCursor();
  last_glyph_hider_.cancel();
  last_glyph_recently_entered_ = false;
  if (!has_selection()) restartLastGlyphRecentlyEntered();
  std::string& val = target_->textBuffer();
  size_t insert_at = cursor_position_ == (int)offsets_.size()
                         ? val.size()
                         : offsets_[cursor_position_];
  if (has_selection()) {
    // Delete the selected text, remove the selection, and set the cursor
    // where there was the selection.
    val.erase(val.begin() + offsets_[selection_begin_],
              selection_end_ == static_cast<int16_t>(offsets_.size())
                  ? val.end()
                  : val.begin() + offsets_[selection_end_]);
    insert_at = offsets_[selection_begin_];
    cursor_position_ = selection_begin_;
  }
  char encoded[4];
  int count = roo_io::WriteUtf8Char(encoded, rune);
  val.insert(insert_at, encoded, count);

  // Need to re-measure, because the glyphs use absolute coordinates, and
  // also, kerning makes it not trivial.
  int16_t saved_pos = cursor_position_ + 1;
  measure();
  cursor_position_ = saved_pos;
  changed();
}

void TextFieldEditor::finish(bool confirmed) {
  if (target_ == nullptr) return;
  internal::TextEditTarget* old = target_;
  last_glyph_recently_entered_ = false;
  last_glyph_hider_.cancel();
  stopCursor(*old);
  target_ = nullptr;
  application_.deactivateTextInput(*this);
  application_.setTextEditorKeyboardVisibility(false);
  old->notifyEditVisualChange();
  old->onEditFinished(confirmed);
}

void TextFieldEditor::enter() { finish(true); }
void TextFieldEditor::cancel() { finish(false); }

void TextFieldEditor::moveCursor(int16_t position, bool extend_selection) {
  if (target_ == nullptr) return;
  position = std::max<int16_t>(
      0, std::min<int16_t>(position, static_cast<int16_t>(glyphs_.size())));
  if (extend_selection) {
    if (!has_selection()) selection_anchor_ = cursor_position_;
    selection_begin_ = std::min(selection_anchor_, position);
    selection_end_ = std::max(selection_anchor_, position);
  } else {
    selection_begin_ = 0;
    selection_end_ = 0;
    selection_anchor_ = position;
  }
  cursor_position_ = position;
  restartCursor();
  target_->notifyEditVisualChange();
}

void TextFieldEditor::moveLeft(bool extend_selection) {
  if (!extend_selection && has_selection()) {
    moveCursor(selection_begin_, false);
  } else {
    moveCursor(cursor_position_ - 1, extend_selection);
  }
}

void TextFieldEditor::moveRight(bool extend_selection) {
  if (!extend_selection && has_selection()) {
    moveCursor(selection_end_, false);
  } else {
    moveCursor(cursor_position_ + 1, extend_selection);
  }
}

void TextFieldEditor::moveHome(bool extend_selection) {
  moveCursor(0, extend_selection);
}

void TextFieldEditor::moveEnd(bool extend_selection) {
  moveCursor(glyphs_.size(), extend_selection);
}

void TextFieldEditor::moveCursorToX(int x) {
  int16_t position = 0;
  int left = 0;
  for (const GlyphMetrics& glyph : glyphs_) {
    const int right = glyph.advance();
    if (x < left + (right - left + 1) / 2) break;
    left = right;
    ++position;
  }
  moveCursor(position, false);
}

void TextFieldEditor::del() {
  if (target_ == nullptr) return;
  if (target_->value().empty()) return;
  last_glyph_recently_entered_ = false;
  last_glyph_hider_.cancel();
  restartCursor();
  if (has_selection()) {
    // Delete the selected text, remove the selection, and set the cursor
    // where there was the selection.
    std::string& val = target_->textBuffer();
    val.erase(val.begin() + offsets_[selection_begin_],
              selection_end_ == static_cast<int16_t>(offsets_.size())
                  ? val.end()
                  : val.begin() + offsets_[selection_end_]);
    // Need to re-measure, because the glyphs use absolute coordinates, and
    // also, kerning makes it not trivial.
    int16_t saved_pos = selection_begin_;
    measure();
    cursor_position_ = saved_pos;
    changed();
  } else if (cursor_position_ > 0) {
    std::string& val = target_->textBuffer();
    if (static_cast<size_t>(cursor_position_) == offsets_.size()) {
      val.erase(val.begin() + offsets_[cursor_position_ - 1], val.end());
    } else {
      val.erase(val.begin() + offsets_[cursor_position_ - 1],
                val.begin() + offsets_[cursor_position_]);
    }
    int16_t saved_pos = cursor_position_ - 1;
    measure();
    cursor_position_ = saved_pos;
    changed();
  }
}

void TextFieldEditor::forwardDelete() {
  if (target_ == nullptr || target_->value().empty()) return;
  if (has_selection()) {
    del();
    return;
  }
  if (cursor_position_ >= static_cast<int16_t>(offsets_.size())) return;
  last_glyph_recently_entered_ = false;
  last_glyph_hider_.cancel();
  restartCursor();
  std::string& val = target_->textBuffer();
  int16_t saved_pos = cursor_position_;
  val.erase(val.begin() + offsets_[cursor_position_],
            cursor_position_ + 1 == static_cast<int16_t>(offsets_.size())
                ? val.end()
                : val.begin() + offsets_[cursor_position_ + 1]);
  measure();
  cursor_position_ = saved_pos;
  selection_anchor_ = saved_pos;
  changed();
}

void TextFieldEditor::refreshMetrics() {
  if (target_ == nullptr) return;
  int16_t cursor = cursor_position_;
  int16_t begin = selection_begin_;
  int16_t end = selection_end_;
  int16_t anchor = selection_anchor_;
  int16_t offset = draw_xoffset_;
  measure();
  cursor_position_ = std::min<int16_t>(cursor, glyphs_.size());
  selection_begin_ = std::min<int16_t>(begin, glyphs_.size());
  selection_end_ = std::min<int16_t>(end, glyphs_.size());
  selection_anchor_ = std::min<int16_t>(anchor, glyphs_.size());
  draw_xoffset_ = offset;
  target_->notifyEditVisualChange();
}

void TextFieldEditor::ensureCursorVisible(int16_t width) {
  int16_t caret =
      cursor_position_ == 0 ? 0 : glyphs_[cursor_position_ - 1].advance();
  width = std::max<int16_t>(2, width);
  // Layout may grow a viewport that was empty when the session began.
  // Discard excess scroll before ensuring the caret is visible.
  int16_t end = glyphs_.empty() ? 0 : glyphs_.back().advance();
  draw_xoffset_ =
      std::max<int16_t>(draw_xoffset_, std::min<int16_t>(0, width - 2 - end));
  if (caret + draw_xoffset_ > width - 2) draw_xoffset_ = width - 2 - caret;
  if (caret + draw_xoffset_ < 0) draw_xoffset_ = -caret;
}

}  // namespace roo_windows
