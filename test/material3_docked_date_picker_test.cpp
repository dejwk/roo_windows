#include <memory>

#include "gtest/gtest.h"
#include "roo_display.h"
#include "roo_display/core/offscreen.h"
#include "roo_windows/core/application.h"
#include "roo_windows/core/environment.h"
#include "roo_windows/core/panel.h"
#include "roo_windows/core/task.h"
#include "roo_windows/material3/date_picker/date_picker_internal.h"
#include "roo_windows/material3/date_picker/docked_date_picker_field.h"

namespace roo_windows::material3 {
namespace {
using HeaderControl = internal::DatePickerHeader::Control;

using roo_time::CivilDay;
class TestPanel : public Panel {
 public:
  using Panel::add;
  using Panel::Panel;
  using Panel::removeLast;
};
class Field : public DockedDatePickerField {
 public:
  using DockedDatePickerField::DockedDatePickerField;
  int accepted = 0;
  int dismissed = 0;

 protected:
  void onAccepted(CivilDay) override {
    EXPECT_FALSE(isPickerOpen());
    ++accepted;
  }
  void onDismissed(DatePickerDismissReason) override { ++dismissed; }
};
template <int Width, int Height>
class DockedDatePickerTestSized : public testing::Test {
 protected:
  DockedDatePickerTestSized()
      : device_(Width, Height, raster_, roo_display::Argb4444()),
        display_(device_),
        environment_(scheduler_),
        app_(&environment_, display_),
        content_(app_.context()),
        owner_(app_.addTaskFullScreen(content_)) {
    auto field = std::make_unique<Field>(app_.context(), "Maintenance date");
    field_ = field.get();
    field_->setDate(CivilDay::FromYmd(2024, 2, 29));
    content_.add(WidgetRef(std::move(field)), Rect(32, 16, Width - 32, 71));
  }
  internal::DatePickerPanel& panel() {
    return *static_cast<internal::DatePickerPanel*>(owner_.focus().scopeRoot());
  }
  /// Taps an in-month day via the same release path as touch input.
  void tapDay(CivilDay day) {
    const internal::DatePickerSession& session = panel().session();
    ASSERT_EQ(session.month, internal::MonthStart(day));
    const int start =
        (7 + session.month.dayOfWeek() - session.firstWeekday()) % 7;
    internal::DatePickerBody& body = panel().body();
    const Rect cell = body.cellBounds(start + day.day() - 1);
    body.onSingleTapUp(cell.xMin() + cell.width() / 2,
                       cell.yMin() + cell.height() / 2);
  }
  roo::byte raster_[Width * Height * 2] = {};
  roo_display::OffscreenDevice<roo_display::Argb4444> device_;
  roo_display::Display display_;
  roo_scheduler::SchedulingService scheduler_;
  Environment environment_;
  Application app_;
  TestPanel content_;
  Task& owner_;
  Field* field_;
};

using DockedDatePickerTest = DockedDatePickerTestSized<480, 640>;
using CompactDockedDatePickerTest = DockedDatePickerTestSized<240, 320>;

// Verifies the default fitting policy and opt-out reach the active presenter.
TEST_F(DockedDatePickerTest, CalendarFittingPolicy) {
  EXPECT_TRUE(field_->shrinkToFit());
  app_.refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_TRUE(panel().session().shrinkToFit());
  field_->dismissPicker();
  field_->setShrinkToFit(false);
  EXPECT_FALSE(field_->shrinkToFit());
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_FALSE(panel().session().shrinkToFit());
}

// Verifies the calendar override does not pin the source text field's density,
// and clearing restores inheritance for the next calendar session.
TEST_F(DockedDatePickerTest, CalendarDensityIsSeparateFromFieldDensity) {
  EXPECT_TRUE(field_->calendarDensityOverride().isInherited());
  field_->setCalendarDensity(Density::kMinus5);
  EXPECT_FALSE(field_->calendarDensityOverride().isInherited());
  EXPECT_TRUE(field_->densityOverride().isInherited());
  app_.refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_EQ(Density::kMinus5, panel().session().density());
  field_->dismissPicker();
  field_->clearCalendarDensityOverride();
  EXPECT_TRUE(field_->calendarDensityOverride().isInherited());
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_EQ(Density::kDefault, panel().session().density());
}

// Verifies tab traversal leaves the field editable and a text-area tap starts
// editing with the normal date validation and commit path.
TEST_F(DockedDatePickerTest, FocusAndTextActivationLeaveCalendarClosed) {
  app_.refresh();
  ASSERT_TRUE(owner_.focus().moveFocus(*owner_.focus().scopeRoot(), false));
  ASSERT_EQ(field_, owner_.focus().focused());
  scheduler_.executeEligibleTasks(10);
  EXPECT_FALSE(field_->isPickerOpen());

  field_->onSingleTapUp(Scaled(24), Scaled(28));
  ASSERT_TRUE(field_->isEdited());
  EXPECT_FALSE(field_->isPickerOpen());
  const CivilDay chosen = CivilDay::FromYmd(2024, 3, 5);
  char text[64];
  DefaultDateTextCodec().format(chosen, text, sizeof(text));
  field_->setText(text);
  owner_.textFieldEditor().enter();
  EXPECT_EQ(chosen, field_->date());
  EXPECT_EQ(1, field_->accepted);
}

// Verifies the trailing affordance exclusively opens the calendar and Back
// restores the field's focus without opening it again.
TEST_F(DockedDatePickerTest, CalendarAffordanceOpensAndRestoresFocus) {
  app_.refresh();
  field_->onSingleTapUp(field_->width() - Scaled(24), Scaled(28));
  ASSERT_TRUE(field_->isPickerOpen());
  ASSERT_TRUE(panel().isDocked());
  EXPECT_NE(field_, owner_.focus().focused());
  EXPECT_FALSE(field_->isEdited());
  EXPECT_EQ(Visibility::kGone,
            static_cast<Widget&>(panel()).focusChildAt(2)->visibility());
  EXPECT_EQ(Visibility::kGone,
            static_cast<Widget&>(panel()).focusChildAt(3)->visibility());
  panel().activateHeader(HeaderControl::kToggleInput);
  EXPECT_EQ(internal::DatePickerMode::kDays, panel().mode());
  EXPECT_EQ(nullptr, panel().input());
  EXPECT_EQ(BackResult::kHandled, owner_.requestBack(BackSource::kEscapeKey));
  EXPECT_EQ(field_, owner_.focus().focused());
  EXPECT_FALSE(field_->isPickerOpen());
}

// Verifies browsing and canceling preserves the previous field text and date.
TEST_F(DockedDatePickerTest, CancelPreservesUnconfirmedText) {
  app_.refresh();
  field_->setText("incomplete");
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  panel().selectMonth(2024, 3);
  field_->dismissPicker();
  EXPECT_EQ("incomplete", field_->text());
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 29), field_->date());
  EXPECT_EQ(1, field_->dismissed);
}

