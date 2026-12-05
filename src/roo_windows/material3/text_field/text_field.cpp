#include "roo_windows/material3/text_field/text_field.h"

#include <algorithm>

#include "roo_display.h"
#include "roo_display/ui/text_label.h"
#include "roo_icons.h"
#include "roo_icons/filled/alert.h"
#include "roo_windows/core/application.h"
#include "roo_windows/core/task.h"
#include "roo_windows/internal/single_line_text.h"
#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
#include "roo_windows/core/editor_destination.h"
#endif
#include "roo_windows/material3/internal/density.h"
#include "roo_windows/material3/text_field/internal/text_field_geometry.h"

namespace roo_windows::material3 {
namespace {
using namespace roo_display;

// Shared Material 3 dimensions, evaluated once to avoid per-field storage.
struct Tokens {
  int16_t radius = Scaled(4);
  int16_t notch = Scaled(4);
  int16_t idle_stroke = std::max(1, Scaled(1));
  int16_t focus_stroke = std::max(1, Scaled(2));
};
const Tokens kTokens;

const MonoIcon kErrorIcon = SCALED_ROO_ICON(filled, alert_error);

// Measures a string using the complete text-style layout configuration.
int16_t TextWidth(roo::string_view text, const TextStyle& style) {
  return style.font()
      .getHorizontalStringMetrics(text, style.fontOptions())
      .advance();
}

// Applies foreground opacity over the supplied painted background.
Color Opacity(Color color, int alpha, Color background) {
  color.set_a(alpha);
  return AlphaBlend(background, color);
}

// Centers the ascent band with the same anchors and rounding as TextLabel.
int CenteredBaseline(const TextStyle& style, int height) {
  const auto& metrics = style.font().metrics();
  return kMiddle.resolveOffset(0, height - 1,
                               -metrics.ascent() - metrics.linegap(),
                               metrics.linegap() - 1);
}

// Draws and excludes one text slot using the field's logical direction.
void DrawText(PaintContext& ctx, roo::string_view value, const TextStyle& style,
              Rect rect, Color color, Color background, bool right_to_left) {
  if (rect.empty()) {
    return;
  }

  PaintContext part = ctx.clipped(rect);
  part.setBgcolor(background);
  part.drawTiled(
      StringViewLabel(value, style.font(), color, style.fontOptions()), rect,
      (right_to_left ? kRight : kLeft) | kMiddle);
  ctx.addExclusion(rect);
}

// Draws and excludes one icon slot over the supplied painted background.
void DrawIcon(PaintContext& ctx, const MonoIcon* source, Rect rect, Color color,
              Color background) {
  if (source == nullptr || rect.empty()) {
    return;
  }

  MonoIcon icon = *source;
  icon.color_mode().setColor(color);
  PaintContext part = ctx.clipped(rect);
  part.setBgcolor(background);
  part.drawTiled(icon, rect, kCenter | kMiddle);
  ctx.addExclusion(rect);
}
}  // namespace

TextField::TextField(ApplicationContext& context, roo::string_view label,
                     TextFieldVariant variant)
    : SurfaceWidget(context),
      label_(label),
      flags_(variant == TextFieldVariant::kOutlined ? kOutlined : 0) {}

TextField::~TextField() {
#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
  ApplicationContext* owner = tryContext();
  if (owner != nullptr && owner->editorDestinationIfPresent() != nullptr) {
    owner->editorDestinationIfPresent()->forgetSource(*this);
  }
#endif
  // Stop the editor before the edit-target base and owned value are destroyed.
  if (isEdited()) {
    getTask()->textFieldEditor().cancel();
  }
}

TextFieldVariant TextField::variant() const {
  return flags_ & kOutlined ? TextFieldVariant::kOutlined
                            : TextFieldVariant::kFilled;
}

void TextField::setVariant(TextFieldVariant value) {
  if (variant() == value) {
    return;
  }
  flags_ ^= kOutlined;
  geometryChanged();
}

LayoutDirection TextField::layoutDirection() const {
  return flags_ & kRtl ? LayoutDirection::kRightToLeft
                       : LayoutDirection::kLeftToRight;
}

void TextField::setLayoutDirection(LayoutDirection value) {
  if (layoutDirection() == value) {
    return;
  }
  flags_ ^= kRtl;
  geometryChanged();
}

void TextField::geometryChanged() {
  invalidateInterior();
  requestLayout();
  updateScroll();
}

void TextField::setText(std::string value) {
  if (value_ == value) {
    return;
  }
  value_ = std::move(value);
  if (isEdited()) {
    getTask()->textFieldEditor().resetMetrics();
  }
  invalidateInterior();
  onTextChanged();
}

void TextField::setLabel(roo::string_view value) {
  if (label_ == value) {
    return;
  }
  label_ = value;
  geometryChanged();
}

void TextField::setPrefixText(roo::string_view value) {
  if (prefix_ == value) {
    return;
  }
  prefix_ = value;
  geometryChanged();
}

void TextField::setSuffixText(roo::string_view value) {
  if (suffix_ == value) {
    return;
  }
  suffix_ = value;
  geometryChanged();
}

roo::string_view TextField::assistiveText() const {
  return hasError() ? error_ : supporting_;
}

void TextField::setSupportingText(roo::string_view value) {
  if (supporting_ == value) {
    return;
  }
  bool had_row = !assistiveText().empty();
  supporting_ = value;
  if (hasError()) {
    return;
  }
  if (had_row != !assistiveText().empty()) {
    geometryChanged();
  } else {
    setDirty(slots().assist);
  }
}

void TextField::setErrorText(roo::string_view value) {
  if (hasError() && error_ == value) {
    return;
  }
  bool had_error = hasError();
  bool had_row = !assistiveText().empty();
  error_ = value;
  flags_ |= kError;
  if (!had_error || had_row != !assistiveText().empty()) {
    geometryChanged();
  } else {
    setDirty(slots().assist);
  }
}

void TextField::clearError() {
  if (!hasError()) {
    return;
  }
  flags_ &= ~kError;
  geometryChanged();
}

void TextField::setLeadingIcon(const MonoIcon* value) {
  if (leading_ == value) {
    return;
  }
  leading_ = value;
  geometryChanged();
}

void TextField::setTrailingIcon(const MonoIcon* value) {
  if (trailing_ == value) {
    return;
  }
  trailing_ = value;
  geometryChanged();
}

const MonoIcon* TextField::effectiveTrailingIcon() const {
  return trailing_ != nullptr ? trailing_ : hasError() ? &kErrorIcon : nullptr;
}

void TextField::setReadOnly(bool value) {
  if (readOnly() == value) {
    return;
  }
  flags_ ^= kReadOnly;
  invalidateInterior();
  if (value && isEdited()) {
    getTask()->textFieldEditor().cancel();
  }
}

bool TextField::floated() const {
  return !value_.empty() || isFocused() || isEdited();
}

internal::TextFieldMetrics TextField::contentMetrics() const {
  const MonoIcon* trailing = effectiveTrailingIcon();
  return {
      text_style_body_large().lineHeight(),
      text_style_body_small().lineHeight(),
      leading_ == nullptr ? 0
                          : std::max<int>(ROO_WINDOWS_ICON_SIZE,
                                          leading_->anchorExtents().height()),
      trailing == nullptr ? 0
                          : std::max<int>(ROO_WINDOWS_ICON_SIZE,
                                          trailing->anchorExtents().height())};
}

Dimensions TextField::getSuggestedMinimumDimensions() const {
  return Dimensions(Scaled(120),
                    internal::ResolveTextFieldNaturalHeight(
                        variant() == TextFieldVariant::kOutlined,
                        !assistiveText().empty(), contentMetrics(),
                        internal::ResolveDensityLevel(densityOverride().resolve(
                            theme().material3Theme().density))));
}

PreferredSize TextField::getPreferredSize() const {
  return PreferredSize(
      PreferredSize::MatchParentWidth(),
      PreferredSize::ExactHeight(getSuggestedMinimumDimensions().height()));
}

TextField::Slots TextField::slots() const {
  const TextStyle& body = text_style_body_large();
  const TextStyle& small = text_style_body_small();
  bool floating = floated();
  const bool outlined = (flags_ & kOutlined) != 0;
  int label_width = 0;
  if (floating) {
    const roo_display::GlyphMetrics metrics =
        small.font().getHorizontalStringMetrics(label_, small.fontOptions());
    label_width = metrics.advance();
    if (outlined) {
      const roo_display::Box ink = metrics.screen_extents();
      label_width =
          std::max(label_width, ink.xMax() + 1) - std::min<int>(0, ink.xMin());
    }
  }
  internal::TextFieldSlotInput input{
      {width(), height()},
      outlined,
      floating,
      layoutDirection() == LayoutDirection::kRightToLeft,
      contentMetrics(),
      label_width,
      floating ? TextWidth(prefix_, body) : 0,
      floating ? TextWidth(suffix_, body) : 0};
  return internal::ResolveTextFieldSlots(
      input, internal::ResolveDensityLevel(
                 densityOverride().resolve(theme().material3Theme().density)));
}

void TextField::paint(PaintContext& ctx) const {
  using namespace roo_display;

  const ColorScheme& colors = theme().material3Theme().color;
  const Slots s = slots();
  Color ancestor = ctx.bgcolor();
  bool outlined = flags_ & kOutlined;
  // Resolve the final container color before blending disabled and interaction
  // state layers, so every foreground slot uses the same opaque background.
  const ColorToken filled_role =
      theme().material3Theme().components.textField.filledContainer;
  Color fill = outlined ? ancestor : colors.resolve(filled_role);
  if (!isEnabled() && !outlined) {
    fill = Opacity(colors.onSurface, 10, ancestor);
  } else if (isEnabled() && (isPressed() || isHover())) {
    const ColorToken role = outlined ? ColorToken::kSurface : filled_role;
    const InteractionState state =
        isPressed() ? InteractionState::kPressed : InteractionState::kHover;
    fill = AlphaBlend(
        fill, colors.contentColorFor(role).withA(interactionOpacity(state)));
  }
  Color input = isEnabled()
                    ? colors.onSurface
                    : Opacity(colors.onSurface, disabledContentOpacity(), fill);
  Color secondary = isEnabled() ? colors.onSurfaceVariant : input;
  Color accent = !isEnabled()                  ? input
                 : hasError()                  ? colors.error
                 : (isFocused() || isEdited()) ? colors.primary
                 : outlined                    ? colors.outline
                                               : colors.onSurfaceVariant;
  Color label_color =
      hasError() || isFocused() || isEdited() ? accent : secondary;
  const bool right_to_left = flags_ & kRtl;
  const TextStyle& body = text_style_body_large();
  const TextStyle& small = text_style_body_small();
  if (floated()) {
    if (outlined && !s.label.empty()) {
      StringViewLabel caption(label_, small.font(), label_color,
                              small.fontOptions());
      // Match TextLabel: center the font ascent on the stroke. Descenders
      // and the particular caption must not change the baseline.
      int stroke = isEnabled() && (isFocused() || isEdited())
                       ? kTokens.focus_stroke
                       : kTokens.idle_stroke;
      int baseline = s.container.yMin() + CenteredBaseline(small, stroke);
      const Box ink = caption.extents();
      const int advance = caption.metrics().advance();
      const HAlign horizontal =
          right_to_left
              ? kRight.shiftBy(std::min<int>(0, advance - 1 - ink.xMax()))
              : kLeft.shiftBy(-std::min<int>(0, ink.xMin()));
      const Rect label = Rect::Intersect(
          bounds(), Rect(s.label.xMin(), s.label.yMin(), s.label.xMax(),
                         std::max<int>(s.label.yMax(), baseline + ink.yMax())));
      PaintContext part = ctx.clipped(label);
      part.setBgcolor(ancestor);
      part.drawTiled(
          caption, label,
          horizontal | kBaseline.toTop().shiftBy(baseline - label.yMin()));
      ctx.addExclusion(label);

      // Settle the gap on both sides separately so even clipped text has
      // clearance from the outline.
      const Rect notch = Rect::Intersect(
          bounds(), Rect(label.xMin() - kTokens.notch, label.yMin(),
                         label.xMax() + kTokens.notch, label.yMax()));
      ctx.clipped(notch).clear();
      ctx.addExclusion(notch);
    } else {
      DrawText(ctx, label_, small, s.label, label_color, fill, right_to_left);
    }
    DrawText(ctx, prefix_, body, s.prefix, secondary, fill, right_to_left);
    DrawText(ctx, suffix_, body, s.suffix, secondary, fill, right_to_left);
    if (!s.viewport.empty()) {
      // Editor metrics are viewport-relative advances. Convert the active
      // selection or caret to that coordinate system before drawing text.
      int16_t begin = 0;
      int16_t end = -1;
      int16_t offset = 0;
      bool recent = false;
      if (isEdited()) {
        const TextFieldEditor& editor = getTask()->textFieldEditor();
        auto advance = [&](int pos) {
          return pos == 0 ? 0 : editor.glyphs()[pos - 1].advance();
        };
        offset = editor.draw_xoffset();
        recent = editor.lastGlyphRecentlyEntered();
        if (editor.has_selection()) {
          begin = advance(editor.selection_begin());
          end = advance(editor.selection_end()) - 1;
        } else if (editor.isBlinkingCursorNowOn()) {
          begin = advance(editor.cursor_position());
          end = begin + 1;
        }
      }
      int baseline = CenteredBaseline(body, s.viewport.height());
      PaintContext part =
          ctx.clipped(s.viewport)
              .translated(s.viewport.xMin(), s.viewport.yMin() + baseline);
      part.setBgcolor(fill);
      Color highlight =
          isEdited() && getTask()->textFieldEditor().has_selection()
              ? Opacity(colors.primary, 64, fill)
              : accent;
      part.drawObject(::roo_windows::internal::SingleLineText(
          body.font(), body.fontOptions(),
          Box(0, -baseline, s.viewport.width() - 1,
              s.viewport.height() - baseline - 1),
          value_, obscureText(), recent, offset, begin, end, input, highlight));
      ctx.addExclusion(s.viewport);
    }
  } else {
    DrawText(ctx, label_, body, s.label, label_color, fill, right_to_left);
  }
  DrawIcon(ctx, leading_, s.leading, secondary, fill);
  DrawIcon(ctx, effectiveTrailingIcon(), s.trailing,
           hasError() ? accent : secondary, fill);
  // Assistive ellipsis borrows a UTF-8 prefix. Dots occupy their own
  // final-color region, avoiding a concatenation allocation.
  roo::string_view assist = assistiveText();
  if (!assist.empty() && !s.assist.empty()) {
    int available = s.assist.width();
    if (TextWidth(assist, small) <= available) {
      DrawText(ctx, assist, small, s.assist, hasError() ? accent : secondary,
               ancestor, right_to_left);
    } else {
      roo::string_view dots = "...";
      while (!dots.empty() && TextWidth(dots, small) > available) {
        dots.remove_suffix(1);
      }
      int dw = TextWidth(dots, small);
      while (!assist.empty() && TextWidth(assist, small) > available - dw) {
        size_t n = assist.size() - 1;
        while (n > 0 &&
               (static_cast<unsigned char>(assist[n]) & 0xc0) == 0x80) {
          --n;
        }
        assist = assist.substr(0, n);
      }
      Rect body_rect = s.assist;
      Rect dots_rect = s.assist;
      if (flags_ & kRtl) {
        dots_rect = Rect(s.assist.xMin(), s.assist.yMin(),
                         s.assist.xMin() + dw - 1, s.assist.yMax());
        body_rect = Rect(dots_rect.xMax() + 1, s.assist.yMin(), s.assist.xMax(),
                         s.assist.yMax());
      } else {
        dots_rect = Rect(s.assist.xMax() - dw + 1, s.assist.yMin(),
                         s.assist.xMax(), s.assist.yMax());
        body_rect = Rect(s.assist.xMin(), s.assist.yMin(), dots_rect.xMin() - 1,
                         s.assist.yMax());
      }
      DrawText(ctx, assist, small, body_rect, hasError() ? accent : secondary,
               ancestor, right_to_left);
      DrawText(ctx, dots, small, dots_rect, hasError() ? accent : secondary,
               ancestor, right_to_left);
    }
  }
  int stroke = isEnabled() && (isFocused() || isEdited()) ? kTokens.focus_stroke
                                                          : kTokens.idle_stroke;
  if (!outlined && !s.container.empty()) {
    Rect indicator(0, s.container.yMax() - stroke + 1, width() - 1,
                   s.container.yMax());
    ctx.fillRect(indicator, accent);
    ctx.addExclusion(indicator);
  }
  // Exclusions preserve foreground pixels while the decoration resolves the
  // container and any remaining ancestor background in one final pass.
  PaintDecoration decoration;
  decoration.bounds = s.container;
  decoration.background = fill;
  uint8_t radius = std::min<int>(kTokens.radius, std::max<int>(0, width() / 2));
  decoration.corner_radii = {radius, radius,
                             static_cast<uint8_t>(outlined ? radius : 0),
                             static_cast<uint8_t>(outlined ? radius : 0)};
  decoration.outline_width = SmallNumber(outlined ? stroke : 0);
  decoration.outline_color = accent;
  if (!s.container.empty()) {
    ctx.addDecoration(decoration);
  }
  // Resolve the remaining ancestor/background/decoration pixels in one pass.
  ctx.clear();
}

bool TextField::isEdited() const {
  const Task* task = getTask();
  return task != nullptr && task->textFieldEditor().isEdited(this);
}

void TextField::startEditing(bool show_keyboard) {
  Task* task = getTask();
  if (!isEnabled() || !isVisible() || readOnly() || task == nullptr ||
      presentationState() == PresentationState::kHidden) {
    return;
  }
  if (!requestFocus() && !bounds().empty()) {
    return;
  }

  invalidateInterior();
  task->textFieldEditor().edit(this, show_keyboard);
}

#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
bool TextField::needsExtraction() const {
  const Task* task = getTask();
  if (task == nullptr || !task->navigation().isAvailable()) return false;
  const Widget* ancestor = this;
  while (ancestor != nullptr && ancestor != &task->panel_) {
    ancestor = ancestor->parent();
  }
  if (ancestor == nullptr) return false;
  const Widget* keyboard_panel =
      task->application().keyboard().getContents().parent();
  if (keyboard_panel == nullptr) return false;
  int available_height = std::max(
      0, std::min<int>(task->panel_.height(),
                       keyboard_panel->offsetTop() - task->panel_.offsetTop()));
  Dimensions minimum = getSuggestedMinimumDimensions();
  return std::max<int>(height(), minimum.height()) > available_height ||
         width() > task->panel_.width();
}

#endif

bool TextField::editInDestination() {
  if (getTask() == nullptr || !isEnabled() || !isVisible() || readOnly() ||
      presentationState() == PresentationState::kHidden)
    return false;
#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
  return context().editorDestination().triggerEditField(*this,
                                                        std::string(label()));
#else
  edit();
  return isEdited();
#endif
}

void TextField::edit() {
  if (!isEnabled() || !isVisible() || readOnly() || getTask() == nullptr ||
      presentationState() == PresentationState::kHidden)
    return;
#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
  if (needsExtraction()) {
    editInDestination();
    return;
  }
#endif
  startEditing(true);
}

void TextField::onClicked() {
  uint8_t tapped = flags_ & (kLeadingTap | kTrailingTap);
  flags_ &= ~(kLeadingTap | kTrailingTap);
  const XDim tap_x = tap_x_;
  tap_x_ = -1;
  if (!isEnabled()) {
    return;
  }
  if (tapped == kLeadingTap && onLeadingAffordanceClicked()) {
    return;
  }
  if (tapped == kTrailingTap && onTrailingAffordanceClicked()) {
    return;
  }
  if (!readOnly()) {
    int text_x = tap_x;
    if (tap_x >= 0) {
      text_x -= slots().viewport.xMin();
      if (isEdited()) text_x -= getTask()->textFieldEditor().draw_xoffset();
    }
    edit();
    if (tap_x >= 0 && isEdited()) {
      getTask()->textFieldEditor().moveCursorToX(text_x);
    }
  }
  Widget::onClicked();
}

void TextField::onSingleTapUp(XDim x, YDim y) {
  Slots s = slots();
  if (!isClickable() || getMainWindow() == nullptr ||
      !s.container.contains(x, y)) {
    return;
  }
  flags_ &= ~(kLeadingTap | kTrailingTap);
  auto hit = [&](Rect r) {
    return !r.empty() &&
           Rect::Intersect(s.container,
                           Rect(r.xMin() - Scaled(8), s.container.yMin(),
                                r.xMax() + Scaled(8), s.container.yMax()))
               .contains(x, y);
  };
  if (hit(s.leading)) {
    flags_ |= kLeadingTap;
  } else if (hit(s.trailing)) {
    flags_ |= kTrailingTap;
  }
  tap_x_ = x;
  if (getClickActivationPolicy() !=
      ClickActivationPolicy::kImmediateNoAnimation) {
    Widget::onSingleTapUp(x, y);
    return;
  }
  // The field has no click animation to settle. A preceding control can
  // still be animating while this tap is ready to start editing.
  setPressed(false);
  onClicked();
}

void TextField::onCancel() {
  flags_ &= ~(kLeadingTap | kTrailingTap | kActivationKey);
  tap_x_ = -1;
  Widget::onCancel();
}

void TextField::onFocusChanged(bool focused) {
  invalidateInterior();
  if (!focused) {
    flags_ &= ~kActivationKey;
    if (isEdited()) {
      getTask()->textFieldEditor().cancel();
    }
  }
}

void TextField::onLayout(bool changed, const Rect& rect) {
  if (isEdited() && !isFocused()) {
    requestFocus();
  }
  updateScroll();
}

void TextField::updateScroll() {
  if (isEdited()) {
    getTask()->textFieldEditor().ensureCursorVisible(slots().viewport.width());
  }
}

void TextField::notifyEditVisualChange() {
  bool edited = isEdited();
  bool was_edited = flags_ & kLastEdited;
  if (edited) {
    flags_ |= kLastEdited;
  } else {
    flags_ &= ~kLastEdited;
  }
  updateScroll();
  if (edited != was_edited) {
    invalidateInterior();
  } else {
    setDirty(slots().viewport);
  }
}

void TextField::notifyTextChanged() {
  Slots s = slots();
  setDirty(Rect(0, 0, width() - 1, s.viewport.yMax()));
  onTextChanged();
}

void TextField::maskingChanged() {
  if (isEdited()) {
    getTask()->textFieldEditor().refreshMetrics();
  }
  invalidateInterior();
}

void TextField::notifyStateChanged(uint16_t diff) {
  SurfaceWidget::notifyStateChanged(diff);
  if (!isEnabled() && isEdited()) {
    getTask()->textFieldEditor().cancel();
  }
}

void TextField::onAnimationFrame(AnimationTag tag,
                                 const AnimationSample& sample) {
  if (tag == 0 && isEdited()) {
    getTask()->textFieldEditor().applyCursorFrame(*this, sample);
  } else {
    SurfaceWidget::onAnimationFrame(tag, sample);
  }
}

bool TextField::onKeyEvent(const KeyEvent& event) {
  if (!isEnabled()) {
    return false;
  }
  bool activation =
      event.code == KeyCode::kEnter || event.code == KeyCode::kSpace;
  if (event.phase == KeyPhase::kUp) {
    if (activation && (flags_ & kActivationKey)) {
      flags_ &= ~kActivationKey;
      return true;
    }
    return false;
  }
  if (event.phase != KeyPhase::kDown && event.phase != KeyPhase::kRepeat) {
    return false;
  }
  if (!isEdited()) {
    if (!activation) {
      return false;
    }
    if (event.phase == KeyPhase::kDown) {
      flags_ |= kActivationKey;
      if (readOnly()) {
        Widget::onClicked();
      } else {
        startEditing(false);
      }
    }
    return true;
  }
  if (activation && (flags_ & kActivationKey)) {
    return true;
  }
  TextFieldEditor& editor = getTask()->textFieldEditor();
  bool shift = event.modifiers & kKeyModifierShift;
  switch (event.code) {
    case KeyCode::kCharacter:
      editor.rune(event.rune);
      return true;
    case KeyCode::kSpace:
      editor.rune(U' ');
      return true;
    case KeyCode::kEnter:
      flags_ |= kActivationKey;
      editor.enter();
      return true;
    case KeyCode::kEscape:
    case KeyCode::kBack:
      editor.cancel();
      return false;
    case KeyCode::kBackspace:
      editor.del();
      return true;
    case KeyCode::kDelete:
      editor.forwardDelete();
      return true;
    case KeyCode::kLeft:
      editor.moveLeft(shift);
      return true;
    case KeyCode::kRight:
      editor.moveRight(shift);
      return true;
    case KeyCode::kHome:
      editor.moveHome(shift);
      return true;
    case KeyCode::kEnd:
      editor.moveEnd(shift);
      return true;
    default:
      return false;
  }
}
}  // namespace roo_windows::material3
