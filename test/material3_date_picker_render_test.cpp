#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "roo_display.h"
#include "roo_display/core/offscreen.h"
#include "roo_display/ui/text_label.h"
#include "roo_testing/system/timer.h"
#include "roo_windows/core/application.h"
#include "roo_windows/core/environment.h"
#include "roo_windows/core/panel.h"
#include "roo_windows/core/task.h"
#include "roo_windows/material3/date_picker/date_picker_internal.h"
#include "roo_windows/material3/date_picker/docked_date_picker_field.h"

namespace roo_windows::test {
struct ApplicationWorkTestAccess {
  /// Samples and dispatches touch synchronously on the test UI thread.
  static void PollPointer(Application& app) {
    app.window_.touch_sensor_.pollOnce();
    app.window_.gesture_detector_.tick();
  }
};

struct AnimationRegistryTestAccess {
  static AnimationTag TagFor(AnimationRegistry& registry, Widget& owner) {
    for (const auto& entry : registry.tracks_) {
      if (entry.first.target == &owner) return entry.first.tag;
    }
    ADD_FAILURE() << "Calendar host has no active settle track";
    return 0;
  }
};
}  // namespace roo_windows::test

namespace roo_windows::material3 {
namespace {
using HeaderControl = internal::DatePickerHeader::Control;

using roo_time::CivilDay;

/// Supplies manually positioned touch samples through the display's input path.
template <int Width, int Height>
class ManualTouchDevice : public roo_display::TouchDevice {
 public:
  void set(bool down, int x, int y) {
    down_ = down;
    x_ = x;
    y_ = y;
  }

  roo_display::TouchResult getTouch(roo_display::TouchPoint* points,
                                    int max_points) override {
    const roo_time::Uptime now = roo_time::Uptime::Now();
    if (!down_ || max_points <= 0) return {now, 0};
    points[0] = {};
    points[0].x = 4095 * x_ / (Width - 1);
    points[0].y = 4095 * y_ / (Height - 1);
    points[0].z = 100;
    return {now, 1};
  }

 private:
  bool down_ = false;
  int x_ = 0;
  int y_ = 0;
};

class WriteCountingDevice final
    : public roo_display::OffscreenDevice<roo_display::Argb4444> {
 public:
  WriteCountingDevice(int width, int height, roo::byte* raster)
      : OffscreenDevice(width, height, raster, roo_display::Argb4444()),
        width_(width),
        writes_(width * height, 0) {}

  void reset() {
    std::fill(writes_.begin(), writes_.end(), 0);
    paint_pixels_ = 0;
    copied_pixels_ = 0;
  }

  void setBlitEnabled(bool enabled) { blit_enabled_ = enabled; }

  const Capabilities& getCapabilities() const override {
    static const Capabilities kWithoutBlit(/*supports_blending=*/true,
                                           /*supports_blit_copy=*/false);
    return blit_enabled_ ? OffscreenDevice::getCapabilities() : kWithoutBlit;
  }

  void blitCopy(int16_t src_x0, int16_t src_y0, int16_t src_x1, int16_t src_y1,
                int16_t dst_x0, int16_t dst_y0) override {
    const int width = src_x1 - src_x0 + 1;
    const int height = src_y1 - src_y0 + 1;
    copied_pixels_ += width * height;
    for (int y = dst_y0; y < dst_y0 + height; ++y) {
      for (int x = dst_x0; x < dst_x0 + width; ++x) ++writes_[y * width_ + x];
    }
    OffscreenDevice::blitCopy(src_x0, src_y0, src_x1, src_y1, dst_x0, dst_y0);
  }

  uint32_t paintPixels() const { return paint_pixels_; }
  uint32_t copiedPixels() const { return copied_pixels_; }

  void setAddress(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1,
                  roo_display::BlendingMode mode) override {
    left_ = x_ = x0;
    right_ = x1;
    y_ = y0;
    OffscreenDevice::setAddress(x0, y0, x1, y1, mode);
  }

  void write(roo_display::Color* colors, uint32_t count) override {
    countPixels(count);
    OffscreenDevice::write(colors, count);
  }

  void fill(roo_display::Color color, uint32_t count) override {
    countPixels(count);
    OffscreenDevice::fill(color, count);
  }

  void writePixels(roo_display::BlendingMode mode, roo_display::Color* values,
                   int16_t* x, int16_t* y, uint16_t count) override {
    for (uint16_t i = 0; i < count; ++i) {
      setAddress(x[i], y[i], x[i], y[i], mode);
      write(values + i, 1);
    }
  }

  void fillPixels(roo_display::BlendingMode mode, roo_display::Color color,
                  int16_t* x, int16_t* y, uint16_t count) override {
    for (uint16_t i = 0; i < count; ++i) {
      setAddress(x[i], y[i], x[i], y[i], mode);
      fill(color, 1);
    }
  }

  void writeRects(roo_display::BlendingMode mode, roo_display::Color* values,
                  int16_t* x0, int16_t* y0, int16_t* x1, int16_t* y1,
                  uint16_t count) override {
    for (uint16_t i = 0; i < count; ++i) {
      fillRects(mode, values[i], x0 + i, y0 + i, x1 + i, y1 + i, 1);
    }
  }

  void fillRects(roo_display::BlendingMode mode, roo_display::Color color,
                 int16_t* x0, int16_t* y0, int16_t* x1, int16_t* y1,
                 uint16_t count) override {
    for (uint16_t i = 0; i < count; ++i) {
      setAddress(x0[i], y0[i], x1[i], y1[i], mode);
      fill(color, (x1[i] - x0[i] + 1) * (y1[i] - y0[i] + 1));
    }
  }

  uint16_t writesAt(int x, int y) const { return writes_[y * width_ + x]; }

 private:
  void countPixels(uint32_t count) {
    paint_pixels_ += count;
    while (count-- != 0) {
      if (x_ < width_ && y_ < static_cast<int>(writes_.size() / width_)) {
        ++writes_[y_ * width_ + x_];
      }
      if (++x_ > right_) {
        x_ = left_;
        ++y_;
      }
    }
  }

  int width_;
  std::vector<uint16_t> writes_;
  uint32_t paint_pixels_ = 0;
  uint32_t copied_pixels_ = 0;
  int x_ = 0;
  int y_ = 0;
  bool blit_enabled_ = true;
  int left_ = 0;
  int right_ = 0;
};

class TestPanel : public Panel {
 public:
  using Panel::add;
  using Panel::Panel;
};

template <int Width, int Height>
class DatePickerRenderSized : public testing::Test {
 protected:
  DatePickerRenderSized()
      : raster_(Width * Height * 2),
        device_(Width, Height, raster_.data()),
        display_(device_, touch_),
        environment_(scheduler_, theme_),
        app_(&environment_, display_),
        content_(app_.context()),
        owner_(app_.addTaskFullScreen(content_)),
        picker_(app_.context()) {
    picker_.setValue(CivilDay::FromYmd(2024, 2, 14));
  }

  void open() {
    app_.refresh();
    ASSERT_EQ(PresentationStartResult::kStarted, picker_.open(owner_));
    device_.reset();
    app_.refresh();
  }

  internal::DatePickerPanel& panel() {
    return *static_cast<internal::DatePickerPanel*>(owner_.focus().scopeRoot());
  }

  internal::DatePickerHeader& header() {
    return *static_cast<internal::DatePickerHeader*>(
        static_cast<Widget&>(panel()).focusChildAt(0));
  }

  internal::DatePickerBody& body() { return panel().body(); }

  SimpleScrollablePanel& viewport() { return panel().viewport(); }

  Widget& bodyHost() { return *static_cast<Widget&>(panel()).focusChildAt(1); }

  /// Dispatches a touch sample using coordinates relative to the viewport.
  void touchCalendar(bool down, int x, int y) {
    touchWidget(bodyHost(), down, x, y);
  }

  /// Dispatches a touch sample relative to the given widget.
  void touchWidget(Widget& widget, bool down, int x, int y) {
    XDim left;
    YDim top;
    widget.getAbsoluteOffset(left, top);
    touch_.set(down, left + x, top + y);
    test::ApplicationWorkTestAccess::PollPointer(app_);
  }

  /// Advances the host clock and draws one animation frame.
  void frameAfter(int millis) {
    system_time_lag_ns(static_cast<int64_t>(millis) * 1000000);
    device_.reset();
    app_.refresh();
  }

  Color pixelAt(int x, int y) const {
    int16_t px = x;
    int16_t py = y;
    Color color;
    device_.raster().readColors(&px, &py, 1, &color);
    return color;
  }

  Color localPixel(const Widget& widget, int x, int y) const {
    XDim dx;
    YDim dy;
    widget.getAbsoluteOffset(dx, dy);
    return pixelAt(dx + x, dy + y);
  }

