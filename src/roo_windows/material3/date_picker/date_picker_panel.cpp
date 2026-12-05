#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>
#include <optional>

#include "roo_display.h"
#include "roo_display/shape/smooth.h"
#include "roo_display/ui/text_label.h"
#include "roo_display/ui/tile.h"
#include "roo_icons.h"
#include "roo_icons/filled/24/action.h"
#include "roo_icons/filled/24/editor.h"
#include "roo_icons/filled/24/navigation.h"
#include "roo_windows/core/application.h"
#include "roo_windows/core/child_layout.h"
#include "roo_windows/core/click_animation.h"
#include "roo_windows/core/paint_context.h"
#include "roo_windows/core/task.h"
#include "roo_windows/material3/button/internal/button_geometry.h"
#include "roo_windows/material3/date_picker/date_picker_internal.h"
#include "roo_windows/material3/internal/density.h"
#include "roo_windows/material3/typography.h"

namespace roo_windows::material3::internal {
using roo_time::CivilDay;
namespace {
using HeaderControl = DatePickerHeader::Control;

constexpr int kHeader = Scaled(112);
constexpr int kFooter = Scaled(64);
constexpr int kKeyboardDialogMargin = Scaled(8);
constexpr int kInputActionGap = Scaled(12);
constexpr int kKeyboardHeader = Scaled(28);
constexpr int kKeyboardFooterMax = Scaled(36);
constexpr int kKeyboardBottomInset = Scaled(4);
constexpr int kMonthSwipeDistance = Scaled(32);
constexpr int kMonthLabelPadding = Scaled(4);
constexpr int kYearExtraWidth = Scaled(16);
constexpr int kYearPageSize = 120;
constexpr int kListColumns = 3;
constexpr int kMonthListRows = kMonthsPerYear / kListColumns;
constexpr int kWeekdayHeaderRows = 1;
constexpr int kDayGridRows = kCalendarWeeks + kWeekdayHeaderRows;
constexpr uint8_t kDirtyHeadline = 1u << static_cast<int>(HeaderControl::kNone);

constexpr int kMarkerInset = (Scaled(2) + 1) / 2;
constexpr int kDayMarkerMaxDiameter = Scaled(40);
constexpr int kDayMarkerTextPadding = Scaled(6);
constexpr int kListMarkerHeight = Scaled(32);
constexpr int kListMarkerRadius = Scaled(8);
constexpr int kListMarkerPaddingX = Scaled(8);
constexpr int kListMarkerPaddingY = Scaled(4);
constexpr roo_display::Alignment kCellAlignment =
    roo_display::kCenter | roo_display::kMiddle;

constexpr int FirstYearOnPage(int year) {
  return kFirstCivilYear +
         (year - kFirstCivilYear) / kYearPageSize * kYearPageSize;
}

constexpr uint8_t ControlBit(HeaderControl control) {
  return 1u << static_cast<int>(control);
}

int MonthIndex(CivilDay month) {
  return (month.year() - kFirstCivilYear) * kMonthsPerYear + month.month() - 1;
}

CivilDay MonthAtIndex(int index) {
  return CivilDay::FromYmd(index / kMonthsPerYear + kFirstCivilYear,
                           index % kMonthsPerYear + 1, 1);
}

/// Resolves nominal calendar cells from the live calendar density policy.
int CellSize(const DatePickerPanel& panel) {
  return Scaled(48 + 4 * ResolveDensityLevel(panel.session().density()));
}

int InsetSize(const DatePickerPanel& panel) {
  const int inset =
      Scaled(16 + 2 * ResolveDensityLevel(panel.session().density()));
  // Floating chrome must stay inside the opaque interior of the 28 dp corners.
  return panel.getBorderStyle().hasRoundedCorners()
             ? std::max(inset, Scaled(16))
             : inset;
}

/// Resolves foreground plus background in one draw, then excludes settled
/// pixels.
void PaintText(PaintContext& ctx, roo::string_view text, const TextStyle& style,
               Color color, Color background, const Rect& bounds,
               roo_display::Alignment alignment = roo_display::kCenter |
                                                  roo_display::kMiddle) {
  if (!ctx.localClip().intersects(bounds)) return;
  roo_display::StringViewLabel label(text, style.font(), color,
                                     style.fontOptions());
  PaintContext local = ctx.clipped(bounds);
  local.setBgcolor(background);
  local.drawTiled(label, bounds, alignment);
  ctx.addExclusion(bounds);
}

struct Marker {
  Rect bounds;
  float radius;
};

/// Sizes day markers from the laid-out cell and fits list markers to the ink.
Marker MakeCellMarker(const Rect& cell,
                      const roo_display::StringViewLabel& label, bool days) {
  const Rect available(cell.xMin() + kMarkerInset, cell.yMin() + kMarkerInset,
                       cell.xMax() - kMarkerInset, cell.yMax() - kMarkerInset);
  const int size =
      std::min<int>({available.width(), available.height(),
                     days ? kDayMarkerMaxDiameter : kListMarkerHeight});
  // Keep a circle when it fits the label. Very short day rows can need a
  // wider capsule to maintain contrast on both digits.
  const int width =
      days
          ? std::min<int>(
                available.width(),
                std::max(size, label.extents().width() + kDayMarkerTextPadding))
          : size;
  const int left = cell.xMin() + (cell.width() - width) / 2;
  const int top = cell.yMin() + (cell.height() - size) / 2;
  const Rect centered(left, top, left + width - 1, top + size - 1);
  if (days) return {centered, size * 0.5f};

  // Match Tile's alignment so glyph bearings and descenders get padding.
  const roo_display::Offset offset =
      kCellAlignment.resolveOffset(cell.asBox(), label.anchorExtents());
  const Rect ink(label.extents().translate(offset.dx, offset.dy));
  const Rect padded(
      ink.xMin() - kListMarkerPaddingX, ink.yMin() - kListMarkerPaddingY,
      ink.xMax() + kListMarkerPaddingX, ink.yMax() + kListMarkerPaddingY);
  const Rect bounds =
      Rect::Intersect(available, Rect::Extent(centered, padded));

  // A corner can curve inward only as far as the ink clearance on one axis.
  const int clearance_x =
      std::min(ink.xMin() - bounds.xMin(), bounds.xMax() - ink.xMax());
  const int clearance_y =
      std::min(ink.yMin() - bounds.yMin(), bounds.yMax() - ink.yMax());
  const int radius =
      std::clamp(std::max(clearance_x, clearance_y), 0, kListMarkerRadius);
  return {bounds, static_cast<float>(radius)};
}

/// Composes a rounded marker with its inherited surface in bounded scratch.
class CellBackground final : public roo_display::Rasterizable {
 public:
  CellBackground(const Rect& cell, const Marker& marker, Color surface,
                 Color fill, Color outline, int outline_width,
                 const PressOverlay* press = nullptr)
      : cell_(cell.asBox()),
        surface_(surface),
        press_(press),
        marker_(roo_display::SmoothFilledRoundRect(
            marker.bounds.xMin(), marker.bounds.yMin(), marker.bounds.xMax(),
            marker.bounds.yMax(), marker.radius, fill)),
        outline_(roo_display::SmoothThickRoundRect(
            marker.bounds.xMin(), marker.bounds.yMin(), marker.bounds.xMax(),
            marker.bounds.yMax(), marker.radius, outline_width, outline)) {}

  roo_display::Box extents() const override { return cell_; }

  void readColors(const int16_t* x, const int16_t* y, uint32_t count,
                  Color* result) const override {
    Color fill[16];
    Color outline[16];
    while (count != 0) {
      const uint32_t batch = std::min<uint32_t>(count, 16);
      marker_.readColorsMaybeOutOfBounds(x, y, batch, fill);
      outline_.readColorsMaybeOutOfBounds(x, y, batch, outline);
      for (uint32_t i = 0; i < batch; ++i) {
        result[i] = AlphaBlend(AlphaBlend(surface_, fill[i]), outline[i]);
        if (press_ != nullptr) {
          Color ink = press_->get(x[i], y[i]);
          ink.set_a(static_cast<uint8_t>(ink.a() * fill[i].a() / 255));
          result[i] = AlphaBlend(result[i], ink);
        }
      }
      x += batch;
      y += batch;
      result += batch;
      count -= batch;
    }
  }

