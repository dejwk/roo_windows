#include "roo_windows/containers/horizontal_page_host.h"

#include <array>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <vector>

#include "gtest/gtest.h"
#include "roo_scheduler.h"
#include "roo_windows/core/environment.h"
#include "roo_windows/core/widget.h"

namespace {
thread_local bool g_track_allocations = false;
thread_local size_t g_allocations = 0;

// Keep the matched deallocation out of GCC's mismatched-new-delete analysis.
[[gnu::noinline]] void FreeAllocation(void* ptr) noexcept { std::free(ptr); }
}  // namespace

void* operator new(size_t size, const std::nothrow_t&) noexcept {
  if (g_track_allocations) ++g_allocations;
  return std::malloc(size == 0 ? 1 : size);
}

void* operator new(size_t size) {
  void* ptr = ::operator new(size, std::nothrow);
  if (ptr == nullptr) std::abort();
  return ptr;
}

void* operator new[](size_t size) { return ::operator new(size); }

void* operator new[](size_t size, const std::nothrow_t& tag) noexcept {
  return ::operator new(size, tag);
}

void operator delete(void* ptr, const std::nothrow_t&) noexcept {
  FreeAllocation(ptr);
}

void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
  FreeAllocation(ptr);
}

void operator delete(void* ptr) noexcept { FreeAllocation(ptr); }
void operator delete[](void* ptr) noexcept { FreeAllocation(ptr); }
void operator delete(void* ptr, size_t) noexcept { FreeAllocation(ptr); }
void operator delete[](void* ptr, size_t) noexcept { FreeAllocation(ptr); }

namespace roo_windows {
namespace {

ApplicationContext MakeContext(Environment& bootstrap) {
  return ApplicationContext(bootstrap.scheduler(), bootstrap.theme(),
                            bootstrap.keyboardColorTheme());
}

class ProbeWidget : public Widget {
 public:
  ProbeWidget(ApplicationContext& context, Dimensions natural)
      : Widget(context),
        natural_(natural),
        measure_count_(0),
        layout_count_(0),
        last_layout_(0, 0, -1, -1) {}

  PreferredSize getPreferredSize() const override {
    return PreferredSize(PreferredSize::WrapContentWidth(),
                         PreferredSize::WrapContentHeight());
  }

  Dimensions getSuggestedMinimumDimensions() const override { return natural_; }

  Dimensions onMeasure(WidthSpec width, HeightSpec height) override {
    ++measure_count_;
    return Dimensions(width.resolveSize(natural_.width()),
                      height.resolveSize(natural_.height()));
  }

  void onLayout(bool changed, const Rect& rect) override {
    (void)changed;
    ++layout_count_;
    last_layout_ = rect;
  }

  int measureCount() const { return measure_count_; }
  int layoutCount() const { return layout_count_; }
  const Rect& lastLayout() const { return last_layout_; }

 private:
  Dimensions natural_;
  int measure_count_;
  int layout_count_;
  Rect last_layout_;
};

class TestHorizontalPageHost : public HorizontalPageHost {
 public:
  explicit TestHorizontalPageHost(ApplicationContext& context)
      : HorizontalPageHost(context) {}

  using HorizontalPageHost::onDrag;
  using HorizontalPageHost::onDragStart;

  struct IndexChange {
    int old_index;
    int new_index;
  };

  const std::vector<IndexChange>& targetChanges() const {
    return target_changes_;
  }

 protected:
  void onTargetIndexChanged(int old_index, int new_index) override {
    target_changes_.push_back(IndexChange{old_index, new_index});
  }