  void expectSingleWrites(bool expect_output = true) const {
    int excess = 0;
    int written = 0;
    for (int y = 0; y < Height; ++y) {
      for (int x = 0; x < Width; ++x) {
        if (device_.writesAt(x, y) > 1) ++excess;
        if (device_.writesAt(x, y) != 0) ++written;
      }
    }
    EXPECT_EQ(0, excess);
    if (expect_output) {
      EXPECT_GT(written, 0);
    }
  }

  /// Checks the longest month, held year feedback and single-write repaints.
  void expectYearFeedbackHasHorizontalPadding() {
    expectSingleWrites();

    const Rect month = header().controlBounds(HeaderControl::kMonth);
    const Rect year = header().controlBounds(HeaderControl::kYear);
    const TextStyle& style = header().navigationTextStyle();
    for (int i = 0; i < internal::kMonthsPerYear; ++i) {
      const char* name = panel().session().locale().month_standalone_wide[i];
      EXPECT_EQ(roo::string_view(name), header().monthLabel(i));
      roo_display::StringViewLabel label(name, style.font(), Color(),
                                         style.fontOptions());
      EXPECT_GE(month.width(), label.anchorExtents().width() + Scaled(8))
          << name;
    }
    const roo_display::StringViewLabel label("2026", style.font(), Color(),
                                             style.fontOptions());
    const roo_display::Alignment alignment =
        roo_display::kCenter | roo_display::kMiddle;
    const roo_display::Offset offset =
        alignment.resolveOffset(year.asBox(), label.anchorExtents());
    const roo_display::Box ink =
        label.extents().translate(offset.dx, offset.dy);
    const int left = ink.xMin() - Scaled(6);
    const int right = ink.xMax() + Scaled(6);
    const int x = year.xMin() + year.width() / 2;
    const int y = year.yMin() + year.height() / 2;
    const Color initial_left = localPixel(header(), left, y);
    const Color initial_right = localPixel(header(), right, y);

    header().onShowPress(x, y);
    frameAfter(theme_.framework.click.durationMillis * 3 / 4);
    ASSERT_TRUE(header().isPressed());
    EXPECT_NE(initial_left, localPixel(header(), left, y));
    EXPECT_NE(initial_right, localPixel(header(), right, y));
    expectSingleWrites();

    const std::vector<roo::byte> pressed = raster_;
    panel().invalidateInterior();
    frameAfter(0);
    expectSingleWrites();
    EXPECT_EQ(pressed, raster_);
  }

  /// Compares the selected glyphs against text drawn on solid selection fill.
  void expectSelectedLabel(const Rect& cell, roo::string_view text,
                           const TextStyle& style) {
    // The full marker can be rounded, so compare just pixels with visible ink.
    const ColorScheme& colors = theme_.material3Theme().color;
    const roo_display::Argb4444 mode;
    const Color primary = mode.toArgbColor(mode.fromArgbColor(colors.primary));
    const roo_display::Box bounds(0, 0, cell.width() - 1, cell.height() - 1);
    std::vector<roo::byte> expected_raster(bounds.area() * 2);
    roo_display::OffscreenDevice<roo_display::Argb4444> expected_device(
        bounds.width(), bounds.height(), expected_raster.data(), mode);
    roo_display::Display expected_display(expected_device);
    expected_display.init(colors.primary);
    const roo_display::StringViewLabel label(
        text, style.font(), colors.onPrimary, style.fontOptions());
    const roo_display::Alignment alignment =
        roo_display::kCenter | roo_display::kMiddle;
    const roo_display::Tile expected(&label, bounds, alignment, colors.primary);
    roo_display::DrawingContext(expected_display).draw(expected);
    const roo_display::Offset offset =
        alignment.resolveOffset(bounds, label.anchorExtents());
    const roo_display::Box ink =
        label.extents().translate(offset.dx, offset.dy);
    ASSERT_TRUE(bounds.contains(ink));
    for (int16_t y = ink.yMin(); y <= ink.yMax(); ++y) {
      for (int16_t x = ink.xMin(); x <= ink.xMax(); ++x) {
        Color pixel;
        expected_device.raster().readColors(&x, &y, 1, &pixel);
        if (pixel == primary) continue;
        EXPECT_EQ(pixel, localPixel(body(), cell.xMin() + x, cell.yMin() + y))
            << "Ink at " << x << ", " << y;
      }
    }
  }

  void finishFeedback() {
    system_time_delay_micros((theme_.framework.click.durationMillis + 50) *
                             1000);
    for (int i = 0; i < 2; ++i) {
      device_.reset();
      app_.refresh();
      expectSingleWrites(false);
    }
  }

  void expectFittedCalendar() {
    EXPECT_TRUE(picker_.shrinkToFit());
    open();
    expectSingleWrites();
    Widget* viewport = body().parent();
    ASSERT_EQ(body().width(), viewport->width());
    ASSERT_EQ(body().height(), viewport->height());
    EXPECT_EQ(0, body().offsetLeft());
    EXPECT_EQ(0, body().offsetTop());
    EXPECT_EQ(body().width() - 1, body().cellBounds(41).xMax());
    EXPECT_EQ(body().height() - 1, body().cellBounds(41).yMax());
    for (int i = 0; i < 42; ++i) {
      const CivilDay day = internal::GridDay(
          panel().session().month, panel().session().firstWeekday(), i);
      if (day.month() != panel().session().month.month()) continue;
      const Rect cell = body().cellBounds(i);
      // Integer division must assign both edges to this cell, including
      // columns and rows that receive the remainder pixel.
      for (int x : {cell.xMin(), cell.xMax()}) {
        for (int y : {cell.yMin(), cell.yMax()}) {
          device_.reset();
          body().onSingleTapUp(x, y);
          app_.refresh();
          EXPECT_EQ(day, panel().session().draft);
          expectSingleWrites(false);
        }
      }
    }
    finishFeedback();
    const std::vector<roo::byte> incremental = raster_;
    device_.reset();
    panel().invalidateInterior();
    app_.refresh();
    expectSingleWrites();
    EXPECT_EQ(incremental, raster_);
  }

