#pragma once

#include "roo_windows/containers/horizontal_page_host.h"
#include "roo_windows/containers/scrollable_panel.h"
#include "roo_windows/core/transient_surface_host.h"
#include "roo_windows/core/widget.h"
#include "roo_windows/material3/button/button.h"
#include "roo_windows/material3/container.h"
#include "roo_windows/material3/date_picker/date_picker.h"
#include "roo_windows/material3/text_field/text_field.h"

namespace roo_windows::material3::internal {

/// Modes share one host, focus scope, and draft.
enum class DatePickerMode : uint8_t { kDays, kMonths, kYears, kInput };

/// Shared calendar surface, defined below the leaf controls.
class DatePickerPanel;

/// Owner-painted header with five keyboard/touch controls.
class DatePickerHeader final : public Widget {
 public:
  /// Header navigation controls in keyboard traversal order.
  enum class Control : uint8_t {
    kPrevious,
    kMonth,
    kYear,
    kNext,
    kToggleInput,
    kNone,
  };

  /// Borrows the session panel for header state and actions.
  DatePickerHeader(ApplicationContext& context, DatePickerPanel& panel);

  /// Reports whether this node participates in keyboard focus.
  bool isFocusable() const override { return true; }

  /// Keeps interaction feedback within the owner-painted controls.
  OverlayType getOverlayType() const override { return OVERLAY_CUSTOM; }

  /// Enables the core-owned click controller for the active control.
  bool isClickable() const override { return true; }

  /// Applies selection immediately while the shared visual feedback finishes.
  ClickActivationPolicy getClickActivationPolicy() const override {
    return ClickActivationPolicy::kImmediateContinueAnimation;
  }

  /// Limits shared press and click repainting to the active control.
  Rect getClickFeedbackBounds() const override;

  /// Starts shared feedback only over an enabled control.
  void onShowPress(XDim x, YDim y) override;

  /// Delivers the active control through the shared click settlement policy.
  void onClicked() override;

  /// Accepts tap gestures for arithmetic hit testing.
  bool supportsTap() const override { return true; }

  /// Activates the control at the widget-local touch position.
  void onSingleTapUp(XDim x, YDim y) override;

  /// Handles cursor movement and activation within the current mode.
  bool onKeyEvent(const KeyEvent& event) override;

  /// Paints final foreground and background through the shared clipper.
  void paint(PaintContext& ctx) const override;

  /// Returns a header-local hit rectangle for one of the five controls.
  Rect controlBounds(Control control) const;

  /// Returns the measured navigation style used by month and year labels.
  const TextStyle& navigationTextStyle() const;

  /// Returns a full or abbreviated standalone month name for this header.
  roo::string_view monthLabel(int month) const;

  /// Marks a navigation control as changed.
  void dirtyControl(Control control);

  /// Marks the draft headline as changed.
  void dirtyHeadline();

  /// Returns fixed target geometry without measuring children.
  Dimensions getSuggestedMinimumDimensions() const override;

 protected:
  Dimensions onMeasure(WidthSpec width, HeightSpec height) override;

  Rect getDirectPaintExclusionBounds() const override { return Rect(); }

 private:
  enum class NavigationStyle : uint8_t { kLarge, kMedium, kSmall };

  /// Shows the input title and mode toggle in a single row above the keyboard.
  bool compactInput() const;

  /// Returns the number of controls exposed by the current presentation.
  int controlCount() const;

  /// Returns the control under a header-local point, or Control::kNone.
  Control controlAt(XDim x, YDim y) const;

  DatePickerPanel& panel_;
  XDim month_width_ = 0;
  Control focused_control_ : 3;
  NavigationStyle navigation_style_ : 2;
  bool abbreviated_months_ : 1;
  mutable uint8_t dirty_parts_ = 0;
};

/// Arithmetic calendar/list cells, without child objects per cell.
class DatePickerBody final : public SurfaceWidget {
 public:
  /// Borrows the panel for arithmetic cell content and selection.
  DatePickerBody(ApplicationContext& context, DatePickerPanel& panel);

