#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "roo_windows/containers/blit_cache_container.h"
#include "roo_windows/core/container.h"
#include "roo_windows/core/touch_event.h"
#include "roo_windows/core/widget_ref.h"

namespace roo_windows {

/// Viewport-sized host that settles on one page and keeps its neighbors ready
/// for horizontal swipes.
class HorizontalPageHost : public Container {
 public:
  /// Creates an empty page host.
  explicit HorizontalPageHost(ApplicationContext& context);

  ~HorizontalPageHost() override;

  /// Allows caller-provided pages to opt out of this host's clip.
  bool mayHaveUnclippedChildren() const override { return true; }

  /// Appends a page to the host's backing page list.
  ///
  /// The first page added becomes the current page. Calls during a recycled
  /// page configuration have no effect.
  void addPage(WidgetRef page);

  /// Removes all pages and detaches any active children.
  void clearPages();

  /// Returns the number of logical pages.
  int pageCount() const;

  /// Returns the currently settled page index, or -1 when empty.
  int currentIndex() const;

  /// Returns the current gesture/programmatic target index, or -1 when empty.
  ///
  /// During a drag, this may switch before `currentIndex()` changes. It is
  /// intended for selector surfaces, such as tabs, that should react as soon
  /// as the gesture has chosen a likely destination.
  int targetIndex() const;

  /// Selects a new current page.
  ///
  /// Returns false if the index is out of range or already selected.
  /// With animation enabled, adjacent targets animate and distant targets snap.
  bool setCurrentIndex(int index, bool animate = true);

  /// Clears invalidated viewport regions left uncovered by active pages.
  void paint(PaintContext& ctx) const override;

 protected:
  /// Shows many logical pages with three caller-owned widgets. A logical page
  /// is an item indexed from zero to @p logical_count minus one. Each widget
  /// in @p pages can display any of those items.
  ///
  /// Starts with the item at @p initial_index selected. The host calls
  /// onBindRecycledPage() for that item and its available neighbors before
  /// returning, without selection notifications. For example, when selection
  /// moves from index 10 to 11, the widgets for 10 and 11 stay attached. The
  /// widget that displayed 9 is then bound to 12, when 12 exists.
  ///
  /// Requires an empty host, a positive count, and an in-range initial index.
  /// Supply three distinct non-null widgets from the host's context. Each
  /// widget must be unparented and outside the host's ancestor chain, and live
  /// until clearPages() or host destruction. Returns false on invalid input
  /// and leaves the host as it was.
  bool setRecycledPages(int logical_count, int initial_index,
                        const std::array<Widget*, 3>& pages);

  /// Populates @p page with the content at @p logical_index whenever the host
  /// assigns it to that item. The widget can hold state from an earlier item.
  /// Set or reset item-specific state from the model during this call, and
  /// request layout if the widget's size changes. The host invalidates the
  /// widget's blit wrapper after the callback.
  ///
  /// The callback may update the page and its contents. Configure the host
  /// and change the selected index outside the callback.
  virtual void onBindRecycledPage(Widget& page, int logical_index);

  /// Allows a fresh horizontal drag to page in @p direction, where -1 means
  /// previous and +1 means next. The default allows both directions, including
  /// overscroll at the ends. A false result leaves admission to other widgets.
  /// A horizontal drag that interrupts a settle can take over its motion.
  virtual bool canStartPageDrag(int direction) const;

  /// Chooses the destination relative to the settled page. Return -1 for
  /// previous, 0 to return to the settled page, or +1 for next. The host
  /// clamps the result to the available neighbors.
  ///
  /// Positive @p offset_in_pages means movement toward the next page. Positive
  /// @p velocity_x means the finger moved right. Zero velocity is also used to
  /// preview the destination during a drag. By default a half-page offset
  /// determines the destination, followed by qualifying fling velocity.
  virtual int releasePageDelta(float offset_in_pages, XDim velocity_x) const;

  /// Reports a drag or transition that has yet to reach a settled page.
  bool isPageInMotion() const;

  /// Cancels touch in this host and returns to the settled page. With
  /// @p animate true, an offset eases back through the normal settle animation.
  /// The canceled touch stream can no longer move the pages or deliver a tap.
  void resetToSettledPage(bool animate);

  /// Hook called after the settled page index changes.
  virtual void onSettledIndexChanged(int old_index, int new_index);

  /// Hook called when the gesture/programmatic target page changes.
  virtual void onTargetIndexChanged(int old_index, int new_index);