 private:
  std::vector<IndexChange> target_changes_;
};

const Container* HostForPage(const Widget* page) {
  const Container* wrapper = page->parent();
  return wrapper == nullptr ? nullptr : wrapper->parent();
}

Rect SlotBoundsForPage(const Widget* page) {
  const Container* wrapper = page->parent();
  if (wrapper == nullptr) return Rect(0, 0, -1, -1);
  return wrapper->parent_bounds();
}

// Verifies that the host auto-selects the first page and keeps the current
// page plus immediate neighbor attached in phase 2.
TEST(HorizontalPageHost, AdjacentAttachmentTracksSelection) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(30, 12));
  auto third = std::make_unique<ProbeWidget>(context, Dimensions(40, 14));
  ProbeWidget* first_ptr = first.get();
  ProbeWidget* second_ptr = second.get();
  ProbeWidget* third_ptr = third.get();

  EXPECT_EQ(-1, host.currentIndex());
  EXPECT_EQ(0, host.pageCount());

  host.addPage(std::move(first));
  host.addPage(std::move(second));
  host.addPage(std::move(third));

  EXPECT_EQ(0, host.currentIndex());
  EXPECT_EQ(3, host.pageCount());
  EXPECT_EQ(&host, HostForPage(first_ptr));
  EXPECT_EQ(&host, HostForPage(second_ptr));
  EXPECT_EQ(nullptr, third_ptr->parent());

  EXPECT_TRUE(host.setCurrentIndex(1, false));
  EXPECT_EQ(1, host.currentIndex());
  EXPECT_EQ(&host, HostForPage(first_ptr));
  EXPECT_EQ(&host, HostForPage(second_ptr));
  EXPECT_EQ(&host, HostForPage(third_ptr));

  EXPECT_TRUE(host.setCurrentIndex(2, false));
  EXPECT_EQ(nullptr, first_ptr->parent());
  EXPECT_EQ(&host, HostForPage(second_ptr));
  EXPECT_EQ(&host, HostForPage(third_ptr));

  EXPECT_FALSE(host.setCurrentIndex(2, false));
}

// Verifies out-of-range programmatic selection is rejected without changing
// current index.
TEST(HorizontalPageHost, RejectsInvalidSelection) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  host.addPage(std::make_unique<ProbeWidget>(context, Dimensions(20, 10)));

  EXPECT_FALSE(host.setCurrentIndex(-1, false));
  EXPECT_FALSE(host.setCurrentIndex(2, false));
  EXPECT_EQ(0, host.currentIndex());
}

// Verifies exact viewport measurement reports the viewport size and only
// measures the currently active page.
TEST(HorizontalPageHost, ExactMeasureUsesViewportAndCurrentPageOnly) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(80, 40));
  ProbeWidget* first_ptr = first.get();
  ProbeWidget* second_ptr = second.get();
  host.addPage(std::move(first));
  host.addPage(std::move(second));

  Dimensions d1 = host.measure(WidthSpec::Exactly(90), HeightSpec::Exactly(50));
  EXPECT_EQ(90, d1.width());
  EXPECT_EQ(50, d1.height());
  EXPECT_EQ(1, first_ptr->measureCount());
  EXPECT_EQ(0, second_ptr->measureCount());

  EXPECT_TRUE(host.setCurrentIndex(1, false));
  Dimensions d2 = host.measure(WidthSpec::Exactly(90), HeightSpec::Exactly(50));
  EXPECT_EQ(90, d2.width());
  EXPECT_EQ(50, d2.height());
  EXPECT_EQ(1, second_ptr->measureCount());
}

// Verifies non-exact measurement scans all stored pages and resolves to a
// single viewport size that fits the largest page.
TEST(HorizontalPageHost, WrapMeasureUsesLargestPage) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto small = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto large = std::make_unique<ProbeWidget>(context, Dimensions(120, 80));
  ProbeWidget* small_ptr = small.get();
  ProbeWidget* large_ptr = large.get();
  host.addPage(std::move(small));
  host.addPage(std::move(large));

  Dimensions measured =
      host.measure(WidthSpec::AtMost(90), HeightSpec::AtMost(50));

  EXPECT_EQ(90, measured.width());
  EXPECT_EQ(50, measured.height());
  EXPECT_EQ(1, small_ptr->measureCount());
  EXPECT_EQ(1, large_ptr->measureCount());
}

