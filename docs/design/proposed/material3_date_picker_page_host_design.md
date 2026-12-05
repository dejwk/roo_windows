# Horizontal page hosting for Material 3 date pickers

**Proposed for review** · 2026-12-05 · Baseline `fe64c45f`

## Objective

Use `HorizontalPageHost` for animated month navigation in the date picker and
enable framebuffer blits during drag and release.

## Motivation

A person swiping across the calendar sees the old and new months move together,
then ease to a resting position. The date picker implements that movement and
painting itself. Tabs already use a shared host for the same motion. On
supported displays, framebuffer copies preserve eligible pixels as a page moves.
Using the host gives both components one implementation of the transition.

## Background

The date picker has one scrollable calendar body. It paints translated slices
of the current and adjacent months during a swipe. Its session owns the
**displayed month** and the **draft**, the date awaiting confirmation. A swipe
changes the displayed month. A day tap changes the draft and, in an anchored
picker, accepts it. [Date picker design](../implemented/material3_date_pickers_design.md) ·
[Current moving-grid implementation](../../../src/roo_windows/material3/date_picker/date_picker_panel.cpp#L623)

`HorizontalPageHost` keeps the settled page and its neighbors attached. It moves
viewport-sized `BlitCacheContainer` wrappers, which use certified pixels in the
display framebuffer as copy sources. The host currently keeps one backing entry
per registered page and claims horizontal drags before child arbitration.
[Horizontal page host design](../implemented/horizontal_page_host_design.md) ·
[Blit wrapper](../../../src/roo_windows/containers/blit_cache_container.h#L9)

## Requirements

1. On a fresh outward swipe at a horizontal edge, move the current and adjacent
   months together. Page once after at least 32 dp of horizontal travel or ease
   back after a shorter or canceled drag. Preserve the 180 ms ease-out and the
   draft. Keep a pan with its original scroller until release, even at an edge.
2. Keep the date picker’s existing day-tap confirmation, touch cancellation,
   keyboard focus, month and year jumps, numeric entry, and docked and modal
   presentation behaviors. Apply day interaction only to the settled month.
3. Browse all 119,988 supported civil months with bounded storage. Allocate
   calendar pages only within the active session and keep drag, paint, and
   page recycling free of new page or wrapper allocations.
4. Copy eligible framebuffer regions during drag and settle. Settle each pixel
   at most once per frame, with the same final output on devices that use the
   repaint fallback.
5. Keep existing static-page and tabs consumers on their current ownership,
   gesture, and release policies.

## Design Overview

The day calendar uses a `HorizontalPageHost` subclass. A **logical page** is
one civil month, indexed by `(year - 1) * 12 + month - 1`. A **recycled page** is
a reusable view of one month, made up of a day grid and its scrollable
viewport. The host needs only three views because a swipe involves the
selected month and its immediate neighbors. The viewport lets an overflowing
grid pan independently of the host’s month transition.

Each recycled page stays paired with its blit wrapper. After a successful
settle, the visible incoming page becomes the settled page and keeps its
wrapper and scroll position. The fully offscreen page on the far side is
rebound to the new neighbor. The panel updates its month header from the
settled index. The month/year lists and numeric input remain separate modes of
that same panel.

![Three reusable calendar views at rest, midway through a swipe, and after settling](figures/material3_date_picker_page_host.svg)

## Design Details

### Page rotation and ownership

The host uses a bounded recycled-page configuration alongside its existing
static-page API. It borrows three distinct page widgets for the configuration’s
lifetime. It uses the existing backing vector for the three references and
stores one logical page count. The recycled path looks up a page by scanning
its three slot bindings. The static path keeps its existing index-to-slot map.

When a swipe settles on March, the February and March views keep their
widgets and wrappers. The view that showed January is now free to show April.
The host calls `onBindRecycledPage()` with that view and April’s index. The
picker sets the grid’s month from the index. The picker session still owns the
draft date, and each grid reads it when rendering its assigned month.

At January of year 1 and December of year 9999, the spare view stays detached.
A programmatic jump snaps to the destination and binds only the months
needed there. [Recycled page contract](../implemented/horizontal_page_host_design.md#recycled-page-windows)

The picker initially has its existing body and viewport. It creates the calendar
host and two additional pairs on first entry to the day calendar. The host
borrows those pairs and the original pair. To enter a list or numeric input
mode, cancel paging and day feedback, detach the host’s pages, and park the
host. Month and year modes attach the original pair to the panel. Keep the
pager and its allocated pool until the session closes, so visits to other entry
modes reuse the allocated objects. Session teardown releases the host’s
borrowed attachments before destroying any page. Construction of the modal
input remains lazy and starts with the existing input-only admission path.

Each day grid reads its bound month and the shared draft, locale, date bounds,
and density. A settled-index callback changes the model’s displayed month after
the destination is visible. Move focus to the new grid when the old grid held
focus and preserve the focused header or action otherwise. Header, keyboard,
and mode changes reset in-flight page motion before making an explicit jump.

### Gesture ownership and entry position

Keep the host’s horizontal dominance and touch-slop checks. Add an admission
hook that checks whether the active viewport is at the edge facing the proposed
direction and the adjacent civil month exists. Leftward movement pages at the
right edge, and rightward movement pages at the left edge. Fitted grids expose
both directions within the civil range. An inward or
interior drag falls through to the scroller and stays there through release.
A new edge contact settles residual scroll motion before arbitration. A new
horizontal drag during a settle takes over from the current visual offset.
[Gesture arbitration](../../../src/roo_windows/core/gesture_detector.cpp#L185)

Prepare the neighboring scroll origins before the first moving frame. The next
month enters at its left edge and the previous month enters at its right edge.
Both carry the outgoing vertical origin, clamped to valid scroll geometry. A
short or canceled drag settles back to the original page. The calendar uses
its existing 32 dp displacement rule in the host’s release-policy hook.

Only the settled grid participates in keyboard traversal and day selection. Gate
focus and tap eligibility independently of widget enabled state so the month
pages keep their regular colors. Suspend tap activation during page motion.
Keep the picker’s press feedback
and deferred tap confirmation, including cancellation of a pending day tap on
a fresh contact. This covers a brief release followed by recontact as well as a
single continuous swipe. The host handles drag ownership and settling.

### Framebuffer reuse and damage

Day viewports resolve their rectangular surfaces against the picker’s themed
container color. The host clips the pages to the shared body viewport, with the
header and actions painted by the panel outside it. On each motion sample, move
the existing wrappers. Their old and new bounds propagate paint damage and let
the cache copy the surviving pixels, then the renderer paints exposed strips.

The host currently calls `invalidateInterior()` on every settle sample. That
reaches the wrappers and discards their copy certificates. Route motion damage
through wrapper movement and the existing parent exposure handling. Use full
invalidation for content, theme, geometry, or binding changes that invalidate
the relevant pixels. In particular, invalidate a recycled wrapper when its
logical month changes. The existing clipper remains responsible for source and
destination certification and fallback painting.
[Current settle invalidation](../../../src/roo_windows/containers/horizontal_page_host.cpp#L498) ·
[Wrapper invalidation](../../../src/roo_windows/containers/blit_cache_container.cpp#L119)

### Resource cost

The ESP32-C3 measurements at the baseline are 448 bytes for the active picker
session, 148 for the page host, 72 per blit wrapper, and 212 for one current
body/viewport pair. The estimated budget is roughly **1.2 KiB of active object storage**
using one existing pair, two extra pairs, the host, and three wrappers. This
estimate precedes the adapter fields, vector backing, allocator overhead, and
savings from deleted paging state. The recycled mode adds one count to the host
and holds three page references regardless of civil year. Closed presenters
keep their current object sizes. Motion retains one shared animation track and
copies from the existing framebuffer. [Picker ABI measurements](../implemented/material3_date_pickers_design.md#rendering-and-resources)

For a 208 × 128 px viewport moving 8 px in one frame, the ideal repaint fringe
is 1,024 pixels out of 26,624. Clipping, dirty foreground, and copy restrictions
can enlarge the repainted region. Measure submitted paints and copy coverage on
both rendering paths before judging the performance gain.

## Proposed API

These protected hooks extend the existing host for subclasses. Ordinary callers
continue to use `addPage()`, `clearPages()`, and `setCurrentIndex()`.

```cpp
// HorizontalPageHost, protected additions.
bool setRecycledPages(int logical_count, int initial_index,
                      const std::array<Widget*, 3>& pages);
virtual void onBindRecycledPage(Widget& page, int logical_index);
virtual bool canStartPageDrag(int direction) const;
virtual int releasePageDelta(float offset_in_pages, XDim velocity_x) const;
bool isPageInMotion() const;
void resetToSettledPage(bool animate);
```

`setRecycledPages()` requires an empty host, a positive count, a valid initial
index, and three distinct widgets that the caller owns. Invalid configuration
returns `false` before altering the host. Initial binding establishes the
selected page immediately. `clearPages()` ends the borrow. `direction` and the
release delta use −1 for previous, +1 for next, and 0 as the release result for
returning to the settled page. The host applies logical boundary checks. The
default hooks preserve static-page interception, half-page settling, and fling
behavior. `resetToSettledPage()` ends current motion at the settled index and
ignores remaining moves from the canceled gesture. The animated form eases back
before the host re-enables taps. `ModalDatePicker` and `DockedDatePickerField`
keep their public interfaces.

## Implementation Plan

Use the [C++ authoring instructions](../../../.github/instructions/general-cpp-code-authoring-instructions.md)
and [widget authoring instructions](../../../.github/instructions/roo-windows-widget-authoring.instructions.md).

### 1. Add recyclable page windows

**Proposed commit** `Add recycled page windows to HorizontalPageHost`

Implement bounded slot binding and stable wrapper ownership on adjacent settle.
Document the opt-in host contract and test initial binding, both endpoints,
long jumps, adjacent rotation, and repeated paging without allocation after
configuration. Run `horizontal_page_host_test` and the existing tabs tests.

### 2. Add drag policy and preserve blit certificates

**Proposed commit** `Support edge paging and blit reuse throughout page motion`

Add the admission, release, and reset hooks. Use a host fixture with a nested
scroller to verify edge claims and sticky panning. Verify that intermediate
settle frames issue certified blits on a capable test device, reduce submitted
paint pixels over the same nonzero offsets, and match the repaint fallback.
Run the host unit and render tests plus `scrollable_panel_animation_test`.

### 3. Move the date picker to the page host

**Proposed commit** `Use HorizontalPageHost for Material 3 month navigation`

Bind the calendar pool, keep the day-tap arbitration and shared draft in the
picker, and remove the picker-owned animation and moving-grid paint path. Update
the implemented design and example. Run the date-picker suites, including the
real-touch false-release regression, mid-settle interruption, mode changes and
focus restoration, and verify C3 object sizes and active heap peak. Record
paint pixels, blit coverage, and frame times over the same swipe with and
without device blit capability.

## Testing Plan

Use host gesture and rendering tests for slot reuse, sticky ownership, and
stationary versus moving frame equality. Use the existing date-picker tests for
selection, focus, density, and modal and docked behavior. Count pixel writes on
initial, dirty, and invalidated repaint, including blit destination writes.
Exercise active slot teardown and gesture interruption in AddressSanitizer
builds. Verify the maintenance-date example and compare both rendering paths
with identical swipe inputs.

## Caveats

Framebuffer benefit depends on the display’s copy capability and certified
source coverage. Track object size separately from peak heap and firmware flash
because shared host code, wrapper allocations, and raster scratch contribute
differently to those measurements.

### Rejected Alternatives

#### Register every civil month as a page

The existing host accepts a static page list and detaches offscreen children.
For this calendar, each entry would still retain a reference and an index-map
entry. Three recyclable pages bound that cost independently of the date range.

#### Share only the drag and settle calculations

A shared motion controller would keep the smaller session and eliminate
position and easing duplication. The picker would still paint its two slices
itself, including responsibility for pixel preservation during motion. The
full host design uses its existing wrapper and copy planner for that work.