  /// Returns the page nearest the viewport center, or -1 when empty.
  /// A neighbor takes over at half a page of displacement in its direction.
  int nearestIndex() const;

  /// Refreshes dependent views when the nearest page changes during motion,
  /// a snap, or presentation reconciliation.
  virtual void onNearestIndexChanged(int old_index, int new_index);

  /// Measures as one viewport, not a strip width.
  Dimensions onMeasure(WidthSpec width, HeightSpec height) override;

  /// Lays out the active current page to fill the viewport.
  void onLayout(bool changed, const Rect& rect) override;

  /// Offers paging after touch slop, before a descendant owns the gesture.
  bool onInterceptTouchEvent(const TouchEvent& event) override;
  DragClaim onDragClaim(XDim x, YDim y, XDim total_dx, YDim total_dy) override;
  DragAxis dragAxis() const override { return DragAxis::kHorizontal; }
  bool supportsFling() const override { return true; }

  /// Initializes an owned drag for animation handoff.
  ///
  /// The host cancels any in-flight settle animation and normalizes drag state
  /// so a new owned drag starts from the current visible fractional position.
  void onDragStart(XDim x, YDim y) override;
  void onDrag(XDim x, YDim y, XDim dx, YDim dy) override;
  void onFling(XDim x, YDim y, XDim vx, YDim vy) override;
  void onDragFinished(XDim x, YDim y) override;
  void onCancel() override;

  void onAnimationFrame(AnimationTag tag,
                        const AnimationSample& sample) override;
  void onAnimationFinished(AnimationTag tag,
                           AnimationFinishReason reason) override;
  void onPresentationChanged(const PresentationChange& change) override;

  bool shouldDelayChildPressedState() override { return true; }

  int getChildrenCount() const override;
  Widget& getChild(int idx) override;
  const Widget& getChild(int idx) const override;

 private:
  enum SlotId : uint8_t {
    kPreviousSlot = 0,
    kCurrentSlot = 1,
    kNextSlot = 2,
    kSlotCount = 3,
  };

  struct ActiveSlot {
    BlitCacheContainer* wrapper = nullptr;
    Widget* page = nullptr;
    int page_index = -1;
    bool attached = false;
  };

  static constexpr AnimationTag kSettle = 0;

  /// Binds slots to pages according to the current settled index.
  void syncActiveSlots();

  /// Retains overlapping bindings and assigns the rest of the recycled window.
  void syncRecycledSlots();

  /// Assigns one slot to one page using a borrowed child attachment.
  void bindSlotToPage(SlotId slot_id, int page_index);

  /// Detaches the current page from the specified slot.
  void clearSlot(SlotId slot_id);

  const ActiveSlot* findActiveSlot(int page_index) const;

  /// Returns the idx-th active child in logical order.
  BlitCacheContainer* activeChildAt(int idx) const;

  /// Positions active pages based on the current fractional page position.
  void updateActivePagePositions();

  /// Silently removes the shared settle channel.
  void cancelSettle();

  /// Returns whether the shared settle channel is active.
  bool isSettling() const;

  /// Starts settle animation toward target page index.
  void startSettleToIndex(int target_index);

  /// Snaps immediately to target page index.
  void snapToIndex(int target_index);

  /// Silently applies the selected target after a detached interval.
  void reconcileToTarget();

  /// Updates the transient target page and notifies subclasses on changes.
  void setTargetIndex(int target_index);

  /// Delivers a nearest-page change after updating the page positions.
  void notifyNearestIndexChanged(int old_index);

  /// Chooses gesture settle target from drag offset and optional fling speed.
  int resolveGestureSettleTarget(XDim velocity_x) const;

  /// Clamps and resists raw page position against host boundaries.
  float applyEdgeResistance(float raw_offset) const;

  std::vector<WidgetRef> pages_;
  std::vector<int8_t> page_to_slot_;
  std::array<std::unique_ptr<BlitCacheContainer>, kSlotCount> slot_wrappers_;
  std::array<ActiveSlot, kSlotCount> active_slots_;

  bool dragging_;
  bool reconcile_when_presented_;

  int recycled_page_count_ = 0;
  int settled_index_;
  int target_index_;
  // Keep motion relative to the settled index so a long logical page range
  // has the same fractional precision as a short one.
  float raw_drag_offset_;
  float page_offset_;
};

}  // namespace roo_windows