// Verifies layout assigns the selected page to the full local viewport rect.
TEST(HorizontalPageHost, LayoutFillsViewportWithSelectedPage) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(30, 12));
  ProbeWidget* first_ptr = first.get();
  ProbeWidget* second_ptr = second.get();
  host.addPage(std::move(first));
  host.addPage(std::move(second));

  host.measure(WidthSpec::Exactly(64), HeightSpec::Exactly(40));
  host.layout(Rect(10, 20, 73, 59));
  EXPECT_EQ(Rect(0, 0, 63, 39), SlotBoundsForPage(first_ptr));
  EXPECT_EQ(Rect(64, 0, 127, 39), SlotBoundsForPage(second_ptr));

  EXPECT_TRUE(host.setCurrentIndex(1, false));
  host.measure(WidthSpec::Exactly(64), HeightSpec::Exactly(40));
  host.layout(Rect(10, 20, 73, 59));
  EXPECT_EQ(Rect(-64, 0, -1, 39), SlotBoundsForPage(first_ptr));
  EXPECT_EQ(Rect(0, 0, 63, 39), SlotBoundsForPage(second_ptr));
}

// Verifies drag updates fractional page position and lays out current and next
// pages at the expected offsets for partial reveal.
TEST(HorizontalPageHost, DragRepositionsCurrentAndAdjacentPages) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(30, 12));
  ProbeWidget* first_ptr = first.get();
  ProbeWidget* second_ptr = second.get();
  host.addPage(std::move(first));
  host.addPage(std::move(second));

  host.measure(WidthSpec::Exactly(100), HeightSpec::Exactly(40));
  host.layout(Rect(0, 0, 99, 39));

  host.onDragStart(0, 0);
  host.onDrag(0, 0, -40, 0);

  EXPECT_EQ(Rect(-40, 0, 59, 39), SlotBoundsForPage(first_ptr));
  EXPECT_EQ(Rect(60, 0, 159, 39), SlotBoundsForPage(second_ptr));
}

// Verifies drag target notifications move selector surfaces, such as tabs,
// before the page has fully settled.
TEST(HorizontalPageHost, DragUpdatesTargetIndexAtSettleThreshold) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  host.addPage(std::make_unique<ProbeWidget>(context, Dimensions(20, 10)));
  host.addPage(std::make_unique<ProbeWidget>(context, Dimensions(30, 12)));

  host.measure(WidthSpec::Exactly(100), HeightSpec::Exactly(40));
  host.layout(Rect(0, 0, 99, 39));

  EXPECT_EQ(0, host.currentIndex());
  EXPECT_EQ(0, host.targetIndex());

  host.onDragStart(0, 0);
  host.onDrag(0, 0, -49, 0);

  EXPECT_EQ(0, host.currentIndex());
  EXPECT_EQ(0, host.targetIndex());
  EXPECT_TRUE(host.targetChanges().empty());

  host.onDrag(0, 0, -1, 0);

  EXPECT_EQ(0, host.currentIndex());
  EXPECT_EQ(1, host.targetIndex());
  ASSERT_EQ(1u, host.targetChanges().size());
  EXPECT_EQ(0, host.targetChanges()[0].old_index);
  EXPECT_EQ(1, host.targetChanges()[0].new_index);

  host.onDrag(0, 0, 1, 0);

  EXPECT_EQ(0, host.currentIndex());
  EXPECT_EQ(0, host.targetIndex());
  ASSERT_EQ(2u, host.targetChanges().size());
  EXPECT_EQ(1, host.targetChanges()[1].old_index);
  EXPECT_EQ(0, host.targetChanges()[1].new_index);
}

