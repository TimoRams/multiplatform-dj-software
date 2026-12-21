# BrockDJ Design System 1.2

BrockDJ uses a neutral graphite interface, Inter typography and compact desktop controls. Amber identifies the product in selected navigation treatments.
Blue remains available for focus and selection. Audio and deck colors carry
meaning within the performance interface. Separate working areas with a surface
step or a single rule. Use a stronger border for focus or a boundary that the
user can drag.

## Semantic tokens

`src/qml/components/UiTheme.qml` is the source of truth. Existing aliases
such as `panelDeep`, `bgDisplay` and `inspectorSurface` remain supported.

| Role | Token | Reference |
| --- | --- | --- |
| Window | `background` | `#09090b` |
| Audio displays | `displayBackground` | `#0b0b0e` |
| Inset work areas | `surfaceInset` | `#101012` |
| Working surface | `surface` | `#151517` |
| Elevated controls | `surfaceRaised` | `#202023` |
| Hover and press | `controlHover`, `controlPressed` | `#29292e`, `#37373e` |
| Separators | `borderSubtle`, `borderStrong` | `#2b2b30`, `#48484f` |
| Text | `textPrimary`, `textSecondary`, `textMuted` | `#fafaf9`, `#d4d4d8`, `#a1a1aa` |
| Focus and selection | `focus`, `controlSelected`, `blueDim` | Outline for keyboard focus, fill and marker for selection |
| Deck identity | `deckA`, `deckB`, `deckC`, `deckD` | Amber, blue, purple, teal |
| Audio and status | `play`, `cue`, `sync`, `warning`, `error`, `errorText`, `vu*` | Separate playback, cue, sync, warning, clip and loudness signals |

Use text or a recognizable symbol alongside color for critical states.
The Library status dot exposes an accessible description and displays the same
status in a tooltip. Use the existing color from a cue, stem, musical key or
phrase when rendering that data.

## Typography and density

Use Inter for general text. Use 11–12 logical pixels for metadata, 12–14 for
ordinary controls and table content, 15 for track titles, and 18 for section
titles. Larger transport values belong close to their units. Allow a compact
transport layout to keep its established clock geometry. For changing numbers
use `UiTheme.applyNumericFontMetrics()` where Qt exposes the font features.
Clock cells and right-aligned table columns also provide stable numeric
alignment on older Qt versions.

The spacing scale is 2, 4, 6, 8, 12, 16 and 24 logical pixels at 100%.
Use 2 px for technical marks, 4 px between adjacent controls, 8 px
for ordinary layout spacing, 12 px between groups, and 16–24 px
around sections and dialogs.
Generic controls are 28 px compact, 34 px standard and 40 px large. Touch
controls use a 44 logical pixel minimum where the layout allows. Use 12 px
horizontal padding on standard buttons, a 16 px icon, and an 8 px gap between
an icon and label. Use a 6 px control radius, 4 px for compact buttons,
menu rows and small pads, 8 px for popups and standalone panels, and 10 px
for custom dialog frames. Switch tracks and thumbs are fully rounded.
Table surfaces, waveforms, meter segments and separators use square geometry.

The top toolbar is 56 px tall, with a square source tile flush to the left
edge. The rest of the toolbar centers its 48 px row and 34 px navigation
surfaces inside that height. Navigation buttons inset their surfaces by
2 px on both sides and retain the full row height as their hit target.
Row spacing gives neighboring focus halos room. The All-in-One Library places
its Artist, Album and other category tiles directly under the header's source
tile. The category rail has the same 56 px width and scrolls on short layouts.
The dedicated Library Workspace keeps the Source tile at the upper left. The
players span the full width; the Collection, USB Devices and Sync Manager rail
starts below the players. Local opens the native BrockDJ collection; when
detected, the local rekordbox library has its own RB Library tile on the same
rail as USB, Files, Streaming, Collection Health and Sync. Collection
groups regular and smart playlists under
one heading. Both playlist icons use horizontal bars; the smart variant adds
an S. The Source page separates locations from their libraries. Collection and
local rekordbox open separately, without importing music. The local rekordbox
row has a separate refresh icon on its trailing edge. Each USB volume offers the indexed
rekordbox format (OneLibrary preferred, legacy fallback), not two copies of its
tracks. Sync Manager offers explicit playlist-file export, not USB database sync.
Use neutral selected surfaces for navigation, transparent idle surfaces and 22 px
separators at group boundaries. Use a segmented group for mutually exclusive
choices such as the two-deck and four-deck selector. The View popup uses
trailing switches so labels line up with the layout selector. Quick access
presents shortcuts on the same graphite surface as the header.

