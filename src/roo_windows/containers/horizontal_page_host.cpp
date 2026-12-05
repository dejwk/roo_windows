#include "roo_windows/containers/horizontal_page_host.h"

#include <algorithm>
#include <cmath>

#include "roo_logging.h"
#include "roo_windows/core/application.h"
#include "roo_windows/core/child_layout.h"
#include "roo_windows/core/gesture_detector.h"

namespace roo_windows {

namespace {

constexpr int16_t kMaxOvershootPx = Scaled(40);
constexpr int16_t kSettleFrameMs = 10;
constexpr int16_t kSettleDurationMs = 180;

template <typename T>
T Clamp(T value, T min_value, T max_value) {
  if (value < min_value) return min_value;
  if (value > max_value) return max_value;
  return value;
}

}  // namespace

HorizontalPageHost::HorizontalPageHost(ApplicationContext& context)
    : Container(context),
      pages_(),
      page_to_slot_(),
      slot_wrappers_(),
      active_slots_(),
      dragging_(false),
      reconcile_when_presented_(false),
      settled_index_(-1),
      target_index_(-1),
      raw_drag_offset_(0.0f),
      page_offset_(0.0f) {
  for (int i = 0; i < kSlotCount; ++i) {
    slot_wrappers_[i] = std::make_unique<BlitCacheContainer>(context);
    active_slots_[i].wrapper = slot_wrappers_[i].get();
  }
  context.presentations().observe(*this);
}

HorizontalPageHost::~HorizontalPageHost() {
  cancelSettle();
  clearPages();
}

void HorizontalPageHost::addPage(WidgetRef page) {
  if (page.get() == nullptr || recycled_page_count_ != 0) return;
  pages_.push_back(std::move(page));
  page_to_slot_.push_back(-1);
  if (settled_index_ < 0) {
    settled_index_ = 0;
    target_index_ = 0;
    syncActiveSlots();
    requestLayout();
    invalidateInterior();
    return;
  }
  syncActiveSlots();
  requestLayout();
  updateActivePagePositions();
}

bool HorizontalPageHost::setRecycledPages(int logical_count, int initial_index,
                                          const std::array<Widget*, 3>& pages) {
  if (!pages_.empty() || initial_index < 0 || initial_index >= logical_count) {
    return false;
  }
  if (pages[0] == pages[1] || pages[0] == pages[2] || pages[1] == pages[2]) {
    return false;
  }
  const Widget* root = this;
  while (root->parent() != nullptr) {
    root = root->parent();
  }
  for (const Widget* page : pages) {
    if (page == nullptr || page->parent() != nullptr || page == root ||
        !sharesContextWith(*page)) {
      return false;
    }
  }

  pages_.reserve(kSlotCount);
  for (Widget* page : pages) {
    pages_.emplace_back(*page);
  }
  recycled_page_count_ = logical_count;
  settled_index_ = initial_index;
  target_index_ = initial_index;
  syncActiveSlots();
  requestLayout();
  invalidateInterior();
  return true;
}

void HorizontalPageHost::onBindRecycledPage(Widget& page, int logical_index) {
  (void)page;
  (void)logical_index;
}

bool HorizontalPageHost::canStartPageDrag(int direction) const {
  (void)direction;
  return true;
}

int HorizontalPageHost::releasePageDelta(float offset_in_pages,
                                         XDim velocity_x) const {
  if (offset_in_pages >= 0.5f) return 1;
  if (offset_in_pages <= -0.5f) return -1;
  const int32_t velocity = velocity_x;
  if (velocity * velocity >= kMinFlingVelocitySquare) {
    return velocity < 0 ? 1 : -1;
  }
  return 0;
}

bool HorizontalPageHost::isPageInMotion() const {
  return dragging_ || page_offset_ != 0.0f || target_index_ != settled_index_;
}

void HorizontalPageHost::resetToSettledPage(bool animate) {
  dragging_ = false;
  if (Application* app = getApplication(); app != nullptr) {
    app->root().click_animation().cancelInSubtree(*this);
    app->gesture_detector().cancelTargetsInSubtree(*this);
  }
  if (settled_index_ < 0) return;
  if (animate) {
    startSettleToIndex(settled_index_);
  } else {
    snapToIndex(settled_index_);
  }
}

void HorizontalPageHost::clearPages() {
  cancelSettle();
  dragging_ = false;
  reconcile_when_presented_ = false;
  for (int i = 0; i < kSlotCount; ++i) {
    clearSlot(static_cast<SlotId>(i));
  }
  pages_.clear();
  page_to_slot_.clear();
  recycled_page_count_ = 0;
  settled_index_ = -1;
  target_index_ = -1;
  raw_drag_offset_ = 0.0f;
  page_offset_ = 0.0f;
  requestLayout();
  invalidateInterior();
}

int HorizontalPageHost::pageCount() const {
  return recycled_page_count_ != 0 ? recycled_page_count_ : pages_.size();
}

int HorizontalPageHost::currentIndex() const { return settled_index_; }

int HorizontalPageHost::targetIndex() const { return target_index_; }

bool HorizontalPageHost::setCurrentIndex(int index, bool animate) {
  if (index < 0 || index >= pageCount()) return false;
  if (index == target_index_) return false;
  if (animate && std::abs(index - settled_index_) == 1) {
    startSettleToIndex(index);
    return true;
  }
  snapToIndex(index);
  return true;
}

void HorizontalPageHost::paint(PaintContext& ctx) const {
  // Container paints this surface after children. Child paint exclusions keep
  // active pages intact, so this clears only exposed overscroll strips.
  Container::paint(ctx);
}

void HorizontalPageHost::onSettledIndexChanged(int old_index, int new_index) {
  (void)old_index;
  (void)new_index;
}

void HorizontalPageHost::onTargetIndexChanged(int old_index, int new_index) {
  (void)old_index;
  (void)new_index;
}

int HorizontalPageHost::nearestIndex() const {
  if (settled_index_ < 0) return -1;
  if (page_offset_ >= 0.5f)
    return std::min(settled_index_ + 1, pageCount() - 1);
  if (page_offset_ <= -0.5f) return std::max(settled_index_ - 1, 0);
  return settled_index_;
}

void HorizontalPageHost::onNearestIndexChanged(int old_index, int new_index) {
  (void)old_index;
  (void)new_index;
}

Dimensions HorizontalPageHost::onMeasure(WidthSpec width, HeightSpec height) {
  if (pageCount() == 0) {
    return Dimensions(width.resolveSize(0), height.resolveSize(0));
  }

  if (width.kind() == EXACTLY && height.kind() == EXACTLY) {
    const ActiveSlot* current = findActiveSlot(settled_index_);
    if (current != nullptr) {
      current->wrapper->measure(width, height);
    }
    return Dimensions(width.value(), height.value());
  }

  XDim max_width = 0;
  YDim max_height = 0;
  const bool recycled = recycled_page_count_ != 0;
  const int count = recycled ? getChildrenCount() : pageCount();
  for (int i = 0; i < count; ++i) {
    Widget& page = recycled ? *activeChildAt(i)->child() : *pages_[i];
    Dimensions d = MeasureChildWithMargins(page, width, height);
    max_width = std::max(max_width, d.width());
    max_height = std::max(max_height, d.height());
  }
  return Dimensions(width.resolveSize(max_width),
                    height.resolveSize(max_height));
}

void HorizontalPageHost::onLayout(bool changed, const Rect& rect) {
  (void)changed;
  (void)rect;
  updateActivePagePositions();
}

bool HorizontalPageHost::onInterceptTouchEvent(const TouchEvent& event) {
  if (event.type() != TouchEvent::MOVE) return false;
  const GestureDetector& gd = getApplication()->gesture_detector();
  const int32_t dx = gd.xTotalMoveDelta();
  const int32_t dy = gd.yTotalMoveDelta();
  if (std::abs(dx) <= kTouchSlop && std::abs(dy) <= kTouchSlop &&
      dx * dx + dy * dy <= kTouchSlopSquare) {
    return false;
  }
  return onDragClaim(event.x(), event.y(), dx, dy) == DragClaim::kAccept;
}

DragClaim HorizontalPageHost::onDragClaim(XDim x, YDim y, XDim total_dx,
                                          YDim total_dy) {
  if (pageCount() < 2) return DragClaim::kReject;
  DragClaim claim = Container::onDragClaim(x, y, total_dx, total_dy);
  if (claim == DragClaim::kAccept && !isSettling() &&
      !canStartPageDrag(total_dx < 0 ? 1 : -1)) {
    return DragClaim::kReject;
  }
  return claim;
}

void HorizontalPageHost::onDragStart(XDim x, YDim y) {
  (void)x;
  (void)y;
  // A new touch should always take over immediately from any in-flight settle
  // animation, so cancel scheduled ticks and start from the current page state.
  cancelSettle();
  reconcile_when_presented_ = false;
  dragging_ = true;
  raw_drag_offset_ = page_offset_;
  setTargetIndex(resolveGestureSettleTarget(0));
}

void HorizontalPageHost::onDrag(XDim x, YDim y, XDim dx, YDim dy) {
  (void)x;
  (void)y;
  (void)dy;
  if (!dragging_ || pageCount() <= 1 || width() <= 0 || settled_index_ < 0) {
    return;
  }
  const int old_nearest = nearestIndex();
  raw_drag_offset_ -= (float)dx / (float)width();
  page_offset_ = applyEdgeResistance(raw_drag_offset_);
  setTargetIndex(resolveGestureSettleTarget(0));
  updateActivePagePositions();
  notifyNearestIndexChanged(old_nearest);
}

void HorizontalPageHost::onFling(XDim x, YDim y, XDim vx, YDim vy) {
  (void)x;
  (void)y;
  (void)vy;
  if (!dragging_) return;
  dragging_ = false;
  startSettleToIndex(resolveGestureSettleTarget(vx));
}

void HorizontalPageHost::onDragFinished(XDim x, YDim y) {
  (void)x;
  (void)y;
  if (!dragging_) return;
  // Fling follows this callback. It must choose the target before a release
  // exactly one page away can synchronously change the settled index.
  if (const Application* app = getApplication();
      app != nullptr && app->gesture_detector().willFling(*this)) {
    return;
  }
  dragging_ = false;
  startSettleToIndex(resolveGestureSettleTarget(0));
}

void HorizontalPageHost::onCancel() {
  Container::onCancel();
  if (!dragging_) return;
  dragging_ = false;
  startSettleToIndex(settled_index_);
}

int HorizontalPageHost::getChildrenCount() const {
  int count = 0;
  for (const ActiveSlot& slot : active_slots_) {
    if (slot.attached) {
      ++count;
    }
  }
  return count;
}

Widget& HorizontalPageHost::getChild(int idx) { return *activeChildAt(idx); }

const Widget& HorizontalPageHost::getChild(int idx) const {
  return *activeChildAt(idx);
}

void HorizontalPageHost::syncActiveSlots() {
  if (recycled_page_count_ != 0) {
    syncRecycledSlots();
    return;
  }

  int prev_idx = settled_index_ - 1;
  int next_idx = settled_index_ + 1;

  if (settled_index_ < 0 || settled_index_ >= pageCount()) {
    clearSlot(kPreviousSlot);
    clearSlot(kCurrentSlot);
    clearSlot(kNextSlot);
    return;
  }

  if (prev_idx >= 0) {
    bindSlotToPage(kPreviousSlot, prev_idx);
  } else {
    clearSlot(kPreviousSlot);
  }

  bindSlotToPage(kCurrentSlot, settled_index_);

  if (next_idx < pageCount()) {
    bindSlotToPage(kNextSlot, next_idx);
  } else {
    clearSlot(kNextSlot);
  }
}

void HorizontalPageHost::syncRecycledSlots() {
  const int first = std::max(0, settled_index_ - 1);
  const int last = std::min(recycled_page_count_ - 1, settled_index_ + 1);
  for (int index = first; index <= last; ++index) {
    if (findActiveSlot(index) != nullptr) continue;

    // A window contains at most one logical page per slot. If an index is
    // missing, a slot is either unbound or bound outside the new window.
    for (int i = 0; i < kSlotCount; ++i) {
      ActiveSlot& slot = active_slots_[i];
      if (slot.page_index >= first && slot.page_index <= last) continue;
      if (!slot.attached) {
        attachChild(WidgetRef(*slot.wrapper));
        slot.page = pages_[i].get();
        slot.wrapper->setChild(WidgetRef(*slot.page));
        slot.attached = true;
      }
      slot.page_index = index;
      onBindRecycledPage(*slot.page, index);
      slot.wrapper->invalidateInterior();
      break;
    }
  }
  for (int i = 0; i < kSlotCount; ++i) {
    const ActiveSlot& slot = active_slots_[i];
    if (slot.attached && (slot.page_index < first || slot.page_index > last)) {
      clearSlot(static_cast<SlotId>(i));
    }
  }
}

void HorizontalPageHost::bindSlotToPage(SlotId slot_id, int page_index) {
  DCHECK(page_index >= 0 && page_index < pageCount());
  ActiveSlot& slot = active_slots_[slot_id];
  int existing_slot = page_to_slot_[page_index];
  if (existing_slot == static_cast<int>(slot_id) &&
      slot.page_index == page_index) {
    return;
  }

  if (existing_slot >= 0 && existing_slot < kSlotCount) {
    clearSlot(static_cast<SlotId>(existing_slot));
  }

  clearSlot(slot_id);

  Widget* page = pages_[page_index].get();
  if (!slot.attached) {
    attachChild(WidgetRef(*slot.wrapper));
    slot.attached = true;
  }
  slot.wrapper->setChild(WidgetRef(*page));
  slot.page = page;
  slot.page_index = page_index;
  page_to_slot_[page_index] = static_cast<int8_t>(slot_id);
}

void HorizontalPageHost::clearSlot(SlotId slot_id) {
  ActiveSlot& slot = active_slots_[slot_id];
  if (slot.page == nullptr && !slot.attached) return;
  if (slot.page_index >= 0 && slot.page_index < (int)page_to_slot_.size() &&
      page_to_slot_[slot.page_index] == static_cast<int8_t>(slot_id)) {
    page_to_slot_[slot.page_index] = -1;
  }
  if (slot.wrapper->child() != nullptr) {
    slot.wrapper->clearChild();
  }
  if (slot.attached) {
    detachChild(slot.wrapper);
    slot.attached = false;
  }
  slot.page = nullptr;
  slot.page_index = -1;
}

const HorizontalPageHost::ActiveSlot* HorizontalPageHost::findActiveSlot(
    int page_index) const {
  for (const ActiveSlot& slot : active_slots_) {
    if (slot.attached && slot.page_index == page_index) return &slot;
  }
  return nullptr;
}

BlitCacheContainer* HorizontalPageHost::activeChildAt(int idx) const {
  DCHECK(idx >= 0);
  int found = 0;
  for (const ActiveSlot& slot : active_slots_) {
    if (!slot.attached) continue;
    if (recycled_page_count_ != 0) {
      // Recycled wrappers rotate. Rank them by index even during binding,
      // when only part of the window may be attached.
      int rank = 0;
      for (const ActiveSlot& other : active_slots_) {
        if (other.attached && other.page_index < slot.page_index) ++rank;
      }
      if (rank == idx) return slot.wrapper;
    } else if (found == idx) {
      return slot.wrapper;
    }
    ++found;
  }
  CHECK(false);
  return nullptr;
}

void HorizontalPageHost::updateActivePagePositions() {
  if (width() <= 0 || height() <= 0) return;
  // Use one rounded translation for the entire strip so adjacent edges meet
  // even when an animation sample falls exactly between pixels.
  const int32_t offset_px = std::lround(page_offset_ * width());
  for (ActiveSlot& slot : active_slots_) {
    if (!slot.attached || slot.page_index < 0) continue;
    const int page_delta = slot.page_index - settled_index_;
    const XDim x = page_delta * width() - offset_px;
    Rect rect(x, 0, x + width() - 1, height() - 1);
    if (slot.wrapper->width() != rect.width() ||
        slot.wrapper->height() != rect.height() ||
        slot.wrapper->isLayoutRequired() || slot.wrapper->isLayoutRequested()) {
      slot.wrapper->layout(rect);
    } else {
      slot.wrapper->moveTo(rect);
    }
  }
}

void HorizontalPageHost::cancelSettle() {
  context().animations().cancel(*this, kSettle);
}

bool HorizontalPageHost::isSettling() const {
  return context().animations().contains(*this, kSettle);
}

void HorizontalPageHost::startSettleToIndex(int target_index) {
  if (settled_index_ < 0 || pageCount() == 0) return;
  target_index = Clamp(target_index, 0, pageCount() - 1);
  target_index = Clamp(target_index, settled_index_ - 1, settled_index_ + 1);
  cancelSettle();
  setTargetIndex(target_index);

  const int target_offset = target_index - settled_index_;
  if (page_offset_ == static_cast<float>(target_offset)) {
    snapToIndex(target_index);
    return;
  }

  if (presentationState() == PresentationState::kDetached) {
    reconcile_when_presented_ = true;
    return;
  }

  AnimationSpec spec =
      AnimationSpec::Value(page_offset_, static_cast<float>(target_offset),
                           roo_time::Millis(kSettleDurationMs));
  spec.minimum_interval = roo_time::Millis(kSettleFrameMs);
  spec.easing.kind = EasingKind::kQuadraticOut;
  if (context().animations().start(*this, kSettle, spec) !=
      AnimationStatus::kOk) {
    snapToIndex(target_index);
    return;
  }
  reconcile_when_presented_ = false;
  if (presentationState() == PresentationState::kHidden) {
    context().animations().pause(*this, kSettle);
  }
}

void HorizontalPageHost::snapToIndex(int target_index) {
  target_index = Clamp(target_index, 0, pageCount() - 1);
  cancelSettle();
  reconcile_when_presented_ = false;
  setTargetIndex(target_index);

  int old_index = settled_index_;
  const int old_nearest = nearestIndex();
  settled_index_ = target_index;
  raw_drag_offset_ = 0.0f;
  page_offset_ = 0.0f;
  syncActiveSlots();
  updateActivePagePositions();
  notifyNearestIndexChanged(old_nearest);
  if (old_index != settled_index_) {
    requestLayout();
    onSettledIndexChanged(old_index, settled_index_);
  }
}

void HorizontalPageHost::reconcileToTarget() {
  if (pageCount() == 0 || target_index_ < 0) return;
  const int old_nearest = nearestIndex();
  settled_index_ = Clamp(target_index_, 0, pageCount() - 1);
  target_index_ = settled_index_;
  raw_drag_offset_ = 0.0f;
  page_offset_ = 0.0f;
  reconcile_when_presented_ = false;
  syncActiveSlots();
  updateActivePagePositions();
  requestLayout();
  notifyNearestIndexChanged(old_nearest);
}

void HorizontalPageHost::setTargetIndex(int target_index) {
  if (pageCount() == 0) {
    target_index = -1;
  } else {
    target_index = Clamp(target_index, 0, pageCount() - 1);
  }
  if (target_index_ == target_index) return;
  int old_index = target_index_;
  target_index_ = target_index;
  onTargetIndexChanged(old_index, target_index_);
}

void HorizontalPageHost::notifyNearestIndexChanged(int old_index) {
  const int nearest = nearestIndex();
  if (nearest != old_index) onNearestIndexChanged(old_index, nearest);
}

int HorizontalPageHost::resolveGestureSettleTarget(XDim velocity_x) const {
  if (settled_index_ < 0) return -1;
  const int delta = Clamp(releasePageDelta(page_offset_, velocity_x), -1, 1);
  return Clamp(settled_index_ + delta, 0, pageCount() - 1);
}

float HorizontalPageHost::applyEdgeResistance(float raw_offset) const {
  if (settled_index_ < 0) return 0.0f;
  const float min_offset = settled_index_ > 0 ? -1.0f : 0.0f;
  const float max_offset = settled_index_ + 1 < pageCount() ? 1.0f : 0.0f;
  if (width() <= 0) return Clamp(raw_offset, min_offset, max_offset);
  if (raw_offset < min_offset) {
    float excess_px = (raw_offset - min_offset) * width();
    float overshoot_px =
        kMaxOvershootPx * excess_px / (-excess_px + kMaxOvershootPx);
    return min_offset + overshoot_px / width();
  }
  if (raw_offset > max_offset) {
    float excess_px = (raw_offset - max_offset) * width();
    float overshoot_px =
        kMaxOvershootPx * excess_px / (excess_px + kMaxOvershootPx);
    return max_offset + overshoot_px / width();
  }
  return raw_offset;
}

void HorizontalPageHost::onAnimationFrame(AnimationTag tag,
                                          const AnimationSample& sample) {
  if (tag != kSettle) {
    Container::onAnimationFrame(tag, sample);
    return;
  }
  // The wrappers' movement damages old and new bounds while preserving
  // framebuffer copy sources. Content changes invalidate their own pixels.
  const int old_nearest = nearestIndex();
  page_offset_ = sample.value;
  updateActivePagePositions();
  notifyNearestIndexChanged(old_nearest);
}

void HorizontalPageHost::onAnimationFinished(AnimationTag tag,
                                             AnimationFinishReason reason) {
  (void)reason;
  if (tag != kSettle) {
    Container::onAnimationFinished(tag, reason);
    return;
  }
  // This may invoke user code and therefore must remain the last operation.
  snapToIndex(target_index_);
}

void HorizontalPageHost::onPresentationChanged(
    const PresentationChange& change) {
  AnimationRegistry& animations = context().animations();
  if (change.detached_since_delivery ||
      change.state == PresentationState::kDetached) {
    animations.cancel(*this, kSettle);
    dragging_ = false;
    reconcile_when_presented_ =
        target_index_ >= 0 &&
        (settled_index_ != target_index_ || page_offset_ != 0.0f);
    return;
  }
  if (change.state == PresentationState::kHidden) {
    animations.pause(*this, kSettle);
    return;
  }
  if (reconcile_when_presented_) {
    reconcileToTarget();
    return;
  }
  animations.resume(*this, kSettle);
}

}  // namespace roo_windows
