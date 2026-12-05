#pragma once

#include <Arduino.h>
#include <inttypes.h>

#include <iostream>

#include "roo_windows/core/panel.h"
#include "roo_windows/core/touch_sensor.h"
#include "roo_windows/core/widget.h"

namespace roo_windows {

static constexpr unsigned int kShowPressTimeoutUs = 100000;
static constexpr unsigned int kTapTimeoutUs = 300000;
static constexpr unsigned int kLongPressTimeoutUs = 300000;

static constexpr unsigned long kClickDelayUs = 1000;

static constexpr int16_t kTouchSlop = 12;

static constexpr int32_t kTouchSlopSquare = kTouchSlop * kTouchSlop;

// 50 pixels per second.
static constexpr int32_t kMinFlingVelocitySquare = 50 * 50;

static constexpr int16_t kMaxFlingVelocity = 8000;  // Pixels per second.

/// Translates raw touch samples into widget gesture callbacks.
///
/// Drains the bound `TouchSensor`, tracks one in-flight gesture at a time, and
/// builds a callback-free hit path, selects gesture roles, and dispatches the
/// owned drag lifecycle callbacks. Also runs the scheduled show-press / tap /
/// long-press timers.
class GestureDetector {
 private:
  enum class Phase : uint8_t { kIdle, kPressTracking, kDragOwned, kLongPress };

 public:
  /// Binds the detector to a root widget tree and a touch input source.
  GestureDetector(Widget& root, TouchSensor& sensor)
      : root_(root),
        sensor_(sensor),
        is_down_(false),
        moved_outside_tap_region_(false),
        drag_just_claimed_(false),
        phase_(Phase::kIdle),
        tap_target_(nullptr),
        long_press_target_(nullptr),
        drag_target_(nullptr) {}

  /// Drains pending touch events, fires due timers, and dispatches gestures.
  /// Input wins ties with timer deadlines. Returns whether touch remains down.
  bool tick();

  /// Returns the earliest pending gesture transition, or Uptime::Max().
  /// Due transitions map to now; source timestamps use 32-bit wrap ordering.
  roo_time::Uptime nextTimeoutDeadline() const;

  /// Aborts the active input stream. This is used when touch input is lost or
  /// superseded and gives each started role one cancellation notification.
  void cancel();

  /// Quiesces a stream before display-wide transient coverage begins.
  ///
  /// A retained non-terminal stream is canceled. A surface opened from its
  /// own successful terminal callback clears that completed stream without
  /// delivering a contradictory cancellation to the same target.
  void cancelForDisplayCoverage();

  /// Cancels retained roles and removes hit-path entries inside `subtree`.
  ///
  /// Call this while the subtree still has its parent chain, immediately
  /// before structural detachment.
  void cancelTargetsInSubtree(Widget& subtree);

  /// Returns the total X movement since the initial touch-down sample.
  int16_t xTotalMoveDelta() const { return latest_.x() - initial_down_.x(); }

  /// Returns the total Y movement since the initial touch-down sample.
  int16_t yTotalMoveDelta() const { return latest_.y() - initial_down_.y(); }

  /// Returns the widget currently receiving gesture callbacks, or nullptr
  /// when no gesture is in flight.
  const Widget* currentGestureTarget() const {
    return phase_ == Phase::kDragOwned
               ? drag_target_
               : (tap_target_ != nullptr ? tap_target_ : long_press_target_);
  }

  /// Returns the deepest widget eligible for taps in the current stream.
  const Widget* tapTarget() const { return tap_target_; }

  /// Returns the deepest widget eligible for long press in the current stream.
  const Widget* longPressTarget() const { return long_press_target_; }

  /// Returns the deepest eligible drag candidate, or the current drag owner.
  const Widget* dragTarget() const { return drag_target_; }

  /// Returns true while a touch is currently pressed down.
  bool isTouchDown() const { return is_down_; }

  /// Reports whether the owned release will deliver onFling() after
  /// onDragFinished(). An owner can defer its release decision to that
  /// callback.
  bool willFling(const Widget& owner) const;

 private:
  class ScheduledEvent {
   public:
    ScheduledEvent() : scheduled_(false), when_(0) {}

    void schedule(uint32_t when) {
      scheduled_ = true;
      when_ = when;
    }

    void clear() { scheduled_ = false; }

    bool isScheduled() const { return scheduled_; }
    uint32_t when() const { return when_; }

   private:
    boolean scheduled_;
    uint32_t when_;
  };

  // Selects the earliest timer with a live gesture role.
  const ScheduledEvent* nextTimeoutEvent() const;

  // Fires transitions before a source timestamp, optionally including ties.
  void dispatchTimeouts(uint32_t when, bool inclusive);

  bool dispatch(TouchEvent::Type type);
  bool arbitrateDrag();
  bool dispatchOwnedMove();
  bool claimDrag(Widget* target);
  bool finishOwnedDrag();
  bool qualifiesForFling(XDim& vx, YDim& vy) const;
  bool offerIntercept(Panel* target, TouchEvent::Type type);
  Widget* previousTouchTarget(Widget* target) const;
  Widget* previousDragCandidate(Widget* target) const;
  void selectRoles();
  void beginRole(Widget* target);
  void cancelRolesExcept(Widget* except);
  void clearStream();

  void cancelEvents() {
    show_press_event_.clear();
    tap_event_.clear();
    long_press_event_.clear();
  }

  Widget& root_;
  TouchSensor& sensor_;

  bool is_down_;
  bool moved_outside_tap_region_;
  bool drag_just_claimed_;
  Phase phase_;

  std::vector<Widget*> touch_target_path_;
  Widget* tap_target_;
  Widget* long_press_target_;
  Widget* drag_target_;

  TouchPoint initial_down_;
  TouchPoint latest_;
  int16_t delta_x_;
  int16_t delta_y_;
  int16_t velocity_x_;
  int16_t velocity_y_;
  unsigned long last_velocity_update_us_;

  ScheduledEvent show_press_event_;
  ScheduledEvent tap_event_;
  ScheduledEvent long_press_event_;
};

}  // namespace roo_windows