## Components and states

| Component | Use |
| --- | --- |
| `Button` | Secondary by default. Choose `primary`, `outline`, `ghost`, `tab`, `segment`, `accent` or `destructive` for the relevant action. `accentColor` carries a functional color and `emphasized` shows selection. |
| `IconButton` | Native button behavior with a local vector symbol. Give icon-only buttons a tooltip and accessible name. |
| `ComboBox`, `TextInputField` | Selectors and editable input. Use `invalid` for validation feedback and retain a specific explanatory label. |
| `ControlFrame`, `PopupFrame` | Shared one-pixel borders, focus halos and popup surfaces. |
| `SegmentedGroup` | Inset tray for grouped buttons. Keep the existing selection binding or use a native exclusive ButtonGroup. |
| `UiMenu`, `MenuEntry`, `UiMenuSeparator` | Inset rows with native menu navigation, submenu activation, optional glyphs, section labels and shortcut text. Use a native Shortcut or Action to bind a shortcut. |
| `UiDialog` | Title, content and native action roles. Existing custom workflow dialogs can reuse the same PopupFrame without changing validation or close behavior. |
| `UiSpinBox`, `UiScrollBar`, `UiProgress` | Native editing, scrolling and determinate progress with shared frames and density. |
| `UiBadge`, `StatusDot` | Compact status with a description, optionally combined with the surrounding view's tooltip. |
| `Knob`, `Slider` | Shared input behavior with focus, drag and disabled presentation. Preserve the existing cursor restoration protocol. |
| `UiCheckBox`, `UiRadioButton`, `UiSwitch` | Native choice controls with consistent focus and readable active and disabled states. |
| Qt Quick Controls Basic | Use for menus, dialogs, scrollbars and other standard control behavior. The application palette provides neutral surfaces and text. |
| Workspace delegates | Keep table interaction, splitter persistence, hardware-specific transport, meters and performance pads within the owning view. Reuse shared color and state tokens. |

Keep focus separate from selected state. Avoid resetting transport or updating
the backend when instantiating a decorative view. Use `Qt.binding` for
runtime values when replacing a binding is necessary.

```qml
import QtQuick
import QtQuick.Controls as Controls
import DJSoftware

IconButton {
    glyph: "search"
    variant: "ghost"
    Accessible.name: qsTr("Search tracks")
    Controls.ToolTip.visible: hovered
    Controls.ToolTip.text: Accessible.name
}

TextInputField {
    placeholderText: qsTr("Filter tracks")
    Accessible.name: placeholderText
}
```

`UiIcon` draws original BrockDJ vector paths in a 24-unit view box.
The paths ship with the application code and use rounded joins and caps with a
consistent weight. Use 14 px for small glyphs, 16 px in standard controls and 18–22 px for navigation where space permits. The icon system has no network or third-party asset dependency.

## Responsive behavior and feature ownership

Evaluate profiles on logical dimensions after applying the user's UI scale.
Compact applies below 1100 logical pixels in width or below 700 in height.
Wide starts at 1600 in width with sufficient height. Standard covers the
remaining range. The header uses shorter labels and a narrower meter below
1500 scaled logical pixels. Keep shared keyboard focus conventions and existing
saved layouts. All-in-One retains touch sizing and its compact navigation.
Refer to [the AIO layout contract](aio-interface.md) for sizing and waveform
details.

The QML module remains `DJSoftware` and its file manifest lives in
`src/CMakeLists.txt`. Presentation changes keep these integration points:

| View | Existing workflows and state |
| --- | --- |
| Shell | Source selection, Library Workspace, performance/library browser, sampler, FX, settings, search, meters, routing, latency, CPU, connectivity, tray and layout preferences |
| Decks and waveforms | Two- and four-deck layouts, overview and GPU waveform items, BPM, keys, quantize, sync, loop, cue and phrase tools, external-input handling, zoom and grid editing |
| Mixer and pads | EQ, filters, faders, crossfader, meters, monitor cue, Deck A–D assignments, all pad modes, stems and sample triggering |
| Library | Virtualized track rows, editable columns, track actions, search, playlists, smart collections, status, preview and device/USB workflows |
| Auxiliary views | Audio and analysis settings, controller mappings, sampler and sequencer, effects, notifications and development tools |

Preserve C++ ownership of audio and library data. Static vector icons use retained
geometry. Existing real-time waveforms, meters and playheads retain their update
paths. Keep gallery and other infrequent surfaces lazy. Avoid adding per-frame
bindings or creating delegates for offscreen tracks.

## Component gallery and visual review