// Verifies a day tap accepts the date after detachment, even when reselecting
// the existing date. Disabled days leave the calendar open.
TEST_F(DockedDatePickerTest, TappingDayCommitsWithoutFooter) {
  field_->setBounds({CivilDay::FromYmd(2024, 2, 15), CivilDay::Invalid()});
  app_.refresh();
  for (const CivilDay selected :
       {CivilDay::FromYmd(2024, 2, 29), CivilDay::FromYmd(2024, 2, 15)}) {
    ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
    app_.refresh();
    tapDay(CivilDay::FromYmd(2024, 2, 14));
    app_.refresh();
    ASSERT_TRUE(field_->isPickerOpen());
    tapDay(selected);
    app_.refresh();
    EXPECT_FALSE(field_->isPickerOpen());
    EXPECT_EQ(selected, field_->date());
    CivilDay parsed;
    EXPECT_EQ(roo_time::TextStatus::kOk,
              DefaultDateTextCodec().parse(field_->text(), parsed).status);
    EXPECT_EQ(selected, parsed);
  }
  EXPECT_EQ(2, field_->accepted);
}

// Verifies Alt+Down opens the calendar from the keyboard.
TEST_F(DockedDatePickerTest, AltDownOpensCalendar) {
  app_.refresh();
  ASSERT_TRUE(field_->requestFocus());
  EXPECT_TRUE(field_->onKeyEvent(
      {KeyPhase::kDown, KeyCode::kDown, kKeyModifierAlt, 0}));
  EXPECT_TRUE(field_->isPickerOpen());
  EXPECT_FALSE(field_->isEdited());
}

// Verifies an anchor without room on any side uses the modal calendar.
TEST_F(DockedDatePickerTest, CalendarAvoidsCoveringAnchor) {
  app_.refresh();
  field_->layout(Rect(32, 278, 448, 333));
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_FALSE(panel().isDocked());
  EXPECT_EQ(640, panel().height());
}

// Verifies compact promotion keeps confirmation and numeric mode available.
TEST_F(CompactDockedDatePickerTest, PromotedCalendarRequiresConfirmation) {
  app_.refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  app_.refresh();
  ASSERT_FALSE(panel().isDocked());
  EXPECT_EQ(Visibility::kVisible,
            static_cast<Widget&>(panel()).focusChildAt(3)->visibility());
  const CivilDay selected = CivilDay::FromYmd(2024, 2, 15);
  tapDay(selected);
  app_.refresh();
  ASSERT_TRUE(field_->isPickerOpen());
  EXPECT_EQ(CivilDay::FromYmd(2024, 2, 29), field_->date());
  panel().activateHeader(HeaderControl::kToggleInput);
  ASSERT_NE(nullptr, panel().input());
  EXPECT_EQ(selected, panel().visibleDraft());
  panel().session().accept();
  app_.refresh();
  EXPECT_FALSE(field_->isPickerOpen());
  EXPECT_EQ(selected, field_->date());
}

// Verifies destruction of an open field silently detaches its calendar.
TEST_F(DockedDatePickerTest, ActiveFieldDestruction) {
  app_.refresh();
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  content_.removeLast();
  scheduler_.executeEligibleTasks(10);
  EXPECT_FALSE(
      app_.root().transient_presentation_slot().hasActivePresentation());
}

// Verifies a calendar ends editing and rejects further underlying field input.
TEST_F(DockedDatePickerTest, EditorIsInactiveWhileCalendarIsOpen) {
  app_.refresh();
  field_->edit();
  EXPECT_TRUE(field_->isEdited());
  ASSERT_EQ(PresentationStartResult::kStarted, field_->openPicker());
  EXPECT_FALSE(field_->isEdited());
  field_->edit();
  EXPECT_FALSE(field_->isEdited());
}
}  // namespace
}  // namespace roo_windows::material3
