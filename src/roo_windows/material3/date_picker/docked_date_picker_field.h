#pragma once

#include <memory>

#include "roo_windows/material3/date_picker/date_picker.h"
#include "roo_windows/material3/text_field/text_field.h"

namespace roo_windows::material3 {

/// Editable date field with a calendar affordance and Alt+Down shortcut.
/// Calendar state exists only while open, and the calendar owns focus until
/// dismissal. Choosing a day in the anchored calendar commits it. The compact
/// modal calendar requires confirmation. Typed dates commit on edit
/// confirmation; invalid text is retained with an error. Calendar cancellation
/// preserves the pre-open text and date. Setters require a closed calendar.
class DockedDatePickerField : public TextField {
 public:
  /// Creates an empty outlined field with a trailing calendar affordance.
  explicit DockedDatePickerField(
      ApplicationContext& context, roo::string_view label,
      TextFieldVariant variant = TextFieldVariant::kOutlined);

  /// Silently cancels an open calendar before the field is destroyed.
  ~DockedDatePickerField() override;

  /// Sets the committed date and updates its formatted text.
  void setDate(roo_time::CivilDay day);

  /// Returns the committed civil date, independent of unconfirmed text.
  roo_time::CivilDay date() const { return date_; }

  /// Sets the explicit today marker for the next session.
  void setToday(roo_time::CivilDay day);

  /// Returns the explicit today marker.
  roo_time::CivilDay today() const { return today_; }

  /// Sets inclusive bounds; reversed intervals reject opening.
  void setBounds(DatePickerBounds bounds);

  /// Returns the configured interval.
  DatePickerBounds bounds() const { return bounds_; }

  /// Seeds the next calendar month, or invalid for automatic selection.
  void setDisplayedMonth(roo_time::CivilDay day);

  /// Returns the current or most recently displayed month.
  roo_time::CivilDay displayedMonth() const;

  /// Fits the day and month grids, as in ModalDatePicker::setShrinkToFit().
  /// Disable to retain density-adjusted cells and scroll overflowing content.
  /// Requires a closed calendar.
  void setShrinkToFit(bool enabled);

  /// Returns whether calendar cells shrink to fit the available area.
  bool shrinkToFit() const { return shrink_to_fit_; }

  /// Sets the calendar chrome, spacing, and preferred cell sizes independently
  /// of the source text field. Selection markers fit the laid-out cells.
  /// The default inherits live application density. Requires a closed calendar.
  void setCalendarDensity(Density density);

  /// Restores live application density for the next calendar. Requires closed.
  void clearCalendarDensityOverride();

  /// Returns the calendar policy, separate from TextField::densityOverride().
  DensityOverride calendarDensityOverride() const { return calendar_density_; }

  /// Captures anchor geometry, opens below the field, or promotes to modal.
  PresentationStartResult openPicker();

  /// Closes the calendar without committing its draft.
  void dismissPicker(
      DatePickerDismissReason reason = DatePickerDismissReason::kProgrammatic);

  /// Returns whether a calendar session or its admission is active.
  bool isPickerOpen() const { return picker_ != nullptr; }

  /// Opens the calendar on Alt+Down. Other keys use normal text editing.
  bool onKeyEvent(const KeyEvent& event) override;

  /// Ends a presentation whose field is detached or hidden.
  void onPresentationChanged(const PresentationChange& change) override;

 protected:
  /// Filters otherwise in-range dates without mutating the field.
  virtual bool isDateEnabled(roo_time::CivilDay day) const { return true; }

  /// Returns shared labels that outlive each calendar session.
  virtual const DatePickerStrings& datePickerStrings() const;

  /// Supplies calendar names and week conventions from shared roo_locale data.
  /// The locale and all its strings must outlive the open calendar session.
  virtual const roo_locale::CalendarLocale& calendarLocale() const;

  /// Returns a shared codec whose output fits 63 bytes.
  virtual const DateTextCodec& dateTextCodec() const;

  /// Receives a committed typed or calendar date. May destroy this field.
  virtual void onAccepted(roo_time::CivilDay day) {}

  /// Receives calendar cancellation after detachment. May destroy this field.
  virtual void onDismissed(DatePickerDismissReason reason) {}

  /// Opens the calendar and keeps the text area available for ordinary edits.
  bool onTrailingAffordanceClicked() override;

  /// Validates uncommitted text with the shared date policy.
  void onTextChanged() override;

  /// Commits valid text on explicit edit confirmation while the picker is idle.
  void onEditFinished(bool confirmed) override;

 private:
  class Picker;
  bool parseText(roo_time::CivilDay& day) const;
  void completed(bool accepted, DatePickerDismissReason reason);

  roo_time::CivilDay date_;
  roo_time::CivilDay today_;
  roo_time::CivilDay month_;
  DatePickerBounds bounds_;
  std::unique_ptr<Picker> picker_;
  bool changing_text_ : 1;
  bool shrink_to_fit_ : 1;
  DensityOverride calendar_density_;
};

static_assert(sizeof(DockedDatePickerField) <=
                  sizeof(TextField) + 24 + 2 * sizeof(void*),
              "Closed fields must not retain calendar widgets or draft text");
}  // namespace roo_windows::material3