// Verifies edge drag resistance at the first page uses capped scroll-panel
// style damping beyond the boundary.
TEST(HorizontalPageHost, EdgeResistanceDampsOutOfRangeDrag) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(30, 12));
  ProbeWidget* first_ptr = first.get();
  host.addPage(std::move(first));
  host.addPage(std::move(second));

  host.measure(WidthSpec::Exactly(100), HeightSpec::Exactly(40));
  host.layout(Rect(0, 0, 99, 39));

  host.onDragStart(0, 0);
  host.onDrag(0, 0, 100, 0);

  EXPECT_EQ(Rect(29, 0, 128, 39), SlotBoundsForPage(first_ptr));
}

// Verifies edge resistance is applied from accumulated raw drag distance, not
// from the previously damped visual page position.
TEST(HorizontalPageHost, EdgeResistanceAccumulatesRawDrag) {
  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap(scheduler);
  ApplicationContext context = MakeContext(bootstrap);

  TestHorizontalPageHost host(context);
  auto first = std::make_unique<ProbeWidget>(context, Dimensions(20, 10));
  auto second = std::make_unique<ProbeWidget>(context, Dimensions(30, 12));
  ProbeWidget* first_ptr = first.get();
  host.addPage(std::move(first));
  host.addPage(std::move(second));

  host.measure(WidthSpec::Exactly(100), HeightSpec::Exactly(40));
  host.layout(Rect(0, 0, 99, 39));

  host.onDragStart(0, 0);
  host.onDrag(0, 0, 100, 0);
  host.onDrag(0, 0, 100, 0);

  EXPECT_EQ(Rect(33, 0, 132, 39), SlotBoundsForPage(first_ptr));
}

class RecycledProbeWidget : public ProbeWidget {
 public:
  using ProbeWidget::ProbeWidget;

  int index = -1;
};

class RecycledProbeHost : public HorizontalPageHost {
 public:
  using HorizontalPageHost::getChildrenCount;
  using HorizontalPageHost::HorizontalPageHost;
  using HorizontalPageHost::onDrag;
  using HorizontalPageHost::onDragStart;
  using HorizontalPageHost::setRecycledPages;

  RecycledProbeWidget& pageAt(int position) {
    return static_cast<RecycledProbeWidget&>(
        static_cast<BlitCacheContainer&>(getChild(position)).getChild(0));
  }

  int bind_count = 0;

 protected:
  void onBindRecycledPage(Widget& page, int logical_index) override {
    static_cast<RecycledProbeWidget&>(page).index = logical_index;
    ++bind_count;
  }
};

class RecycledPageHostTest : public testing::Test {
 protected:
  void expectWindow(std::initializer_list<int> indices) {
    ASSERT_EQ(static_cast<int>(indices.size()), host.getChildrenCount());
    int position = 0;
    for (int index : indices) {
      EXPECT_EQ(index, host.pageAt(position++).index);
    }
  }

  roo_scheduler::SchedulingService scheduler;
  Environment bootstrap{scheduler};
  ApplicationContext context = MakeContext(bootstrap);
  RecycledProbeWidget first{context, Dimensions(20, 10)};
  RecycledProbeWidget second{context, Dimensions(30, 12)};
  RecycledProbeWidget third{context, Dimensions(40, 14)};
  RecycledProbeHost host{context};
  const std::array<Widget*, 3> pool{&first, &second, &third};
};

