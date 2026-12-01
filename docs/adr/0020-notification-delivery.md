# ADR 0020 — Scoped cross-platform notification delivery

**Status:** Accepted implementation direction for [#40](https://github.com/genyleap/genycaster/issues/40). Desktop delivery is owned by the running main application as of v1.2.0. See the current desktop decision below; earlier stages document historical implementation and qualification, not present deployment state.

## Decision

Treat the canonical inbox as authoritative and OS delivery as a bounded, best-effort wake hint. Do not keep the Qt scene graph alive merely to receive a notification. Do not require social signing authority or custody secrets for notification delivery.

The account service derives the exact issuer, protocol subject and device session from existing device authentication. It stores encrypted destination credentials with authenticated principal binding and a separate endpoint digest. Subscription registration, lookup and revocation require verified device sessions; writes also require existing CSRF protection. Device retirement and session expiry revoke subscriptions. A normal rotation of a still-valid device session transfers its existing subscriptions atomically before deleting the old cookie; repeated registration of the same destination preserves the subscription ID. Session expiration is checked before leasing and again before dispatch. A message already handed to an OS provider cannot be recalled reliably.

Trusted ingestion uses source-scoped compare-and-swap cursors, canonical event IDs, idempotent inserts and per-subscription category filtering. The delivery ledger uses bounded leases and capped exponential retry. Adapters must implement transport-specific endpoint validation, TLS, request cancellation, expiration handling, and provider response classification. The version-2 wake envelope contains only the opaque subscription UUID and canonical event ID; version 1 remains readable. The authenticated target endpoint resolves the event to an inbox, cast or profile only for the matching live device subscription. No actor, cast text, account identity, signer or arbitrary URL is sent to the lock screen.

Migrations 019, 020 and 021 remain unapplied to production. Migration 020 deliberately retires any pre-proof subscriptions; no deployed push subscriptions are expected. A new opt-in is required after migration. No public endpoint can inject a social event. Server adapters exist for FCM HTTP v1, APNs HTTP/2, VAPID Web Push and WNS raw delivery. Accepted GenyBuzz events enter the delivery outbox transactionally. A standalone worker now composes the adapters, leases deliveries and runs scheduled pruning. A bounded ingestion loop reads separately configured Farcaster and HyperSnap indexed notification sources with exact network and issuer binding, canonical event identities and compare-and-swap cursors. This is best-effort polling, not a lossless event stream; five-minute freshness, bounded pages and four-way account concurrency require throughput and provider-contract qualification before rollout. Conversation events are not yet normalized.

## Configuration and process separation

The API and standalone worker read the same operator-owned JSON file using GENYCASTER_PUSH_CONFIG_FILE; the file must not be group/world accessible. Version 1 configuration contains a 64-hex-character encryptionKey, transports (adapter-name to provider options), sources (network, HTTPS indexed origin and optional API key), and explicit enrollment (array of enabled transport names). Keep enrollment empty until qualification. The worker command is npm run notification-worker in services/account-sync, with GENYCASTER_DATABASE_URL and GENYCASTER_PUSH_CONFIG_FILE set by the operator. The file and credentials must never be committed, passed through the client, or printed. Configure the actual indexed v2 source, not an unverified raw Snapchain endpoint. The current schema does not distinguish multiple APNs topics/environments per service instance. No production worker has been started.

Android FCM packaging automatically discovers the operator-provided
`google-services.json` in the checkout root (ignored by Git). CMake generates
the four required Android values in its binary directory and verifies the
package and sender identity. `GENYCASTER_ANDROID_FCM_CONFIG` selects a different
client JSON; the legacy `GENYCASTER_ANDROID_FCM_RESOURCES` XML override is still
accepted. Without configuration, independent source builds exclude Firebase.
Official Android CI and diagnostic Android CI use the repository secret
`ANDROID_FIREBASE_CLIENT_JSON`, require FCM at configure time, and audit the
resulting APK for the manifest, resources and native receiver. Firebase client
configuration is public app identification, not server authorization. Never
supply server private keys in Android resources or CI. Server enrollment
remains independently gated.

## Platform boundaries and acceptance

| Target | Source implementation | Remaining |
| --- | --- | --- |
| Android | Optional native FCM service, permission activity, local subscription gate, token refresh, generic alert and authenticated click routing | Endpoint proof is implemented in source; Android SDK build, signed physical-device qualification |
| WASM/PWA | Browser permission, subscription/preferences, service worker, local subscription gate, authenticated target resolution and warm/cold activation | Endpoint proof is implemented in source; full WASM build and real browser/device qualification |
| iOS/macOS | Opt-in Objective-C++ APNs receiver, shared registration/proof gate, permissions, opaque activation and signing policy; macOS tray fallback | Xcode compilation, provisioned device, actual Qt delegate/cold activation and live APNs qualification |
| Windows | Opt-in C++/WinRT receiver, channel acquisition, common proof gate, raw COM activation path before GUI startup and local toast; manifest extension template | Native SDK compilation, signed package/PFN mapping, COM activation and live WNS qualification |
| Linux | Independent opt-in C++26 Qt Core/Network/D-Bus agent, scoped pull capability, acknowledgement and activation, tray fallback | Packaged AppImage/DEB and real desktop-session qualification |

Desktop fallback is not remote push and cannot wake a terminated process. Generic lock-screen content is fixed; configurable privacy remains open. Native platform qualification, signed package provisioning, provider credentials, operational key rotation, ingestion capacity and live provider contracts remain release blockers.

Native push is subject to OS permissions, force-stop/force-quit, power policies, connectivity, platform services and packaging. Never promise delivery under every termination mode. The release gate requires real signed artifacts, physical-device background/termination and activation tests, denied permission, account switch, logout, revocation, rotation, offline/retry, duplicate and privacy tests, plus measured CPU and battery behavior. Do not add a foreground service solely to simulate push.

References: [Android FCM receive](https://firebase.google.com/docs/cloud-messaging/android/receive), [Apple APNs](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns), [Windows push](https://learn.microsoft.com/en-us/windows/apps/windows-app-sdk/notifications/push-notifications/), [Web notificationclick](https://developer.mozilla.org/en-US/docs/Web/API/ServiceWorkerGlobalScope/notificationclick_event).

## Stage 2 verification

Transport tests generate ephemeral RSA/EC keys and verify the actual signatures, encrypted payload, destination allowlist and provider error classification without contacting a live push endpoint. The lifecycle scenario was exercised on an embedded PostgreSQL engine with the restricted API role. The release gate includes isolated PostgreSQL 16 fixtures for real concurrent leases and device session rotation; this CI job has not yet been dispatched for this stage. No migration or transport credentials have been deployed.

Provider contracts: [FCM HTTP v1](https://firebase.google.com/docs/cloud-messaging/send/v1-api), [FCM errors](https://firebase.google.com/docs/cloud-messaging/error-codes), [APNs requests](https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns), [APNs responses](https://developer.apple.com/documentation/usernotifications/handling-notification-responses-from-apns), [web-push](https://www.npmjs.com/package/web-push).

## Stage 3 verification

Worker/ingestion, WNS adapter and browser subscription/activation fixtures exercise the source implementation without live transport credentials. The lifecycle and authenticated target scenario was exercised using embedded PostgreSQL with the restricted API role. These are development checks, not signed device acceptance. No production migration, deployment or full release CI has been run.

## Stage 4 — Endpoint ownership and native boundaries

The API requires schema 020 and a one-time endpoint possession challenge for new or changed FCM/Web Push destinations. A challenge is bound to the verified device, session, issuer, subject, transport and exact normalized registration request. Its random 256-bit secret is transmitted only via the destination, stored only as a digest in PostgreSQL, and expires after 90 seconds. The API returns only the challenge identifier. Confirmation consumes the proof atomically in the registration transaction; failed or replayed proofs cannot create a subscription. Existing unchanged destinations can update categories without re-proving. Pending challenges are rate-limited by device and endpoint, and pruned. The browser displays a generic verification notice to respect user-visible Web Push; secrets are never placed in system notification text or activation URLs. FCM consumes the challenge in the existing native service without opening Qt. The server rejects enrollment for other transports until their possession protocol and receiver exist.

The client architecture is C++/Qt-first: preferences, account/session validation, authenticated registration and routing stay in Qt/C++. Android Java is restricted to the system lifecycle boundary (FCM callbacks, OS permission, notification display, receipt handoff), so the scene graph need not start for a background message. Avoid importing a second general-purpose application runtime to replace this small bridge. Apple needs native UserNotifications/APNs integration, Windows can use C++/WinRT, and Linux can use Qt Core/DBus without Qt Quick. These are not completed adapters.

Indexed polling now ingests all fetched fresh events in bounded batches of 100 and processes up to four accounts concurrently per source. This removes truncation within the fetched window but does not guarantee lossless delivery beyond the five-page limit; capacity testing is still required. Private conversation notifications require a real authenticated conversation event source and are not synthesized from public cast activity.


## Stage 5 — C++-first Android receiver

Decision: retain Google's small Android FCM transport and the platform lifecycle callbacks. Do not add the entire Firebase C++ SDK merely to remove a few Java entry points. Its documented default listener/forwarding mechanism still uses Android services; custom message handling may require a ListenerService subclass. Moving to a provider-displayed notification payload would bypass the process-dead local subscription and challenge gate. Instead the FCM data-only service loads an independent, Qt-free C++26 JNI shared library (genycaster_push_receiver). The platform-neutral receiver policy validates the wake, distinguishes proof messages from alerts, bounds proof state, rejects stale token completions, gates activation to the stored subscription, suppresses consecutive duplicates, and tracks the acquired token's rotation epoch. Java owns only Android/Firebase API calls, callbacks, notification construction, private SharedPreferences, and the asynchronous platform token-deletion fence. No provider SDK type or raw JNI call crosses into the account controller.

When the Qt application is running, the separate AndroidPushBridge uses QJniObject and dynamically registers a native wake callback with QJniEnvironment. Only a reason enum is queued to the Qt event loop; the callback never includes a token or proof. With successful registration the idle timer is stopped; operations in progress retain a bounded polling/timeout path, and foreground polling is the fallback if callback registration fails. Foreground and account session reconciliation remain asynchronous. A monotonic registration generation prevents late completions after cancellation, and a persisted rotation epoch prevents binding an old token from clearing a concurrent rotation.

The JNI library is built and packaged only when Android FCM client configuration is supplied. It does not link to the UI or Qt. The C++ policy is host-tested with GCC 16 C++26, and the exact JNI receiver sources were compiled and loaded by a host JDK with JNI checking enabled; the host binary depended only on the standard C/C++ runtime. These checks do not prove Android NDK compilation, Android process-dead FCM delivery, or APK behavior. Device and production qualification remain mandatory. Apple, Windows and Linux independent native receivers remain outstanding.

References: [Firebase C++ messaging setup](https://firebase.google.com/docs/cloud-messaging/cpp/get-started), [Firebase Android receive](https://firebase.google.com/docs/cloud-messaging/android/receive-messages), [Qt 6.12 JNI](https://doc.qt.io/qt-6.12/qjnienvironment.html).


## Current desktop decision — single application process (1.2.0)

The owner-approved desktop contract supersedes the independent-process and
companion packaging decisions recorded in stages 6, 8–10 and the later macOS
accessory correction below. Genycaster itself owns the asynchronous HTTPS
session receiver. Close-to-Tray/minimize keeps delivery active; explicit Quit,
sign-out, revocation or process termination stops it. No companion executable,
accessory dispatch mode, autostart or second tray is shipped. The private
binding revision retires older companions; a local lock prevents concurrent
delivery during upgrade. The authenticated account controller starts delivery
only for a verified device session and enabled subscription. A receiver failure
stops the receiver, not the GUI. The wire name linux-session, scoped capability,
leases, deduplication, read watermarks, private preview opt-in, localization,
and authenticated target resolution remain unchanged.

Linux presents via freedesktop D-Bus; macOS presents through UserNotifications
in the actual application bundle; Windows reuses the single existing Qt tray.
Windows presentation remains best-effort (no OS acceptance receipt). Mobile
FCM/APNs and browser Service Worker paths are unaffected; optional provisioned
desktop APNs/WNS remain outside the default release configuration. Native
desktop presentation and resource qualification remain open.

### Historical stages (superseded desktop process decisions)

## Stage 6 — Independent Linux desktop session

Linux has no universal OS push broker. The opt-in GenycasterNotify companion runs independently of the GUI in the current logged-in desktop session. It links Qt Core, Network and DBus only and uses the freedesktop Notifications service. It is a bounded HTTPS pull transport (15–18 seconds idle, backoff to 60 seconds), not an OS push service. No automatic systemd service or autostart is installed. The agent terminates when its private session binding is removed or replaced, the session bus disappears, or the server rejects its capability. It can be restarted by the authenticated UI on reconciliation. It cannot deliver after logout from the desktop session, power-off, or force-killing the companion.

A 256-bit random capability generated by the local device is stored only in the owner-private runtime directory, not in normal settings, arguments, QML or social credentials. It has no third-party routing address, so no external endpoint-possession challenge is needed. Registration still requires the existing verified device session and CSRF. The API accepts the capability only at POST /api/v1/cloud/push/session/poll, rejects browser cookies/origins, returns an opaque wake and lease only, and accepts an acknowledgement bound to that subscription and lease. Worker dispatch excludes Linux leases. Session expiry and revocation invalidate the capability. The companion rechecks the local binding before display and activation, uses generic content, and acknowledges only after D-Bus accepts the notification. Dedupe is consecutive-event based, not exactly-once. Notification clicks hand an opaque receipt to the main app via a private local file; the authenticated target API remains the only authority for Cast/Profile navigation. A current remote subscription suppresses the process-alive tray fallback.

Configuration: add an empty object linux-session to the operator transport map and explicitly include linux-session in enrollment only in a qualified environment. The existing schema already supports linux-session. The packaging scripts stage the companion alongside Genycaster for both AppImage and DEB. GCC 16 C++26 linked the receiver, and its ELF dependencies contain no Qt Gui/Quick/QML; the Qt Linux controller syntax check and embedded PostgreSQL restricted-role lease/revoke scenario passed. Actual packaged runtime, real desktop daemon actions, load testing and real device/server deployment remain acceptance requirements.


## Stage 7 — Apple and Windows native adapter candidates

The native bridges implement the same C++ account-controller contract as Android and Linux. Migration 021 extends the atomic destination-ownership proof ledger to APNs and WNS. The shared server-side transport configuration accepts these only when explicitly enrolled; keep enrollment empty until qualification. The Windows adapter uses the Entra OAuth v2 endpoint with the WNS scope and validates token-query channel URLs.

Apple: opt in with `GENYCASTER_ENABLE_APPLE_PUSH=ON`. Ninja iOS development signing requires an exact Push-enabled profile; simulator builds are rejected. macOS/Xcode builds require explicit signed entitlements (`GENYCASTER_APPLE_PUSH_ENTITLEMENTS`); macOS local signing requires the matching profile (`GENYCASTER_MACOS_PUSH_PROFILE`). The small Objective-C++ boundary uses C++20 because CMake's Objective-C++26 compiler detection is unavailable; the main application retains C++26. It adds only absent remote-registration callbacks to the expected Qt native delegate, refuses to replace a pre-existing notification-center delegate, and runs shared C++ policy on the main thread. Real Qt 6.12 delegate compatibility and cold activation must be tested. APNs may display the fixed generic alert before the application can check its binding; an already accepted alert cannot be reliably recalled after logout. Only the opaque receipt is resolved through the authenticated API. A single server instance currently supports one APNs topic/environment; do not mix development and production tokens in that deployment.

Windows: opt in with `GENYCASTER_ENABLE_WINDOWS_PUSH=ON`, a generated Windows App SDK C++/WinRT projection directory (`GENYCASTER_WNS_WINRT_INCLUDE_DIR`), actual Entra service principal object ID (`GENYCASTER_WNS_OBJECT_ID`), application ID (`GENYCASTER_WNS_APP_ID`) and separate stable toast activation CLSID (`GENYCASTER_WNS_TOAST_CLSID`). The generated `GenycasterPushExtensions.xml` fragment must be merged into an actual signed package manifest with the required Windows App SDK runtime dependency. The existing NSIS installer does not provide package identity. The OS package family name must be mapped to the Entra application before production background activation. No secret enters the client build. The raw COM startup path constructs a QCoreApplication rather than the graphical shell; the toast contains only generic text and an opaque receipt. The WinRT callbacks are marshalled onto the Qt thread; cancel invalidates the registration generation. Runtime package and notification permission checks fail closed. This adapter and its COM/package integration have not yet been compiled or executed on Windows.

Host verification: the server transport, lifecycle and signing-policy fixtures were exercised without provider credentials. Native Apple and Windows SDK builds, real devices, signed packages, cold activation and permission/revocation behavior remain mandatory. Conversation events still need an authenticated source; generic lock-screen content remains the safe default. No production migration, worker, release or full matrix dispatch was performed.


## Stage 8 — Desktop fallback without vendor enrollment

The default macOS and Windows builds now share the same independent desktop-session HTTPS receiver as Linux, without requiring APNs provisioning or WNS package identity. The wire name linux-session remains for compatibility; this is a best-effort pull transport, not native remote push. The same 256-bit scoped capability, lease, revocation and authenticated activation rules apply. Linux still uses Qt Core/Network/DBus. macOS and Windows use Qt Widgets' windowless system tray adapter for local display, without Qt Quick, QML or account/signer runtime. The tray API has no delivery receipt, so acknowledgements on these platforms mean an attempted local presentation, not confirmed user visibility. OS notification settings and tray behavior apply. No background autostart is installed. The companion must remain alive in the logged-in desktop session. A private POSIX directory or a per-user/session Windows directory restricted by ACL to the user and SYSTEM holds only the opaque capability and receipts. Default macOS bundle and Windows staging include the companion; the macOS deployment tool processes its dependencies and the existing signing policy remains unchanged. APNs and WNS can still be explicitly selected for provisioned builds instead of the fallback.

iOS native background push still requires Apple entitlements. On WebKit with PushManager and Notification APIs, preserve the app service-worker registration and use a push-only mode without a fetch listener or precache, so iOS Home Screen apps can use Web Push without intercepting WASM streaming. Older WebKit retains the existing worker-removal recovery. Real Safari/iOS permission, user-gesture subscription, activation, and signed desktop packaging are not yet qualified. Keep server enrollment disabled until device tests. No migration or production deployment was performed.


### Stage 9 — Desktop presentation and unread state

macOS/Windows use a single status item owned by the registered companion, with local-only menu actions to restore the main client and quit its GUI without stopping the opted-in companion. The quit receipt is bound to a per-process nonce, PID, subscription and ten-second window. Linux retains the main app's status item because its receiver has no tray. The main application uses Qt's native badge-number API while it is running; status items use a density-aware numeric red overlay and clear at zero. The bounded badge count uses the first 100 canonical indexed rows and the existing owner-specific monotonic read watermark, not delivery attempts. A snapshot of validated timestamps is held in the existing CAS cursor field; the desktop capability returns only the count and timestamps, not actor identities or message bodies. A private binding-scoped local snapshot synchronizes the visible client count/read watermark with the helper; the newer observation wins at a matching watermark. If a source is unavailable or incomplete, the last confirmed count may be stale. The existing cursor format remains accepted; no database migration is needed. The desktop receiver receives a validated category outside the unchanged wake envelope and chooses local category-specific text. Sender names, cast text and private message bodies remain excluded. OS taskbar/Dock badges depend on platform support and are only guaranteed to be requested while the graphical app exists; after complete Quit the companion status item remains. Signed native Windows and macOS visual/activation verification is still required.


### Stage 10 — Single desktop identity and borderless badges

Use the same solid-red, white-number badge renderer on every Qt status item,
without the previous white border. The macOS companion uses the process-local
AppKit accessory activation policy (no Dock tile or application switcher entry),
and its diagnostic output reports dockHidden. The main app's Info.plist and
identity are unchanged; the helper's Qt foreground-transform environment
override is removed when launching the main GUI. Windows keeps a windowless
tray companion; Linux keeps the D-Bus-only helper. The shared binding revision
retires earlier receiver processes on refresh without replacing their server
subscription. The main app retains the native Dock/taskbar number.

On iOS, foreground authoritative unread updates use Qt's native badge API; on
installed web apps they use feature-detected Badging API methods. Android's
optional FCM adapter updates an existing notification's number without posting
a badge-only notification or replaying an alert. The OS/launcher owns these
appearances; Android may show only a dot. No unverified push wake increments
an unread count. These mobile/web foreground changes do not imply an
authoritative background count when the app is closed, or enable native iOS
push without Apple provisioning. No server changes or database migration.


### Stage 11 — Default preference and shared desktop badge

The Notifications inbox is read/navigation only. Settings → Notifications
owns the background toggle, authorization status, categories and separately
labelled local desktop alerts. The preference defaults to on per local
authenticated network/FID; an explicit off persists across restarts.
Default intent is not proof of delivery or OS permission. A supported native
adapter can enroll automatically only if its permission check permits a
noninteractive acquisition; the web adapter retains the user-gesture
requirement. For Qt tray delivery the OS may suppress banners despite API
availability. Disabling retires the local gate immediately and attempts to
revoke the verified current remote subscription, including after restart
without an in-memory registration. Failed remote revocation is retried on
the next verified refresh. Existing pre-preference installations have no
persisted push-off intent, so the default applies to them too.

The session receiver and main GUI each own a separate atomic badge snapshot
in the private binding directory. Both select the latest valid observation
at the highest read watermark, scoped to the current subscription UUID.
A nonauthoritative GUI refresh publishes presence only, never an unread
zero. Directory change notifications update the Dock/taskbar and tray
without a separate network request. Repeated read actions at the same
watermark cannot overwrite a newer count. Binding revision 4 retires earlier
companions. The Qt/X11 runtime fixture verifies watcher delivery, snapshot
ordering, logout cleanup, invalid/foreign receipt rejection and duplicate
read protection. The three edited QML files compile in an isolated Qt QML
cache fixture; full native GUI and Windows/macOS device validation are still
required. The desktop helper is not a Dock/taskbar application after Quit.
There is no new server deployment or schema migration.


### Stage 12 — Provider selection and explicit tray exit

Settings groups use neutral surfaces and shared switches. Source options
are derived from configured, authenticated-owner-compatible indexed providers.
All is the default. Migration 022 adds subscription source mode and source
change time, and records the provider of queued social deliveries. Identical
canonical event IDs are deduplicated per subscription even when observed
by both providers. The existing primary inbox badge remains independent of
push source filtering; GenyBuzz is a Genycaster event independent of provider.
An explicit tray Quit suspends the desktop receiver until the next GUI launch,
without revoking the subscription or changing the saved push preference.
Close-to-background and GUI-only Quit remain distinct. Revision 5 upgrades
older helpers. Production migration 022 and a qualified independent Farcaster
indexed source are required before both source choices can be offered.


### Stage 13 — Reopen and quiet preference reconciliation

Desktop launch explicitly restores the main window. Existing-instance IPC
retries a bounded connection and reports failure rather than pretending a
reopen succeeded. On macOS Qt's application-state event restores a hidden
GUI; a reopen AppleEvent delivered to the accessory receiver is forwarded
to the verified local GUI launcher. The helper remains accessory-only and
does not reopen on ordinary tray focus. Revision 6 retires older helpers.

Routine preference refresh is throttled to five minutes per verified
account, with explicit retries and session/rotation refreshes exempt.
An already active subscription remains interactive during the background
read, and an explicit edit waits for that read to finish. A transient
refresh error preserves the confirmed delivery state. Source selection uses
the existing Mini App presentation-card visual language and actual
configured providers, not placeholder availability. No new server
configuration, provider or database migration is introduced in this stage.
Native Cocoa and full GUI runtime verification remain necessary.


### Core feature freeze and release qualification

The core source implementation is frozen at the current desktop-pilot
baseline. The remaining acceptance gates are maintained in the
[roadmap](../12-roadmap.md) and tracked by #40, which stays open.
The macOS pilot demonstrates actual banner delivery; it is not a
cross-platform production qualification. Only the desktop session
transport is enrolled in the restricted pilot. Independent Farcaster
source enrollment is deferred. No new transport, credential, enrollment
scope, service rollout or platform guarantee follows from this freeze.
Correctness, security, privacy and platform/release verification remain
in scope. Other product features remain deferred until notification release qualification.


### Release hardening — admission and receiver packaging

The desktop pull endpoint has process-local aggregate and per-capability
token budgets plus a concurrent request ceiling. Endpoint proof delivery
has a separate aggregate/per-principal budget. Raw credentials are not
retained; admission maps are bounded and idle entries expire only after
their full refill interval. This protects the single-process pilot from
unbounded parallel database work and outbound verification traffic. It is
not a distributed rate limiter or a capacity certification; edge limits
and multi-instance qualification remain required. A rate-limited receiver
uses its existing bounded retry backoff. DEB and Windows staging reject
missing companion binaries; Windows checks target PE architecture and
Qt Widgets presence. Local Windows packaging also stages the companion.
AppImage mount lifetime after main-process exit remains a release test.

### Android system notification presentation

The Android alert uses a transparent monochrome status glyph derived from the
launcher brand mark, with a localized activity title rather than a duplicate
application name. The system owns notification coloring and launcher badge
presentation; no artificial numeric unread value is inferred from a wake.
The content remains generic and the authenticated target resolution and
subscription gate are unchanged. Native Android presentation qualification
is still required after resource changes.

### Android grouped activity pilot

Android v2 receipts now support bounded separate notifications (eight active
children) with distinct PendingIntent identities, an inbox summary and
account-scoped cancellation. A legacy v1 wake remains generic. The summary
uses the authoritative foreground badge observation, not the number of
received wakes. The optional FCM adapter setting activityCategories (default
false) permits only a trusted event-kind enum on v2 activity receipts, never
proofs, actor names, account identity, content, URLs or credentials. The
public lock-screen version remains generic. Other transports are unchanged.
The pilot may enable this operator setting; a per-user content-preview
preference and private authenticated/encrypted rich content are not yet
implemented. Native Android grouped display, cancellation and activation
need device qualification.


### Device-scoped private previews

Migration 023 adds opt-in preview grants, stored as capability digests,
and short-lived encrypted event details. New grants do not expose earlier
events. The verified device must explicitly enable previews; a separate
read capability is scoped to its subscription and attempted delivery.
Expiry, category and source filters, session revocation, and local binding
checks remain mandatory. No actor, content, avatar URL, or category is
included in third-party wakes on a preview-ready ledger. Preview ciphertext
is pruned in bounded batches after ten minutes. The configured media
gateway can return small allowlisted public raster avatars as bytes; an
unavailable image falls back to text, not a device-side external request.

Android FCM, the Linux/macOS/Windows desktop-session receiver and Web Push
implement this contract. The shared settings default to private content
being hidden. Android supplies a generic public lock-screen version;
desktop and browser lock-screen presentation remains subject to OS policy.
Previously displayed OS notifications may persist outside app control.
APNs and optional native WNS still use the generic fallback until their
native private-preview implementations and provisioning are qualified.
Background numeric unread counts are not inferred from the number of wakes.
Actual native packaging, cold-start delivery, and OS presentation remain
release gates; source implementation and fixture tests are not device
qualification.


### Background language parity

Android notification strings, desktop helper presentation and Web Push
titles and descriptions now share the Qt translation source catalogs (ADR
0013). The generated resources cover all shipped languages. The chosen UI
language, not an unrelated regional format setting, controls the receiver.
The default is English and explicit System mode follows the system locale.
This is a packaging and presentation change, not a new push authorization.

Native WNS cold COM activation also reads the embedded catalog and the
persisted public UI language. The locale survives sign-out; no account data
is needed. Native APNs alerts use fixed title-loc-key and loc-key values
resolved by Apple against generated Localizable.strings resources, including
the proof message. APNs uses the OS-selected app language rather than the
Qt-only in-app override when the process is not running. Provisioned Apple
clients must ship these resources before the localized server payload is
enabled. Neither change grants native private previews: APNs and WNS remain
generic until their independent private-capability receivers and signing
are qualified. Production FCM and desktop preview activation requires both
migration 023 and a matching API/worker revision; a client update alone
cannot enable this setting.

### Rich activity presentation

Compact reply/mention/quote envelopes retain text only when the single
actor matches the explicit cast author, or when an absent author is
represented by the envelope's single actor. Fields from complementary
profiles are merged only by the same FID; grouped activity never borrows
an arbitrary actor. Reactions and recasts do not copy the original cast
text as a message from the actor.

The Account API uses the existing restricted public raster gateway and
normalizes its image bytes to a 128-pixel JPEG. Input bytes, pixels,
concurrent transforms and output bytes are bounded. No external image
URL, capability, or actor information is added to the third-party wake
or activation receipt. Existing authorization rechecks remain mandatory.

The Qt catalogs export actor/activity title templates to Web Push, Android
FCM and desktop-session helpers. An authored cast supplies the body;
actor-only activity does not invent a message. A disabled or unavailable
preview retains the generic alert. WebKit iOS web apps may ignore custom
notification icons; native APNs service extensions and native WNS rich
presentation require separate provisioned implementations and OS tests.
The desktop tray fallback is subject to OS presentation policies.

### Native macOS notification identity and Android launch continuity (2026-12-01)

The default macOS session receiver is dispatched through the actual bundle executable with `--desktop-session-receiver` before constructing the GUI or account runtime. Its accessory process still uses the existing private capability, receipt validation, preview opt-in, lease acknowledgements and shutdown rules. The GUI also registers the native notification delegate for foreground presentation and validated activation callbacks. Legacy helper packaging remains compatible; APNs-provisioned builds are unchanged. Banner/list presentation and cold activation must be qualified on a signed macOS device, independently of badge counts.

Android uses Qt's sticky native splash drawable with the same launch artwork and system light/dark canvas as the OS starting window. The QML startup cover remains an input/readiness gate but renders no second logo on normal Android startup. The native drawable is removed after a ready or diagnostic frame; system-bar contrast follows the application palette after removal. Desktop/iOS startup and WebAssembly shell behavior are unchanged. Native device visual verification remains required.