  /// Admits keyboard focus for the active grid or list.
  bool isFocusable() const override;

  /// Keeps interaction feedback within the owner-painted controls.
  OverlayType getOverlayType() const override { return OVERLAY_CUSTOM; }

  /// Enables the core-owned click controller for the active control.
  bool isClickable() const override { return true; }

  /// Lets real day taps settle before selecting or closing the calendar.
  ClickActivationPolicy getClickActivationPolicy() const override;

  /// Limits shared press and click repainting to the active control.
  Rect getClickFeedbackBounds() const override;

  /// Starts shared feedback only over an enabled control.
  void onShowPress(XDim x, YDim y) override;

  /// Delivers the active control through the shared click settlement policy.
  void onClicked() override;

  /// Accepts taps on the active body while month paging is at rest.
  bool supportsTap() const override;

  /// Activates the control at the widget-local touch position.
  void onSingleTapUp(XDim x, YDim y) override;

  /// Handles cursor movement and activation within the current mode.
  bool onKeyEvent(const KeyEvent& event) override;

  /// Stops residual scroll motion at a day-grid edge before drag arbitration.
  void onDown(XDim x, YDim y) override;

  /// Cancels pending tap feedback.
  void onCancel() override;

  /// Binds this grid to the month it displays until the host reuses it.
  void bindMonth(roo_time::CivilDay month);

  /// Returns the month represented by the grid.
  roo_time::CivilDay month() const;

  /// Applies a released day tap before an explicit confirmation action.
  void applyPendingDayTap();

  /// Paints final foreground and background through the shared clipper.
  void paint(PaintContext& ctx) const override;

  /// Resolves the enclosing picker surface color.
  Color background() const override;

  /// Returns fixed target geometry without measuring children.
  Dimensions getSuggestedMinimumDimensions() const override;

  /// Selects the draft/month cursor without changing scroll during layout.
  void resetCursor();

  /// Maps a cell index to content-local coordinates.
  Rect cellBounds(int index) const;

  /// Bounds work by the current mode and the final civil year.
  int cellCount() const;

  /// Scrolls the current keyboard cell into the viewport.
  void revealCursor();

 protected:
  Dimensions onMeasure(WidthSpec width, HeightSpec height) override;

 private:
  static constexpr int8_t kNoCell = -1;
  static constexpr int8_t kNoSelectionTransition = -2;

  /// Identifies a day tap delivered by the touch dispatcher.
  bool isDayTouch() const;

  /// Erases a departing selection transition before its retained state is
  /// reset.
  void onClickAnimationChanged(float previous_progress) override;

  /// Marks one valid cell without damaging the rest of the calendar.
  void dirtyCell(int index);

  /// Finds a selected day in the current month's grid, or -1 outside it.
  int selectedCell(roo_time::CivilDay day, roo_time::CivilDay month) const;

  /// Returns a cell for a body-local point, or -1 outside the selectable grid.
  int cellAt(XDim x, YDim y) const;

  /// Rejects adjacent-month dates and dates excluded by the session policy.
  bool cellEnabled(int index) const;

  /// Applies an enabled day or changes the month/year body selection.
  void activate(int index);
  DatePickerPanel& panel_;
  roo_time::CivilDay month_;
  int16_t cursor_ = 0;
  int8_t pressed_cell_ = kNoCell;
  // A completed paint snapshot collapses repeated edits without a cell bitmap.
  mutable roo_time::CivilDay painted_selection_;
  mutable int16_t painted_cursor_ = kNoCell;
  mutable bool painted_focused_ : 1;
  bool abbreviated_months_ : 1;
  // kNoCell means the month previously had no selected cell.
  int8_t transition_from_ = kNoSelectionTransition;
};

/// Scrolls one grid or list and resolves exposed pixels to the picker surface.
class DatePickerViewport final : public SimpleScrollablePanel {
 public:
  /// Borrows an owner-painted grid or list.
  DatePickerViewport(ApplicationContext& context, DatePickerBody& body)
      : SimpleScrollablePanel(context, WidgetRef(body), Direction::kBoth) {}

