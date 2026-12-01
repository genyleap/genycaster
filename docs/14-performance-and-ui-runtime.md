# 14 — Performance and UI Runtime Contract

## Goal

The product target is a native, highly responsive social client with Telegram-class interaction quality. C++ is not itself a performance guarantee; the architecture must keep expensive work off the UI path and use local-first state, deterministic layouts, incremental updates, and efficient rendering.

## UI architecture

Preferred long-term model:

```text
QML application shell
    │
    ├── navigation
    ├── sheets/dialogs
    ├── settings
    ├── profile/detail surfaces
    ├── ordinary forms/controls
    └── motion/orchestration

C++ presentation layer
    │
    ├── application-facing presentation models
    ├── immutable/incremental snapshots
    └── UI-safe commands

Hot timeline rendering
    ├── Feed
    └── Chat
```

For hot timelines, the architecture must permit migration to custom `QQuickItem` / Qt Quick Scene Graph rendering without changing domain/application/timeline engines.

### UI source ownership

`ui/app/main.cpp` is the only file at the application root. All other
Qt adapters belong to shared capability groups: `bootstrap/`, `runtime/`,
`social/`, `browser/`, `miniapp/`, `identity/`, `network/`,
`data/`, `media/`, `settings/`, `update/`, `platform/` and
`diagnostics/`. A directory owns cooperating sources, never just one
`.cpp/.hpp` pair. See `docs/15-ui-app-boundaries.md`.

The scene-graph renderers share `ui/render/` as `stroke`,
`superellipse` and `sparkline`. QML source files live in feature
groups beneath `ui/components/`; the physical source paths are registered
in `ui/components/source_paths.json`. Public QML component names,
singleton names and their `Farcaster.Client` resource aliases stay stable,
even if a physical source filename is shortened.

Browser-visible files in `ui/wasm/` retain their public URL filenames:
changing them requires a separate installer, service-worker and deployment
migration. Always update CMake, tests, localization checks and architecture
guards when moving any UI source. Keep provider-neutral domain code out
of the Qt presentation boundary.

## Do not prematurely custom-render everything

The first implementation may use optimized Qt Quick delegates where they meet performance targets.

Custom scene-graph rendering should be introduced when benchmarks demonstrate a meaningful bottleneck.

The key requirement in Phase 0 is **renderer replaceability**, not premature renderer complexity.

## Timeline separation

```text
FeedEngine / ChatTimelineEngine
          ↓
      Snapshot/Diff
          ↓
Presentation Model
          ↓
Renderer
```

The renderer must not own network, persistence, ranking, or synchronization logic.

## Thread/executor model

Conceptual responsibilities:

```text
UI/Main thread
  input, tiny state commits, layout scheduling

Qt Render/Scene Graph thread
  GPU rendering

Network executor
  HTTP/WebSocket/coroutine I/O

Database executor
  SQLite reads/writes/migrations

Sync/model executor
  reconciliation, timeline updates, normalization

Media worker pool
  image/video metadata/decode/preprocessing

Crypto worker
  signing/encryption/decryption where appropriate
```

Exact executor topology may evolve, but expensive work must not drift onto the UI thread.

### Shutdown ownership

Responsibility: the native composition root stops network admission and drains
background work before Qt application destruction disables event delivery.
Capability origin: Local. Mandatory for the native UI; absent from the
provider-free core. Public contract: an application-scoped shutdown owner and a
Qt transport request scope, both idempotently stoppable. Dependencies: Qt Core
and the Qt HTTP adapter only. No new persisted or local domain state is created;
offline/cache behavior is unchanged. Shutdown reports `Unavailable` for stopped
HTTP work, does not retry or fail over, and never treats an interrupted write as
proof that the server rejected it.

Every background job must either own its inputs or have an owner that joins it
before releasing borrowed dependencies. A `QPointer` or cancelled observer alone
does not cancel network work. Blocking Qt HTTP requests must register with the
application request scope: stopping it rejects subsequent requests and queues
abort on each reply's owning thread. The global Qt pool is drained while
`QCoreApplication` is still alive, including early-return cleanup. Do not rely
on the Qt application destructor to drain event-driven workers, detach them, or
force-terminate them to hide a lifecycle defect. Dedicated executors/reactors
remain RAII-owned and must finish before application destruction.

Workers must not use `BlockingQueuedConnection` to wait on the GUI during
shutdown. Platform launch requests use a shutdown-aware dispatch gate: pending
calls are rejected and their waiters wake without another GUI event. Dispatch
also has a deadline while the application is running; timed-out callbacks must
not launch a browser later or capture references to expired caller stack data.

Tests proving this boundary use a local server that deliberately withholds a
response, exercise GET/POST, queued/follow-up requests, normal quit and scope
destruction, and enforce a process timeout. Smoke modes disable live insights
and therefore cannot alone prove shutdown with active market requests.