 private:
  roo_display::Box cell_;
  Color surface_;
  const PressOverlay* press_;
  roo_display::SmoothShape marker_;
  roo_display::SmoothShape outline_;
};

/// Chooses legible compact text without retaining per-cell font state.
const TextStyle& CellTextStyle(YDim cell_height, int nominal_cell) {
  if (cell_height >= nominal_cell) return text_style_body_medium();
  if (cell_height < Scaled(18)) return text_style_label_small();
  if (cell_height < Scaled(24)) return text_style_body_small();
  return text_style_body_medium();
}

/// Blends selection colors using the shared click's retained sample.
Color SelectionColor(Color from, Color to, float amount) {
  return AlphaBlend(from, to.withA(static_cast<uint8_t>(255 * amount)));
}

/// Keeps borrowed foreground and background alive through a synchronous draw.
void PaintComposedControl(PaintContext& ctx,
                          const roo_display::Drawable& foreground,
                          const Rect& bounds, const Marker& marker,
                          Color background, Color fill, Color outline,
                          int outline_width, const PressOverlay* press) {
  const CellBackground composed(bounds, marker, background, fill, outline,
                                outline_width, press);
  roo_display::Tile tile(&foreground, bounds.asBox(), kCellAlignment);
  tile.setBackground(&composed);
  // Short bands keep Tile's background filter from allocating raster streams.
  // The borrowed sources stay alive through this synchronous draw only.
  for (int y = bounds.yMin(); y <= bounds.yMax(); y += 8) {
    PaintContext band = ctx.clipped(Rect(bounds.xMin(), y, bounds.xMax(),
                                         std::min<int>(y + 7, bounds.yMax())));
    band.drawObject(tile);
  }
  ctx.addExclusion(bounds);
}

/// Samples bounded ripple/fade feedback without reading time from paint.
PressOverlay MakePressFeedback(const Widget& widget, const Rect& bounds,
                               Color ink) {
  const ClickAnimation* animation = widget.getClickAnimation();
  const float progress = animation == nullptr ? 1.0f : animation->progress();
  const int x = animation == nullptr ? bounds.xMin() + bounds.width() / 2
                                     : animation->xCenter();
  const int y = animation == nullptr ? bounds.yMin() + bounds.height() / 2
                                     : animation->yCenter();
  const int dx = std::max(x - bounds.xMin(), bounds.xMax() - x);
  const int dy = std::max(y - bounds.yMin(), bounds.yMax() - y);
  const bool fade = animation != nullptr &&
                    animation->reveal() == ClickOverlayAnimation::kFade;
  const float reveal =
      fade ? 1.0f : 1.0f - (1.0f - progress) * (1.0f - progress);
  const float opacity =
      widget.isPressed() ? (fade ? progress : 1.0f) : 1.0f - progress;
  ink.set_a(static_cast<uint8_t>(
      widget.interactionOpacity(InteractionState::kPressed) * opacity));
  return PressOverlay(
      x, y, static_cast<int>(std::sqrt(dx * dx + dy * dy) * reveal) + 1, ink);
}

/// Resolves glyphs, rounded markers, and sampled feedback in one tile.
void PaintCell(PaintContext& ctx, roo::string_view text, const Rect& cell,
               Color foreground, Color background, Color accent,
               float selection, bool today, bool focused, bool days,
               int nominal_cell, const PressOverlay* press) {
  const TextStyle& style = CellTextStyle(cell.height(), nominal_cell);
  if (selection == 0.0f && !today && !focused && press == nullptr) {
    PaintText(ctx, text, style, foreground, background, cell);
    return;
  }
  roo_display::StringViewLabel label(text, style.font(), foreground,
                                     style.fontOptions());
  PaintComposedControl(
      ctx, label, cell, MakeCellMarker(cell, label, days), background,
      SelectionColor(background, accent, selection),
      today || focused ? accent : roo_display::color::Transparent,
      focused ? Scaled(2) : Scaled(1), press);
}

/// Keeps header click feedback inside its own circular or pill-shaped control.
void PaintHeaderControl(PaintContext& ctx, const Widget& widget,
                        const roo_display::Drawable& content,
                        const Rect& bounds, Color foreground, Color background,
                        bool wide) {
  const YDim h = std::min<YDim>(Scaled(40), bounds.height() - Scaled(4));
  const int w = wide ? bounds.width() - Scaled(4) : h;
  const int x = bounds.xMin() + (bounds.width() - w) / 2;
  const int y = bounds.yMin() + (bounds.height() - h) / 2;
  const PressOverlay press = MakePressFeedback(widget, bounds, foreground);
  PaintComposedControl(ctx, content, bounds,
                       {Rect(x, y, x + w - 1, y + h - 1), h * 0.5f}, background,
                       background, roo_display::color::Transparent, 0, &press);
}

/// Makes room for seven compact calendar rows on short displays.
int HeaderHeight(const DatePickerPanel& panel, bool shrink, int height) {
  if (panel.isDocked()) return CellSize(panel) + InsetSize(panel) / 2;
  const int level = ResolveDensityLevel(panel.session().density());
  return shrink && height < Scaled(320) ? Scaled(80 + 2 * level)
                                        : kHeader + Scaled(4 * level);
}

int FooterHeight(const DatePickerPanel& panel, bool shrink, int height) {
  if (panel.isDocked()) return 0;
  const int level = ResolveDensityLevel(panel.session().density());
  return (shrink && height < Scaled(320) ? Scaled(48) : kFooter) +
         Scaled(4 * level);
}

int BottomInset(const DatePickerPanel& panel, bool shrink, int height) {
  return !panel.isDocked() && shrink && height < Scaled(320)
             ? InsetSize(panel) / 2
             : InsetSize(panel);
}

int InputHeaderHeight(const DatePickerPanel& panel) {
  return Scaled(80 + 2 * ResolveDensityLevel(panel.session().density()));
}

int InputFooterHeight(const DatePickerPanel& panel) {
  return CellSize(panel) + InsetSize(panel);
}

/// Returns the keyboard's top in window coordinates while it edits this input.
std::optional<YDim> EditorKeyboardTop(const DatePickerPanel& panel) {
#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
  const Task* task = panel.getTask();
  if (task != nullptr && panel.mode() == DatePickerMode::kInput &&
      panel.input()->isEdited()) {
    const Widget& keyboard = task->application().keyboard().getContents();
    if (keyboard.isVisible() && keyboard.parent() != nullptr) {
      return keyboard.parent()->offsetTop();
    }
  }
#endif
  return std::nullopt;
}

struct VerticalLayout {
  int height;
  int header;
  int footer;
  int bottom_inset;
};

/// Keeps the input and actions in the portion above the on-screen keyboard.
VerticalLayout ResolveVerticalLayout(const DatePickerPanel& panel,
                                     const Rect& bounds) {
  const int height = bounds.height();
  const bool shrink = panel.session().shrinkToFit();
  if (panel.mode() == DatePickerMode::kInput) {
    const std::optional<YDim> keyboard_top = EditorKeyboardTop(panel);
    if (keyboard_top.has_value()) {
      const int available =
          std::clamp<int>(*keyboard_top - bounds.yMin(), 0, height);
      if (available < height ||
          height < panel.getSuggestedMinimumDimensions().height()) {
        return {available, kKeyboardHeader,
                std::min(CellSize(panel), kKeyboardFooterMax),
                kKeyboardBottomInset};
      }
      return {available, InputHeaderHeight(panel), InputFooterHeight(panel),
              InsetSize(panel)};
    }
    return {height, InputHeaderHeight(panel), InputFooterHeight(panel),
            InsetSize(panel)};
  }
  return {height, HeaderHeight(panel, shrink, height),
          FooterHeight(panel, shrink, height),
          BottomInset(panel, shrink, height)};
}

}  // namespace

DatePickerHeader::DatePickerHeader(ApplicationContext& context,
                                   DatePickerPanel& panel)
    : Widget(context),
      panel_(panel),
      focused_control_(Control::kPrevious),
      navigation_style_(NavigationStyle::kLarge),
      abbreviated_months_(false) {}

bool DatePickerHeader::compactInput() const {
  return panel_.mode() == DatePickerMode::kInput && height() <= kKeyboardHeader;
}

Rect DatePickerHeader::controlBounds(Control control) const {
  const int cell_size = CellSize(panel_);
  if (panel_.mode() == DatePickerMode::kInput) {
    return control == Control::kToggleInput
               ? Rect(width() - cell_size, 0, width() - 1,
                      std::min<YDim>(cell_size, height()) - 1)
               : Rect(0, 0, -1, -1);
  }
  const YDim navigation_height =
      panel_.isDocked()
          ? height()
          : std::min<YDim>(cell_size,
                           std::max<YDim>(Scaled(24), height() - Scaled(40)));
  const YDim y = height() - navigation_height;
  switch (control) {
    case Control::kPrevious:
      return Rect(0, y, cell_size - 1, height() - 1);
    case Control::kMonth:
      return Rect(cell_size, y, cell_size + month_width_ - 1, height() - 1);
    case Control::kYear:
      return Rect(cell_size + month_width_, y, width() - cell_size - 1,
                  height() - 1);
    case Control::kNext:
      return Rect(width() - cell_size, y, width() - 1, height() - 1);
    case Control::kToggleInput:
      return Rect(width() - cell_size, 0, width() - 1,
                  std::min<YDim>(cell_size, y) - 1);
    default:
      return Rect();
  }
}

const TextStyle& DatePickerHeader::navigationTextStyle() const {
  return navigation_style_ == NavigationStyle::kLarge ? text_style_label_large()
         : navigation_style_ == NavigationStyle::kMedium
             ? text_style_label_medium()
             : text_style_label_small();
}

Dimensions DatePickerHeader::getSuggestedMinimumDimensions() const {
  return Dimensions(2 * CellSize(panel_) + Scaled(112),
                    HeaderHeight(panel_, false, 0));
}

roo::string_view DatePickerHeader::monthLabel(int month) const {
  const roo_locale::CalendarLocale& locale = panel_.session().locale();
  return abbreviated_months_ ? locale.month_standalone_abbreviated[month]
                             : locale.month_standalone_wide[month];
}

Dimensions DatePickerHeader::onMeasure(WidthSpec width, HeightSpec height) {
  const int cell_size = CellSize(panel_);
  const int w = width.resolveSize(getSuggestedMinimumDimensions().width());
  if (panel_.mode() == DatePickerMode::kInput) {
    return Dimensions(w, height.resolveSize(InputHeaderHeight(panel_)));
  }
  const int available = w - 2 * cell_size;
  int year_width = 0;
  // Prefer abbreviated locale forms to reducing the navigation typography.
  // Measure all months so the hit targets and format stay stable on navigation.
  for (NavigationStyle navigation :
       {NavigationStyle::kLarge, NavigationStyle::kMedium,
        NavigationStyle::kSmall}) {
    navigation_style_ = navigation;
    const TextStyle& style = navigationTextStyle();
    roo_display::StringViewLabel year("9999", style.font(), Color(),
                                      style.fontOptions());
    year_width = std::max(Scaled(32), year.anchorExtents().width() + Scaled(8));
    for (bool abbreviated : {false, true}) {
      abbreviated_months_ = abbreviated;
      int month_width = 0;
      for (int month = 0; month < kMonthsPerYear; ++month) {
        roo_display::StringViewLabel label(monthLabel(month), style.font(),
                                           Color(), style.fontOptions());
        month_width = std::max<int>(month_width, label.anchorExtents().width());
      }
      const int spare =
          available - month_width - year_width - kMonthLabelPadding;
      if (spare < 0) continue;
      // Share spare space between the month and year controls after reserving
      // room for the longest month label.
      const int extra_year_width = std::min(spare / 2, kYearExtraWidth);
      month_width_ = available - year_width - extra_year_width;
      return Dimensions(
          w, height.resolveSize(getSuggestedMinimumDimensions().height()));
    }
  }
  navigation_style_ = NavigationStyle::kSmall;
  abbreviated_months_ = true;
  month_width_ = std::max(1, available - year_width);
  return Dimensions(
      w, height.resolveSize(getSuggestedMinimumDimensions().height()));
}

void DatePickerHeader::dirtyControl(Control control) {
  dirty_parts_ |= ControlBit(control);
  setDirty(controlBounds(control));
}

void DatePickerHeader::dirtyHeadline() {
  if (compactInput()) return;
  dirty_parts_ |= kDirtyHeadline;
  const int bottom = panel_.mode() == DatePickerMode::kInput
                         ? height()
                         : controlBounds(Control::kPrevious).yMin();
  setDirty(Rect(0, 0, width() - CellSize(panel_) - 1, bottom - 1));
}

void DatePickerHeader::paint(PaintContext& ctx) const {
  const int cell_size = CellSize(panel_);
  const DatePickerSession& session = panel_.session();
  const CivilDay header_month = panel_.headerMonth();
  const auto& colors = theme().material3Theme().color;
  Color bg = panel_.background();
  bool input = panel_.mode() == DatePickerMode::kInput;
  const int headline_bottom =
      input ? height() : controlBounds(Control::kPrevious).yMin();
  const bool compact = compactInput();
  const int title_height = compact                        ? height()
                           : headline_bottom < Scaled(56) ? Scaled(16)
                                                          : Scaled(24);
  if (!panel_.isDocked() && isInvalidated())
    PaintText(ctx,
              input ? session.strings().headline_input_date
                    : session.strings().headline_select_date,
              text_style_label_large(), colors.onSurfaceVariant, bg,
              Rect(0, 0, width() - cell_size - 1, title_height - 1),
              roo_display::kLeft | roo_display::kMiddle);
  if (!panel_.isDocked() && !compact &&
      (isInvalidated() || (dirty_parts_ & kDirtyHeadline) != 0)) {
    char text[64] = {};
    const CivilDay draft = panel_.visibleDraft();
    if (draft.isValid()) session.codec().format(draft, text, sizeof(text));
    PaintText(
        ctx, draft.isValid() ? roo::string_view(text) : roo::string_view("—"),
        headline_bottom < Scaled(56) ? text_style_title_large()
                                     : text_style_headline_small(),
        colors.onSurface, bg,
        Rect(0, title_height, width() - cell_size - 1, headline_bottom - 1),
        roo_display::kLeft | roo_display::kMiddle);
  }
  const Control focused = input ? Control::kToggleInput : focused_control_;
  for (int i = 0; i < controlCount(); ++i) {
    const Control control = static_cast<Control>(i);
    if (!isInvalidated() && (dirty_parts_ & ControlBit(control)) == 0) continue;
    Rect bounds = controlBounds(control);
    if (bounds.empty()) continue;
    Color foreground =
        isFocused() && focused == control ? colors.primary : colors.onSurface;
    const bool feedback =
        control == focused && (getClickAnimation() != nullptr || isPressed());
    if (control == Control::kPrevious || control == Control::kNext ||
        control == Control::kToggleInput) {
      MonoIcon icon = control == Control::kPrevious
                          ? ic_filled_24_navigation_chevron_left()
                      : control == Control::kNext
                          ? ic_filled_24_navigation_chevron_right()
                          : (input ? ic_filled_24_action_calendar_today()
                                   : ic_filled_24_editor_mode_edit());
      icon.color_mode().setColor(foreground);
      if (feedback) {
        PaintHeaderControl(ctx, *this, icon, bounds, foreground, bg, false);
      } else {
        PaintContext local = ctx.clipped(bounds);
        local.setBgcolor(bg);
        local.drawTiled(icon, bounds,
                        roo_display::kCenter | roo_display::kMiddle);
        ctx.addExclusion(bounds);
      }
    } else {
      roo::string_view label;
      char year[16];
      if (control == Control::kMonth) {
        label = monthLabel(header_month.month() - 1);
      } else {
        std::snprintf(year, sizeof(year), "%d", header_month.year());
        label = year;
      }
      if (feedback) {
        roo_display::StringViewLabel text(label, navigationTextStyle().font(),
                                          foreground,
                                          navigationTextStyle().fontOptions());
        PaintHeaderControl(ctx, *this, text, bounds, foreground, bg, true);
      } else {
        PaintText(ctx, label, navigationTextStyle(), foreground, bg, bounds);
      }
    }
  }
  dirty_parts_ = 0;
}

int DatePickerHeader::controlCount() const {
  return static_cast<int>(panel_.isDocked() ? Control::kToggleInput
                                            : Control::kNone);
}

DatePickerHeader::Control DatePickerHeader::controlAt(XDim x, YDim y) const {
  for (int i = 0; i < controlCount(); ++i) {
    const Control control = static_cast<Control>(i);
    if (controlBounds(control).contains(x, y)) return control;
  }
  return Control::kNone;
}

Rect DatePickerHeader::getClickFeedbackBounds() const {
  return controlBounds(focused_control_);
}

void DatePickerHeader::onShowPress(XDim x, YDim y) {
  const Control control = controlAt(x, y);
  if (control == Control::kNone) return;
  panel_.prepareInteraction(*this);
  if (isClicking() && !isPressed()) onCancel();
  dirtyControl(focused_control_);
  focused_control_ = control;
  dirtyControl(focused_control_);
  requestFocus();
  Widget::onShowPress(x, y);
}

void DatePickerHeader::onSingleTapUp(XDim x, YDim y) {
  const Control control = controlAt(x, y);
  if (control == Control::kNone ||
      (isPressed() && control != focused_control_)) {
    onCancel();
    return;
  }
  panel_.prepareInteraction(*this);
  if (isClicking() && !isPressed()) onCancel();
  dirtyControl(focused_control_);
  focused_control_ = control;
  dirtyControl(focused_control_);
  requestFocus();
  Widget::onSingleTapUp(x, y);
}

void DatePickerHeader::onClicked() { panel_.activateHeader(focused_control_); }

bool DatePickerHeader::onKeyEvent(const KeyEvent& event) {
  if (event.phase != KeyPhase::kDown && event.phase != KeyPhase::kRepeat)
    return false;
  const bool input = panel_.mode() == DatePickerMode::kInput;
  if (input) focused_control_ = Control::kToggleInput;
  if (event.code == KeyCode::kLeft || event.code == KeyCode::kRight) {
    if (input) return true;
    onCancel();
    dirtyControl(focused_control_);
    const int count = controlCount();
    const int step = event.code == KeyCode::kLeft ? count - 1 : 1;
    focused_control_ = static_cast<Control>(
        (static_cast<int>(focused_control_) + step) % count);
    dirtyControl(focused_control_);
    return true;
  }
  if (event.code == KeyCode::kEnter || event.code == KeyCode::kSpace) {
    const Rect control = controlBounds(focused_control_);
    onSingleTapUp(control.xMin() + control.width() / 2,
                  control.yMin() + control.height() / 2);
    return true;
  }
  return false;
}

DatePickerBody::DatePickerBody(ApplicationContext& context,
                               DatePickerPanel& panel)
    : SurfaceWidget(context),
      panel_(panel),
      painted_focused_(false),
      abbreviated_months_(false) {}

Color DatePickerBody::background() const { return panel_.background(); }

bool DatePickerBody::isFocusable() const {
  return panel_.mode() != DatePickerMode::kInput &&
         (panel_.mode() != DatePickerMode::kDays ||
          month() == panel_.session().month);
}

bool DatePickerBody::supportsTap() const {
  return isFocusable() && !panel_.isPaging();
}

void DatePickerBody::bindMonth(CivilDay month) {
  onCancel();
  month_ = month;
  resetCursor();
}

CivilDay DatePickerBody::month() const {
  return month_.isValid() ? month_ : panel_.session().month;
}

bool DatePickerBody::isDayTouch() const {
  return panel_.mode() == DatePickerMode::kDays && isHandlingGesture();
}

ClickActivationPolicy DatePickerBody::getClickActivationPolicy() const {
  if (isDayTouch()) return ClickActivationPolicy::kAfterNaturalAnimation;
  return panel_.isDocked() && panel_.mode() == DatePickerMode::kDays
             ? ClickActivationPolicy::kAfterRefreshNoAnimation
             : ClickActivationPolicy::kImmediateContinueAnimation;
}

int DatePickerBody::cellCount() const {
  return panel_.mode() == DatePickerMode::kDays ? kCalendarDayCells
         : panel_.mode() == DatePickerMode::kMonths
             ? kMonthsPerYear
             : std::min(kYearPageSize, kLastCivilYear - panel_.firstYear() + 1);
}

Dimensions DatePickerBody::getSuggestedMinimumDimensions() const {
  const int cell_size = CellSize(panel_);
  const int rows = panel_.mode() == DatePickerMode::kDays
                       ? kDayGridRows
                       : (cellCount() + kListColumns - 1) / kListColumns;
  return Dimensions(kDaysPerWeek * cell_size, rows * cell_size);
}

Dimensions DatePickerBody::onMeasure(WidthSpec width, HeightSpec height) {
  const Dimensions desired = getSuggestedMinimumDimensions();
  int w = desired.width();
  int h = desired.height();
  if (panel_.session().shrinkToFit()) {
    if (width.value() > 0) w = width.value();
    if (height.value() > 0 && panel_.mode() != DatePickerMode::kYears)
      h = height.value();
  }
  abbreviated_months_ = false;
  if (panel_.mode() == DatePickerMode::kMonths) {
    const TextStyle& style =
        CellTextStyle(h / kMonthListRows, CellSize(panel_));
    for (int month = 0; month < kMonthsPerYear; ++month) {
      roo_display::StringViewLabel label(
          panel_.session().locale().month_standalone_wide[month], style.font(),
          Color(), style.fontOptions());
      if (label.anchorExtents().width() + Scaled(8) > w / kListColumns)
        abbreviated_months_ = true;
    }
  }
  return Dimensions(width.resolveSize(w), height.resolveSize(h));
}

Rect DatePickerBody::cellBounds(int index) const {
  const bool days = panel_.mode() == DatePickerMode::kDays;
  const int columns = days ? kDaysPerWeek : kListColumns;
  const int column = index % columns;
  const int row = index / columns + (days ? kWeekdayHeaderRows : 0);
  const int rows =
      days ? kDayGridRows : (cellCount() + kListColumns - 1) / kListColumns;
  return Rect(column * width() / columns, row * height() / rows,
              (column + 1) * width() / columns - 1,
              (row + 1) * height() / rows - 1);
}

void DatePickerBody::paint(PaintContext& ctx) const {
  const DatePickerSession& session = panel_.session();
  const CivilDay month = this->month();
  const auto& colors = theme().material3Theme().color;
  const bool days = panel_.mode() == DatePickerMode::kDays;
  const bool full = isInvalidated();
  const bool focused = isFocused();
  const ClickAnimation* animation = getClickAnimation();
  // Use the released cell for feedback while confirmation is still pending.
  const bool pending_tap = days && animation != nullptr && pressed_cell_ >= 0;
  const CivilDay selection_day =
      pending_tap ? GridDay(month, session.firstWeekday(), pressed_cell_)
                  : session.draft;
  const int visible_cursor = pending_tap ? pressed_cell_ : cursor_;
  const float raw_progress =
      animation == nullptr ? 1.0f : animation->progress();
  const float progress =
      raw_progress * raw_progress * (3.0f - 2.0f * raw_progress);
  const bool transition = days && animation != nullptr &&
                          transition_from_ != kNoSelectionTransition;

  if (days && full) {
    for (int col = 0; col < kDaysPerWeek; ++col) {
      const Rect first = cellBounds(col);
      PaintText(
          ctx,
          session.locale()
              .weekday_narrow[(col + session.firstWeekday()) % kDaysPerWeek],
          CellTextStyle(first.height(), CellSize(panel_)),
          colors.onSurfaceVariant, background(),
          Rect(first.xMin(), 0, first.xMax(), first.yMin() - 1));
    }
  }
  const int old_selection =
      days ? selectedCell(painted_selection_, month) : kNoCell;
  const int new_selection = days ? selectedCell(selection_day, month) : kNoCell;
  for (int i = 0; i < cellCount(); ++i) {
    Rect cell = cellBounds(i);
    if (!ctx.localClip().intersects(cell)) continue;
    // External invalidation repaints all exposed pixels. A state-only repaint
    // needs just cells whose selection or keyboard marker changed since paint.
    const bool old_selected = i == old_selection;
    const bool new_selected = i == new_selection;
    if (!full && old_selected == new_selected &&
        (painted_focused_ && painted_cursor_ == i) ==
            (focused && visible_cursor == i))
      continue;
    char number[12];
    roo::string_view text;
    bool enabled = true;
    bool selected = false;
    bool today = false;
    if (days) {
      const CivilDay day = GridDay(month, session.firstWeekday(), i);
      enabled =
          day.isValid() && day.month() == month.month() && session.enabled(day);
      selected = new_selected;
      today = day.isValid() && day == session.today();
      if (day.isValid()) {
        std::snprintf(number, sizeof(number), "%d", day.day());
        text = number;
      }
    } else if (panel_.mode() == DatePickerMode::kMonths) {
      text = abbreviated_months_
                 ? session.locale().month_standalone_abbreviated[i]
                 : session.locale().month_standalone_wide[i];
      selected = i + 1 == session.month.month();
    } else {
      std::snprintf(number, sizeof(number), "%d", panel_.firstYear() + i);
      text = number;
      selected = panel_.firstYear() + i == session.month.year();
    }
    float selection = selected ? 1.0f : 0.0f;
    if (transition) {
      if (selected)
        selection = progress;
      else if (i == transition_from_)
        selection = 1.0f - progress;
    }
    Color color = today ? colors.primary : colors.onSurface;
    if (!enabled)
      color = AlphaBlend(background(), colors.onSurfaceVariant.withA(97));
    color = SelectionColor(color, colors.onPrimary, selection);
    const int feedback_cell = pressed_cell_ >= 0 ? pressed_cell_ : cursor_;
    const bool feedback =
        i == feedback_cell && (animation != nullptr || isPressed());
    const PressOverlay press =
        feedback ? MakePressFeedback(*this, cell, color) : PressOverlay();
    PaintContext cell_ctx = ctx.clipped(cell);
    PaintCell(cell_ctx, text, cell, color, background(), colors.primary,
              selection, today, focused && visible_cursor == i, days,
              CellSize(panel_), feedback ? &press : nullptr);
    cell_ctx.clear();
    ctx.addExclusion(cell);
  }
  if (full) ctx.clear();
  painted_selection_ = selection_day;
  painted_cursor_ = visible_cursor;
  painted_focused_ = focused;
}

void DatePickerBody::activate(int index) {
  if (index < 0 || index >= cellCount()) return;
  DatePickerSession& session = panel_.session();
  if (panel_.mode() == DatePickerMode::kDays) {
    const CivilDay day = GridDay(month(), session.firstWeekday(), index);
    if (day.isValid() && day.month() == month().month()) panel_.selectDate(day);
  } else if (panel_.mode() == DatePickerMode::kMonths) {
    panel_.selectMonth(session.month.year(), index + 1);
  } else {
    panel_.selectMonth(panel_.firstYear() + index, session.month.month());
  }
}

int DatePickerBody::cellAt(XDim x, YDim y) const {
  const bool days = panel_.mode() == DatePickerMode::kDays;
  const int columns = days ? kDaysPerWeek : kListColumns;
  const int rows =
      days ? kDayGridRows : (cellCount() + kListColumns - 1) / kListColumns;
  if (x < 0 || y < 0 || x >= width() || y >= height()) return kNoCell;
  const int row =
      ((y + 1) * rows - 1) / height() - (days ? kWeekdayHeaderRows : 0);
  if (row < 0) return kNoCell;
  const int index = row * columns + ((x + 1) * columns - 1) / width();
  return index < cellCount() ? index : kNoCell;
}

bool DatePickerBody::cellEnabled(int index) const {
  if (index < 0 || index >= cellCount()) return false;
  if (panel_.mode() != DatePickerMode::kDays) return true;
  const DatePickerSession& session = panel_.session();
  const CivilDay day = GridDay(month(), session.firstWeekday(), index);
  return day.isValid() && day.month() == month().month() &&
         session.enabled(day);
}

void DatePickerBody::dirtyCell(int index) {
  if (index >= 0 && index < cellCount()) setDirty(cellBounds(index));
}

int DatePickerBody::selectedCell(CivilDay day, CivilDay month) const {
  if (!day.isValid() || MonthStart(day) != month) return kNoCell;
  const int offset =
      (kDaysPerWeek + month.dayOfWeek() - panel_.session().firstWeekday()) %
      kDaysPerWeek;
  return offset + day.day() - 1;
}

Rect DatePickerBody::getClickFeedbackBounds() const {
  const int index = pressed_cell_ >= 0 ? pressed_cell_ : cursor_;
  return index < 0 ? Rect(0, 0, -1, -1) : cellBounds(index);
}

void DatePickerBody::onShowPress(XDim x, YDim y) {
  const int index = cellAt(x, y);
  if (!supportsTap() || !cellEnabled(index)) return;
  panel_.prepareInteraction(*this);
  if (isClicking() && !isPressed()) onCancel();
  transition_from_ = kNoSelectionTransition;
  // Keep the keyboard cursor until the touch dispatcher accepts a tap.
  pressed_cell_ = index;
  if (isDayTouch()) {
    setPressed(true);
    return;
  }
  Widget::onShowPress(x, y);
}

void DatePickerBody::onSingleTapUp(XDim x, YDim y) {
  const int index = cellAt(x, y);
  const int pressed = pressed_cell_ >= 0 ? pressed_cell_ : cursor_;
  if (!supportsTap() || !cellEnabled(index) ||
      (isPressed() && index != pressed)) {
    onCancel();
    return;
  }
  panel_.prepareInteraction(*this);
  if (isClicking() && !isPressed()) onCancel();
  if (panel_.mode() == DatePickerMode::kDays) {
    const CivilDay draft = panel_.session().draft;
    const CivilDay day =
        GridDay(month(), panel_.session().firstWeekday(), index);
    transition_from_ =
        day == draft ? kNoSelectionTransition : selectedCell(draft, month());
  }
  if (isDayTouch()) {
    if (isFocused()) dirtyCell(cursor_);
    pressed_cell_ = index;
    // Start the confirmation animation on release so even a long press can
    // be followed by a new contact that cancels a premature release sample.
    setPressed(false);
    Widget::onSingleTapUp(x, y);
    return;
  }
  pressed_cell_ = kNoCell;
  dirtyCell(cursor_);
  cursor_ = index;
  dirtyCell(cursor_);
  requestFocus();
  Widget::onSingleTapUp(x, y);
  if (getClickAnimation() == nullptr) onClickAnimationChanged(-1.0f);
}

void DatePickerBody::onClicked() {
  if (!supportsTap()) return;
  if (pressed_cell_ >= 0) {
    dirtyCell(cursor_);
    cursor_ = pressed_cell_;
    pressed_cell_ = kNoCell;
    requestFocus();
    dirtyCell(cursor_);
  }
  activate(cursor_);
}

void DatePickerBody::onDown(XDim, YDim) {
  onCancel();
  if (panel_.mode() != DatePickerMode::kDays || parent() == nullptr) return;
  auto& viewport = *static_cast<DatePickerViewport*>(parent());
  if (viewport.atHorizontalEdge(-1) || viewport.atHorizontalEdge(1)) {
    // Pin residual scroll motion before the host tests the edge.
    const ScrollPosition scroll = viewport.getScrollPosition();
    viewport.scrollTo(scroll.x, scroll.y);
  }
}

void DatePickerBody::onCancel() {
  Widget::onCancel();
  pressed_cell_ = kNoCell;
}

void DatePickerBody::applyPendingDayTap() {
  if (panel_.mode() != DatePickerMode::kDays || pressed_cell_ < 0 ||
      isPressed() || getClickAnimation() == nullptr) {
    return;
  }
  const int index = pressed_cell_;
  onCancel();
  activate(index);
}

void DatePickerBody::onClickAnimationChanged(float) {
  // Keep the departing and arriving cells as separate damage rectangles, so
  // distant selections do not repaint the unchanged dates between them.
  if (transition_from_ >= 0) invalidateInterior(cellBounds(transition_from_));
  if (getClickAnimation() == nullptr) {
    if (panel_.mode() == DatePickerMode::kDays && pressed_cell_ >= 0 &&
        isFocused()) {
      dirtyCell(cursor_);
    }
    transition_from_ = kNoSelectionTransition;
  }
}

void DatePickerBody::resetCursor() {
  dirtyCell(cursor_);
  dirtyCell(painted_cursor_);
  const DatePickerSession& session = panel_.session();
  if (panel_.mode() == DatePickerMode::kDays) {
    const CivilDay month = this->month();
    dirtyCell(selectedCell(painted_selection_, month));
    const int offset =
        (kDaysPerWeek + month.dayOfWeek() - session.firstWeekday()) %
        kDaysPerWeek;
    cursor_ = offset +
              ((session.draft.isValid() && MonthStart(session.draft) == month)
                   ? session.draft.day() - 1
                   : 0);
    if (!cellEnabled(cursor_)) {
      cursor_ = 0;
      while (cursor_ < cellCount() && !cellEnabled(cursor_)) ++cursor_;
      if (cursor_ == cellCount()) cursor_ = kNoCell;
    }
  } else if (panel_.mode() == DatePickerMode::kMonths) {
    cursor_ = session.month.month() - 1;
  } else {
    cursor_ = std::max(0, std::min(cellCount() - 1,
                                   session.month.year() - panel_.firstYear()));
  }
  dirtyCell(cursor_);
}

void DatePickerBody::revealCursor() {
  if (cursor_ >= 0) panel_.scrollTo(cellBounds(cursor_));
}

bool DatePickerBody::onKeyEvent(const KeyEvent& event) {
  if (!isFocusable() ||
      (event.phase != KeyPhase::kDown && event.phase != KeyPhase::kRepeat)) {
    return false;
  }
  const int previous_cursor = cursor_;
  const int columns =
      panel_.mode() == DatePickerMode::kDays ? kDaysPerWeek : kListColumns;
  int next = cursor_;
  switch (event.code) {
    case KeyCode::kPageUp:
    case KeyCode::kPageDown:
      panel_.activateHeader(event.code == KeyCode::kPageUp
                                ? HeaderControl::kPrevious
                                : HeaderControl::kNext);
      return true;
    case KeyCode::kLeft:
      --next;
      break;
    case KeyCode::kRight:
      ++next;
      break;
    case KeyCode::kUp:
      next -= columns;
      break;
    case KeyCode::kDown:
      next += columns;
      break;
    case KeyCode::kHome:
      next = 0;
      break;
    case KeyCode::kEnd:
      next = cellCount() - 1;
      break;
    case KeyCode::kEnter:
    case KeyCode::kSpace:
      panel_.resetPageMotion();
      if (cellEnabled(cursor_)) {
        const Rect cell = cellBounds(cursor_);
        onSingleTapUp(cell.xMin() + cell.width() / 2,
                      cell.yMin() + cell.height() / 2);
      }
      return true;
    default:
      return false;
  }
  panel_.resetPageMotion();
  onCancel();
  dirtyCell(previous_cursor);
  cursor_ = std::max(0, std::min(cellCount() - 1, next));
  revealCursor();
  dirtyCell(cursor_);
  return true;
}

bool DatePickerViewport::revealFocusedDescendant(Widget& descendant) {
  return &descendant == contents() ||
         SimpleScrollablePanel::revealFocusedDescendant(descendant);
}

XDim DatePickerViewport::horizontalEdge(int direction) const {
  return direction < 0 ? 0 : std::min<int>(0, width() - body().width());
}

bool DatePickerViewport::atHorizontalEdge(int direction) const {
  const XDim x = getScrollPosition().x;
  return direction < 0 ? x >= 0 : x <= horizontalEdge(direction);
}

DatePickerCalendar::DatePickerCalendar(ApplicationContext& context,
                                       DatePickerPanel& panel,
                                       DatePickerViewport& original)
    : HorizontalPageHost(context),
      panel_(panel),
      original_(original),
      second_(context, panel),
      third_(context, panel) {}

DatePickerCalendar::~DatePickerCalendar() { clearPages(); }

void DatePickerCalendar::bind(CivilDay month) {
  CHECK(setRecycledPages(kCalendarMonthCount, MonthIndex(month),
                         {&original_, &second_.viewport, &third_.viewport}));
}

void DatePickerCalendar::jumpTo(CivilDay month) {
  setCurrentIndex(MonthIndex(month), false);
}

int DatePickerCalendar::childPosition(int index) const {
  return index - std::max(0, currentIndex() - 1);
}

DatePickerViewport& DatePickerCalendar::viewportAt(int position) {
  return static_cast<DatePickerViewport&>(
      static_cast<BlitCacheContainer&>(getChild(position)).getChild(0));
}

const DatePickerViewport& DatePickerCalendar::viewportAt(int position) const {
  return static_cast<const DatePickerViewport&>(
      static_cast<const BlitCacheContainer&>(getChild(position)).getChild(0));
}

DatePickerViewport& DatePickerCalendar::settledViewport() {
  return viewportAt(childPosition(currentIndex()));
}

const DatePickerViewport& DatePickerCalendar::settledViewport() const {
  return viewportAt(childPosition(currentIndex()));
}

CivilDay DatePickerCalendar::nearestMonth() const {
  return MonthAtIndex(nearestIndex());
}

void DatePickerCalendar::updateSelection() {
  for (int i = 0; i < getChildrenCount(); ++i) {
    viewportAt(i).body().resetCursor();
  }
}

Dimensions DatePickerCalendar::onMeasure(WidthSpec width, HeightSpec height) {
  // The scrollable neighbors need their body geometry before they can slide
  // into view. The panel gives all three pages the same exact viewport.
  if (width.kind() != EXACTLY || height.kind() != EXACTLY) {
    return HorizontalPageHost::onMeasure(width, height);
  }
  for (int i = 0; i < getChildrenCount(); ++i) {
    getChild(i).measure(width, height);
  }
  return Dimensions(width.value(), height.value());
}

void DatePickerCalendar::onBindRecycledPage(Widget& page, int logical_index) {
  auto& viewport = static_cast<DatePickerViewport&>(page);
  viewport.body().bindMonth(MonthAtIndex(logical_index));
}

bool DatePickerCalendar::canStartPageDrag(int direction) const {
  const int index = currentIndex() + direction;
  return index >= 0 && index < pageCount() &&
         settledViewport().atHorizontalEdge(direction);
}

int DatePickerCalendar::releasePageDelta(float offset_in_pages, XDim) const {
  const long offset = std::lround(offset_in_pages * width());
  if (offset >= kMonthSwipeDistance && canStartPageDrag(1)) return 1;
  if (offset <= -kMonthSwipeDistance && canStartPageDrag(-1)) return -1;
  return 0;
}

void DatePickerCalendar::onDragStart(XDim x, YDim y) {
  if (!isPageInMotion()) {
    const int settled = childPosition(currentIndex());
    const YDim scroll_y = settledViewport().getScrollPosition().y;
    for (int i = 0; i < getChildrenCount(); ++i) {
      if (i == settled) continue;
      DatePickerViewport& neighbor = viewportAt(i);
      neighbor.scrollTo(neighbor.horizontalEdge(settled - i), scroll_y);
    }
  }
  HorizontalPageHost::onDragStart(x, y);
}

void DatePickerCalendar::onNearestIndexChanged(int old_index, int new_index) {
  panel_.invalidateMonthLabels(MonthAtIndex(old_index),
                               MonthAtIndex(new_index));
}

void DatePickerCalendar::onSettledIndexChanged(int old_index, int new_index) {
  const CivilDay month = MonthAtIndex(new_index);
  // Explicit jumps have already updated the model and own their focus policy.
  if (panel_.session().month == month) return;
  const int previous = childPosition(old_index);
  const bool move_focus = previous >= 0 && previous < getChildrenCount() &&
                          viewportAt(previous).body().isFocused();
  panel_.displayMonth(month);
  DatePickerBody& incoming = settledViewport().body();
  incoming.resetCursor();
  if (move_focus) incoming.requestFocus();
}

DatePickerPanel::Action::Action(ApplicationContext& context,
                                DatePickerPanel& panel, bool confirm)
    : Button(context,
             confirm ? panel.session().strings().ok_label
                     : panel.session().strings().cancel_label,
             ButtonVariant::kText),
      panel_(panel),
      confirm_(confirm) {}

Padding DatePickerPanel::Action::getPadding() const {
  const int8_t level = ResolveDensityLevel(panel_.session().density());
  const ButtonContentMetrics metrics =
      ResolveButtonContentMetrics(label(), icon(), size(), level);
  return ResolveButtonPadding(size(), smallButtonPadding(),
                              metrics.content_height, level);
}

void DatePickerPanel::Action::onShowPress(XDim x, YDim y) {
  panel_.prepareInteraction(*this);
  Button::onShowPress(x, y);
}

void DatePickerPanel::Action::onSingleTapUp(XDim x, YDim y) {
  panel_.prepareInteraction(*this);
  Button::onSingleTapUp(x, y);
}

void DatePickerPanel::Action::onClicked() {
  if (confirm_)
    panel_.session().accept();
  else {
    panel_.session().dismiss_reason = DatePickerDismissReason::kCancel;
    panel_.session().finish(PresentationFinishReason::kCancel);
  }
}

DatePickerPanel::Input::Input(ApplicationContext& context,
                              DatePickerPanel& panel)
    : TextField(context, panel.session().codec().placeholder(),
                TextFieldVariant::kOutlined),
      panel_(panel) {}

DensityOverride DatePickerPanel::Input::densityOverride() const {
  return DensityOverride::Explicit(panel_.session().density());
}

DatePickerPanel::DatePickerPanel(ApplicationContext& context,
                                 DatePickerSession& session)
    : Material3Container(context),
      session_(session),
      header_(context, *this),
      body_(context, *this),
      viewport_(context, body_),
      cancel_(context, *this, false),
      confirm_(context, *this, true),
      full_screen_(false),
      docked_(false),
      syncing_input_(false),
      input_valid_(false),
      reveal_pending_(true),
      focus_pending_(false) {
  attachChild(header_);
  attachChild(viewport_);
  attachChild(cancel_);
  attachChild(confirm_);
}

DatePickerPanel::~DatePickerPanel() {
  if (input_) detachChild(input_.get());
  detachChild(&confirm_);
  detachChild(&cancel_);
  detachChild(&bodyHost());
  calendar_.reset();
  detachChild(&header_);
  viewport_.clearContents();
}

Widget* DatePickerPanel::preferredFocusChild() {
  if (mode_ == DatePickerMode::kInput) return input_.get();
  return &body();
}

DatePickerCalendar* DatePickerPanel::activeCalendar() const {
  return calendar_ != nullptr && calendar_->parent() == this ? calendar_.get()
                                                             : nullptr;
}

Widget& DatePickerPanel::bodyHost() {
  DatePickerCalendar* calendar = activeCalendar();
  return calendar != nullptr ? static_cast<Widget&>(*calendar) : viewport_;
}

DatePickerViewport& DatePickerPanel::viewport() {
  DatePickerCalendar* calendar = activeCalendar();
  return calendar != nullptr ? calendar->settledViewport() : viewport_;
}

void DatePickerPanel::prepareCalendar() {
  if (mode_ != DatePickerMode::kDays || activeCalendar() != nullptr) return;
  if (calendar_ == nullptr) {
    calendar_ =
        std::make_unique<DatePickerCalendar>(context(), *this, viewport_);
  }
  detachChild(&viewport_);
  calendar_->bind(session_.month);
  attachChild(*calendar_);
}

void DatePickerPanel::parkCalendar() {
  DatePickerCalendar* calendar = activeCalendar();
  if (calendar == nullptr) return;
  detachChild(calendar);
  calendar->clearPages();
  attachChild(viewport_);
}

bool DatePickerPanel::isPaging() const {
  const DatePickerCalendar* calendar = activeCalendar();
  return calendar != nullptr && calendar->isPageInMotion();
}

CivilDay DatePickerPanel::headerMonth() const {
  const DatePickerCalendar* calendar = activeCalendar();
  return calendar != nullptr ? calendar->nearestMonth() : session_.month;
}

void DatePickerPanel::resetPageMotion() {
  if (DatePickerCalendar* calendar = activeCalendar(); calendar != nullptr) {
    calendar->resetToSettledPage(false);
  }
}

ColorToken DatePickerPanel::containerRole() const {
  return theme().material3Theme().components.datePicker.container;
}

void DatePickerPanel::setDocked(bool docked) {
  docked_ = docked;
  const Visibility actions = docked ? Visibility::kGone : Visibility::kVisible;
  cancel_.setVisibility(actions);
  confirm_.setVisibility(actions);
}

BorderStyle DatePickerPanel::getBorderStyle() const {
  return BorderStyle(full_screen_ ? 0 : Scaled(28), 0);
}

Dimensions DatePickerPanel::getSuggestedMinimumDimensions() const {
  const Dimensions calendar = calendarDimensions();
  if (mode_ != DatePickerMode::kInput) return calendar;
  return Dimensions(calendar.width(),
                    InputHeaderHeight(*this) +
                        input_->getSuggestedMinimumDimensions().height() +
                        kInputActionGap + InputFooterHeight(*this));
}

Dimensions DatePickerPanel::calendarDimensions() const {
  const int cell_size = CellSize(*this);
  const int inset = InsetSize(*this);
  return Dimensions(kDaysPerWeek * cell_size + 2 * inset,
                    HeaderHeight(*this, false, 0) + kDayGridRows * cell_size +
                        FooterHeight(*this, false, 0) + inset);
}

Rect DatePickerPanel::modalBounds(const Rect& window) const {
  if (full_screen_) return window;
  const Dimensions preferred = getSuggestedMinimumDimensions();
  const std::optional<YDim> keyboard_top = EditorKeyboardTop(*this);
  const YDim available =
      keyboard_top.value_or(window.yMax() + 1) - window.yMin();
  const YDim height =
      keyboard_top.has_value()
          ? std::min(preferred.height(), available - 2 * kKeyboardDialogMargin)
          : preferred.height();
  const XDim left = window.xMin() + (window.width() - preferred.width()) / 2;
  const YDim top = window.yMin() + (available - height) / 2;
  return Rect(left, top, left + preferred.width() - 1, top + height - 1);
}

Rect DatePickerPanel::resolveLayoutBounds(const Rect& offered) const {
  const MainWindow* window = getMainWindow();
  return window == nullptr || isDocked() ? offered
                                         : modalBounds(window->bounds());
}

Dimensions DatePickerPanel::minimumViewportDimensions() const {
  const int span = Scaled(240 + 8 * ResolveDensityLevel(session_.density()));
  return Dimensions(span, span);
}

Widget& DatePickerPanel::getChild(int index) {
  switch (index) {
    case 0:
      return header_;
    case 1:
      return bodyHost();
    case 2:
      return cancel_;
    case 3:
      return confirm_;
    default:
      return *input_;
  }
}

const Widget& DatePickerPanel::getChild(int index) const {
  switch (index) {
    case 0:
      return header_;
    case 1:
      if (const DatePickerCalendar* calendar = activeCalendar();
          calendar != nullptr) {
        return *calendar;
      }
      return viewport_;
    case 2:
      return cancel_;
    case 3:
      return confirm_;
    default:
      return *input_;
  }
}

Dimensions DatePickerPanel::onMeasure(WidthSpec width, HeightSpec height) {
  const int cell_size = CellSize(*this);
  const int inset = InsetSize(*this);
  const Dimensions desired = getSuggestedMinimumDimensions();
  const Rect bounds =
      resolveLayoutBounds(Rect(0, 0, width.resolveSize(desired.width()) - 1,
                               height.resolveSize(desired.height()) - 1));
  const int w = bounds.width();
  const VerticalLayout layout = ResolveVerticalLayout(*this, bounds);
  const int body_height = layout.height - layout.header - layout.footer;
  header_.measure(WidthSpec::Exactly(w - 2 * inset),
                  HeightSpec::Exactly(layout.header - inset / 2));
  if (mode_ == DatePickerMode::kInput) {
    input_->measure(WidthSpec::Exactly(w - 2 * inset),
                    HeightSpec::AtMost(std::max(0, body_height)));
  } else {
    bodyHost().measure(
        WidthSpec::Exactly(w - 2 * inset),
        HeightSpec::Exactly(std::max(0, body_height - layout.bottom_inset)));
  }
  if (!isDocked()) {
    MeasureChildWithMargins(cancel_, WidthSpec::Exactly(Scaled(96)),
                            HeightSpec::Exactly(cell_size));
    MeasureChildWithMargins(confirm_, WidthSpec::Exactly(Scaled(64)),
                            HeightSpec::Exactly(cell_size));
  }
  return Dimensions(w, bounds.height());
}

void DatePickerPanel::onLayout(bool, const Rect& offered) {
  const Rect bounds = resolveLayoutBounds(offered);
  if (bounds != offered) moveTo(bounds);
  const int inset = InsetSize(*this);
  const VerticalLayout layout = ResolveVerticalLayout(*this, bounds);
  const int footer_top = layout.height - layout.footer;
  const int bottom = layout.height - layout.bottom_inset - 1;
  header_.layout(
      Rect(inset, inset / 2, width() - inset - 1, layout.header - 1));
  if (mode_ == DatePickerMode::kInput) {
    const int input_height = input_->getSuggestedMinimumDimensions().height();
    input_->layout(
        Rect(inset, layout.header, width() - inset - 1,
             std::min(footer_top, layout.header + input_height) - 1));
  } else {
    bodyHost().layout(Rect(inset, layout.header, width() - inset - 1,
                           bottom - layout.footer));
  }
  if (!isDocked()) {
    LayoutChildWithMargins(cancel_,
                           Rect(width() - inset - Scaled(160), footer_top,
                                width() - inset - Scaled(64) - 1, bottom));
    LayoutChildWithMargins(confirm_,
                           Rect(width() - inset - Scaled(64), footer_top,
                                width() - inset - 1, bottom));
  }
  if (focus_pending_) {
    focus_pending_ = false;
    preferredFocusChild()->requestFocus();
  }
  if (reveal_pending_ && mode_ != DatePickerMode::kInput) {
    reveal_pending_ = false;
    body().revealCursor();
  }
}

void DatePickerPanel::scrollTo(const Rect& cell) {
  DatePickerViewport& viewport = this->viewport();
  const ScrollPosition pos = viewport.getScrollPosition();
  int x = pos.x;
  int y = pos.y;
  if (cell.xMin() + x < 0)
    x = -cell.xMin();
  else if (cell.xMax() + x >= viewport.width())
    x = viewport.width() - cell.xMax() - 1;
  if (cell.yMin() + y < 0)
    y = -cell.yMin();
  else if (cell.yMax() + y >= viewport.height())
    y = viewport.height() - cell.yMax() - 1;
  viewport.scrollTo(x, y);
}

void DatePickerPanel::updateSelection() {
  confirm_.setEnabled(session_.enabled(visibleDraft()));
  if (DatePickerCalendar* calendar = activeCalendar(); calendar != nullptr) {
    calendar->updateSelection();
  } else {
    body_.resetCursor();
  }
}

void DatePickerPanel::selectDate(CivilDay day) {
  if (!session_.enabled(day)) return;
  if (isDocked()) {
    session_.draft = day;
    session_.accept();
    return;
  }
  if (session_.draft == day) return;
  session_.draft = day;
  header_.dirtyHeadline();
  updateSelection();
}

void DatePickerPanel::selectMonth(int year, int month) {
  CivilDay next = CivilDay::FromYmd(year, month, 1);
  if (!next.isValid()) return;
  displayMonth(next);
  setMode(DatePickerMode::kDays);
}

void DatePickerPanel::prepareInteraction(Widget& source) {
  if (&source != &header_) header_.onCancel();
  DatePickerBody& active = body();
  if (&source == &confirm_ && !isDocked()) active.applyPendingDayTap();
  if (&source != &active) active.onCancel();
}

void DatePickerPanel::activateHeader(HeaderControl control) {
  if (mode_ == DatePickerMode::kInput && control != HeaderControl::kToggleInput)
    return;
  switch (control) {
    case HeaderControl::kToggleInput:
      setMode(mode_ == DatePickerMode::kInput ? DatePickerMode::kDays
                                              : DatePickerMode::kInput);
      return;
    case HeaderControl::kMonth:
    case HeaderControl::kYear: {
      const DatePickerMode list = control == HeaderControl::kMonth
                                      ? DatePickerMode::kMonths
                                      : DatePickerMode::kYears;
      setMode(mode_ == list ? DatePickerMode::kDays : list);
      return;
    }
    case HeaderControl::kNone:
      return;
    case HeaderControl::kPrevious:
    case HeaderControl::kNext:
      break;
  }
  const int direction = control == HeaderControl::kPrevious ? -1 : 1;
  if (mode_ == DatePickerMode::kYears) {
    first_year_ = std::clamp(first_year_ + direction * kYearPageSize,
                             kFirstCivilYear, FirstYearOnPage(kLastCivilYear));
    body_.resetCursor();
    viewport_.scrollToTop();
    reveal_pending_ = true;
    requestLayout();
    body_.invalidateInterior();
  } else if (mode_ != DatePickerMode::kInput) {
    shiftDisplayedMonth(direction);
  }
}

void DatePickerPanel::shiftDisplayedMonth(int delta) {
  resetPageMotion();
  body().onCancel();
  const CivilDay next = ShiftMonth(session_.month, delta);
  if (!next.isValid()) return;
  const bool body_focused = body().isFocused();
  displayMonth(next);
  if (DatePickerCalendar* calendar = activeCalendar(); calendar != nullptr) {
    calendar->jumpTo(next);
    if (body_focused && !body().requestFocus()) focus_pending_ = true;
  } else {
    body_.invalidateInterior();
  }
  reveal_pending_ = true;
  requestLayout();
  updateSelection();
}

void DatePickerPanel::displayMonth(CivilDay month) {
  const CivilDay previous = session_.month;
  session_.month = month;
  if (activeCalendar() == nullptr) invalidateMonthLabels(previous, month);
}

void DatePickerPanel::invalidateMonthLabels(CivilDay previous, CivilDay next) {
  if (previous.month() != next.month())
    header_.dirtyControl(HeaderControl::kMonth);
  if (previous.year() != next.year())
    header_.dirtyControl(HeaderControl::kYear);
}

void DatePickerPanel::setMode(DatePickerMode mode) {
  if (isDocked() && mode == DatePickerMode::kInput) return;
  if (mode == DatePickerMode::kInput && !input_) {
    input_.reset(new (std::nothrow) Input(context(), *this));
    if (!input_) return;
    attachChild(*input_);
  }
  resetPageMotion();
  body().onCancel();
  if (mode != DatePickerMode::kDays) parkCalendar();
  if (mode_ == DatePickerMode::kInput && mode != DatePickerMode::kInput &&
      session_.draft.isValid()) {
    displayMonth(MonthStart(session_.draft));
  }
  mode_ = mode;
  focus_pending_ = true;
  reveal_pending_ = true;
  if (mode == DatePickerMode::kYears) {
    first_year_ = FirstYearOnPage(session_.month.year());
  }
  if (input_) {
    syncing_input_ = true;
    if (mode == DatePickerMode::kInput) {
      char text[64] = {};
      if (session_.draft.isValid())
        session_.codec().format(session_.draft, text, sizeof(text));
      input_->setText(text);
    }
    syncing_input_ = false;
    input_->setVisibility(mode == DatePickerMode::kInput ? Visibility::kVisible
                                                         : Visibility::kGone);
  }
  viewport_.setVisibility(mode == DatePickerMode::kInput
                              ? Visibility::kGone
                              : Visibility::kVisible);
  prepareCalendar();
  if (DatePickerCalendar* calendar = activeCalendar(); calendar != nullptr) {
    calendar->jumpTo(session_.month);
  }
  viewport().scrollToTop();
  requestLayout();
  invalidateInterior();
  if (mode == DatePickerMode::kInput) {
    inputChanged();
  } else {
    updateSelection();
  }
}

CivilDay DatePickerPanel::visibleDraft() const {
  return mode_ == DatePickerMode::kInput && !input_valid_ ? CivilDay::Invalid()
                                                          : session_.draft;
}

void DatePickerPanel::inputChanged() {
  if (syncing_input_ || input_ == nullptr || mode_ != DatePickerMode::kInput) {
    return;
  }
  const CivilDay previous = visibleDraft();
  const bool empty = input_->text().empty();
  CivilDay parsed;
  input_valid_ = !empty &&
                 session_.codec().parse(input_->text(), parsed).status ==
                     roo_time::TextStatus::kOk &&
                 session_.enabled(parsed);
  if (input_valid_) session_.draft = parsed;
  if (previous != visibleDraft()) header_.dirtyHeadline();
  if (empty || input_valid_) {
    input_->clearError();
  } else {
    input_->setErrorText(session_.strings().invalid_date);
  }
  updateSelection();
}
}  // namespace roo_windows::material3::internal