  /// Returns the arithmetic body displayed by this viewport.
  DatePickerBody& body() { return static_cast<DatePickerBody&>(*contents()); }
  const DatePickerBody& body() const {
    return static_cast<const DatePickerBody&>(*contents());
  }

  /// The picker reveals individual cursor cells without moving the entire
  /// grid when focus transfers to an incoming month.
  bool revealFocusedDescendant(Widget& descendant) override;

  /// Gives the horizontal origin at the edge facing the given page direction.
  XDim horizontalEdge(int direction) const;

  /// Reports whether a fresh gesture in that direction is at the scroll edge.
  bool atHorizontalEdge(int direction) const;
};

/// Hosts three reusable month views for one active calendar session.
class DatePickerCalendar final : public HorizontalPageHost {
 public:
  /// Borrows the panel's original viewport and owns two more grid/viewport
  /// pairs.
  DatePickerCalendar(ApplicationContext& context, DatePickerPanel& panel,
                     DatePickerViewport& original);

  /// Releases the host's borrows before the additional views are destroyed.
  ~DatePickerCalendar() override;

  /// Configures the page window around @p month.
  void bind(roo_time::CivilDay month);

  /// Shows @p month immediately as part of explicit calendar navigation.
  void jumpTo(roo_time::CivilDay month);

  /// Returns the viewport for the current settled month.
  DatePickerViewport& settledViewport();
  const DatePickerViewport& settledViewport() const;

  /// Returns the month nearest the viewport center.
  roo_time::CivilDay nearestMonth() const;

  /// Refreshes the focus cursor and selection damage of each bound grid.
  void updateSelection();

  using HorizontalPageHost::isPageInMotion;
  using HorizontalPageHost::resetToSettledPage;

 protected:
  Dimensions onMeasure(WidthSpec width, HeightSpec height) override;
  void onBindRecycledPage(Widget& page, int logical_index) override;
  bool canStartPageDrag(int direction) const override;
  int releasePageDelta(float offset_in_pages, XDim velocity_x) const override;
  void onDragStart(XDim x, YDim y) override;
  void onNearestIndexChanged(int old_index, int new_index) override;
  void onSettledIndexChanged(int old_index, int new_index) override;

 private:
  struct Page {
    Page(ApplicationContext& context, DatePickerPanel& panel)
        : body(context, panel), viewport(context, body) {}

    DatePickerBody body;
    DatePickerViewport viewport;
  };

  /// Converts a bound month index to child order within the current window.
  int childPosition(int index) const;

  DatePickerViewport& viewportAt(int position);
  const DatePickerViewport& viewportAt(int position) const;

  DatePickerPanel& panel_;
  DatePickerViewport& original_;
  Page second_;
  Page third_;
};

/// Surface with pinned chrome and one scrollable, owner-painted body.
class DatePickerPanel final : public Material3Container {
 public:
  /// Constructs fixed chrome and arithmetic body; numeric input stays lazy.
  DatePickerPanel(ApplicationContext& context, DatePickerSession& session);

  /// Detaches borrowed children before their member storage is destroyed.
  ~DatePickerPanel() override;

  /// Keeps internally controlled direct children on the single-scan path.
  bool mayHaveUnclippedChildren() const override { return false; }

  /// Uses the Material 3 high surface-container role.
  ColorToken containerRole() const override;

  /// Rounds floating panels and leaves full-screen corners square.
  BorderStyle getBorderStyle() const override;

  /// Reports whether this node participates in keyboard focus.
  bool isFocusable() const override { return false; }

  /// Focuses the active calendar body or numeric input on admission.
  Widget* preferredFocusChild() override;

  /// Returns the calendar or date input's preferred content size.
  Dimensions getSuggestedMinimumDimensions() const override;