Open **View → Development Controls → Component gallery**. The gallery is
loaded on demand, with size and variant examples, checked and disabled states,
long labels, editable inputs, menus, dialogs, tables and performance controls. It can render without any
audio engine objects. Tab through the controls and open the example menu or
dialog to review focus and pressed states.

Capture references with the software-rendered test fixtures or the actual app
using its isolated startup smoke profile. Create the target directories before
running the commands.

```sh
BROCKDJ_UI_CAPTURE_DIR=/tmp/brockdj-components \
BROCKDJ_TEST_CAPTURE_DIR=/tmp/brockdj-components \
ctest --test-dir build-tests -R '^qml_component$' --output-on-failure

BROCKDJ_APP_CAPTURE_DIR=/tmp/brockdj-app \
build-tests/bin/BrockDJ --ci-startup-smoke-test
```

The app capture covers the populated Library preparation view and its BPM
dialog, the mirrored Dual Deck layout and Expanded Library, header navigation hover, quick access, View and latency popups,
source selection, sampler, effects, and development tools. It also covers
the performance layout at 1280×720, 1280×800, 1366×768, 1920×1080, 2560×1440
and 3840×2160, plus four-deck and All-in-One layouts and Settings. Set
`QT_SCALE_FACTOR=1.25` for fractional display scaling. The component fixtures
exercise application UI scaling independently of display scaling and cover
long titles, waveform surroundings, sample states and active controls.

Single Deck uses the direct Deck A preparation route. Dual Deck uses the
existing performance mixer, including channel routing and headphone cue;
confirming a layout change that also changes the route does not move or stop
the transports. Expanded Library leaves the route unchanged and restores the
previous deck layout. The selected deck layout and Dual splitter height are
saved separately from the browser's search, columns, and navigation state.
Compact, Standard and Comfortable density adjust row height without
replacing the column table or changing its configured columns. The Library
toolbar keeps search visible and moves analysis and columns into Actions
when horizontal space is limited.

The existing `analysis_lifetime` failure concerns MP0 waveform publication.
The stem waveform animation test requires a hardware scene graph.
GPU waveform performance, physical audio devices, MIDI/HID and jog displays require
target-hardware verification. Software-rendered Linux captures cover the
desktop visual checks for this release. macOS and Windows require their own
rendered checks.


## Visual reference

The geometry targets come from the rendered shadcn Radix examples and the
New York v4 registry. Reference pages were captured in headless Firefox at
device pixel ratio 1. The comparison used the closed button, input, select and
tab previews and the expanded menu, dialog and select previews. The native
gallery was captured at device pixel ratio 1. The dark QML controls use a
compact 34 px baseline between the rendered 32 px example and the registry
36 px default. Menus use 28 px rows, 4 px insets and a subdued trailing
shortcut column. The native keyboard focus ring uses an outer halo and a
separate border. These dimensions adapt the reference to BrockDJ’s layout.

- [shadcn component directory](https://ui.shadcn.com/docs/components)
- [Theming](https://ui.shadcn.com/docs/theming)
- [New York v4 source](https://github.com/shadcn-ui/ui/tree/main/apps/v4/registry/new-york-v4/ui)
- [Rendered dropdown](https://ui.shadcn.com/docs/components/radix/dropdown-menu)
- [Rendered dialog](https://ui.shadcn.com/docs/components/radix/dialog)
- [Rendered switch](https://ui.shadcn.com/docs/components/radix/switch)
- [Rendered toggle group](https://ui.shadcn.com/docs/components/radix/toggle-group)

All application presentation remains native QML. The public reference pages
and their screenshot tooling are used only for review.

## Prepare workspace patterns

The Library Workspace (Prepare) stays neutral: color appears only for data
(deck identity, cues, musical key, waveform, playback state).

- Tokens: `cardRadius` (8), `rowHeight` and `controlHeightPrepare` (32),
  `textSubtle`, `hairline`, `selectionSurface` and `hoverSurface`.
- All controls in a toolbar row share the 32 px height. Secondary actions use
  the `outline` variant, tertiary actions the `ghost` variant, and Performance
  is the only filled button in the top bar.
- Deck info and waveform sit in bordered 8 px cards. Inside a card use
  borderless ghost buttons for BPM, key and time.
- Empty hot cue slots have no border and show a plus only on hover. Filled
  slots keep the colored left bar.
- Sidebar rows are 30 px with vector icons, a neutral selected surface and
  muted counts. Table selection uses `selectionSurface` with a neutral marker.
- The sorted column is marked by a chevron only, and the keyboard focus line
  above the table is a neutral 1 px rule.
- All visible Prepare strings are English and wrapped in `qsTr()`.