For native UI shutdown, the composition root also has an explicit QML
teardown phase **after** `QGuiApplication::exec()` returns and **before**
the runtime/controller owners are destroyed. It stops admitting new
background requests and joins the bootstrap worker. It gives pending QML
incubation a bounded final pass while contexts are live, then detaches the
incubation controller. It releases window content and remaining popups before
destroying the overlay. When a popup is a
`Loader.item`, deactivating the loader clears its reference and schedules
popup deletion. The teardown drains that deletion while the overlay is still
alive. It then synchronously destroys the QML roots, drains deferred cleanup,
and collects JS garbage while the GUI dispatcher is still installed.
This addresses the lifetime gap behind warnings about incomplete QML object
creation and attempts to start timers after an event dispatcher has gone.
The same sequence applies to macOS, Windows, Linux, Android and iOS;
WebAssembly retains its browser event-loop lifetime.

Qt Creator's `QML debugging is enabled` is a **Debug-build** diagnostic.
It is not a production logging feature. The macOS Text Services
`TSM AdjustCapsLockLEDForKeyTransitionHandling` line originates outside
GenyCaster and is not a QML teardown error. Qt engine/timer warnings are
not hidden through message handlers or logging flags: the native shutdown
sequence must be verified by a real close-after-use test on each platform.

## Hard UI-thread prohibitions

Never perform on the UI thread:

- network I/O;
- database I/O;
- JSON parsing of provider payloads;
- cryptographic operations;
- image/video decode;
- large persistence serialization;
- complete timeline rebuilds for incremental changes;
- large provider-to-domain normalization passes.

## Deterministic timeline layout

### Explorer magazine presentation

Responsibility: the Explorer presentation can arrange existing cast rows in
independent, variable-height columns. Capability origin: Local; optional visual
composition, with the existing timeline available. Public contract: a saved
magazine/timeline choice and target card width (420, 500 or 640 logical pixels).
The default targets two roughly 500-pixel columns; small cards may use three.
Narrow windows fall back to one column. Home and both shell rails retain their
existing composition.

Canonical data/invariants: casts, provider ordering, pagination, actions and
stable identities remain owned by the existing feed. New cards are assigned in
source order to the shortest estimated column; their assignment stays fixed
while metadata loads. Reordering or changing the column count recomputes lanes.
Dependencies: existing QML cast presentation and feed model only. Expected
failures: missing metadata/images keep the existing fallback; pending delegates
use estimated heights. Local state: display preferences in the existing
Explorer QSettings category; measured heights are transient per item/width.
Offline behavior, provider policy/disablement and failover semantics are
unchanged: this presentation consumes cached rows and introduces no requests.

Only near-viewport cast trees are instantiated; offscreen slots retain measured
geometry. Layout work is coalesced, and idle geometry changes preserve a visible
cast anchor. Required coverage: mixed heights, column containment, bounded live
delegates, append/reorder/reuse, resize, return from detail, RTL, keyboard scroll
and existing pagination/interaction paths. Source implementation is separate
from Qt runtime qualification; do not infer rendering or frame-time results
from a source review.

### Native viewport-window Magazine (November 2026)

`FeedRowsModel::reconcile()` accepts an ordered snapshot of primitive, stable
roles from Explorer and Profile, then emits Qt model insert/move/remove/change
notifications in C++; changes with almost no shared IDs use one bounded reset.
Heavy cast payloads stay keyed in the presentation surface and never become
variable-typed `QAbstractItemModel` roles. The Qt model is GUI-thread-owned;
network, decode and persistence still execute through the existing read workers.

`MasonryWindowModel` in `ui/app/social/feed_rows.{hpp,cpp}` owns numeric
heights, lane assignments, RTL coordinates, stable-ID lookup, cached samples
and per-lane source indexes. Its `QAbstractListModel` exposes **only** the
viewport and adjacent retention range to `FeedMasonryView.qml`. A Repeater
over that *windowed model* is intentional; using the full source model in a
Repeater is forbidden because that would instantiate one QML slot per cast.
Viewport admission is found by per-lane binary search, and adjacent delegate
identity is reconciled incrementally instead of resetting the whole window on
each scroll event. Gallery text and media remain Qt Quick delegates; only
layout geometry and stable-window indexing are native.

Source updates and geometry measurement are coalesced, and a same-cast viewer
reaction revision retains the previous painted height until new content
provides a real measurement. The cover/header instances are retained across
Magazine/Timeline toggles so the banner is not re-incubated on every switch.
Height samples are keyed by stable identity, revision and layout width at
hundredth-pixel precision. A narrower card must not reuse a measurement from a
24-pixel bucket that wrapped its text differently. Actual measured content
always wins. Geometry notifications name only the changed roles so moving a
slot does not invalidate its cast payload. QML coalesces measurements on a
16-ms timer; ending a wheel gesture alone does not rebuild all numeric slots.

Supporting previews incubate asynchronously after admission; admission timers
must not synchronously construct several heavy preview trees in one GUI turn.
Inline paragraphs populate only the selected text renderer, avoiding duplicate
shaping in an invisible platform-selection editor. The bounded preload window
starts cast construction before the next viewport enters, while retention
continues to preserve nearby delegates on reverse scroll.