  std::vector<roo::byte> raster_;
  WriteCountingDevice device_;
  ManualTouchDevice<Width, Height> touch_;
  roo_display::Display display_;
  roo_scheduler::SchedulingService scheduler_;
  Theme theme_;
  Environment environment_;
  Application app_;
  TestPanel content_;
  Task& owner_;
  ModalDatePicker picker_;
};

using DatePickerRender = DatePickerRenderSized<400, 576>;
using DatePickerWidePortrait = DatePickerRenderSized<320, 480>;
using DatePickerPortrait = DatePickerRenderSized<240, 320>;
using DatePickerLandscape = DatePickerRenderSized<320, 240>;
using DatePickerVerticalOverflow = DatePickerRenderSized<400, 320>;
using DatePickerMinimum = DatePickerRenderSized<240, 240>;
using DatePickerUneven = DatePickerRenderSized<257, 321>;
using DatePickerTiny = DatePickerRenderSized<200, 200>;

// Verifies a portrait calendar fits and all cell edges select the right date.
TEST_F(DatePickerPortrait, FittedCalendar) { expectFittedCalendar(); }

// Verifies the two months follow the drag, ease out after release, and preserve
// the draft while settling each pixel once in every repaint.
TEST_F(DatePickerPortrait, FittedDaysSwipeToAdjacentMonths) {
  open();
  expectSingleWrites();
  const CivilDay selected = panel().session().draft;
  const CivilDay february = CivilDay::FromYmd(2024, 2, 1);
  const CivilDay march = CivilDay::FromYmd(2024, 3, 1);
  const std::vector<roo::byte> initial = raster_;
  const int x = viewport().width() * 3 / 4;
  const int y = viewport().height() / 2;

  touchCalendar(true, x, y);
  system_time_lag_ns(120000000);
  app_.gesture_detector().tick();
  ASSERT_TRUE(body().isPressed());
  touchCalendar(true, x - 80, y);
  EXPECT_FALSE(body().isPressed());
  EXPECT_FALSE(body().isClicking());
  EXPECT_EQ(february, picker_.displayedMonth());
  frameAfter(0);
  expectSingleWrites();
  EXPECT_NE(initial, raster_);
  const std::vector<roo::byte> dragged = raster_;
  const int incoming_width = -app_.gesture_detector().xTotalMoveDelta();
  ASSERT_GT(incoming_width, 0);
  panel().invalidateInterior();
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(dragged, raster_);

  touchCalendar(false, x - 80, y);
  frameAfter(0);
  frameAfter(65);
  expectSingleWrites();
  EXPECT_NE(dragged, raster_);
  EXPECT_EQ(february, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
  frameAfter(200);
  EXPECT_EQ(march, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
  expectSingleWrites();

  // Compare the revealed March rows with the same pixels at rest. The first
  // rows are excluded because keyboard focus is only drawn on a settled month.
  XDim left;
  YDim top;
  viewport().getAbsoluteOffset(left, top);
  const int row_bytes = 240 * 2;
  for (int row = top + viewport().height() / 2; row < top + viewport().height();
       ++row) {
    const auto at_rest = raster_.begin() + row * row_bytes + left * 2;
    const auto in_motion = dragged.begin() + row * row_bytes +
                           (left + viewport().width() - incoming_width) * 2;
    EXPECT_TRUE(std::equal(at_rest, at_rest + incoming_width * 2, in_motion));
  }

  touchCalendar(true, x - 80, y);
  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_EQ(february, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
  expectSingleWrites();
  const std::vector<roo::byte> returned = raster_;

  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(returned, raster_);
}

// Verifies the pinned month and year follow the halfway point in either
// direction, including during settle, while the model waits for completion.
TEST_F(DatePickerPortrait, HeaderLabelsFollowTheNearestMonth) {
  const CivilDay december = CivilDay::FromYmd(2024, 12, 1);
  const CivilDay january = CivilDay::FromYmd(2025, 1, 1);
  picker_.setDisplayedMonth(december);
  open();
  const CivilDay draft = panel().session().draft;

  auto label_pixels = [&](HeaderControl control) {
    XDim left;
    YDim top;
    header().getAbsoluteOffset(left, top);
    const Rect label = header().controlBounds(control).translate(left, top);
    std::vector<roo::byte> pixels;
    for (YDim y = label.yMin(); y <= label.yMax(); ++y) {
      const auto begin =
          raster_.begin() + 2 * (y * display_.width() + label.xMin());
      pixels.insert(pixels.end(), begin, begin + 2 * label.width());
    }
    return pixels;
  };
  const auto december_pixels = label_pixels(HeaderControl::kMonth);
  const auto old_year_pixels = label_pixels(HeaderControl::kYear);
  const int width = bodyHost().width();
  const int y = bodyHost().height() / 2;
  const int start = width * 4 / 5;
  const int quarter = start - width / 4;
  const int beyond_half = start - width * 3 / 5;
  touchCalendar(true, start, y);
  touchCalendar(true, quarter, y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_TRUE(december_pixels == label_pixels(HeaderControl::kMonth));
  EXPECT_TRUE(old_year_pixels == label_pixels(HeaderControl::kYear));

  touchCalendar(true, beyond_half, y);
  frameAfter(0);
  expectSingleWrites();
  const auto january_pixels = label_pixels(HeaderControl::kMonth);
  const auto new_year_pixels = label_pixels(HeaderControl::kYear);
  EXPECT_TRUE(december_pixels != january_pixels);
  EXPECT_TRUE(old_year_pixels != new_year_pixels);
  EXPECT_EQ(december, picker_.displayedMonth());
  EXPECT_EQ(draft, panel().session().draft);

  touchCalendar(true, quarter, y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_TRUE(december_pixels == label_pixels(HeaderControl::kMonth));
  EXPECT_TRUE(old_year_pixels == label_pixels(HeaderControl::kYear));
  touchCalendar(false, quarter, y);
  frameAfter(0);
  EXPECT_TRUE(december_pixels == label_pixels(HeaderControl::kMonth));

  frameAfter(65);
  expectSingleWrites();
  EXPECT_TRUE(january_pixels == label_pixels(HeaderControl::kMonth));
  EXPECT_TRUE(new_year_pixels == label_pixels(HeaderControl::kYear));
  EXPECT_EQ(december, picker_.displayedMonth());
  frameAfter(200);
  EXPECT_EQ(january, picker_.displayedMonth());
  EXPECT_EQ(draft, panel().session().draft);
  EXPECT_TRUE(january_pixels == label_pixels(HeaderControl::kMonth));

  touchCalendar(true, width / 5, y);
  touchCalendar(true, width * 4 / 5, y);
  frameAfter(0);
  EXPECT_TRUE(december_pixels == label_pixels(HeaderControl::kMonth));
  app_.gesture_detector().cancel();
  touchCalendar(false, width * 4 / 5, y);
  frameAfter(0);
  frameAfter(65);
  expectSingleWrites();
  EXPECT_TRUE(january_pixels == label_pixels(HeaderControl::kMonth));
  EXPECT_TRUE(new_year_pixels == label_pixels(HeaderControl::kYear));
  EXPECT_EQ(january, picker_.displayedMonth());
}

// Verifies a brief release before a swipe cannot select a day, while a genuine
// tap still selects after its feedback completes.
TEST_F(DatePickerPortrait, InterruptedDayTapDoesNotSelectDuringSwipe) {
  open();
  const CivilDay selected = panel().session().draft;
  const int x = viewport().width() * 3 / 4;
  const int y = viewport().height() / 2;

  touchCalendar(true, x, y);
  frameAfter(120);
  app_.gesture_detector().tick();
  ASSERT_TRUE(body().isPressed());
  frameAfter(400);
  touchCalendar(false, x, y);
  frameAfter(0);
  ASSERT_EQ(selected, panel().session().draft);
  touchCalendar(true, x, y);
  touchCalendar(true, x - 80, y);
  touchCalendar(false, x - 80, y);
  frameAfter(0);
  frameAfter(400);
  EXPECT_EQ(CivilDay::FromYmd(2024, 3, 1), picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);

  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  frameAfter(0);
  frameAfter(400);
  EXPECT_EQ(3, panel().session().draft.month());
}

// Verifies the same drag and settle render identically on both devices, and
// records traffic and refresh time for a complete month transition.
TEST_F(DatePickerPortrait, MonthSwipeBlitAndFallbackMatch) {
  struct SwipeStats {
    uint32_t paint_pixels = 0;
    uint32_t copied_pixels = 0;
    int64_t refresh_us = 0;
  };
  std::vector<std::vector<roo::byte>> fallback_frames;
  std::array<SwipeStats, 2> stats;
  const CivilDay february = CivilDay::FromYmd(2024, 2, 1);
  for (int pass = 0; pass < 2; ++pass) {
    SCOPED_TRACE(pass);
    device_.setBlitEnabled(pass == 1);
    picker_.setDisplayedMonth(february);
    open();
    int frame = 0;
    auto capture = [&] {
      SCOPED_TRACE(frame);
      device_.reset();
      const auto begin = std::chrono::steady_clock::now();
      app_.refresh();
      stats[pass].refresh_us +=
          std::chrono::duration_cast<std::chrono::microseconds>(
              std::chrono::steady_clock::now() - begin)
              .count();
      stats[pass].paint_pixels += device_.paintPixels();
      stats[pass].copied_pixels += device_.copiedPixels();
      expectSingleWrites();
      if (pass == 0) {
        fallback_frames.push_back(raster_);
      } else {
        ASSERT_TRUE(raster_ == fallback_frames[frame]);
      }
      ++frame;
    };

    const int x = viewport().width() * 3 / 4;
    const int y = viewport().height() / 2;
    touchCalendar(true, x, y);
    for (int delta : {25, 50, 80}) {
      touchCalendar(true, x - delta, y);
      capture();
    }

    touchCalendar(false, x - 80, y);
    Widget& calendar = bodyHost();
    AnimationRegistry& registry = app_.context().animations();
    const AnimationTag tag =
        test::AnimationRegistryTestAccess::TagFor(registry, calendar);
    ASSERT_EQ(AnimationStatus::kOk, registry.pause(calendar, tag));
    for (int elapsed : {35, 65, 100, 140}) {
      ASSERT_EQ(AnimationStatus::kOk,
                registry.seek(calendar, tag, roo_time::Millis(elapsed)));
      capture();
    }
    ASSERT_EQ(AnimationStatus::kOk, registry.finish(calendar, tag));
    capture();
    EXPECT_EQ(CivilDay::FromYmd(2024, 3, 1), picker_.displayedMonth());
    picker_.dismiss();
    ASSERT_FALSE(picker_.isOpen());
  }
  EXPECT_EQ(0u, stats[0].copied_pixels);
  EXPECT_GT(stats[1].copied_pixels, 0u);
  EXPECT_LT(stats[1].paint_pixels, stats[0].paint_pixels);
  for (int pass = 0; pass < 2; ++pass) {
    const std::string prefix = pass == 0 ? "fallback_" : "blit_";
    RecordProperty(prefix + "paint_pixels",
                   std::to_string(stats[pass].paint_pixels));
    RecordProperty(prefix + "copied_pixels",
                   std::to_string(stats[pass].copied_pixels));
    RecordProperty(prefix + "refresh_us",
                   std::to_string(stats[pass].refresh_us));
  }
}

// Verifies taking over a settle preserves its last visual offset. Only the
// settled grid participates in focus, and focus follows a successful page.
TEST_F(DatePickerPortrait, DragInterruptsSettleAndTransfersGridFocus) {
  open();
  Widget* outgoing = &body();
  EXPECT_EQ(outgoing, owner_.focus().focused());
  Widget* incoming =
      bodyHost().focusChildAt(2)->focusChildAt(0)->focusChildAt(0);
  EXPECT_FALSE(incoming->isFocusable());
  EXPECT_FALSE(incoming->supportsTap());
  const CivilDay selected = panel().session().draft;
  const int y = viewport().height() / 2;
  touchCalendar(true, 155, y);
  touchCalendar(true, 87, y);
  touchCalendar(false, 87, y);
  frameAfter(0);
  frameAfter(55);
  const Container* wrapper = viewport().parent();
  const XDim before = wrapper->offsetLeft();
  ASSERT_LT(before, -68);
  ASSERT_GT(before, -viewport().width());

  touchCalendar(true, 72, y);
  touchCalendar(true, 107, y);
  const XDim interrupted = wrapper->offsetLeft();
  EXPECT_NEAR(before + 35, interrupted, 1);
  frameAfter(240);
  EXPECT_EQ(interrupted, wrapper->offsetLeft());
  EXPECT_EQ(outgoing, owner_.focus().focused());
  EXPECT_FALSE(outgoing->supportsTap());
  touchCalendar(false, 107, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_EQ(CivilDay::FromYmd(2024, 3, 1), picker_.displayedMonth());
  EXPECT_EQ(incoming, owner_.focus().focused());
  EXPECT_EQ(incoming, &body());
  EXPECT_TRUE(incoming->supportsTap());
  EXPECT_FALSE(outgoing->isFocusable());
  EXPECT_EQ(selected, panel().session().draft);

  // A swipe leaves focus on the header when the grid did not own it.
  ASSERT_TRUE(header().requestFocus());
  touchCalendar(true, 72, y);
  touchCalendar(true, 142, y);
  touchCalendar(false, 142, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 1), picker_.displayedMonth());
  EXPECT_EQ(&header(), owner_.focus().focused());
}

// Verifies tapping an open month or year selector returns to the day grid
// with the same displayed month and draft.
TEST_F(DatePickerPortrait, HeaderSelectorsToggleBackToDayGrid) {
  open();
  Widget* calendar = &bodyHost();
  const CivilDay month = picker_.displayedMonth();
  const CivilDay draft = panel().session().draft;
  auto tap_header = [&](HeaderControl control) {
    const Rect bounds = header().controlBounds(control);
    const XDim x = bounds.xMin() + bounds.width() / 2;
    const YDim y = bounds.yMin() + bounds.height() / 2;
    touchWidget(header(), true, x, y);
    touchWidget(header(), false, x, y);
    frameAfter(0);
    expectSingleWrites();
  };

  tap_header(HeaderControl::kMonth);
  EXPECT_EQ(internal::DatePickerMode::kMonths, panel().mode());
  tap_header(HeaderControl::kMonth);
  EXPECT_EQ(internal::DatePickerMode::kDays, panel().mode());
  EXPECT_EQ(calendar, &bodyHost());
  EXPECT_EQ(&body(), owner_.focus().focused());

  tap_header(HeaderControl::kYear);
  EXPECT_EQ(internal::DatePickerMode::kYears, panel().mode());
  tap_header(HeaderControl::kMonth);
  EXPECT_EQ(internal::DatePickerMode::kMonths, panel().mode());
  tap_header(HeaderControl::kYear);
  EXPECT_EQ(internal::DatePickerMode::kYears, panel().mode());
  tap_header(HeaderControl::kYear);
  EXPECT_EQ(internal::DatePickerMode::kDays, panel().mode());
  EXPECT_EQ(calendar, &bodyHost());
  EXPECT_EQ(&body(), owner_.focus().focused());
  EXPECT_EQ(month, picker_.displayedMonth());
  EXPECT_EQ(draft, panel().session().draft);
}

// Verifies list and numeric modes park the page host, cancel an active stream,
// and restore focus to the settled grid after a distant calendar jump.
TEST_F(DatePickerPortrait, ModeChangesReuseCalendarAndRestoreFocus) {
  open();
  Widget* calendar = &bodyHost();
  const CivilDay original_month = picker_.displayedMonth();
  const int y = viewport().height() / 2;
  touchCalendar(true, 160, y);
  touchCalendar(true, 82, y);
  ASSERT_TRUE(panel().isPaging());
  panel().setMode(internal::DatePickerMode::kYears);
  touchCalendar(false, 82, y);
  frameAfter(240);
  EXPECT_EQ(original_month, picker_.displayedMonth());
  EXPECT_EQ(&body(), owner_.focus().focused());
  EXPECT_NE(calendar, &bodyHost());
  EXPECT_EQ(nullptr, calendar->parent());

  panel().selectMonth(9999, 12);
  frameAfter(0);
  EXPECT_EQ(CivilDay::FromYmd(9999, 12, 1), picker_.displayedMonth());
  EXPECT_EQ(calendar, &bodyHost());
  EXPECT_EQ(&body(), owner_.focus().focused());
  expectSingleWrites();

  panel().setMode(internal::DatePickerMode::kInput);
  frameAfter(0);
  EXPECT_EQ(panel().input(), owner_.focus().focused());
  EXPECT_EQ(nullptr, calendar->parent());
  panel().setMode(internal::DatePickerMode::kDays);
  frameAfter(0);
  EXPECT_EQ(original_month, picker_.displayedMonth());
  EXPECT_EQ(calendar, &bodyHost());
  EXPECT_EQ(&body(), owner_.focus().focused());
}

// Verifies tapping OK during day-tap feedback confirms the released date.
TEST_F(DatePickerRender, ConfirmUsesReleasedDayTap) {
  open();
  const CivilDay chosen = CivilDay::FromYmd(2024, 2, 15);
  const Rect day = body().cellBounds(18);
  const int x = day.xMin() + day.width() / 2;
  const int y = day.yMin() + day.height() / 2;
  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  EXPECT_NE(chosen, panel().session().draft);

  Widget* confirm = static_cast<Widget&>(panel()).focusChildAt(3);
  ASSERT_NE(nullptr, confirm);
  touchWidget(*confirm, true, confirm->width() / 2, confirm->height() / 2);
  touchWidget(*confirm, false, confirm->width() / 2, confirm->height() / 2);
  frameAfter(0);
  frameAfter(400);
  frameAfter(0);
  EXPECT_FALSE(picker_.isOpen());
  EXPECT_EQ(chosen, picker_.value());
}

// Verifies short and canceled drags animate back without changing the draft.
TEST_F(DatePickerPortrait, ShortAndCanceledDragsDoNotPage) {
  open();
  const CivilDay month = picker_.displayedMonth();
  const CivilDay selected = panel().session().draft;
  const int x = viewport().width() * 3 / 4;
  const int y = viewport().height() / 2;

  touchCalendar(true, x, y);
  touchCalendar(true, x - 20, y);
  touchCalendar(false, x - 20, y);
  frameAfter(0);
  EXPECT_TRUE(panel().isPaging());
  frameAfter(200);
  EXPECT_FALSE(panel().isPaging());
  EXPECT_EQ(month, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);

  touchCalendar(true, x, y);
  touchCalendar(true, x - 80, y);
  app_.gesture_detector().cancel();
  touchCalendar(false, x - 80, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_FALSE(panel().isPaging());
  EXPECT_EQ(month, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
}

// Verifies panning continues through release after reaching the right edge.
// A separate outward swipe pages from that edge, even during spring-back.
TEST_F(DatePickerPortrait, OverflowingDaysPageOnlyOnOutwardEdgeSwipes) {
  picker_.setShrinkToFit(false);
  open();
  const int min_x = viewport().width() - body().width();
  ASSERT_LT(min_x, 0);
  const CivilDay february = CivilDay::FromYmd(2024, 2, 1);
  const CivilDay march = CivilDay::FromYmd(2024, 3, 1);
  const CivilDay selected = panel().session().draft;
  const int x = viewport().width() * 3 / 4;
  const int y = viewport().height() / 2;
  constexpr YDim kScrollY = -36;
  viewport().scrollTo(0, kScrollY);

  touchCalendar(true, x, y);
  touchCalendar(true, x - 60, y);
  EXPECT_LT(viewport().getScrollPosition().x, 0);
  EXPECT_GT(viewport().getScrollPosition().x, min_x);
  touchCalendar(true, x - 145, y);
  EXPECT_LE(viewport().getScrollPosition().x, min_x);
  touchCalendar(true, x - 150, y);
  touchCalendar(false, x - 150, y);
  EXPECT_EQ(february, picker_.displayedMonth());

  touchCalendar(true, x, y);
  touchCalendar(true, x - 80, y);
  touchCalendar(false, x - 80, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_EQ(march, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
  EXPECT_EQ(0, viewport().getScrollPosition().x);
  EXPECT_EQ(kScrollY, viewport().getScrollPosition().y);

  touchCalendar(true, x - 80, y);
  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  frameAfter(0);
  frameAfter(200);
  EXPECT_EQ(february, picker_.displayedMonth());
  EXPECT_EQ(selected, panel().session().draft);
  EXPECT_EQ(min_x, viewport().getScrollPosition().x);
  EXPECT_EQ(kScrollY, viewport().getScrollPosition().y);
}

// Verifies that horizontal ownership leaves vertical scrolling available when
// only the height overflows and leaves the year list scrollable.
TEST_F(DatePickerVerticalOverflow, VerticalDragsStillScroll) {
  picker_.setShrinkToFit(false);
  open();
  ASSERT_LE(body().width(), viewport().width());
  const CivilDay month = picker_.displayedMonth();
  const int x = viewport().width() / 2;
  const int y = viewport().height() * 3 / 4;
  viewport().scrollToTop();
  touchCalendar(true, x, y);
  touchCalendar(true, x, y - 64);
  EXPECT_LT(viewport().getScrollPosition().y, 0);
  touchCalendar(false, x, y - 64);
  EXPECT_EQ(month, picker_.displayedMonth());

  panel().setMode(internal::DatePickerMode::kYears);
  app_.refresh();
  viewport().scrollToTop();
  touchCalendar(true, x, y);
  touchCalendar(true, x, y - 64);
  EXPECT_LT(viewport().getScrollPosition().y, 0);
  touchCalendar(false, x, y - 64);
  EXPECT_EQ(internal::DatePickerMode::kYears, panel().mode());
  EXPECT_EQ(month, picker_.displayedMonth());
}

// Verifies a held press can turn into a year scroll without moving the
// keyboard cursor, and that a subsequent tap still navigates to its year.
TEST_F(DatePickerPortrait, YearScrollCancelsPressAndKeepsCursor) {
  device_.setBlitEnabled(false);
  open();
  const CivilDay month = picker_.displayedMonth();
  const CivilDay draft = panel().session().draft;
  panel().activateHeader(HeaderControl::kYear);
  frameAfter(0);
  ASSERT_EQ(internal::DatePickerMode::kYears, panel().mode());
  ASSERT_TRUE(body().isFocused());
  expectSingleWrites();

  const int selected = month.year() - panel().firstYear();
  const int target_year = month.year() + 1;
  const Rect target = body().cellBounds(selected + 1);
  const int x = target.xMin() + target.width() / 2;
  const int y = viewport().height() / 2;
  const int start_scroll = y - (target.yMin() + target.height() / 2);
  viewport().scrollTo(0, start_scroll);
  frameAfter(0);
  ASSERT_EQ(start_scroll, viewport().getScrollPosition().y);

  touchCalendar(true, x, y);
  frameAfter(120);
  app_.gesture_detector().tick();
  frameAfter(0);
  ASSERT_TRUE(body().isPressed());
  EXPECT_EQ(target, body().getClickFeedbackBounds());
  expectSingleWrites();

  const int dragged_y = y - Scaled(48);
  touchCalendar(true, x, dragged_y);
  touchCalendar(false, x, dragged_y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_LT(viewport().getScrollPosition().y, start_scroll);
  EXPECT_FALSE(body().isPressed());
  EXPECT_FALSE(body().isClicking());
  EXPECT_EQ(body().cellBounds(selected), body().getClickFeedbackBounds());
  EXPECT_EQ(internal::DatePickerMode::kYears, panel().mode());
  EXPECT_EQ(month, picker_.displayedMonth());
  EXPECT_EQ(draft, panel().session().draft);

  viewport().scrollTo(0, start_scroll);
  frameAfter(0);
  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(internal::DatePickerMode::kDays, panel().mode());
  EXPECT_EQ(CivilDay::FromYmd(target_year, month.month(), 1),
            picker_.displayedMonth());
  EXPECT_EQ(draft, panel().session().draft);
}

// Verifies compact chrome leaves room for all six weeks in landscape
// and keeps the input toggle above the month navigation row.
TEST_F(DatePickerLandscape, FittedCalendar) {
  expectFittedCalendar();
  const Rect previous = header().controlBounds(HeaderControl::kPrevious);
  const Rect input_toggle = header().controlBounds(HeaderControl::kToggleInput);
  EXPECT_EQ(Scaled(32), previous.height());
  EXPECT_EQ(Scaled(40), input_toggle.height());
  EXPECT_EQ(input_toggle.yMax() + 1, previous.yMin());
}

// Verifies the smallest admitted display still paints all calendar rows once.
TEST_F(DatePickerMinimum, FittedCalendar) { expectFittedCalendar(); }

// Verifies remainder pixels in fitted cell dimensions keep correct hit tests.
TEST_F(DatePickerUneven, FittedCalendar) { expectFittedCalendar(); }

// Verifies tighter shared density admits and fits a 200 px display.
TEST_F(DatePickerTiny, TightDensityFitsTinyDisplay) {
  theme_.material3Theme().density = Density::kMinus5;
  expectFittedCalendar();
}

// Verifies the shortest day rows can widen a marker to keep both digits
// legible.
TEST_F(DatePickerTiny, TightDayMarkerCoversBothDigits) {
  picker_.setDensity(Density::kMinus5);
  picker_.setValue(CivilDay::FromYmd(2024, 2, 29));
  open();
  expectSingleWrites();

  const int first_cell = (7 + CivilDay::FromYmd(2024, 2, 1).dayOfWeek() -
                          panel().session().firstWeekday()) %
                         7;
  expectSelectedLabel(body().cellBounds(first_cell + 28), "29",
                      text_style_label_small());
}

// Verifies local calendar density admits tiny displays while the rest of the
// application retains its default density.
TEST_F(DatePickerTiny, CalendarDensityCanBeTightenedIndependently) {
  picker_.setDensity(Density::kMinus5);
  EXPECT_EQ(Density::kDefault, theme_.material3Theme().density);
  expectFittedCalendar();
}

// Verifies explicit default remains pinned and clearing restores the live
// application density without copying a resolved inherited value.
TEST_F(DatePickerRender, CalendarDensityOverrideAndClear) {
  theme_.material3Theme().density = Density::kMinus5;
  picker_.setShrinkToFit(false);
  EXPECT_TRUE(picker_.densityOverride().isInherited());
  picker_.setDensity(Density::kDefault);
  EXPECT_FALSE(picker_.densityOverride().isInherited());
  open();
  EXPECT_EQ(Density::kDefault, panel().session().density());
  EXPECT_EQ(Scaled(48), body().cellBounds(0).width());
  theme_.material3Theme().density = Density::kMinus2;
  app_.invalidateTheme(true);
  app_.refresh();
  EXPECT_EQ(Scaled(48), body().cellBounds(0).width());
  picker_.dismiss();
  app_.refresh();
  picker_.clearDensityOverride();
  EXPECT_TRUE(picker_.densityOverride().isInherited());
  open();
  EXPECT_EQ(Density::kMinus2, panel().session().density());
  EXPECT_EQ(Scaled(40), body().cellBounds(0).width());
}

// Verifies fitting consumes space released by denser chrome in both axes,
// including density changes after the panel has already been admitted.
TEST_F(DatePickerPortrait, FittedGridFillsSpaceAtEveryDensity) {
  open();
  for (int level = 0; level >= -5; --level) {
    theme_.material3Theme().density = static_cast<Density>(level);
    app_.invalidateTheme(true);
    device_.reset();
    app_.refresh();
    EXPECT_EQ(body().parent()->width(), body().width());
    EXPECT_EQ(body().parent()->height(), body().height());
    EXPECT_EQ(body().width() - 1, body().cellBounds(41).xMax());
    EXPECT_EQ(body().height() - 1, body().cellBounds(41).yMax());
    expectSingleWrites();
  }
}

// Verifies compact floating chrome cannot fill outside the rounded panel.
TEST_F(DatePickerRender, DenseFloatingChromePreservesRoundedCorners) {
  picker_.setDensity(Density::kMinus5);
  open();
  EXPECT_LT(panel().width(), 400);
  EXPECT_LT(panel().height(), 576);
  EXPECT_EQ(localPixel(panel(), 0, 0),
            localPixel(panel(), Scaled(8), Scaled(4)));
  expectSingleWrites();
}

// Verifies all density levels change calendar spacing through the live theme.
TEST_F(DatePickerRender, SharedDensityControlsCalendarGeometry) {
  picker_.setShrinkToFit(false);
  open();
  for (int level = 0; level >= -5; --level) {
    theme_.material3Theme().density = static_cast<Density>(level);
    app_.invalidateTheme(true);
    device_.reset();
    app_.refresh();
    EXPECT_EQ(Scaled(48 + 4 * level), body().cellBounds(0).width());
    EXPECT_EQ(Scaled(48 + 4 * level), body().cellBounds(0).height());
    expectSingleWrites();
  }
}

// Verifies opting out retains the original full-size scrolling day grid.
TEST_F(DatePickerPortrait, FittingCanBeDisabled) {
  picker_.setShrinkToFit(false);
  EXPECT_FALSE(picker_.shrinkToFit());
  open();
  EXPECT_EQ(Scaled(336), body().width());
  EXPECT_EQ(Scaled(336), body().height());
  EXPECT_EQ(Scaled(48), body().cellBounds(0).width());
  EXPECT_EQ(Scaled(48), body().cellBounds(0).height());
  EXPECT_GT(body().width(), body().parent()->width());
  EXPECT_GT(body().height(), body().parent()->height());
}

// Verifies disabled and adjacent-month taps leave selection, focus, and pixels
// unchanged, including the would-be cursor outline.
TEST_F(DatePickerRender, DisabledDatesDoNotAcquireFeedback) {
  picker_.setBounds(
      {CivilDay::FromYmd(2024, 2, 10), CivilDay::FromYmd(2024, 2, 20)});
  open();
  const std::vector<roo::byte> before = raster_;
  const CivilDay selected = panel().session().draft;
  for (int i = 0; i < 42; ++i) {
    const CivilDay day = internal::GridDay(panel().session().month,
                                           panel().session().firstWeekday(), i);
    if (day.month() == 2 && picker_.bounds().contains(day)) continue;
    const Rect cell = body().cellBounds(i);
    device_.reset();
    body().onSingleTapUp(cell.xMin() + cell.width() / 2,
                         cell.yMin() + cell.height() / 2);
    app_.refresh();
    EXPECT_EQ(selected, panel().session().draft);
    EXPECT_EQ(&body(), owner_.focus().focused());
    EXPECT_EQ(before, raster_);
    EXPECT_FALSE(body().isClicking());
    EXPECT_FALSE(body().isPressed());
    EXPECT_EQ(0, device_.writesAt(200, 200));
  }
}

// Verifies the anchored calendar settles each pixel once on initial, dirty,
// and invalidated paints, including rounded edges above the opaque form.
TEST_F(DatePickerRender, DockedCalendarRepaintsOnce) {
  auto source = std::make_unique<DockedDatePickerField>(app_.context(), "Date");
  DockedDatePickerField& field = *source;
  field.setDate(CivilDay::FromYmd(2024, 2, 14));
  content_.add(WidgetRef(std::move(source)), Rect(16, 16, 383, 71));
  app_.refresh();
  device_.reset();
  ASSERT_EQ(PresentationStartResult::kStarted, field.openPicker());
  app_.refresh();
  ASSERT_TRUE(panel().isDocked());
  expectSingleWrites();
  const std::vector<roo::byte> initial = raster_;

  device_.reset();
  ASSERT_TRUE(body().onKeyEvent({KeyPhase::kDown, KeyCode::kRight, 0, 0}));
  app_.refresh();
  expectSingleWrites();
  EXPECT_NE(initial, raster_);

  const std::vector<roo::byte> dirty = raster_;
  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(dirty, raster_);
}

// Verifies the docked header fits the longest month and shows held feedback
// past both sides of the year text, settling each pixel once on each paint.
TEST_F(DatePickerWidePortrait, DockedYearFeedbackHasHorizontalPadding) {
  auto source = std::make_unique<DockedDatePickerField>(app_.context(), "Date");
  DockedDatePickerField& field = *source;
  field.setDate(CivilDay::FromYmd(2026, 9, 1));
  field.setCalendarDensity(Density::kMinus3);
  content_.add(WidgetRef(std::move(source)), Rect(16, 16, 303, 71));
  app_.refresh();
  device_.reset();
  ASSERT_EQ(PresentationStartResult::kStarted, field.openPicker());
  app_.refresh();
  ASSERT_TRUE(panel().isDocked());
  expectYearFeedbackHasHorizontalPadding();
}

// Verifies the floating modal has room for the longest month and held year
// feedback at the regular demo density, with a single write per pixel.
TEST_F(DatePickerWidePortrait, ModalYearFeedbackHasHorizontalPadding) {
  picker_.setValue(CivilDay::FromYmd(2026, 9, 1));
  picker_.setDensity(Density::kMinus3);
  open();
  ASSERT_TRUE(panel().getBorderStyle().hasRoundedCorners());
  expectYearFeedbackHasHorizontalPadding();
}

// Verifies the same feedback and month fit in the compact portrait modal.
TEST_F(DatePickerPortrait, ModalYearFeedbackHasHorizontalPadding) {
  picker_.setValue(CivilDay::FromYmd(2026, 9, 1));
  picker_.setDensity(Density::kMinus5);
  open();
  ASSERT_FALSE(panel().getBorderStyle().hasRoundedCorners());
  expectYearFeedbackHasHorizontalPadding();
}

#if ROO_WINDOWS_ENABLE_SOFTWARE_KEYBOARD
// Verifies the modal wraps the input and error text, hides calendar controls,
// and repaints exposed pixels as the body changes or the keyboard opens.
TEST_F(DatePickerRender, FloatingInputWrapsContentAndAvoidsKeyboard) {
  open();
  expectSingleWrites();
  const Rect calendar = panel().parent_bounds();
  const auto tap_toggle = [&] {
    const Rect toggle = header().controlBounds(HeaderControl::kToggleInput);
    const int x = toggle.xMin() + toggle.width() / 2;
    const int y = toggle.yMin() + toggle.height() / 2;
    touchWidget(header(), true, x, y);
    touchWidget(header(), false, x, y);
    frameAfter(0);
    expectSingleWrites();
  };
  tap_toggle();
  ASSERT_EQ(internal::DatePickerMode::kInput, panel().mode());
  for (HeaderControl control : {HeaderControl::kPrevious, HeaderControl::kMonth,
                                HeaderControl::kYear, HeaderControl::kNext}) {
    EXPECT_TRUE(header().controlBounds(control).empty());
    panel().activateHeader(control);
    EXPECT_EQ(internal::DatePickerMode::kInput, panel().mode());
  }
  const Rect wrapped = panel().parent_bounds();
  EXPECT_LT(wrapped.height(), calendar.height() / 2);
  EXPECT_EQ(wrapped.width(), calendar.width());
  const Widget& confirm = *static_cast<Widget&>(panel()).focusChildAt(3);
  const YDim action_height = confirm.height();
  finishFeedback();
  const std::vector<roo::byte> incremental = raster_;
  app_.root().invalidateDescending();
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(incremental, raster_);

  TextField& input = *panel().input();
  touchWidget(input, true, input.width() / 2, input.height() / 2);
  touchWidget(input, false, input.width() / 2, input.height() / 2);
  frameAfter(0);
  expectSingleWrites();
  ASSERT_TRUE(input.isEdited());
  Widget& keyboard = app_.keyboard().getContents();
  ASSERT_TRUE(keyboard.isVisible());
  XDim left;
  YDim keyboard_top;
  keyboard.getAbsoluteOffset(left, keyboard_top);
  EXPECT_LT(panel().parent_bounds().yMax(), keyboard_top);
  EXPECT_LT(panel().parent_bounds().yMin(), wrapped.yMin());
  EXPECT_EQ(action_height, confirm.height());

  input.setText("02/");
  frameAfter(0);
  expectSingleWrites();
  ASSERT_TRUE(input.hasError());
  EXPECT_GE(input.height(), input.getSuggestedMinimumDimensions().height());
  EXPECT_LT(panel().parent_bounds().yMax(), keyboard_top);
  input.setText("02/14/2024");
  owner_.textFieldEditor().enter();
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(wrapped, panel().parent_bounds());

  tap_toggle();
  EXPECT_EQ(internal::DatePickerMode::kDays, panel().mode());
  EXPECT_EQ(calendar, panel().parent_bounds());
}

// Verifies the compact modal's input and actions remain usable while real
// touches open the keyboard and replace a digit in the middle of the date.
TEST_F(DatePickerPortrait, NumericInputOpensKeyboardAndEditsMiddleDigit) {
  picker_.setDensity(Density::kMinus5);
  open();
  expectSingleWrites();
  const Rect toggle = header().controlBounds(HeaderControl::kToggleInput);
  const int toggle_x = toggle.xMin() + toggle.width() / 2;
  const int toggle_y = toggle.yMin() + toggle.height() / 2;
  touchWidget(header(), true, toggle_x, toggle_y);
  touchWidget(header(), false, toggle_x, toggle_y);
  frameAfter(0);
  ASSERT_EQ(internal::DatePickerMode::kInput, panel().mode());

  TextField& input = *panel().input();
  const TextStyle& style = text_style_body_large();
  const int digit_end =
      Scaled(16) + style.font()
                       .getHorizontalStringMetrics("02/14", style.fontOptions())
                       .advance();
  touchWidget(input, true, digit_end, input.height() / 2);
  touchWidget(input, false, digit_end, input.height() / 2);
  frameAfter(0);
  expectSingleWrites();
  Widget& keyboard = app_.keyboard().getContents();
  ASSERT_TRUE(keyboard.isVisible());
  ASSERT_TRUE(input.isEdited());
  ASSERT_EQ(5, owner_.textFieldEditor().cursor_position());

  XDim left;
  YDim keyboard_top;
  keyboard.getAbsoluteOffset(left, keyboard_top);
  YDim input_top;
  input.getAbsoluteOffset(left, input_top);
  EXPECT_LE(input_top + input.height(), keyboard_top);
  Widget& confirm = *static_cast<Widget&>(panel()).focusChildAt(3);
  YDim action_top;
  confirm.getAbsoluteOffset(left, action_top);
  EXPECT_LE(action_top + confirm.height(), keyboard_top);
  const Color keyboard_background =
      app_.context().keyboardColorTheme().background;
  const roo_display::Argb4444 mode;
  EXPECT_EQ(mode.toArgbColor(mode.fromArgbColor(keyboard_background)),
            localPixel(keyboard, 0, 0));

  app_.keyboard().setPage(1);
  frameAfter(0);
  touchWidget(input, true, digit_end, input.height() / 2);
  touchWidget(input, false, digit_end, input.height() / 2);
  const int delete_x = keyboard.width() * 15 / 16;
  const int delete_y = keyboard.height() * 5 / 8;
  touchWidget(keyboard, true, delete_x, delete_y);
  touchWidget(keyboard, false, delete_x, delete_y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ("02/1/2024", input.text());
  const int one_x = keyboard.width() / 20;
  const int one_y = keyboard.height() / 5;
  touchWidget(keyboard, true, one_x, one_y);
  touchWidget(keyboard, false, one_x, one_y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ("02/11/2024", input.text());
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 11), panel().session().draft);

  const std::vector<roo::byte> incremental = raster_;
  app_.root().invalidateDescending();
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(incremental, raster_);

  touchWidget(confirm, true, confirm.width() / 2, confirm.height() / 2);
  touchWidget(confirm, false, confirm.width() / 2, confirm.height() / 2);
  frameAfter(400);
  expectSingleWrites();
  EXPECT_FALSE(picker_.isOpen());
  EXPECT_FALSE(keyboard.isVisible());
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 11), picker_.value());
}

// Verifies the keyboard's Done key restores the whole picker backdrop while
// keeping the numeric picker open, including the area behind the old keyboard.
TEST_F(DatePickerPortrait, KeyboardDoneRestoresNumericPicker) {
  const CivilDay date = CivilDay::FromYmd(2026, 10, 2);
  picker_.setDensity(Density::kMinus5);
  picker_.setEntryMode(DatePickerEntryMode::kInput);
  picker_.setValue(date);
  open();
  expectSingleWrites();
  const std::vector<roo::byte> initial = raster_;

  TextField& input = *panel().input();
  touchWidget(input, true, input.width() / 4, input.height() / 2);
  touchWidget(input, false, input.width() / 4, input.height() / 2);
  frameAfter(0);
  expectSingleWrites();
  Widget& keyboard = app_.keyboard().getContents();
  ASSERT_TRUE(keyboard.isVisible());
  ASSERT_TRUE(input.isEdited());

  const int done_x = keyboard.width() * 15 / 16;
  const int done_y = keyboard.height() * 7 / 8;
  touchWidget(keyboard, true, done_x, done_y);
  touchWidget(keyboard, false, done_x, done_y);
  frameAfter(0);
  expectSingleWrites();
  ASSERT_TRUE(picker_.isOpen());
  EXPECT_FALSE(keyboard.isVisible());
  EXPECT_FALSE(input.isEdited());
  EXPECT_EQ(date, panel().session().draft);
  EXPECT_EQ(initial, raster_);

  const std::vector<roo::byte> incremental = raster_;
  app_.root().invalidateDescending();
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(incremental, raster_);
}
#endif

// Verifies neutral, invalid, and explicitly invalidated numeric input settle
// each pixel once, including restoring the neutral field after an error.
TEST_F(DatePickerRender, EmptyInputValidationRepaintsOnce) {
  picker_.setValue(CivilDay::Invalid());
  picker_.setEntryMode(DatePickerEntryMode::kInput);
  open();
  expectSingleWrites();
  const std::vector<roo::byte> neutral = raster_;

  device_.reset();
  panel().input()->setText("02/");
  app_.refresh();
  expectSingleWrites();
  EXPECT_NE(neutral, raster_);

  device_.reset();
  panel().input()->setText("");
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(neutral, raster_);

  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(neutral, raster_);
}

// Verifies a retained draft only gets its selection marker in its own month.
TEST_F(DatePickerRender, AdjacentMonthHasNoSelectionMarker) {
  const CivilDay selected = CivilDay::FromYmd(2024, 2, 29);
  picker_.setValue(selected);
  open();
  expectSingleWrites();

  device_.reset();
  panel().activateHeader(HeaderControl::kNext);
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(selected, panel().session().draft);
  const Color primary = body().theme().material3Theme().color.primary;
  const roo_display::Argb4444 mode;
  const Color marker = mode.toArgbColor(mode.fromArgbColor(primary));
  const int cell =
      (7 + selected.dayOfWeek() - panel().session().firstWeekday()) % 7;
  const Rect bounds = body().cellBounds(cell);
  EXPECT_NE(marker, localPixel(body(), bounds.xMin() + bounds.width() / 2,
                               bounds.yMin() + Scaled(8)));

  const std::vector<roo::byte> navigated = raster_;
  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(navigated, raster_);
}

// Verifies a month with no enabled dates has no initial purple cursor marker.
TEST_F(DatePickerRender, UnavailableMonthHasNoCursorMarker) {
  picker_.setBounds(
      {CivilDay::FromYmd(2024, 3, 1), CivilDay::FromYmd(2024, 3, 31)});
  open();
  EXPECT_FALSE(panel().session().draft.isValid());
  const Color primary = body().theme().material3Theme().color.primary;
  roo_display::Argb4444 mode;
  const Color marker = mode.toArgbColor(mode.fromArgbColor(primary));
  int primary_pixels = 0;
  for (int y = 0; y < body().height(); ++y) {
    for (int x = 0; x < body().width(); ++x) {
      if (localPixel(body(), x, y) == marker) ++primary_pixels;
    }
  }
  EXPECT_EQ(0, primary_pixels);
  expectSingleWrites();
}

// Verifies a short touch animates selection before confirming the draft.
// Recontact cancels the preview, and finishing leaves the day cells visually
// settled when the confirmed date is applied.
TEST_F(DatePickerRender, ShortTapAnimatesSelectionBeforeConfirmation) {
  open();
  const CivilDay previous = CivilDay::FromYmd(2024, 2, 14);
  const CivilDay chosen = CivilDay::FromYmd(2024, 2, 15);
  const Rect old_cell = body().cellBounds(17);
  const Rect new_cell = body().cellBounds(18);
  const XDim x = new_cell.xMin() + new_cell.width() / 2;
  const YDim y = new_cell.yMin() + new_cell.height() / 2;
  const int halfway = theme_.framework.click.durationMillis / 2;

  auto old_marker = [&] {
    return localPixel(body(), old_cell.xMin() + old_cell.width() / 4,
                      old_cell.yMin() + old_cell.height() * 2 / 3);
  };
  const Color initial_marker = old_marker();
  const std::vector<roo::byte> initial = raster_;
  touchCalendar(true, x, y);
  touchCalendar(false, x, y);
  frameAfter(halfway);
  expectSingleWrites();
  ASSERT_NE(nullptr, body().getClickAnimation());
  EXPECT_EQ(previous, panel().session().draft);
  const Color intermediate_marker = old_marker();
  EXPECT_NE(initial_marker, intermediate_marker);

  touchCalendar(true, x, y);
  frameAfter(0);
  expectSingleWrites();
  EXPECT_EQ(previous, panel().session().draft);
  EXPECT_TRUE(initial == raster_);

  touchCalendar(false, x, y);
  frameAfter(halfway);
  expectSingleWrites();
  EXPECT_EQ(previous, panel().session().draft);
  frameAfter(halfway + 20);
  expectSingleWrites();
  EXPECT_EQ(chosen, panel().session().draft);
  EXPECT_NE(intermediate_marker, old_marker());
  const std::vector<roo::byte> terminal = raster_;
  frameAfter(0);
  expectSingleWrites(false);

  XDim left;
  YDim top;
  body().getAbsoluteOffset(left, top);
  for (const Rect& cell : {old_cell, new_cell}) {
    for (YDim row = cell.yMin(); row <= cell.yMax(); ++row) {
      const auto offset =
          2 * ((top + row) * display_.width() + left + cell.xMin());
      EXPECT_TRUE(std::equal(terminal.begin() + offset,
                             terminal.begin() + offset + 2 * cell.width(),
                             raster_.begin() + offset));
    }
  }
}

// Verifies day clicks share the core timeline, animate only changed cells,
// settle each pixel once, and end at the same image as explicit invalidation.
TEST_F(DatePickerRender, DayRippleAndSelectionTransitionStayWithinCells) {
  open();
  const Rect target = body().cellBounds(18);  // February 15, 2024.
  device_.reset();
  body().onSingleTapUp(target.xMin() + target.width() / 2,
                       target.yMin() + target.height() / 2);
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 15), panel().session().draft);
  ASSERT_NE(nullptr, body().getClickAnimation());
  app_.refresh();
  expectSingleWrites();
  const std::vector<roo::byte> start = raster_;
  system_time_lag_ns(80000000);
  device_.reset();
  app_.refresh();
  expectSingleWrites();
  EXPECT_NE(start, raster_);
  XDim dx;
  YDim dy;
  body().getAbsoluteOffset(dx, dy);
  EXPECT_EQ(0, device_.writesAt(dx + 2, dy + 2));
  EXPECT_EQ(0, device_.writesAt(dx + 2, dy + body().cellBounds(0).yMin() + 2));
  finishFeedback();
  EXPECT_FALSE(body().isClicking());
  EXPECT_EQ(nullptr, body().getClickAnimation());
  const std::vector<roo::byte> settled = raster_;
  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(settled, raster_);
}

// Verifies distant selection transitions preserve every intervening cell.
TEST_F(DatePickerRender, DistantSelectionPreservesInterveningDates) {
  open();
  const Rect target = body().cellBounds(31);  // February 28, 2024.
  const Rect between = body().cellBounds(24);
  XDim dx;
  YDim dy;
  body().getAbsoluteOffset(dx, dy);
  body().onSingleTapUp(target.xMin() + 4, target.yMin() + 4);
  app_.refresh();
  system_time_lag_ns(80000000);
  device_.reset();
  app_.refresh();
  expectSingleWrites();
  for (int y = between.yMin(); y <= between.yMax(); ++y) {
    for (int x = between.xMin(); x <= between.xMax(); ++x)
      EXPECT_EQ(0, device_.writesAt(dx + x, dy + y));
  }
  finishFeedback();
}

// Verifies a held press does not select early and leaving for another cell
// cancels selection; quick repeated taps and keyboard activation remain usable.
TEST_F(DatePickerRender, PressCancellationRetappingAndKeyboardFeedback) {
  open();
  const Rect first = body().cellBounds(18);
  const Rect second = body().cellBounds(19);
  const CivilDay original = panel().session().draft;
  body().onShowPress(first.xMin() + 4, first.yMin() + 4);
  app_.refresh();
  EXPECT_TRUE(body().isPressed());
  EXPECT_EQ(original, panel().session().draft);
  body().onSingleTapUp(second.xMin() + 4, second.yMin() + 4);
  EXPECT_EQ(original, panel().session().draft);
  EXPECT_FALSE(body().isPressed());
  EXPECT_FALSE(body().isClicking());
  body().onSingleTapUp(first.xMin() + 4, first.yMin() + 4);
  body().onSingleTapUp(second.xMin() + 4, second.yMin() + 4);
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 16), panel().session().draft);
  body().onKeyEvent({KeyPhase::kDown, KeyCode::kLeft, 0, 0});
  body().onKeyEvent({KeyPhase::kDown, KeyCode::kEnter, 0, 0});
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 15), panel().session().draft);
  EXPECT_TRUE(body().isClicking());
  finishFeedback();
}

// Verifies disabled dates cannot start held feedback and navigation retires
// day feedback without leaving selected-day artifacts in the next month.
TEST_F(DatePickerRender, DisabledPressAndMonthNavigationCannotLeaveRipple) {
  picker_.setBounds(
      {CivilDay::FromYmd(2024, 2, 10), CivilDay::FromYmd(2024, 2, 20)});
  open();
  const Rect disabled = body().cellBounds(4);
  body().onShowPress(disabled.xMin() + 4, disabled.yMin() + 4);
  EXPECT_FALSE(body().isPressed());
  EXPECT_FALSE(body().isClicking());
  const Rect enabled = body().cellBounds(18);
  body().onSingleTapUp(enabled.xMin() + 4, enabled.yMin() + 4);
  const Rect next = header().controlBounds(HeaderControl::kNext);
  header().onSingleTapUp(next.xMin() + 4, next.yMin() + 4);
  EXPECT_FALSE(body().isClicking());
  EXPECT_EQ(CivilDay::FromYmd(2024, 3, 1), panel().session().month);
  EXPECT_TRUE(header().isClicking());
  app_.refresh();
  finishFeedback();
  const std::vector<roo::byte> settled = raster_;
  panel().invalidateInterior();
  app_.refresh();
  EXPECT_EQ(settled, raster_);
}

// Verifies focus never adds a header-center halo or tints the whole day grid.
TEST_F(DatePickerRender, FocusFeedbackBelongsToIndividualControls) {
  open();
  const Color background = localPixel(panel(), 20, 4);
  EXPECT_EQ(background, localPixel(body(), 2, 2));
  const Rect next = header().controlBounds(HeaderControl::kNext);
  header().onSingleTapUp(next.xMin() + next.width() / 2,
                         next.yMin() + next.height() / 2);
  app_.refresh();
  EXPECT_EQ(background,
            localPixel(header(), header().width() / 2, header().height() / 2));
  EXPECT_EQ(background, localPixel(body(), 2, 2));
}

// Verifies all supported month names and four-digit years fit compact labels.
TEST_F(DatePickerRender, HeaderLabelsFitCompactWidth) {
  open();
  header().measure(WidthSpec::Exactly(Scaled(208)),
                   HeightSpec::Exactly(Scaled(104)));
  header().layout(Rect(0, 0, Scaled(208) - 1, Scaled(104) - 1));
  const TextStyle& style = header().navigationTextStyle();
  for (int i = 0; i < 12; ++i) {
    const roo::string_view month = header().monthLabel(i);
    EXPECT_EQ(panel().session().locale().month_standalone_abbreviated[i],
              month);
    roo_display::StringViewLabel label(month, style.font(), Color(),
                                       style.fontOptions());
    EXPECT_LE(label.anchorExtents().width(),
              header().controlBounds(HeaderControl::kMonth).width())
        << std::string(month.data(), month.size());
  }
  roo_display::StringViewLabel year("9999", style.font(), Color(),
                                    style.fontOptions());
  EXPECT_LE(year.anchorExtents().width(),
            header().controlBounds(HeaderControl::kYear).width());
}

// Verifies compact chrome leaves room for a larger day circle and for a month
// marker that covers the whole Jan label, including the bottom of the J.
// Initial, cursor-dirty, and invalidated paints settle each pixel once.
TEST_F(DatePickerPortrait, TightCalendarMarkersFitTheirCells) {
  const CivilDay selected = CivilDay::FromYmd(2024, 1, 14);
  picker_.setDensity(Density::kMinus5);
  picker_.setValue(selected);
  open();
  expectSingleWrites();
  const ColorScheme& colors = body().theme().material3Theme().color;
  const roo_display::Argb4444 mode;
  const Color primary = mode.toArgbColor(mode.fromArgbColor(colors.primary));
  const int first_cell = (7 + CivilDay::FromYmd(2024, 1, 1).dayOfWeek() -
                          panel().session().firstWeekday()) %
                         7;
  const int selected_cell = first_cell + selected.day() - 1;
  const Rect day = body().cellBounds(selected_cell);
  EXPECT_EQ(primary, localPixel(body(), day.xMin() + day.width() / 2,
                                day.yMin() + Scaled(2)));

  panel().setMode(internal::DatePickerMode::kMonths);
  device_.reset();
  app_.refresh();
  expectSingleWrites();
  const std::vector<roo::byte> initial = raster_;

  expectSelectedLabel(body().cellBounds(0), "Jan", text_style_body_medium());

  device_.reset();
  ASSERT_TRUE(body().onKeyEvent({KeyPhase::kDown, KeyCode::kRight, 0, 0}));
  app_.refresh();
  expectSingleWrites();
  EXPECT_NE(initial, raster_);
  const std::vector<roo::byte> moved = raster_;

  device_.reset();
  body().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(moved, raster_);
}

// Verifies initial, selection-dirty, and invalidated repaint settle each pixel
// once; unchanged cells remain untouched by selection-only changes.
TEST_F(DatePickerRender, InitialDirtyAndInvalidatedPaintWritePixelsOnce) {
  open();
  expectSingleWrites();
  device_.reset();
  panel().selectDate(CivilDay::FromYmd(2024, 2, 15));
  app_.refresh();
  expectSingleWrites();
  XDim dx;
  YDim dy;
  body().getAbsoluteOffset(dx, dy);
  EXPECT_EQ(0, device_.writesAt(dx + 2, dy + 2));
  const std::vector<roo::byte> incremental = raster_;
  device_.reset();
  panel().invalidateInterior();
  app_.refresh();
  expectSingleWrites();
  EXPECT_EQ(incremental, raster_);
  EXPECT_EQ(1, device_.writesAt(dx + 2, dy + 2));
}
}  // namespace
}  // namespace roo_windows::material3
