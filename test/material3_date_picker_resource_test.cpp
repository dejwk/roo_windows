#include <cstdlib>
#include <new>
#include <vector>

#include "gtest/gtest.h"
#include "roo_windows/material3/date_picker/date_picker_internal.h"
#include "roo_windows_render_test_support.h"

namespace {
bool tracking = false;
size_t allocations = 0;
bool measuring_heap = false;
size_t active_bytes = 0;
size_t peak_bytes = 0;

struct LiveAllocation {
  void* pointer = nullptr;
  size_t size = 0;
};

LiveAllocation live_allocations[512];

void* Allocate(size_t size) {
  void* pointer = std::malloc(size == 0 ? 1 : size);
  if (tracking) ++allocations;
  if (!measuring_heap || pointer == nullptr) return pointer;
  for (LiveAllocation& allocation : live_allocations) {
    if (allocation.pointer != nullptr) continue;
    allocation = {pointer, size};
    active_bytes += size;
    if (active_bytes > peak_bytes) peak_bytes = active_bytes;
    return pointer;
  }
  std::abort();
}

// GCC can mistake these matched malloc/free overrides for an allocation
// mismatch after inlining a delete into GoogleTest.
[[gnu::noinline]] void FreeAllocation(void* ptr) noexcept {
  if (measuring_heap && ptr != nullptr) {
    for (LiveAllocation& allocation : live_allocations) {
      if (allocation.pointer != ptr) continue;
      active_bytes -= allocation.size;
      allocation = {};
      break;
    }
  }
  std::free(ptr);
}
}  // namespace

