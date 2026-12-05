#include "roo_windows/material3/date_picker/docked_date_picker_field.h"

#include <new>

#include "roo_icons.h"
#include "roo_icons/filled/24/action.h"
#include "roo_logging.h"
#include "roo_windows/core/task.h"
#include "roo_windows/core/transient_surface_host.h"

namespace roo_windows::material3 {
using roo_time::CivilDay;
namespace {
const MonoIcon& CalendarIcon() {
  static const MonoIcon icon = ic_filled_24_action_calendar_today();
  return icon;
}
}  // namespace

/// Active-only presenter borrowing its source field.
class DockedDatePickerField::Picker final : public ModalDatePicker {
 public:
  /// Borrows the source field for configuration and terminal delivery.
  explicit Picker(DockedDatePickerField& field)
      : ModalDatePicker(field.context()), field_(field) {}

 protected:
  bool isDateEnabled(CivilDay day) const override {
    return field_.isDateEnabled(day);
  }
  const DatePickerStrings& datePickerStrings() const override {
    return field_.datePickerStrings();
  }
  const roo_locale::CalendarLocale& calendarLocale() const override {
    return field_.calendarLocale();
  }
  const DateTextCodec& dateTextCodec() const override {
    return field_.dateTextCodec();
  }
  void onAccepted(CivilDay) override {
    field_.completed(true, DatePickerDismissReason::kCancel);
  }
  void onDismissed(DatePickerDismissReason reason) override {
    field_.completed(false, reason);
  }

 private:
  DockedDatePickerField& field_;
};

DockedDatePickerField::DockedDatePickerField(ApplicationContext& context,
                                             roo::string_view label,
                                             TextFieldVariant variant)
    : TextField(context, label, variant),
      changing_text_(false),
      shrink_to_fit_(true) {
  setTrailingIcon(&CalendarIcon());
}

DockedDatePickerField::~DockedDatePickerField() {
  context().presentations().unobserve(*this);
  changing_text_ = true;
  picker_.reset();
}

void DockedDatePickerField::setDate(CivilDay day) {
  CHECK(!isPickerOpen());
  date_ = day;
  char text[64] = {};
  if (day.isValid()) dateTextCodec().format(day, text, sizeof(text));
  changing_text_ = true;
  setText(text);
  changing_text_ = false;
  clearError();
}

void DockedDatePickerField::setToday(CivilDay day) {
  CHECK(!isPickerOpen());
  today_ = day;
}

void DockedDatePickerField::setBounds(DatePickerBounds bounds) {
  CHECK(!isPickerOpen());
  bounds_ = bounds;
}

void DockedDatePickerField::setDisplayedMonth(CivilDay day) {
  CHECK(!isPickerOpen());
  month_ = internal::MonthStart(day);
}

void DockedDatePickerField::setShrinkToFit(bool enabled) {
  CHECK(!isPickerOpen());
  shrink_to_fit_ = enabled;
}

void DockedDatePickerField::setCalendarDensity(Density density) {
  CHECK(!isPickerOpen());
  calendar_density_ = DensityOverride::Explicit(density);
}

void DockedDatePickerField::clearCalendarDensityOverride() {
  CHECK(!isPickerOpen());
  calendar_density_ = DensityOverride{};
}

CivilDay DockedDatePickerField::displayedMonth() const {
  return picker_ != nullptr ? picker_->displayedMonth() : month_;
}

const DatePickerStrings& DockedDatePickerField::datePickerStrings() const {
  return DefaultDatePickerStrings();
}

const roo_locale::CalendarLocale& DockedDatePickerField::calendarLocale()
    const {
  return DefaultDatePickerCalendarLocale();
}

const DateTextCodec& DockedDatePickerField::dateTextCodec() const {
  return DefaultDateTextCodec();
}

bool DockedDatePickerField::parseText(CivilDay& day) const {
  return dateTextCodec().parse(text(), day).status ==
             roo_time::TextStatus::kOk &&
         bounds_.contains(day) && isDateEnabled(day);
}

PresentationStartResult DockedDatePickerField::openPicker() {
  if (isPickerOpen()) return PresentationStartResult::kHostBusy;
  Task* owner = getTask();
  ::roo_windows::internal::TransientSourceGeometry geometry;
  if (!isEnabled() || owner == nullptr ||
      !::roo_windows::internal::CaptureTransientSourceGeometry(*owner, *this,
                                                               geometry)) {
    return PresentationStartResult::kInteractionOwnerUnavailable;
  }
  picker_.reset(new (std::nothrow) Picker(*this));
  if (picker_ == nullptr) return PresentationStartResult::kSurfaceUnavailable;
  CivilDay seed;
  // An unconfirmed but valid typed date seeds the draft without committing it.
  picker_->setValue(parseText(seed) ? seed : date_);
  picker_->setToday(today_);
  picker_->setBounds(bounds_);
  picker_->setShrinkToFit(shrink_to_fit_);
  if (calendar_density_.isInherited()) {
    picker_->clearDensityOverride();
  } else {
    picker_->setDensity(calendar_density_.resolve(Density::kDefault));
  }
  picker_->setDisplayedMonth(month_);
  PresentationStartResult result =
      picker_->openAt(*owner, &geometry.bounds_in_window);
  if (result != PresentationStartResult::kStarted) {
    picker_.reset();
    return result;
  }
  context().presentations().observe(*this);
  return result;
}

void DockedDatePickerField::dismissPicker(DatePickerDismissReason reason) {
  if (picker_ != nullptr) picker_->dismiss(reason);
}

bool DockedDatePickerField::onKeyEvent(const KeyEvent& event) {
  if (isEnabled() && event.code == KeyCode::kDown &&
      (event.modifiers & kKeyModifierAlt) != 0) {
    if (event.phase == KeyPhase::kDown) onTrailingAffordanceClicked();
    return true;
  }
  return TextField::onKeyEvent(event);
}

bool DockedDatePickerField::onTrailingAffordanceClicked() {
  if (requestFocus()) openPicker();
  return true;
}

void DockedDatePickerField::onPresentationChanged(
    const PresentationChange& change) {
  if (isPickerOpen() && (change.state != PresentationState::kPresented ||
                         change.detached_since_delivery)) {
    dismissPicker(DatePickerDismissReason::kOwnerUnavailable);
  }
}

void DockedDatePickerField::onTextChanged() {
  if (changing_text_) return;
  CivilDay parsed;
  if (text().empty() || parseText(parsed))
    clearError();
  else
    setErrorText(datePickerStrings().invalid_date);
}

void DockedDatePickerField::onEditFinished(bool confirmed) {
  if (!confirmed || isPickerOpen()) return;
  CivilDay parsed;
  if (!parseText(parsed)) {
    setErrorText(datePickerStrings().invalid_date);
    return;
  }
  date_ = parsed;
  clearError();
  onAccepted(parsed);
}

void DockedDatePickerField::completed(bool accepted,
                                      DatePickerDismissReason reason) {
  CivilDay value = picker_->value();
  month_ = picker_->displayedMonth();
  context().presentations().unobserve(*this);
  picker_.reset();
  if (accepted) {
    setDate(value);
    onAccepted(value);
  } else {
    onDismissed(reason);
  }
}
}  // namespace roo_windows::material3