// Verifies initial binding, adjacent rotation in both directions, and exact
// measurement of the logical current page after its physical slot changes.
TEST_F(RecycledPageHostTest, RotatesWithoutReattachingOverlappingPages) {
  ASSERT_TRUE(host.setRecycledPages(120, 10, pool));
  EXPECT_EQ(120, host.pageCount());
  EXPECT_EQ(10, host.currentIndex());
  EXPECT_EQ(10, host.targetIndex());
  EXPECT_EQ(3, host.bind_count);
  expectWindow({9, 10, 11});

  RecycledProbeWidget& previous = host.pageAt(0);
  RecycledProbeWidget& current = host.pageAt(1);
  RecycledProbeWidget& next = host.pageAt(2);
  const Container* previous_wrapper = previous.parent();
  const Container* current_wrapper = current.parent();
  const Container* next_wrapper = next.parent();
  ASSERT_TRUE(host.setCurrentIndex(11, false));
  expectWindow({10, 11, 12});
  EXPECT_EQ(4, host.bind_count);
  EXPECT_EQ(&current, &host.pageAt(0));
  EXPECT_EQ(&next, &host.pageAt(1));
  EXPECT_EQ(&previous, &host.pageAt(2));
  EXPECT_EQ(previous_wrapper, previous.parent());
  EXPECT_EQ(current_wrapper, current.parent());
  EXPECT_EQ(next_wrapper, next.parent());

  host.measure(WidthSpec::Exactly(100), HeightSpec::Exactly(60));
  EXPECT_EQ(0, current.measureCount());
  EXPECT_EQ(1, next.measureCount());
  EXPECT_EQ(0, previous.measureCount());
  host.layout(Rect(0, 0, 99, 59));
  EXPECT_EQ(Rect(0, 0, 99, 59), SlotBoundsForPage(&next));

  ASSERT_TRUE(host.setCurrentIndex(10, false));
  expectWindow({9, 10, 11});
  EXPECT_EQ(5, host.bind_count);
  EXPECT_EQ(&current, &host.pageAt(1));
  EXPECT_EQ(&next, &host.pageAt(2));
  EXPECT_EQ(current_wrapper, current.parent());
  EXPECT_EQ(next_wrapper, next.parent());
}

// Verifies both endpoints park the unavailable neighbor and a distant jump
// binds only the available destination window.
TEST_F(RecycledPageHostTest, BoundsTheWindowAcrossDistantJumps) {
  constexpr int kMonthCount = 119988;
  ASSERT_TRUE(host.setRecycledPages(kMonthCount, 0, pool));
  expectWindow({0, 1});
  EXPECT_EQ(2, host.bind_count);
  EXPECT_EQ(nullptr, third.parent());
  EXPECT_FALSE(host.setCurrentIndex(-1));
  const Dimensions measured =
      host.measure(WidthSpec::AtMost(100), HeightSpec::AtMost(60));
  EXPECT_EQ(30, measured.width());
  EXPECT_EQ(12, measured.height());
  EXPECT_EQ(0, third.measureCount());

  ASSERT_TRUE(host.setCurrentIndex(kMonthCount - 1));
  EXPECT_EQ(kMonthCount - 1, host.currentIndex());
  expectWindow({kMonthCount - 2, kMonthCount - 1});
  EXPECT_EQ(4, host.bind_count);
  EXPECT_FALSE(host.setCurrentIndex(kMonthCount));

  RecycledProbeWidget& last_page = host.pageAt(1);
  const Container* last_wrapper = last_page.parent();
  ASSERT_TRUE(host.setCurrentIndex(kMonthCount - 2, false));
  expectWindow({kMonthCount - 3, kMonthCount - 2, kMonthCount - 1});
  EXPECT_EQ(5, host.bind_count);
  ASSERT_TRUE(host.setCurrentIndex(kMonthCount - 1, false));
  expectWindow({kMonthCount - 2, kMonthCount - 1});
  EXPECT_EQ(5, host.bind_count);
  EXPECT_EQ(last_wrapper, last_page.parent());

  ASSERT_TRUE(host.setCurrentIndex(0));
  expectWindow({0, 1});
  EXPECT_EQ(7, host.bind_count);
}