Cast action groups reflow to additional rows when their intrinsic widths no
longer fit; they must not impose an oversized minimum width on the text/media
column or rely on clipping to hide actions. An Item wrapper reports the full
height of the action rows, and their positions use that same geometry; nested
layout negotiation must not leave the utility row outside the measured card.
Button implicit widths come from the icon/count cluster, never from flexible
spacers whose assigned widths feed back into the next size calculation.
The shell maps the floating compose
button's top into each reading viewport to reserve a separate scroll-to-top
hit area above it, including when desktop rails or the footer change bounds.

Conversation replies use the same native primitive-role reconciliation rather
than a per-hydration global revision counter. Only a cast whose visible text,
metadata, context, reaction, or engagement fields change invalidates its
delegate; unchanged sibling replies keep their QML item and measured height.
Opening another conversation explicitly clears the old conversation scope.

Verification: `tests/ui/feed_rows_model_tests.cpp` exercises real Qt model
signals and 600-row numeric geometry; `tests/ui/masonry_view_runtime_tests.cpp`
loads the production QML with a native 800-row model and checks viewport
admission and reverse scrolling; `tests/ui/feed_geometry_runtime.mjs`
tests real `ListView` delegate reuse and changing heights with Qt Quick.
These tests are **not** evidence of achieved frame-rate, production media
decode performance, or cross-device qualification. Record such metrics with
the benchmark methodology in `docs/PERFORMANCE.md`.

Feed/chat should avoid viewport instability caused by late media/reaction layout changes.

### Mobile single-image geometry

On compact phone Timeline, Profile and conversation surfaces, single photos
(including image links promoted to media) are laid out at the entire available
card width with height `ceil(width / actual_image_aspect)`. Portrait screenshots
must **not** inherit the desktop editorial 0.45 aspect clamp, the 720–900px
photo-height ceiling, or the temporary link-to-image reservation.

`CastEmbedsPanel` and `EmbedPreview` propagate the app's reactive compact
presentation to `GalleryLayout`; the desktop Magazine's intentionally compact
card styling alone must not trigger the phone mode. Provider metadata wins over
a stale placeholder reservation, and decoded aspect is retained unmodified in
the shared bounded feed cache. The heavy image still uses Qt Quick
`PreserveAspectFit` and lazy tile admission. When source dimensions are only
known after decoding, a debounced aspect commit waits until kinetic scrolling
settles; the existing native/Timeline height tracking then updates card
geometry without intentionally clipping or overlaying neighboring casts.

All single photos use the shared painted-rectangle alpha mask, including
Magazine cards, compact Timeline and temporary fitted reservations. Window
width and natural-aspect discovery must not switch a single photo back to an
opaque inverse corner cover; those covers exposed straight raster edges during
resize. Native multi-image galleries retain their direct texture path and
vector corner covers, colored from the owning card's surface. Browser galleries
retain alpha masks for both single and multiple images. Mask admission remains
bound to ready, visible media through `SuperellipseImage`.

Regression coverage includes `tests/ui/mobile_gallery_runtime_tests.cpp`
(real Qt 6.12 QML layout and delayed aspect resolution), and
`tests/wasm/explorer_profile_media_stability.test.mjs` plus
`tests/wasm/scroll_stability_regressions.test.mjs`. Full mobile-browser
scroll-performance qualification remains separate from geometry tests.

### Browser wheel input

The existing `genycaster.ui.web.wheel` presentation adapter owns wheel input
for every Qt Quick canvas viewport, including forms and popup lists. It
consumes each eligible DOM event exactly once, retains fractional pixels and
coalesces stationary-pointer bursts into one viewport update per browser
animation frame. Changing the pointer target or modifiers flushes the previous
target first. Ctrl-wheel and input outside the canvas retain their existing
browser/Qt handling rather than entering this adapter.
Modal boundaries and shifted ListView origins apply to the shared lookup.
Canvas hit testing also resolves the owning Qt window wrapper when Qt sets
`pointer-events: none` on its canvas inside a screen shadow root; requiring the
canvas itself in the event path would bypass the adapter across all screens.
DOM cancellation runs in an explicitly non-passive capture listener;
Emscripten's default-passive root callback must not call `preventDefault()`.

Direct viewport writes do not set `Flickable.moving`. Profile anchor and
entry-position timers must therefore yield to `contentY` changes immediately;
only synchronous position writes owned by the surface may bypass cancellation.
Being queued to restore an anchor is not the same as applying that restore.
These are mandatory Local presentation rules with no domain/provider, stored
state, offline or failover changes. Missing, disabled or destroyed viewports
consume no pending motion; cached content remains independently usable.
Boundary coverage: `ui.browser_wheel_fallback`, `ui.profile_wheel`, and the
browser wheel/scroll stability suites under `tests/wasm/`.

Long-term layout engine should support:

- cached text layout keyed by entity ID + width + font scale + theme-relevant parameters;
- known media aspect ratios before full decode where possible;
- stable variable-height estimation/calculation;
- incremental invalidation;
- exact viewport anchoring when older/newer content is inserted.

## Media pipeline

Conceptual pipeline:

```text
URL
 ↓
Cache lookup
 ↓
metadata/thumbnail
 ↓
worker decode
 ↓
GPU texture
```

Requirements:

- priority by viewport proximity;
- cancellation;
- request deduplication;
- memory-pressure handling;
- disk cache;
- reduced expensive work during high-velocity scroll where appropriate.

## Prefetch and navigation

Later phases may implement:

- adaptive prefetch based on direction/velocity/network/memory/battery;
- predictive navigation data preparation on pointer/touch-down with cancellation if navigation does not complete.

These are optimizations, not domain semantics.

## Engineering performance targets

Targets are budgets to test, not claims of achieved performance:

```text
touch → visible response       ≤ 1 frame where feasible
optimistic local insert        ≤ 16 ms target
cached conversation open       < 100 ms target
warm resume                    < 150 ms target
cached feed first paint        < 250 ms target
60 Hz flows                    near-zero dropped frames target
120 Hz                         first-class design target
UI-thread network/DB/JSON      0
```

All targets must be validated on a real device matrix before being treated as achieved.

## Device matrix direction

Performance testing should eventually cover:

- current iPhone flagship;
- older supported iPhone;
- current Pixel/Android flagship;
- mid-range Android;
- low-memory Android;
- Apple Silicon macOS;
- Windows x64;
- Linux desktop.

## Apple SDK build warnings and native Mini App integration

The macOS adapter at `ui/app/miniapp/browser_macos.m` uses Apple's modern
`WKWebView`, **not** the deprecated `WebView`/WebKitLegacy class. Earlier
umbrella imports (`AppKit.h` and `WebKit.h`) pulled unrelated legacy SDK
symbols, including OpenGL/ColorSync declarations, into the translation unit.
The adapter now imports only its directly used AppKit, WebKit and
QuartzCore class headers. Apple Clang's subsequent C++26 build revealed
that `WKWebViewConfiguration.h` and `WKNavigationDelegate.h` forward-declare
`WKPreferences`, `WKNavigationAction` and `WKNavigationResponse` rather
than providing their property definitions. Each class's concrete WebKit
header is now imported directly, and the CMake SDK probe includes the
same declarations; restoring umbrella headers is not necessary.
The November 2026 macOS clean-build log confirmed
that this did **not** fully resolve the SDK problem: upstream LLVM Clang 23,
running in C++26 mode, diagnosed mixed-enum operations in Apple
`CGImage.h` and `ColorSyncDeprecated.h` as hard language errors. C++26
(P2864R2) removed these implicit mixed-enum operations, so this is not
a missing cast in GenyCaster's Mini App logic.

The macOS adapter now separates the C++26 Qt host from the pure
Objective-C AppKit/WebKit implementation using a narrow opaque C ABI.
The C++26 file browser_macos.cpp owns Qt URLs, JSON validation, localization,
origin policy, and Mini App callbacks. browser_macos.m owns WKWebView and
the native view lifecycle. browser_macos_native.h defines the GUI-thread-only
handle and borrowed-string callback contract.

AppleClang compiles the native implementation in Objective-C mode, avoiding
C++26 mixed-enum restrictions on legacy SDK headers. Core and bridge C++
remain C++26. No Python-generated SDK copies or Clang VFS overlays are needed.
macOS builds and runtime tests must still verify both supported architectures.

**No `#pragma clang diagnostic ignored`, `-Wno-deprecated-declarations`,
or other diagnostic-suppression workaround is used.** A warning in Apple's
SDK headers is not evidence that GenyCaster calls the corresponding legacy
API; do not port absent speech or ColorSync features as a workaround. The only app-owned deprecated
call reported by the November 2026 build, `NSBox.borderType`, was removed:
the Mini App loading background is now drawn by an opaque `NSView` subclass
that repaints when the system appearance changes. Avoid replacing it with a
transparent `NSBox`, because that would reveal web content behind the
loading overlay.

Other actionable warnings from that build were fixed in their owners:
the custody phrase scan explicitly converts characters to unsigned before
`std::isspace`; the Mini App FID authorization comparison uses an exact
JSON integer instead of converting a `uint64` to `double`; unused lambda
captures and aliases were removed. QML's generated `InitialSetup_qml.cpp`
AOT integer-narrowing warning was caused by a QML `Array.indexOf()`
expression inferred as `qsizetype` before assignment to an `int` slot.
`InitialSetup.qml` now uses boolean `includes()` to avoid the narrowing
without touching the Qt-generated translation unit. If a new generated
warning appears, trace it back to its source QML expression instead of
silencing the compiler.

**SDK consistency:** the reported OpenGL `-Wavailability` warning includes
both `/Applications/Xcode.app/.../MacOSX.sdk` and
`/Library/Developer/CommandLineTools/SDKs/MacOSX27.sdk` in the same
diagnostic. That indicates inconsistent SDK headers/availability macros
during this invocation, not an OpenGL call made by GenyCaster. Verify:

```sh
xcode-select -p
xcrun --sdk macosx --show-sdk-path
xcodebuild -version
printf '%s\n' "$SDKROOT"
```

Configure the active developer directory and Qt Creator's CMake kit to use
one consistent Xcode SDK, then rerun CMake with a fresh cache if the SDK path
changed. Do not disable the project's availability checks or switch to
deprecated OpenGL APIs. Official references:
[Apple NSBox borderType](https://developer.apple.com/documentation/appkit/nsbox/bordertype),
[WKWebView](https://developer.apple.com/documentation/webkit/wkwebview/),
[AVSpeechSynthesizer](https://developer.apple.com/documentation/avfaudio/avspeechsynthesizer),
[Xcode command-line tool settings](https://developer.apple.com/documentation/xcode/configuring-command-line-tools-settings).

## Qt Quick and C++ ownership — current audit

GenyCaster's UI is **one adaptive Qt Quick application**, not a separate
mobile application. Its cross-platform executable entry, Qt-facing controllers,
Mini App adapters, runtime composition and QML application window live in
`ui/app/`. Platform packaging properties are isolated in `properties/`; operating-system code adapters remain in `src/platform/` and narrowly owned `ui/app/` files,
and visual resources/components remain in `ui/render/`, `ui/components/`,
`ui/theme/` and `ui/assets/`. The retired demo data is not part of the QML
module.

A source inventory in November 2026 found **156 shipped component QML files**
with roughly **57.9k lines** and around **695 named JavaScript functions**.
These counts indicate where to inspect responsibilities; they do not measure
runtime performance, duplicated logic or how many lines should be removed.
The largest imperative surfaces include FeedSurface, ProfileSurface, AppShell,
GenyVideoPlayer, NotificationSurface and ComposerDrawer.

| Responsibility | Preferred owner | Why |
|---|---|---|
| Page layout, themes, accessibility, animation, declarative bindings | QML | Native reactive UI; translating it into C++ adds boilerplate and can weaken iteration |
| Canonical content normalization, security checks, token/URL parsers | C++ domain/application or bounded presentation adapter | Shared behavior, typed contracts, fuzzable tests and trusted input boundaries |
| Network, image/metadata fetching, cancellation, retry and caching | C++ provider/transport workers | No GUI-thread I/O; bounded memory and explicit ownership |
| Feed models, reconciliation, paging and stable item identity | C++ presentation/application | Incremental model updates avoid large JS list transformations |
| Playback state, Mini App permissions and signer transitions | C++ lifecycle/authority owners | Centralized state machines, scoped permissions and testable failure cases |
| Numerical chart sampling, decimation and coordinate generation | C++ rendering helper | Deterministic arithmetic outside reactive JavaScript; QML continues painting |

**First small migration:** `ui/components/content/TokenSparkline.qml` went from
**138 to 48 lines** by moving finite-value filtering, bounded decimation,
smoothing and point generation to `ui/render/sparkline.cpp`.
The Shape/PathPolyline and color behavior remain declarative. This is not
evidence of a frame-time improvement; `ui.token_sparkline_geometry` exercises
the C++ geometry and platform rendering still requires live tests.

### Candidates for incremental migration

1. **FeedSurface, ProfileSurface and AppShell** — inventory each JavaScript
   function. Move state reconciliation, repeated view-model transformations,
   navigation state machines and policy checks into existing C++ controllers;
   keep local UI focus, anchors, transitions and layout bindings in QML.
2. **ComposerDrawer and rich media surfaces** — move text validation,
   revision-aware draft persistence, media admission and parser work into C++.
   Existing C++ models and QML renderers must remain the single authorities;
   avoid new parallel implementations.
3. **TokenSemantic and locale helpers** — migrate *canonical* token locator
   parsing and input normalization to a typed C++ adapter, while preserving
   `qsTrId` lookups and locale-revision bindings where Qt translation updates
   need them.
4. **GenyVideoPlayer / Mini Apps** — review asynchronous state ownership,
   request lifetime and permission transitions. Keep interaction animations
   and platform-specific visual composition in QML. Never confuse visual
   component size with an automatically safe refactor.

**Migration gate:** preserve QML public properties and signals; add behavior
tests before replacing a JavaScript helper; check desktop/compact/RTL behavior,
native/WASM runtime and package resource aliases; benchmark hot paths; and
delete the old JS function only after the C++ implementation has matching
semantics. No goal of "zero JavaScript" is appropriate for a declarative UI.


## Frosted overlays and Neon surfaces — November 2026

The user-supplied **Genyleap Hub Neon UI Kit v0.4.5** is a visual
reference, not an alternative product theme module. GenyCaster retains its
own `Theme`, superellipse renderer, typography, accent and layout policies.

- `DrawerBackdrop` owns the shared frosted overlay for `GenyDrawer`,
  `GenyModal` and `GenyAdaptiveDialog`. The native renderer uses the
  UI Kit's **two-pass Gaussian** shader; the capture is frozen after opening
  instead of continuously replaying the underlying feed. The snapshot scales
  with device-pixel ratio but caps its longest edge at 4096 pixels.
- Settings is an **edge-to-edge, full-viewport inspector** on desktop
  (`GenyModal.fullScreen`) and on mobile (`GenyDrawer.fullScreen`).
  Its opaque surface has no rounded outer corners, backdrop blur, scrim,
  glow, or fullscreen opacity animation. No hidden workspace texture is
  captured during theme changes. Other transient dialogs retain their
  existing inset geometry and frosted material.
- When an overlay actually exposes the underlying workspace, the optimized
  `DrawerBackdrop` option still uses a frozen, downsampled MultiEffect
  snapshot (at most 48% of the logical viewport and a 1440 px edge), with
  coalesced refreshes after palette updates.
- Settings uses seven on-demand page loaders rather than constructing every
  invisible inspector. Palette switching temporarily bypasses per-surface
  material tweens so a mode change cannot queue hundreds of competing color
  animations. Interaction/hover animations resume after the palette settles.
- WebAssembly uses a deliberately lower-resolution, on-demand MultiEffect
  snapshot to avoid expensive full-screen GPU passes on the browser's main
  thread. Missing or unsupported texture capture keeps the scrim rather than
  silently turning a popup into a non-modal surface.
- `sourceItem` must reference the **workspace behind the popup**, never
  `Window.contentItem`, `Overlay.overlay`, or the popup itself. Callers
  directly hosted on Overlay must supply the real workspace explicitly.
  Changing the source hierarchy requires a recursion/hidden-content audit.
- `NeonSurface` is the single shared material owner. It inherits
  GenyCaster's retained `Superellipse` geometry and keeps filling, stroke,
  focus, opacity transitions and Neon in the **same component**. `NeonHalo`
  projects the pointer onto the actual n=4 Lamé outline using the UI Kit's
  bounded closest-point calculation, preserving the last sample on exit to
  prevent jumps. The legacy separate overlay implementations are retired.
- `NeonStatePlate` uses the Kit's independent selected/hover/pressed opacity
  layers with a focus stroke drawn last. Tabs, sidebar navigation and ComboBox
  menu rows share that state machine instead of repainting a single abrupt
  rectangle.
- Primary buttons, floating Compose, popup surfaces, navigation capsules,
  setup cards, KPI summaries, input fields, text areas, switches, ComboBox,
  multi-select, the Pro badge and feed-pulse summary now use those shared
  materials. Parent Control hover may be passed explicitly to compensate
  for pointer delivery on `Control.background`.
  Repeated plain feed rows **do not** allocate Neon shaders by default.
  Ambient rims are stationary on touch displays; only real busy states orbit.
- Material paint transitions are independent of the Neon preference. Turning
  off Neon removes only the decorative rim without disabling regular hover,
  pressed, selected or keyboard focus feedback.
- The saved `Appearance → Neon edge lighting` preference controls visibility
  independently of energy saving. Reduced Motion or power saving stops **only
  light movement**, preserving the selected Neon skin as a static material.
  The loading animation never stands in for real task progress.
  Repeated feed rows do not instantiate permanent shader animations.
- Wallet approval retains `NoAutoClose` and does not treat background taps
  as cancellation. Full-screen media viewers intentionally retain their
  dark, high-contrast presentation instead of blurring the media.
- GLSL sources are compiled offline with the official Qt 6.12 `qsb` tool.
  Portable, versioned `.qsb` shader variants are checked in and bundled via
  `qt_add_resources` so every release job does not need ShaderTools installed.
  The resource paths are `/genycaster/effects/gaussian.frag.qsb` and
  `/genycaster/effects/neon.frag.qsb` on **all configured targets**.

Verification: `tests/wasm/neon_surface_contract.test.mjs`, Qt 6.12
CMake configure and individual qsb compilation. The 2026-11-15 Linux
**headless Qt Quick material smoke** additionally loaded copies of the real
`NeonHalo`, `NeonSurface` and `NeonStatePlate` with a mock Theme and
mock Superellipse shape: with Neon on it recorded 25,241 bright pixels
and a maximum channel value of about 0.67; with Neon off it recorded
19,496 bright pixels and a maximum of about 0.27. Both executions exited
zero with no shader/QML runtime warnings. This compares the **material
layer**, not the GenyCaster app or the production QSG geometry.

These results do **not** establish full native rendering quality: opening
multiple nested drawers, mixed DPR, light/dark, Persian/Arabic RTL,
keyboard and touch dismissal, Windows/macOS/Linux/Android/WASM GPU
performance and reduced motion still require real device smoke tests.

### GenyHub Kit hover parity and QML lifetime repair — 2026-11-15

The first port was not behaviorally equivalent to the attached Kit. The
repair follows source files from genyleap-hub-neon-uikit-v0.4.5-source.zip,
not a screenshot or attempts to amplify an already-visible glow:

- `NeonGeometry.js` uses the Kit's arc-length table and closest-point
  projection and is registered as `components/NeonGeometry.js` in the
  flattened `Farcaster.Client` QML module. The old approximate `orbitPoint`
  implementation and QML-local corner minimizer are retired.
- `NeonHalo.qml` samples **synchronously** in property change handlers.
  `Qt.callLater(samplePointer)` is forbidden in transient delegates: those
  QML items can die before the callback runs, producing `invalid context`
  and `orbitPoint ... is not a function` errors. The active NumberAnimation
  is destroyed together with the Halo.
- `NeonStatePlate` matches the Kit: separate selection/hover/pressed/focus
  plates, independent short opacity transitions, **no permanent Neon**
  on TabButton and ComboBox menu rows. The Sidebar navigation items instead
  have a separate `NeonHalo`, as in the reference app.
- `SideNavigation` has a shared passive pointer across the whole Sidebar.
  Each `NavItem` maps that pointer to its own space and uses the same
  95-logical-pixel proximity envelope as GenyHub. This keeps reflections
  continuous across gaps between adjacent rows.
- Ordinary enabled `ActionButton`s keep their Neon interactivity stable
  when hovered becomes false. Previously the loader unloaded immediately
  on mouse exit, cutting off the fade-out.
- The fragment shader returns to the Kit's one-logical-pixel antialiased
  edge and 0.32 stationary rim. Custom wider/thicker borders from the first
  port did not match the GenyHub visual language.

**Verification:** Node geometry and surface contract tests; Qt 6.12 QML
resource-path and cache compilation; Linux Qt Quick test destroying and
recreating an active NeonHalo every 16 ms without runtime warnings;
and real mouse-event checks on a sample interactive surface.
With the reference shader, top-left pointer testing measured
259897 (left strip) vs 209355 (right strip); top-right pointer
testing measured 209379 (left strip) vs 278152 (right strip).
The pointer tests were separate Qt processes: a second synthetic
QTest mouse-move crashed the Xvfb harness even with Neon disabled.
These results are not validation of the full macOS application.

Texture-mipmap warnings, HTTP authentication failures, and shutdown
incubation messages are independent of this Neon repair until separately
traced to a common cause.

### 2026-11-15 real-desktop video: boxed-surface coverage

The 36.78-second, 3120x1944/60fps user-supplied desktop screen recording
`2026-11-15 11-53-46.mp4` shows *missing material ownership*, not a
global failure of the QSB fragment shader. The Dashboard shortcuts,
composer and most right-rail cards (0–11 seconds), Explorer magazine
casts (12–24 seconds), and Appearance controls (26–36 seconds) largely
painted plain Superellipse borders. The focused composer in the video
showed a full static blue outline, not the Kit's localized pointer glint.

The corrective coverage is deliberately semantic, not a global replacement
of every QSG Superellipse (which would decorate avatars, data dots,
loading skeletons, dividers and pressed indicators incorrectly):

- Dashboard: shortcut Repeater, both desktop/mobile composer surfaces,
  activity card and Explorer launcher use NeonSurface. The shortcut's
  existing MouseArea supplies local hover coordinates explicitly.
- Context rail: WidgetCard owns one quiet Kit-style ambient perimeter for
  calendar, assets, feed and market widgets; the asset face also has an
  independent material without disturbing its flip animation.
- Explorer: Magazine Cast cards use a low-strength ambient rim and a
  passive message-surface HoverHandler, while timeline posts continue
  using their existing non-card background and media layout.
- Stats and markets: named KPI, trend, engagement, breakdown and
  insight cards now use the shared material without altering plots.
- Appearance: color-accent box, scale controls, motion/power settings,
  range/toggle cards and grouped mobile settings are Kit panels.
- Peripheral cards: status, profile trust, Bookmarks, notifications and
  desktop Mini App store rows also provide material interaction.

**GPU budget:** primary and contextual cards use stationary ambient
reflections. Repeated quiet action buttons, saved Casts, notifications
and the Mini App store use `deferredNeon` to allocate a shader only
while hovered. A retained `hoverLifetime` continues through the
exit fade; inactive normal timeline Casts allocate no halo.
Functionality, semantics, translations, focus policies, responsive
layout geometry and user-controlled Neon preferences are unchanged.

`tests/wasm/neon_video_surface_coverage.test.mjs` guards all three
recorded scenes and the list virtualization policy; it runs in the
lightweight CI gate. `qmlcachegen` of the touched components and
Qt Quick/Xvfb screenshots with an overlaid MouseArea verify source
compatibility and real pointer glints, but do not substitute for an
end-to-end macOS UI test, particularly under Metal and HiDPI.

### Onboarding-to-composer Neon coverage — 2026-11-15 follow-up

The 93-second desktop recording (2026-11-15 12-20-36.mp4) shows that
the old `SetupPrimaryButton` and 24 native recovery fields still used
plain Superellipse backgrounds, `SetupActionCard` enabled its neon only
for showcase/primary variants, and the language wheel, consent, theme
selection, Composer editing surfaces and menu tabs were inconsistent.

Instead of giving every icon and separator its own shader, a semantic
`NeonCard` derives from the shared `NeonSurface`; actual cards and panels
opt into the common ambient rim, pointer coordinates, focus and fading.
The small decorations, chart dots, data skeletons and media textures
remain plain and do not allocate GPU effects.

Setup now gives the primary CTA, all enabled account/provider/legal
choices, language wheel, consent button, 24 sensitive recovery inputs,
appearance choices, completion badge and recovery-phrase display the
appropriate semantic material. Recovery words never enter any shader
property; the ambient recovery card is display-only.

`NeonStatePlate` preserves selection, pressed, hover and focus layers
while adding a *transient* demand-loaded glint, including unsegmented
GenyTabButtons, Settings navigation and palette swatches. Sidebar
items disable the duplicate plate glow because their own shared
proximity halo already owns it.

Composer uses Neon surfaces for its toolbar, media/insert panels,
quoted-Cast context, desktop editor container, channel search, thread
editors and clear-confirmation popup. The underlying editable text
and native input context remain unmodified.

Coverage source tests are in neon_global_setup_coverage.test.mjs and
the existing Neon contract suites. Live macOS/Metal/HiDPI visuals
and platform performance still need a device smoke run; source tests
must not be presented as equivalent to visual approval.

### Direct raster materials and scroll composition — 2026-11-27

The mobile recording shows late Home identity hydration changing the headline
height, full-content overscroll, and unstable image presentation during
scrolling. The recording alone cannot establish GPU frame timing.

Following [Neon's rendering architecture](https://github.com/genyleap/neon/blob/fd35c89c95b3982fa555be1522f50d507d468947/docs/rendering-architecture.md),
static clipped media now samples Qt's existing image texture directly through
an atlas-aware analytic contour shader. This removes the image and mask
offscreen targets for that path without a second image cache or a separate
scene graph. Fit, crop, alpha, source replacement and arbitrary contour
exponents remain supported. Animated and unsupported-backend paths retain
their existing fallback. This is a focused technique adoption, not a full
Neon dependency integration.

Admission and retention use one viewport sample per media scope. Shared
environmental reflection capture and blur retain their textures while the
active Home, feed or profile reader moves. Pull-to-refresh uses vertical
overshoot for its indicator while keeping content within bounds. Home keeps
a one-line greeting slot during identity hydration; the browser splash waits
two animation-frame turns after the existing runtime and auth readiness gates.

Verification: Qt 6.12 OpenGL pixel fixtures on llvmpipe at DPR 1, 1.25, 2
and 3; actual Qt drag/refresh fixture; native and WASM viewport policy
fixtures; shader variant reflection; 22 targeted source contracts. Actual
iOS Safari, Android, Metal and hardware frame-time/texture-memory profiling
remain separate acceptance gates. No measured device FPS gain is claimed.

#### Elastic pull-to-refresh interaction correction

The bounded-content overlay did not match the requested interaction.
Restore Qt's DragOverBounds / FollowBoundsBehavior and the shared indicator
inside the real overscroll gap for feed, masonry, profile, notifications and
bookmarks. Refresh remains a single top-origin drag/release action. The
reading canvas returns elastically to its resting position. Direct raster
materials, viewport lifetime hysteresis, reflection motion gating and
startup readiness changes are unchanged.

### Startup motion and mention lookup continuity

Native desktop and iOS animate the existing QML launch mark and fade the same readiness-gated cover; Android 12+ retains the animated system SplashScreenView until the first presentable Qt frame; its legacy Qt drawable is transparent, preventing a second branded intro. The system view performs the exit fade. Earlier Android releases retain the OS-provided static starting drawable; no extra QML intro is inserted. The iOS launch storyboard remains static until the runtime owns the view. WASM starts its mark animation only when the boot content is actually shown, and both warm and cold launches retire the cover on opacity transition completion (bounded timeout fallback). Reduced-motion preferences disable the runtime fades; Android's system animator policy governs its OS-owned entrance.

Mention suggestions use the account-compatible indexed reader, with the existing cache-first read service as a fallback on empty/unavailable results. HyperSnap writers may select both legacy Farcaster FIDs and native FIDs; legacy writers exclude native-only FIDs. Result updates are scoped to request generation and authenticated account epoch; decimal FID strings cross the QML selection boundary without JS rounding. WASM alone reserves a bounded suggestion rail to prevent DOM occlusion; native compact and desktop suggestions use a caret-aligned, scrollable popup confined to the editor viewport. Native marked text participates in lookup without committing the IME until explicit selection. Error and genuine empty-result states are distinct. Native packaging and device interaction remain separate acceptance gates.

The native mention popup intersects the mapped editor viewport with the live keyboard rectangle and computes its position and height together. Android also consumes only actual docked IME overlap when its overlay has not already resized. The rich editor uses the Theme's proportional line height in its HTML projection, leaving the authored AST and UTF-8 wire content unchanged.
