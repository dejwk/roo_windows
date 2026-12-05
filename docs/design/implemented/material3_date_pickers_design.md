# Material 3 date pickers

## Status and scope

Implemented on 2026-09-19: single-date modal calendar, modal numeric input,
month/year selection, and docked date field with compact-screen promotion.
This document reconciles the earlier proposal with the current shared
transient host and the requested exclusive calendar focus behavior.

The implementation uses `roo_time::CivilDay`, never midnight timestamps.
Calendar selection is independent of time zones and daylight-saving changes.
Applications supply `today` explicitly, using their own clock and local-date
policy. No picker reads a clock, retains a time zone, or duplicates civil-date
arithmetic. Valid civil years are 1 through 9999.

Range selection, simultaneous field editing while the calendar is open,
live anchor repositioning, and arbitrary nested transient surfaces are future
work. Nothing in this component changes the transient-host model.

## Public API

Headers are under `roo_windows/material3/date_picker/`:

- `date_picker_types.h`: `DatePickerBounds`, `DatePickerEntryMode`,
  `DatePickerDismissReason`, `DatePickerStrings`, and `DateTextCodec`.
- `date_picker.h`: reusable `ModalDatePicker` presenter.
- `docked_date_picker_field.h`: `DockedDatePickerField`, a `TextField` subclass.

`ModalDatePicker` is a lightweight presenter, rather than a persistent widget
container. Configure it while closed, then call `open(Task&)`. The return value
is `PresentationStartResult`; unavailable owners, invalid bounds, unsuitable
viewports, and a busy host fail without taking over the current presentation.
It never replaces another active transient.

```cpp
#include "roo_windows/material3/date_picker/date_picker.h"

class MaintenancePicker : public roo_windows::material3::ModalDatePicker {
 public:
  using ModalDatePicker::ModalDatePicker;
 protected:
  void onAccepted(roo_time::CivilDay day) override {
    // Persist the confirmed civil date in the application model.
  }
};

// Keep the presenter alive for the session.
// MaintenancePicker picker(context);
// picker.setValue(roo_time::CivilDay::FromYmd(2026, 10, 1));
// picker.setToday(local_today);
// picker.setBounds({local_today, roo_time::CivilDay::FromYmd(2028, 12, 31)});
// picker.setEntryMode(DatePickerEntryMode::kCalendar);  // Or kInput.
// PresentationStartResult result = picker.open(owner_task);
```

Modal values use `setValue()/value()`. Docked fields use `setDate()/date()` to
avoid colliding with the inherited text editor's `value()` virtual method.
Both expose `setToday()`, `setBounds()`, `setDisplayedMonth()`, and
`setShrinkToFit()/shrinkToFit()`. Setters
require a closed picker. An invalid date represents no selection; invalid
bound endpoints mean unbounded. Reversed bounds reject admission.

Override `isDateEnabled(CivilDay)` for application filtering, and
`datePickerStrings()` for picker labels, `calendarLocale()` for shared
`roo_locale::CalendarLocale` names and week conventions, and `dateTextCodec()`
for numeric input. Filtering and
conversion must not mutate the presentation. Shared labels and codecs must
outlive their use; format output, including NUL, must fit a 64-byte buffer.

Calendar names and the first weekday come directly from
`roo_locale::DefaultCalendarLocale()`, including `ROO_CALENDAR_LOCALE` overrides.
The picker retains no copy of the locale descriptor or its name arrays. Compact
headers and month grids use the locale's standalone abbreviated month names
when wide names do not fit. `DatePickerStrings` contains only picker labels.
English numeric defaults use `MM/DD/YYYY`; `ROO_LANG=ROO_LANG_pl` selects
`DD.MM.RRRR`. Defaults delegate strict date-only
parsing and formatting to `roo_time`. Empty input disables confirmation and
keeps the field neutral. Partial, impossible, or out-of-bounds input also
shows a validation error.

## Session and commit semantics

An active-only `DatePickerSession` owns the panel, draft, visible month and
focus scope. Opening seeds the visible month from the explicit month, value,
today, lower bound, upper bound, then January 1970. Invalid or disabled values
start with an empty draft. The committed value remains unchanged until OK.