  /// Returns the calendar footprint used to decide full-screen promotion.
  Dimensions calendarDimensions() const;

  /// Positions the current modal body in the window or above its keyboard.
  Rect modalBounds(const Rect& window) const;

  /// Returns the smallest viewport supported at the current theme density.
  Dimensions minimumViewportDimensions() const;

  /// Returns the active model borrowed by this panel.
  DatePickerSession& session() { return session_; }

  /// Returns the active model borrowed by this panel.
  const DatePickerSession& session() const { return session_; }

  /// Returns the currently visible body.
  DatePickerMode mode() const { return mode_; }

  /// Returns the first year of the bounded year page.
  int firstYear() const { return first_year_; }

  /// Retires another owner-painted control's feedback before a new gesture.
  void prepareInteraction(Widget& source);

  /// Dispatches previous, month, year, next or input-toggle activation.
  void activateHeader(DatePickerHeader::Control control);

  /// Changes body and restores the last valid draft when leaving numeric input.
  void setMode(DatePickerMode mode);

  /// Returns the draft shown in the headline and eligible for confirmation.
  roo_time::CivilDay visibleDraft() const;

  /// Returns the month and year shown in the header navigation labels.
  roo_time::CivilDay headerMonth() const;

  /// Updates an enabled draft date and accepts it in an anchored calendar.
  void selectDate(roo_time::CivilDay day);

  /// Displays another month without changing the draft.
  void selectMonth(int year, int month);

  /// Moves the displayed month while retaining the draft.
  void shiftDisplayedMonth(int delta);

  /// Lazily attaches the month pager before the calendar's first layout.
  void prepareCalendar();

  /// Returns the viewport and body used by the current mode.
  DatePickerViewport& viewport();
  DatePickerBody& body() { return viewport().body(); }

  /// Reports whether a calendar drag or settle is under way.
  bool isPaging() const;

  /// Cancels paging and touch feedback before explicit keyboard or mode
  /// changes.
  void resetPageMotion();

  /// Parses numeric input and updates validation plus confirmation eligibility.
  void inputChanged();

  /// Refreshes headline, confirmation state and body cursor.
  void updateSelection();

  /// Displays the calendar without the modal heading, toggle or actions.
  void setDocked(bool docked);

  /// Reports whether this panel is an anchored calendar.
  bool isDocked() const { return docked_; }

  /// Removes outer corner rounding for compact window-filling presentation.
  void setFullScreen(bool value) { full_screen_ = value; }

  /// Reveals a content-local target without reducing its touch size.
  void scrollTo(const Rect& cell);

  /// Returns the lazy input widget, or null before input is first requested.
  TextField* input() { return input_.get(); }

  /// @copydoc input()
  const TextField* input() const { return input_.get(); }

 protected:
  int getChildrenCount() const override { return input_ ? 5 : 4; }
  Widget& getChild(int index) override;
  const Widget& getChild(int index) const override;
  Dimensions onMeasure(WidthSpec width, HeightSpec height) override;
  void onLayout(bool changed, const Rect& rect) override;

 private:
  friend class DatePickerCalendar;

  DatePickerCalendar* activeCalendar() const;
  /// Resolves placement of a hosted modal after its body or keyboard changes.
  Rect resolveLayoutBounds(const Rect& offered) const;

  Widget& bodyHost();
  void parkCalendar();
  void displayMonth(roo_time::CivilDay month);
  void invalidateMonthLabels(roo_time::CivilDay previous,
                             roo_time::CivilDay next);

  /// Fixed Cancel or OK action borrowing the active panel.
  class Action final : public Button {
   public:
    /// Binds one fixed terminal action to the active panel.
    Action(ApplicationContext& context, DatePickerPanel& panel, bool confirm);

    /// Uses the calendar's density for internal action spacing.
    Padding getPadding() const override;

    /// Retires calendar feedback before starting the action's shared press.
    void onShowPress(XDim x, YDim y) override;