// Verifies an adjacent drag retains pixel precision high in the logical range.
TEST_F(RecycledPageHostTest, DragUsesTheSamePrecisionAtDistantIndices) {
  constexpr int kMonthCount = 119988;
  ASSERT_TRUE(host.setRecycledPages(kMonthCount, kMonthCount - 2, pool));
  host.measure(WidthSpec::Exactly(220), HeightSpec::Exactly(60));
  host.layout(Rect(0, 0, 219, 59));
  RecycledProbeWidget& current = host.pageAt(1);
  host.onDragStart(0, 0);
  host.onDrag(0, 0, -1, 0);
  EXPECT_EQ(-1, SlotBoundsForPage(&current).xMin());
  host.onDrag(0, 0, -1, 0);
  EXPECT_EQ(-2, SlotBoundsForPage(&current).xMin());
}

// Verifies invalid setup is atomic and clearing releases every borrowed page.
TEST_F(RecycledPageHostTest, RejectsInvalidConfigurationAndCanBeReconfigured) {
  EXPECT_FALSE(host.setRecycledPages(0, 0, pool));
  EXPECT_FALSE(host.setRecycledPages(3, 3, pool));
  EXPECT_FALSE(host.setRecycledPages(3, 0, {&first, &second, nullptr}));
  EXPECT_FALSE(host.setRecycledPages(3, 0, {&first, &first, &second}));
  EXPECT_FALSE(host.setRecycledPages(3, 0, {&host, &first, &second}));
  EXPECT_EQ(0, host.pageCount());
  EXPECT_EQ(0, host.bind_count);

  host.addPage(WidgetRef(first));
  EXPECT_FALSE(host.setRecycledPages(3, 0, pool));
  EXPECT_EQ(1, host.pageCount());
  host.clearPages();

  ASSERT_TRUE(host.setRecycledPages(1, 0, pool));
  expectWindow({0});
  EXPECT_FALSE(host.setRecycledPages(3, 0, pool));
  host.addPage(WidgetRef(second));
  EXPECT_EQ(1, host.pageCount());
  EXPECT_EQ(nullptr, second.parent());
  host.clearPages();
  EXPECT_EQ(0, host.pageCount());
  EXPECT_EQ(-1, host.currentIndex());
  EXPECT_EQ(-1, host.targetIndex());
  for (const Widget* page : pool) EXPECT_EQ(nullptr, page->parent());

  host.addPage(WidgetRef(third));
  EXPECT_EQ(1, host.pageCount());
  EXPECT_EQ(&host, HostForPage(&third));
}

// Verifies recurring binding and endpoint parking need no allocations after
// configuring the pool.
TEST_F(RecycledPageHostTest, RepeatedPagingDoesNotAllocate) {
  constexpr int kCount = 12;
  ASSERT_TRUE(host.setRecycledPages(kCount, 0, pool));
  const WidthSpec width = WidthSpec::Exactly(100);
  const HeightSpec height = HeightSpec::Exactly(60);
  const Rect bounds(0, 0, 99, 59);
  g_allocations = 0;
  g_track_allocations = true;
  int moves = 0;
  for (int step = 1; step <= 4 * (kCount - 1); ++step) {
    const int phase = step % (2 * (kCount - 1));
    const int index = phase < kCount ? phase : 2 * (kCount - 1) - phase;
    if (host.setCurrentIndex(index, false)) ++moves;
    host.measure(width, height);
    host.layout(bounds);
  }
  g_track_allocations = false;
  EXPECT_EQ(4 * (kCount - 1), moves);
  EXPECT_EQ(0u, g_allocations);
  expectWindow({0, 1});
}

// Verifies the host stays within its pointer-size-aware storage budget.
TEST(HorizontalPageHost, PhaseThreeSizeBudget) {
  constexpr size_t kHorizontalPageHostBudget =
      sizeof(Container) + sizeof(std::vector<WidgetRef>) +
      sizeof(std::vector<int8_t>) + 17 * sizeof(void*) + 40;
  EXPECT_LE(sizeof(HorizontalPageHost), kHorizontalPageHostBudget);
}

}  // namespace
}  // namespace roo_windows