Day selection updates only the draft. Browsing with the arrows or month/year
selectors preserves the draft, even when its date is outside the visible month. The
selection marker appears only in the selected date's own month. Switching
calendar to input formats the draft. The calendar toggle is available with
empty or invalid input. It restores the last valid draft and displays its
month, or keeps the previously displayed month when there is no draft.

Numeric entry keeps the calendar toggle in the header and hides month and year
navigation. A floating dialog wraps the date field and actions and moves above
the on-screen keyboard while editing. On a display that requires full-screen
promotion, the picker keeps its full-screen surface.

Completion detaches the surface, restores focus, and frees session state
before delivering exactly one terminal hook: `onAccepted(day)` or
`onDismissed(reason)`. Hooks may destroy or reopen the presenter. Cancellation
preserves the committed value. Dismissal distinguishes Cancel, outside tap,
Back, programmatic dismissal, and an unavailable owner. Destruction silently
cancels without application callbacks. The registration cancels before its
owned panel and focus scope are destroyed.

Back closes a month/year body first, returning to the day grid. From calendar
or input it dismisses the picker. Outside interaction dismisses through the
host barrier, after pointer dispatch unwinds, without activating underlying
content. Owner navigation ends the session through the shared host contract.

## Docked field and focus

The trailing calendar icon and Alt+Down open the picker. Tab focuses the field,
and activating the text area starts editing. Applications can also call
`openPicker()` directly. The calendar owns focus while open and restores the
prior focus on dismissal.

A valid unconfirmed typed date seeds the calendar draft without committing it.
Choosing a day in the anchored calendar commits and closes it. The promoted
modal uses OK to confirm the draft. Both update the date and field text before
calling `onAccepted()`. Outside tap and Back dismiss without changing the
pre-open text or committed date. Direct field editing uses the same codec and
bounds. Invalid text remains visible with an error.

The field observes presentation changes while open, dismissing when detached
or hidden. The anchor is captured at admission. Live movement/repositioning
is not implemented.

## Presentation and geometry

One `TransientSurfaceHost` owns attachment, barrier paint, input isolation and
focus restoration. The presenter supplies an explicit interaction owner and
its focus scope. There are no extra popup tasks, no second active-presentation
authority, and no nested menus. Month and year selection replace the panel
body inside the existing surface.

At default density and 100% scale, the modal panel is 368 by 528 dp and the
anchored calendar is 368 by 408 dp. Both use 16 dp outer clearance. The modal
centers on a scrim. The anchored calendar uses below-start placement with
flipping and clamping and a transparent barrier. Its single navigation row
opens the day, month, and year grids. The source field carries the date value.
When space is insufficient or the anchored placement would cover the source,
the picker uses the full window with modal controls, a scrim, and square corners.
At default density, viewports smaller than 240 by 240 dp reject admission.
The live `Theme::material3Theme().density` reduces nominal cells from 48 dp to
28 dp in 4 dp steps, together with panel padding and chrome. At `kMinus5`,
the minimum viewport is 200 by 200 dp. Density changes whitespace; fitting
chooses smaller text only when cells still exceed the available area.
Floating panels retain a 16 dp inset to keep chrome inside their 28 dp rounded
corners; square full-screen panels use the tighter density inset. Both
policies use the exact cell rectangles for touch targets without copying
resolved theme values into the presenter. After changing density on a live theme,
call `app.invalidateTheme(true)` to request both measurement and painting.

Calendar density can also be pinned independently while the presenter is closed:

```cpp
picker.setDensity(roo_windows::material3::Density::kMinus5);
date_field.setCalendarDensity(roo_windows::material3::Density::kMinus5);
```

`clearDensityOverride()` and `clearCalendarDensityOverride()` restore live theme
inheritance. Explicit `kDefault` remains pinned even when the application theme
is tighter. A docked calendar's policy is separate from its source text field's
`densityOverride()`. Internal actions and numeric input use the calendar policy.
The one-byte policies occupy existing alignment padding on ESP32-C3.

