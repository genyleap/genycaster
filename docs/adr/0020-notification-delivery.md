# ADR 0020 — Notification delivery independent of the UI process

**Status:** Accepted implementation direction for [#40](https://github.com/genyleap/genycaster/issues/40). Stage 2 source implementation; not production-qualified.

## Decision

Treat the canonical inbox as authoritative and OS delivery as a bounded, best-effort wake hint. Do not keep the Qt scene graph alive merely to receive a notification. Do not require social signing authority or custody secrets for notification delivery.

The account service derives the exact issuer, protocol subject and device session from existing device authentication. It stores encrypted destination credentials with authenticated principal binding and a separate endpoint digest. Subscription registration, lookup and revocation require verified device sessions; writes also require existing CSRF protection. Device retirement and session expiry revoke subscriptions. A normal rotation of a still-valid device session transfers its existing subscriptions atomically before deleting the old cookie; repeated registration of the same destination preserves the subscription ID. Session expiration is checked before leasing and again before dispatch. A message already handed to an OS provider cannot be recalled reliably.

Trusted ingestion uses source-scoped compare-and-swap cursors, canonical event IDs, idempotent inserts and per-subscription category filtering. The delivery ledger uses bounded leases and capped exponential retry. Adapters must implement transport-specific endpoint validation, TLS, request cancellation, expiration handling, and provider response classification. The generic version-1 wake envelope contains only the opaque subscription UUID. No actor, cast text, account identity, signer or arbitrary URL is sent to the lock screen.

Migration 019 is additive and remains unapplied until qualified. The API deliberately returns unavailable unless a validated transport and configured delivery store are injected. No public endpoint can inject a social event. Server-side FCM HTTP v1, APNs HTTP/2 and VAPID Web Push adapters now exist. Tests verify real JWT signatures and Web Push encryption, using simulated provider responses rather than live credentials. API runtime composition and a continuous dispatch worker are not enabled. Accepted GenyBuzz events enter the delivery outbox in the same database transaction, with consent, mute, DND and seen-state rechecks before dispatch. Social protocol source reconciliation remains unfinished. Five-minute delivery freshness and bounded seven-day event retention are implemented; the maintenance method still requires a worker schedule. Before activation, implement social source reconciliation, cursor reset policy, rate limits, metrics, operational key rotation and token/endpoint enrollment proof. The endpoint transport schema does not yet distinguish multiple APNs topics/environments within one service instance.

## Platform boundaries and acceptance

| Target | Initial source | Required before native push is advertised |
| --- | --- | --- |
| Windows, macOS, Linux | Explicitly opt-in Qt tray fallback using existing badge polling while app runs | Native receiver/activation integration; Windows packaging identity and WNS qualification; macOS APNs entitlements and topic selection; opt-in session receiver on Linux |
| Android | Shared protocol-scoped inbox and stale callback rejection | FCM server sender in source; native receiver or approved alternative, OS permission and channels, token rotation, click handling, signed build and device lifecycle tests |
| iOS | Shared protocol-scoped inbox and stale callback rejection | APNs server sender in source; native registration, provisioning/entitlements, permission, launch handling and device lifecycle tests |
| WASM/PWA | Service worker wake validation and same-origin page restoration | VAPID server sender in source; browser opt-in and subscription lifecycle, authenticated inbox routing, browser/device tests |

The desktop fallback uses the existing polling interval, suppresses old notifications at startup and alerts while the process remains alive with an inactive window. It is not remote push and cannot wake a terminated process. The Web Push receiver currently focuses or opens the app page, not an individual cast. It suppresses application-generated notification content for invalid or revoked subscriptions; browser-level policy may differ. No browser subscription UI is enabled.

Native push is subject to OS permissions, force-stop/force-quit, power policies, connectivity, platform services and packaging. Never promise delivery under every termination mode. The release gate requires real signed artifacts, physical-device background/termination and activation tests, denied permission, account switch, logout, revocation, rotation, offline/retry, duplicate and privacy tests, plus measured CPU and battery behavior. Do not add a foreground service solely to simulate push.

References: [Android FCM receive](https://firebase.google.com/docs/cloud-messaging/android/receive), [Apple APNs](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns), [Windows push](https://learn.microsoft.com/en-us/windows/apps/windows-app-sdk/notifications/push-notifications/), [Web notificationclick](https://developer.mozilla.org/en-US/docs/Web/API/ServiceWorkerGlobalScope/notificationclick_event).

## Stage 2 verification

Transport tests generate ephemeral RSA/EC keys and verify the actual signatures, encrypted payload, destination allowlist and provider error classification without contacting a live push endpoint. The lifecycle scenario was exercised on an embedded PostgreSQL engine with the restricted API role. The release gate includes isolated PostgreSQL 16 fixtures for real concurrent leases and device session rotation; this CI job has not yet been dispatched for this stage. No migration or transport credentials have been deployed.

Provider contracts: [FCM HTTP v1](https://firebase.google.com/docs/cloud-messaging/send/v1-api), [FCM errors](https://firebase.google.com/docs/cloud-messaging/error-codes), [APNs requests](https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns), [APNs responses](https://developer.apple.com/documentation/usernotifications/handling-notification-responses-from-apns), [web-push](https://www.npmjs.com/package/web-push).
