#include "roo_windows/core/gesture_detector.h"

#include <algorithm>

namespace roo_windows {
namespace {

// Uses the still-attached physical parent chain during pre-detach cleanup.
bool IsInSubtree(const Widget& candidate, const Widget& subtree) {
  for (const Widget* current = &candidate; current != nullptr;
       current = current->parent()) {
    if (current == &subtree) return true;
  }
  return false;
}

}  // namespace

bool GestureDetector::tick() {
  const uint32_t now_us = static_cast<uint32_t>(micros());
  TouchSensor::Event events[TouchSensor::kQueueCapacity];
  int event_count = sensor_.drain(events, TouchSensor::kQueueCapacity);
  for (int i = 0; i < event_count; ++i) {
    const TouchSensor::Event& event = events[i];
    dispatchTimeouts(static_cast<uint32_t>(event.when_us), false);
    if (event.type == TouchSensor::Event::DOWN) {
      if (is_down_) cancel();
      is_down_ = true;
      phase_ = Phase::kPressTracking;
      initial_down_ = latest_ = TouchPoint(event.x, event.y, event.when_us);
      velocity_x_ = velocity_y_ = 0;
      last_velocity_update_us_ = event.when_us;
      touch_target_path_.clear();
      root_.fillTouchTargetPath(event.x, event.y, touch_target_path_);
      selectRoles();
      moved_outside_tap_region_ = false;
      drag_just_claimed_ = false;
      if (long_press_target_ != nullptr) {
        long_press_event_.schedule(event.when_us + kLongPressTimeoutUs);
      }
      if (tap_target_ != nullptr) {
        uint32_t show_delay = tap_target_->parent() != nullptr &&
                                      tap_target_->parent()->isScrollable()
                                  ? kShowPressTimeoutUs
                                  : 0;
        show_press_event_.schedule(event.when_us + show_delay);
      }
      beginRole(tap_target_);
      if (long_press_target_ != tap_target_) beginRole(long_press_target_);
      if (drag_target_ != tap_target_ && drag_target_ != long_press_target_) {
        beginRole(drag_target_);
      }
    } else if (event.type == TouchSensor::Event::UP) {
      is_down_ = false;
      latest_ = TouchPoint(event.x, event.y, event.when_us);
      velocity_x_ = event.velocity_x;
      velocity_y_ = event.velocity_y;
      dispatch(TouchEvent::UP);
      clearStream();
    } else if (is_down_) {
      delta_x_ = event.x - latest_.x();
      delta_y_ = event.y - latest_.y();
      velocity_x_ = event.velocity_x;
      velocity_y_ = event.velocity_y;
      last_velocity_update_us_ = event.when_us;
      latest_ = TouchPoint(event.x, event.y, event.when_us);
      if (delta_x_ != 0 || delta_y_ != 0) {
        dispatch(TouchEvent::MOVE);
      }
    }
  }

  dispatchTimeouts(now_us, true);
  return is_down_;
}

const GestureDetector::ScheduledEvent* GestureDetector::nextTimeoutEvent()
    const {
  const ScheduledEvent* next = nullptr;
  if (tap_target_ != nullptr && show_press_event_.isScheduled()) {
    next = &show_press_event_;
  }
  if (long_press_target_ != nullptr && long_press_event_.isScheduled() &&
      (next == nullptr ||
       static_cast<int32_t>(long_press_event_.when() - next->when()) < 0)) {
    next = &long_press_event_;
  }
  return next;
}

roo_time::Uptime GestureDetector::nextTimeoutDeadline() const {
  const ScheduledEvent* next = nextTimeoutEvent();
  if (next == nullptr) return roo_time::Uptime::Max();
  roo_time::Uptime now = roo_time::Uptime::Now();
  int32_t remaining = static_cast<int32_t>(
      next->when() - static_cast<uint32_t>(now.inMicros()));
  return remaining <= 0 ? now : now + roo_time::Micros(remaining);
}

void GestureDetector::dispatchTimeouts(uint32_t when, bool inclusive) {
  // A press has at most two actionable timers: show-press and long-press.
  // Each is cleared before its callback, so two iterations can deliver both
  // when dispatch is late. The retained tap_event_ record is not scheduled or
  // selected by nextTimeoutEvent(), so it does not add a third transition.
  // Recheck after each callback because it can cancel the stream or detach a
  // remaining target. The fixed cap also bounds work if a callback reenters
  // the detector and starts another stream; any remaining due timer is exposed
  // by nextTimeoutDeadline() for a later dispatch.
  for (int i = 0; i < 2; ++i) {
    const ScheduledEvent* next = nextTimeoutEvent();
    if (next == nullptr) return;
    int32_t elapsed = static_cast<int32_t>(when - next->when());
    if (elapsed < 0 || (elapsed == 0 && !inclusive)) return;
    if (next == &show_press_event_) {
      Widget* target = tap_target_;
      XDim dx;
      YDim dy;
      target->getAbsoluteOffset(dx, dy);
      show_press_event_.clear();
      target->onShowPress(latest_.x() - dx, latest_.y() - dy);
    } else {
      Widget* target = long_press_target_;
      XDim dx;
      YDim dy;
      target->getAbsoluteOffset(dx, dy);
      long_press_event_.clear();
      phase_ = Phase::kLongPress;
      cancelRolesExcept(target);
      if (long_press_target_ == target && phase_ == Phase::kLongPress) {
        target->onLongPress(latest_.x() - dx, latest_.y() - dy);
      }
    }
  }
}

bool GestureDetector::dispatch(TouchEvent::Type type) {
  if (type == TouchEvent::MOVE && phase_ == Phase::kLongPress) {
    Widget* target = long_press_target_;
    if (target == nullptr) return false;
    XDim x;
    YDim y;
    target->getAbsoluteOffset(x, y);
    target->onLongPressMove(latest_.x() - x, latest_.y() - y);
    // The callback can cancel or detach its target; do not dereference it
    // again.
    return true;
  }
  if (type == TouchEvent::MOVE && phase_ == Phase::kDragOwned) {
    return dispatchOwnedMove();
  }
  if (type == TouchEvent::UP && phase_ == Phase::kDragOwned) {
    return finishOwnedDrag();
  }

  if (type == TouchEvent::UP && phase_ == Phase::kLongPress) {
    Widget* target = long_press_target_;
    if (target == nullptr) return false;
    XDim x;
    YDim y;
    target->getAbsoluteOffset(x, y);
    target->onLongPressFinished(latest_.x() - x, latest_.y() - y);
    cancelRolesExcept(target);
    return true;
  }

  if (type == TouchEvent::UP && phase_ == Phase::kPressTracking) {
    Widget* target = tap_target_;
    if (target == nullptr || moved_outside_tap_region_) {
      cancelRolesExcept(nullptr);
      return false;
    }
    XDim x;
    YDim y;
    target->getAbsoluteOffset(x, y);
    if (!target->getSloppyTouchBounds().contains(latest_.x() - x,
                                                 latest_.y() - y)) {
      cancelRolesExcept(nullptr);
      return false;
    }
    target->onSingleTapUp(latest_.x() - x, latest_.y() - y);
    cancelRolesExcept(target);
    return true;
  }

  // Interception is available only before a drag has an owner.
  if (type == TouchEvent::MOVE && phase_ == Phase::kPressTracking &&
      touch_target_path_.size() > 1) {
    for (size_t i = 0; i < touch_target_path_.size() - 1; ++i) {
      if (offerIntercept((Panel*)touch_target_path_[i], type)) {
        return claimDrag(touch_target_path_[i]);
      }
    }
  }

  if (type == TouchEvent::MOVE && phase_ == Phase::kPressTracking) {
    return arbitrateDrag();
  }

  return false;
}

bool GestureDetector::arbitrateDrag() {
  int16_t total_dx = latest_.x() - initial_down_.x();
  int16_t total_dy = latest_.y() - initial_down_.y();
  int32_t dist_square = total_dx * total_dx + total_dy * total_dy;
  if (dist_square <= kTouchSlopSquare) return true;

  while (drag_target_ != nullptr) {
    XDim x;
    YDim y;
    drag_target_->getAbsoluteOffset(x, y);
    DragClaim claim = drag_target_->onDragClaim(
        latest_.x() - x, latest_.y() - y, total_dx, total_dy);
    if (claim == DragClaim::kAccept) return claimDrag(drag_target_);
    if (claim == DragClaim::kDefer) return true;
    drag_target_ = previousDragCandidate(drag_target_);
  }
  moved_outside_tap_region_ = true;
  cancelEvents();
  cancelRolesExcept(nullptr);
  return false;
}

bool GestureDetector::claimDrag(Widget* target) {
  drag_target_ = target;
  phase_ = Phase::kDragOwned;
  moved_outside_tap_region_ = true;
  drag_just_claimed_ = true;
  cancelEvents();
  cancelRolesExcept(target);
  XDim x;
  YDim y;
  target->getAbsoluteOffset(x, y);
  target->onDragStart(latest_.x() - x, latest_.y() - y);
  return dispatchOwnedMove();
}

bool GestureDetector::dispatchOwnedMove() {
  if (drag_target_ == nullptr) return false;
  XDim x;
  YDim y;
  drag_target_->getAbsoluteOffset(x, y);
  // The first dispatch uses total displacement, so arbitration/defer does not
  // discard motion. Subsequent dispatches use the incremental sample delta.
  XDim dx = drag_just_claimed_ ? latest_.x() - initial_down_.x() : delta_x_;
  YDim dy = drag_just_claimed_ ? latest_.y() - initial_down_.y() : delta_y_;
  drag_just_claimed_ = false;
  drag_target_->onDrag(latest_.x() - x, latest_.y() - y, dx, dy);
  return true;
}

bool GestureDetector::finishOwnedDrag() {
  if (drag_target_ == nullptr) return false;
  XDim x;
  YDim y;
  drag_target_->getAbsoluteOffset(x, y);
  Widget* owner = drag_target_;
  owner->onDragFinished(latest_.x() - x, latest_.y() - y);
  XDim vx = velocity_x_;
  YDim vy = velocity_y_;
  if (drag_target_ == owner && owner->supportsFling() &&
      qualifiesForFling(vx, vy)) {
    owner->onFling(latest_.x() - x, latest_.y() - y, vx, vy);
  }
  phase_ = Phase::kIdle;
  return true;
}

bool GestureDetector::willFling(const Widget& owner) const {
  if (phase_ != Phase::kDragOwned || is_down_ || drag_target_ != &owner ||
      !owner.supportsFling()) {
    return false;
  }
  XDim vx = velocity_x_;
  YDim vy = velocity_y_;
  return qualifiesForFling(vx, vy);
}

bool GestureDetector::qualifiesForFling(XDim& vx, YDim& vy) const {
  int32_t abs_vx = vx < 0 ? -static_cast<int32_t>(vx) : vx;
  int32_t abs_vy = vy < 0 ? -static_cast<int32_t>(vy) : vy;
  switch (drag_target_->dragAxis()) {
    case DragAxis::kNone:
      return false;
    case DragAxis::kHorizontal:
      vy = 0;
      return abs_vx * abs_vx > kMinFlingVelocitySquare;
    case DragAxis::kVertical:
      vx = 0;
      return abs_vy * abs_vy > kMinFlingVelocitySquare;
    case DragAxis::kBoth:
      return abs_vx * abs_vx + abs_vy * abs_vy > kMinFlingVelocitySquare;
  }
  return false;
}

Widget* GestureDetector::previousTouchTarget(Widget* target) const {
  for (size_t i = 1; i < touch_target_path_.size(); ++i) {
    if (touch_target_path_[i] == target) return touch_target_path_[i - 1];
  }
  return nullptr;
}

Widget* GestureDetector::previousDragCandidate(Widget* target) const {
  Widget* previous = previousTouchTarget(target);
  while (previous != nullptr && previous->dragAxis() == DragAxis::kNone) {
    previous = previousTouchTarget(previous);
  }
  return previous;
}

void GestureDetector::selectRoles() {
  tap_target_ = nullptr;
  long_press_target_ = nullptr;
  drag_target_ = nullptr;
  for (auto it = touch_target_path_.rbegin(); it != touch_target_path_.rend();
       ++it) {
    Widget* widget = *it;
    if (tap_target_ == nullptr && widget->supportsTap()) tap_target_ = widget;
    if (long_press_target_ == nullptr && widget->supportsLongPress()) {
      long_press_target_ = widget;
    }
    if (drag_target_ == nullptr && widget->dragAxis() != DragAxis::kNone) {
      drag_target_ = widget;
    }
  }
}

void GestureDetector::beginRole(Widget* target) {
  if (target == nullptr) return;
  XDim dx;
  YDim dy;
  target->getAbsoluteOffset(dx, dy);
  target->onDown(latest_.x() - dx, latest_.y() - dy);
}

void GestureDetector::cancelRolesExcept(Widget* except) {
  // Roles may intentionally point at the same widget. Clear each pointer as
  // it is considered so one started role gets no duplicate onCancel().
  Widget* roles[] = {tap_target_, long_press_target_, drag_target_};
  for (Widget* role : roles) {
    if (role == nullptr || role == except) continue;
    bool already_canceled = false;
    for (Widget* earlier : roles) {
      if (earlier == role) break;
      if (earlier == nullptr || earlier == except) continue;
      already_canceled = true;
      break;
    }
    if (!already_canceled) role->onCancel();
  }
  if (tap_target_ != except) tap_target_ = nullptr;
  if (long_press_target_ != except) long_press_target_ = nullptr;
  if (drag_target_ != except) drag_target_ = nullptr;
}

void GestureDetector::clearStream() {
  cancelEvents();
  touch_target_path_.clear();
  tap_target_ = long_press_target_ = drag_target_ = nullptr;
  drag_just_claimed_ = false;
  phase_ = Phase::kIdle;
}

void GestureDetector::cancel() {
  if (phase_ == Phase::kIdle) return;
  cancelEvents();
  cancelRolesExcept(nullptr);
  is_down_ = false;
  clearStream();
}

void GestureDetector::cancelForDisplayCoverage() {
  if (phase_ == Phase::kIdle) return;
  if (!is_down_) {
    // A host opened synchronously from terminal UP. That role already
    // completed successfully and must not receive onCancel() as well.
    clearStream();
    return;
  }
  cancel();
}

void GestureDetector::cancelTargetsInSubtree(Widget& subtree) {
  Widget** roles[] = {&tap_target_, &long_press_target_, &drag_target_};
  Widget* canceled[3] = {};
  int canceled_count = 0;
  bool terminal_dispatch = !is_down_;
  // Remove structural references before invoking callbacks that may mutate
  // or destroy the departing presenter subtree.
  touch_target_path_.erase(
      std::remove_if(
          touch_target_path_.begin(), touch_target_path_.end(),
          [&subtree](Widget* target) { return IsInSubtree(*target, subtree); }),
      touch_target_path_.end());
  for (Widget** role : roles) {
    if (*role == nullptr || !IsInSubtree(**role, subtree)) continue;
    bool already_canceled = false;
    for (int i = 0; i < canceled_count; ++i) {
      if (canceled[i] == *role) already_canceled = true;
    }
    if (!already_canceled) canceled[canceled_count++] = *role;
    *role = nullptr;
  }
  if (canceled_count > 0) {
    cancelEvents();
    if (phase_ != Phase::kIdle) phase_ = Phase::kPressTracking;
    // Detachment from a successful terminal callback removes retained
    // addresses but must not contradict that completion with onCancel().
    if (!terminal_dispatch) {
      for (int i = 0; i < canceled_count; ++i) canceled[i]->onCancel();
    }
  }
}

bool GestureDetector::offerIntercept(Panel* target, TouchEvent::Type type) {
  if (!target->isVisible()) {
    return false;
  }
  XDim dx;
  YDim dy;
  target->getAbsoluteOffset(dx, dy);
  return target->onInterceptTouchEvent(
      TouchEvent(type, latest_.x() - dx, latest_.y() - dy));
}

}  // namespace roo_windows