The full-screen fallback pins the header and Cancel/OK actions. Both presenters
shrink the calendar to fit by default, keeping all seven weekday columns and six
week rows visible. Density first resolves nominal panel geometry and chrome.
Fitted cells then fill the complete remaining viewport in both axes, including
room released by tighter density. Measurement distributes remainder pixels
across cells, and hit testing uses those same boundaries. Small cells use compact typography and
markers; displays shorter than 320 dp also use a compact header and footer.
Shrinking reduces touch-target sizes. Calling `setShrinkToFit(false)` while
closed restores nominal density-sized cells, two-axis scrolling, and cursor
reveal. At default density those cells have 48 dp targets. The bounded year list
keeps vertical scrolling in either policy. Numeric input shares the panel chrome.

![Fitted portrait calendar geometry](figures/material3_date_picker_fit.svg)

The day grid computes 42 cells arithmetically, including disabled adjacent
month dates. Month selection uses 12 cells. Year selection uses pages of up to
120 years, three columns, with previous/next page controls. This bounds scroll
coordinates for the library's 16-bit geometry instead of allocating or laying
out thousands of year rows.

Activating the month or year header opens its list. Activating the same
header again returns to the day grid and preserves the draft.

Dragging horizontally pans while there are more columns in that direction.
The viewport keeps ownership through release, even if the drag reaches an
edge. At the right edge, a new left swipe pages to the next month. At the
left edge, a new right swipe pages to the previous month. When the whole
month fits horizontally, both paging directions are available. The current
and adjacent grids follow the finger and ease out over 180 ms on release.
A horizontal travel of at least 32 dp settles to the adjacent month. Shorter
or canceled drags settle back to the current month. The draft stays selected.
A day press provides feedback, and selection waits for a completed tap to
settle. A new touch cancels any pending day tap. Vertical drags still scroll
when there are more rows than fit.

The [month pager design](material3_date_picker_page_host_design.md) uses three
views for the selected month and its immediate neighbors. Each view holds a
day grid and its scrollable viewport. When February settles on March, the
February and March views keep their widgets and wrappers. The view that
displayed January is rebound to April after it leaves the viewport. The
month and year labels switch halfway through the page transition, including
during the release animation.

The incoming month starts at the edge facing the outgoing month. It carries
the outgoing vertical scroll offset, clamped to its scroll range. When the
grid owns focus, focus follows the settled month and preserves those scroll
origins. A focused header or action keeps focus. Month and year lists reuse
the original grid and viewport while the pager is detached.

Tab traverses header, body and actions (or the input field). Within the header,
Left/Right selects a control and Enter/Space activates it. In the body,
arrows move the cursor, Home/End reach the first/last cell, PageUp/PageDown
navigate months or year pages, and Enter/Space selects. Disabled days cannot
be committed through either touch or keyboard.

## Rendering and resources

The header and day/month/year cells are owner-painted; there are no per-day
widgets or row objects. Glyphs and rounded markers resolve together through a
tile with a raster background, including at reduced cell sizes. Short draw bands
avoid allocating background streams. Header feedback and keyboard outlines belong to individual
controls; generic header-center halos and whole-grid focus tint are suppressed.
Clipping skips non-visible body cells. Calendar selection and keyboard cursor
changes compare against the previous paint snapshot and repaint only changed
cells. Header updates track changed controls and the draft headline. Coalesced edits do not retain intermediate
selections. External invalidation, including framework focus-surface changes,
continues to repaint the exposed region. Panel flags share one byte.

Day and header presses use the core-owned shared `ClickAnimation`. A bounded
ripple is composed inside the active marker; day selection colors interpolate
from the retained sample without a widget timer or animation-registry track.
The selection marker and ripple animate together on tap-up. The date becomes
the draft after the animation completes, so a new touch can still cancel it.
The departing and arriving date cells report separate damage rectangles, so
unchanged dates between distant selections remain unwritten. Cancellation,
mode changes, and rapid retaps retire the previous feedback before starting
another interaction. Disabled dates cannot start feedback. The previous
selection index uses existing body alignment padding: the complete change,
including fitting, density, and locale hooks, adds zero object bytes on ESP32-C3.