    /// Lets footer actions follow a day selection without waiting for its
    /// ripple.
    void onSingleTapUp(XDim x, YDim y) override;

    /// Confirms an enabled draft or dismisses without committing.
    void onClicked() override;

   private:
    DatePickerPanel& panel_;
    bool confirm_;
  };

  /// Lazy numeric editor sharing the panel draft and validation.
  class Input final : public TextField {
   public:
    /// Uses the shared codec hint and reports edits to the active panel.
    Input(ApplicationContext& context, DatePickerPanel& panel);

    /// Keeps numeric-input spacing aligned with the calendar density policy.
    DensityOverride densityOverride() const override;

   protected:
    void onTextChanged() override { panel_.inputChanged(); }

   private:
    DatePickerPanel& panel_;
  };

  DatePickerSession& session_;
  DatePickerHeader header_;
  DatePickerBody body_;
  DatePickerViewport viewport_;
  Action cancel_;
  Action confirm_;
  std::unique_ptr<Input> input_;
  std::unique_ptr<DatePickerCalendar> calendar_;
  DatePickerMode mode_ = DatePickerMode::kDays;
  int16_t first_year_ = kFirstCivilYear;
  bool full_screen_ : 1;
  bool docked_ : 1;
  bool syncing_input_ : 1;
  bool input_valid_ : 1;
  bool reveal_pending_ : 1;
  bool focus_pending_ : 1;
};

/// Active-only state. Destruction explicitly cancels before scope/panel
/// teardown.
class DatePickerSession final : public TransientPresentationRegistration {
 private:
  ModalDatePicker& owner_;
  FocusScope scope_;

 public:
  /// Seeds the draft and visible month from closed presenter configuration.
  explicit DatePickerSession(ModalDatePicker& owner);

  /// Silently cancels the registration before destroying scope and panel.
  ~DatePickerSession() override;

  /// Resolves anchored/centered/compact placement and admits one hosted root.
  PresentationStartResult show(Task& task, const Rect* anchor);

  /// Combines civil validity, bounds and the application filter.
  bool enabled(roo_time::CivilDay day) const;

  /// Finishes with an action only if the current draft remains enabled.
  void accept();

  /// Borrows the presenter locale table.
  const DatePickerStrings& strings() const {
    return owner_.datePickerStrings();
  }

  /// Borrows the presenter calendar names and regional week conventions.
  const roo_locale::CalendarLocale& locale() const {
    return owner_.calendarLocale();
  }

  /// Converts the locale weekday index at the civil-date arithmetic boundary.
  roo_time::DayOfWeek firstWeekday() const {
    return static_cast<roo_time::DayOfWeek>(locale().first_weekday);
  }

  /// Borrows the presenter numeric codec.
  const DateTextCodec& codec() const { return owner_.dateTextCodec(); }

  /// Returns the configured calendar fitting policy without retaining a copy.
  bool shrinkToFit() const { return owner_.shrinkToFit(); }

  /// Resolves the presenter policy without retaining a copied theme or density.
  Density density() const {
    return owner_.densityOverride().resolve(
        panel.theme().material3Theme().density);
  }

  /// Returns the explicitly configured today marker.
  roo_time::CivilDay today() const { return owner_.today_; }

  /// Last valid uncommitted selection, retained through incomplete edits.
  roo_time::CivilDay draft;

  /// First day of the visible month, independent of the committed value.
  roo_time::CivilDay month;

  /// Presenter-specific reason retained until terminal delivery.
  DatePickerDismissReason dismiss_reason =
      DatePickerDismissReason::kProgrammatic;

  /// Presentation-only widget storage owned by this registration.
  DatePickerPanel panel;

 protected:
  void detachPresentation(PresentationFinishReason) override {}
  void onFinished(PresentationFinishReason reason) override;
  BackResult onBackRequested(BackSource source) override;
};
}  // namespace roo_windows::material3::internal
