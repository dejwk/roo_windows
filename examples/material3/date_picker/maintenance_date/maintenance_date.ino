// Set one maintenance date using a modal calendar, the modal's text entry
// mode, or a calendar attached to the date field.

#ifdef ROO_TESTING
#ifdef ROO_MAINTENANCE_DATE_COMPACT_DISPLAY
#include "roo_testing/devices/display/ili9341/ili9341spi.h"
using EmulatedDisplay = FakeIli9341Spi;
#else
#include "roo_testing/devices/display/ili9486/ili9486spi.h"
using EmulatedDisplay = FakeIli9486Spi;
#endif

#include "roo_testing/devices/touch/xpt2046/xpt2046spi.h"
#include "roo_testing/microcontrollers/esp32/fake_esp32.h"
#include "roo_testing/transducers/ui/viewport/flex_viewport.h"
#include "roo_testing/transducers/ui/viewport/fltk/fltk_viewport.h"
#include "roo_windows/fake/fltk_key_source.h"

using roo_testing_transducers::FlexViewport;
using roo_testing_transducers::FltkViewport;

struct Emulator {
  FltkViewport viewport;
  FlexViewport flex_viewport;
  EmulatedDisplay display;
  FakeXpt2046Spi touch;

  Emulator()
      : viewport(),
        flex_viewport(viewport, 1, FlexViewport::kRotationNone),
        display(flex_viewport),
        touch(flex_viewport, FakeXpt2046Spi::Calibration(269, 249, 3829, 3684,
                                                         true, false, false)) {
    FakeEsp32().attachSpiDevice(display, 4, 5, 6);
    FakeEsp32().gpio.attachOutput(7, display.cs());
    FakeEsp32().gpio.attachOutput(2, display.dc());
    FakeEsp32().gpio.attachOutput(3, display.rst());
    FakeEsp32().attachSpiDevice(touch, 4, 5, 6);
    FakeEsp32().gpio.attachOutput(1, touch.cs());
  }
} emulator;

roo_windows::fake::FltkKeySource emulator_keys;
#endif

#include "Arduino.h"
#include "roo_display.h"
#if defined(ROO_TESTING) && !defined(ROO_MAINTENANCE_DATE_COMPACT_DISPLAY)
#include "roo_display/driver/ili9486.h"
#else
#include "roo_display/driver/ili9341.h"
#endif
#include "roo_display/driver/touch_xpt2046.h"
#include "roo_scheduler.h"
#include "roo_windows.h"

using namespace roo_display;
using namespace roo_windows;

static constexpr int kCsPin = 7;
static constexpr int kDcPin = 2;
static constexpr int kRstPin = 3;
static constexpr int kSpiSckPin = 4;
static constexpr int kSpiMisoPin = 5;
static constexpr int kSpiMosiPin = 6;
static constexpr int kTouchCsPin = 1;

// The 320 × 480 emulator has room for a centered dialog and a docked calendar.
// The compact emulator and physical ILI9341 use the 240 × 320 screen.
#if defined(ROO_TESTING) && !defined(ROO_MAINTENANCE_DATE_COMPACT_DISPLAY)
Ili9486spi<kCsPin, kDcPin, kRstPin> screen{Orientation()};
#else
Ili9341spi<kCsPin, kDcPin, kRstPin> screen{Orientation()};
#endif
TouchXpt2046<kTouchCsPin> touch;
Display display(screen, touch,
                TouchCalibration(269, 249, 3829, 3684,
                                 Orientation::LeftDown()));

// Adjust the SPI pins and touch calibration above for your display.
void InitDisplay() {
  SPI.begin(kSpiSckPin, kSpiMisoPin, kSpiMosiPin);
  display.enableTurbo();
  display.init();
}

#include "roo_windows/containers/flex_layout.h"
#include "roo_windows/containers/scrollable_panel.h"
#include "roo_windows/material3/button/button.h"
#include "roo_windows/material3/date_picker/docked_date_picker_field.h"

roo_scheduler::SchedulingService scheduler;
Environment env(scheduler);
#ifdef ROO_TESTING
Application app(&env, display, emulator_keys, true);
#else
Application app(&env, display);
#endif

using material3::DatePickerEntryMode;
using roo_time::CivilDay;

class MaintenanceField : public material3::DockedDatePickerField {
 public:
  explicit MaintenanceField(ApplicationContext& context)
      : DockedDatePickerField(context, "Maintenance date") {}

 protected:
  void onAccepted(CivilDay) override {
    setSupportingText("Maintenance date saved");
  }
};
MaintenanceField date_field(app.context());

class MaintenancePicker : public material3::ModalDatePicker {
 public:
  using ModalDatePicker::ModalDatePicker;

 protected:
  void onAccepted(CivilDay day) override {
    date_field.setDate(day);
    date_field.setSupportingText("Maintenance date saved");
  }
};
MaintenancePicker picker(app.context());
material3::Button calendar(app.context(), "Modal calendar");
material3::Button numeric(app.context(), "Modal date input");
FlexLayout form(app.context(), FlexDirection::kColumn);
SimpleScrollablePanel scroller(app.context(), form);

void OpenDate(DatePickerEntryMode mode) {
  picker.setValue(date_field.date());
  picker.setEntryMode(mode);
  if (picker.open(*calendar.getTask()) != PresentationStartResult::kStarted) {
    date_field.setSupportingText("Date picker is unavailable");
  }
}

void setup() {
  // The larger emulator has room for 36 dp cells in a floating calendar.
  // Keep the tighter setting on the 240 × 320 screen to free space for days.
  const material3::Density density = screen.effective_width() >= 320
                                         ? material3::Density::kMinus3
                                         : material3::Density::kMinus5;
  picker.setDensity(density);
  date_field.setCalendarDensity(density);

  // Civil dates are explicit: applications decide how to obtain local today.
  CivilDay today = CivilDay::FromYmd(2026, 9, 19);
  material3::DatePickerBounds bounds{today, CivilDay::FromYmd(2028, 12, 31)};
  date_field.setDate(CivilDay::FromYmd(2026, 10, 1));
  date_field.setToday(today);
  date_field.setBounds(bounds);
  date_field.setSupportingText("Open docked picker");
  picker.setToday(today);
  picker.setBounds(bounds);
  calendar.setOnInteractiveChange(
      [] { OpenDate(DatePickerEntryMode::kCalendar); });
  numeric.setOnInteractiveChange([] { OpenDate(DatePickerEntryMode::kInput); });
  form.setGap(Scaled(8));
  form.setPadding(Padding(Scaled(8)));
  // Place the anchor first so there is room to open the calendar below it.
  form.add(date_field);
  form.add(calendar);
  form.add(numeric);
  // On the 240 × 320 screen, all three routes open full-screen. Swipe left
  // or right to browse months before confirming. The default fit policy
  // shows the whole month. Turn it off with setShrinkToFit(false) to keep
  // nominal cell sizes and scroll overflowing content.
  app.addTaskFullScreen(scroller);
  InitDisplay();
  app.start();
  scheduler.run();
}
void loop() {}