Idle presenters retain only configuration and a session pointer. Numeric
input is allocated lazily when that mode is first requested, then retained
until the session ends. The docked wrapper allocates its presenter when the
calendar is requested. Existing widgets retain no picker strings, timers, or
host fields.

Measured with the installed ESP32-C3 RISC-V compiler, `-fno-exceptions` and
`-fno-rtti` (object sizes, excluding allocator metadata and external host/editor
state):

| Object | Bytes |
| --- | ---: |
| Closed `ModalDatePicker` | 36 |
| Base Material 3 `TextField` | 104 |
| Closed `DockedDatePickerField` | 132 |
| Active `DatePickerSession`, including panel | 448 |
| `DatePickerPanel` (included in session) | 408 |
| Header (included in panel) | 32 |
| Body, including paint snapshot (included in panel) | 44 |
| Viewport (included in panel) | 168 |
| Calendar host with two additional grid/viewport pairs | 592 |
| Each of the three framebuffer blit wrappers | 72 |

Input-only opening allocates the numeric editor on demand. The first entry
to day mode allocates the calendar host and its wrappers, which the session
retains through mode changes. The session, host and wrappers account for
1,256 bytes on ESP32-C3 before the vector backing and allocator overhead.
The host holds three borrowed page references across all 119,988 months and
uses one shared animation track to settle. It copies from the existing
framebuffer.

Run `benchmarks/material3_date_picker_size_probe.sh COMPILER NM` with sibling
Roo libraries, or set `ROO_LIBRARIES_ROOT`. This is a target-ABI object-size
probe, not a firmware flash-size or peak-heap measurement.

The resource regression found zero allocations during warmed navigation, mode
switching, and shared click admission and cancellation. The emulator recorded
3,408 bytes of additional live C++ allocations after opening the calendar
and a peak of 3,976 bytes through an animated month change. This workload
includes framework and rendering allocations. The ESP32-C3 probe measures
object sizes independently.

An eight-frame swipe trace on the 240 × 320 emulated display rendered the
same framebuffer with both device capabilities. It counted paint and copy
destinations together and found at most one write per pixel per frame.

| Output path | Paint pixels | Copied pixels | Total refresh time in one emulator run |
| --- | ---: | ---: | ---: |
| Repaint | 216,448 | 0 | 6.95 ms |
| Blit | 79,872 | 136,576 | 3.38 ms |

Ten selection-update frames recorded 258 allocations through the existing
`roo_display` glyph-stream renderer. Upstream glyph allocation remains a
separate optimization.

## Validation and example

Focused tests cover civil bounds/locale helpers, drafts and terminal hooks,
input validation, month/year transitions, civil endpoints, shared-host rejection,
owner navigation, outside dismissal, callback reopening/destruction, field
explicit opening, direct editing, focus restoration, and editor isolation. Golden tests cover modal
calendar/input/error/month/year bodies, fitted and scrolling compact layouts,
and closed/anchored/
promoted docked fields. A separate target verifies Polish defaults.

The `maintenance_date` emulator target uses a 320 × 480 display. The buttons
open a centered modal in calendar or text-entry mode, and the field's calendar
icon opens the anchored calendar. All three routes update the same maintenance
date. The `maintenance_date_compact` emulator target matches the sketch's
physical 240 × 320 ILI9341/XPT2046 setup and demonstrates full-screen promotion.
Both targets live in `//examples/material3/date_picker/maintenance_date`.

The eight date-picker test targets pass with picker sources and test subclasses
compiled using `--per_file_copt='.*date_picker.*\.cpp@-fno-exceptions,-fno-rtti'`.
The rendering, presentation, docked behavior, and shared-click targets also
pass with `--config=asan`.
Related text-field, keyboard-avoidance, dialog, menu and transient-host
regressions pass. The example builds; interactive hardware checks were not run.

## Future work

- Simultaneous editing of the docked source while its calendar is open.
- Live anchor tracking and repositioning during a session.
- Range selection and richer locale-specific headline formatting.
- Upstream allocation-free glyph rendering.