void* operator new(size_t size) {
  if (void* p = Allocate(size); p != nullptr) return p;
  std::abort();
}
void* operator new[](size_t size) { return ::operator new(size); }
// Keep nothrow allocations on the same malloc/free path under ASan.
void* operator new(size_t size, const std::nothrow_t&) noexcept {
  return Allocate(size);
}
void* operator new[](size_t size, const std::nothrow_t& tag) noexcept {
  return ::operator new(size, tag);
}
void operator delete(void* p, const std::nothrow_t&) noexcept {
  FreeAllocation(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept {
  FreeAllocation(p);
}
void operator delete(void* p) noexcept { FreeAllocation(p); }
void operator delete[](void* p) noexcept { FreeAllocation(p); }
void operator delete(void* p, size_t) noexcept { FreeAllocation(p); }
void operator delete[](void* p, size_t) noexcept { FreeAllocation(p); }

namespace roo_windows::material3 {
namespace {
using HeaderControl = internal::DatePickerHeader::Control;

class DatePickerResource
    : public test_support::RooWindowsRenderTestSized<400, 576> {};

// Measures incremental live heap from opening the calendar through an
// animated month change, including the framework and renderer allocations
// reached by this workload.
TEST_F(DatePickerResource, ActiveCalendarHeapPeak) {
  Panel content(context());
  Task& task = app_.addTaskFullScreen(content);
  ModalDatePicker picker(context());
  picker.setValue(roo_time::CivilDay::FromYmd(2024, 2, 29));
  refresh();

  for (LiveAllocation& allocation : live_allocations) allocation = {};
  active_bytes = 0;
  peak_bytes = 0;
  measuring_heap = true;
  const PresentationStartResult opened = picker.open(task);
  size_t at_rest = 0;
  if (opened == PresentationStartResult::kStarted) {
    refresh();
    at_rest = active_bytes;
    auto& host = *static_cast<HorizontalPageHost*>(
        task.focus().scopeRoot()->focusChildAt(1));
    host.setCurrentIndex(host.currentIndex() + 1);
    refresh();
    delay(65);
    refresh();
    delay(130);
    refresh();
    picker.dismiss();
    refresh();
  }
  measuring_heap = false;

  ASSERT_EQ(PresentationStartResult::kStarted, opened);
  EXPECT_GE(at_rest, sizeof(internal::DatePickerSession) +
                         sizeof(internal::DatePickerCalendar) +
                         3 * sizeof(BlitCacheContainer));
  RecordProperty("calendar_retained_bytes", std::to_string(at_rest));
  RecordProperty("calendar_peak_bytes", std::to_string(peak_bytes));
  RecordProperty("after_close_retained_bytes", std::to_string(active_bytes));
  task.navigation().clear();
}

// Verifies calendar navigation and draft changes have no warmed allocation
// cost; records the upstream glyph-stream allocation cost separately from
// picker state.
TEST_F(DatePickerResource, NavigationDoesNotAllocate) {
  Panel content(context());
  Task& task = app_.addTaskFullScreen(content);
  ModalDatePicker picker(context());
  picker.setValue(roo_time::CivilDay::FromYmd(2024, 2, 29));
  refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, picker.open(task));
  auto& panel =
      *static_cast<internal::DatePickerPanel*>(task.focus().scopeRoot());
  refresh();
  for (int pass = 0; pass < 2; ++pass) {
    allocations = 0;
    tracking = pass == 1;
    for (int i = 0; i < 24; ++i) {
      panel.activateHeader(i % 2 ? HeaderControl::kPrevious
                                 : HeaderControl::kNext);
      panel.selectDate(roo_time::CivilDay::FromYmd(2024, 2, i % 28 + 1));
    }
    panel.setMode(internal::DatePickerMode::kMonths);
    panel.setMode(internal::DatePickerMode::kDays);
    tracking = false;
  }
  EXPECT_EQ(0u, allocations);
  allocations = 0;
  for (int i = 0; i < 10; ++i) {
    panel.selectDate(roo_time::CivilDay::FromYmd(2024, 2, i + 1));
    tracking = true;
    refresh();
    tracking = false;
  }
  RecordProperty("paint_allocations_10_frames", std::to_string(allocations));
  EXPECT_LT(allocations, 400u);
  picker.dismiss();
  task.navigation().clear();
}
// Verifies shared click admission, semantic delivery, and cancellation retain
// no per-day allocation or animation track after the first interaction warms.
TEST_F(DatePickerResource, ClickStateDoesNotAllocate) {
  Panel content(context());
  Task& task = app_.addTaskFullScreen(content);
  ModalDatePicker picker(context());
  picker.setValue(roo_time::CivilDay::FromYmd(2024, 2, 14));
  refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, picker.open(task));
  refresh();
  auto& body = *static_cast<internal::DatePickerBody*>(task.focus().focused());
  const Rect cell = body.cellBounds(18);
  for (int pass = 0; pass < 2; ++pass) {
    allocations = 0;
    tracking = pass == 1;
    body.onShowPress(cell.xMin() + 4, cell.yMin() + 4);
    body.onSingleTapUp(cell.xMin() + 4, cell.yMin() + 4);
    body.onCancel();
    tracking = false;
  }
  EXPECT_EQ(0u, allocations);
  picker.dismiss();
  task.navigation().clear();
}

// Verifies coalesced selection/cursor edits match a full repaint and leave an
// unrelated cell untouched; external invalidation must restore that cell.
TEST_F(DatePickerResource, IncrementalPaintMatchesInvalidation) {
  Panel content(context());
  Task& task = app_.addTaskFullScreen(content);
  ModalDatePicker picker(context());
  picker.setValue(roo_time::CivilDay::FromYmd(2024, 2, 14));
  refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, picker.open(task));
  refresh();
  auto& panel =
      *static_cast<internal::DatePickerPanel*>(task.focus().scopeRoot());
  Widget* body = task.focus().focused();
  ASSERT_NE(nullptr, body);
  // Sunday-first February 2024: cell 21 is February 18, away from these edits.
  XDim bx = 0;
  YDim by = 0;
  body->getAbsoluteOffset(bx, by);
  int16_t x = bx + 10, y = by + 4 * Scaled(48) + 10;
  const Color original_pixel = pixelAt(x, y);
  const Color sentinel = roo_display::color::Red;
  offscreen_.fillPixels(roo_display::BlendingMode::kSource, sentinel, &x, &y,
                        1);
  panel.selectDate(roo_time::CivilDay::FromYmd(2024, 2, 15));
  panel.selectDate(roo_time::CivilDay::FromYmd(2024, 2, 16));
  refresh();
  EXPECT_EQ(test_support::QuantizeToArgb4444(sentinel), pixelAt(x, y));
  // Restore just the deliberately corrupted pixel for a whole-raster
  // comparison.
  offscreen_.fillPixels(roo_display::BlendingMode::kSource, original_pixel, &x,
                        &y, 1);
  std::vector<roo::byte> incremental(raster_, raster_ + sizeof(raster_));
  panel.invalidateInterior();
  refresh();
  EXPECT_EQ(incremental,
            std::vector<roo::byte>(raster_, raster_ + sizeof(raster_)));
  body->onKeyEvent({KeyPhase::kDown, KeyCode::kLeft, 0, 0});
  body->onKeyEvent({KeyPhase::kDown, KeyCode::kLeft, 0, 0});
  refresh();
  incremental.assign(raster_, raster_ + sizeof(raster_));
  panel.invalidateInterior();
  refresh();
  EXPECT_EQ(incremental,
            std::vector<roo::byte>(raster_, raster_ + sizeof(raster_)));
  Widget* header = static_cast<Widget&>(panel).focusChildAt(0);
  ASSERT_TRUE(header->requestFocus());
  refresh();
  header->onKeyEvent({KeyPhase::kDown, KeyCode::kRight, 0, 0});
  header->onKeyEvent({KeyPhase::kDown, KeyCode::kRight, 0, 0});
  refresh();
  incremental.assign(raster_, raster_ + sizeof(raster_));
  panel.invalidateInterior();
  refresh();
  EXPECT_EQ(incremental,
            std::vector<roo::byte>(raster_, raster_ + sizeof(raster_)));
  picker.dismiss();
  task.navigation().clear();
}
}  // namespace
}  // namespace roo_windows::material3
