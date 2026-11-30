# ADR 0020 — Notification delivery independent of the UI process

**Status:** Accepted implementation direction for [#40](https://github.com/genyleap/genycaster/issues/40). Initial source foundation only; not production-qualified.

## Decision

Treat the canonical inbox as authoritative and OS delivery as a bounded, best-effort wake hint. Do not keep the Qt scene graph alive merely to receive a notification. Do not require social signing authority or custody secrets for notification delivery.

The account service derives the exact issuer, protocol subject and device session from existing device authentication. It stores encrypted destination credentials with authenticated principal binding and a separate endpoint digest. Subscription registration, lookup and revocation require verified device sessions; writes also require existing CSRF protection. Session deletion cascades to subscriptions and queued deliveries. Session expiration is checked before leasing and again before dispatch. A message already handed to an OS provider cannot be recalled reliably.

Trusted ingestion uses source-scoped compare-and-swap cursors, canonical event IDs, idempotent inserts and per-subscription category filtering. The delivery ledger uses bounded leases and capped exponential retry. Adapters must implement transport-specific endpoint validation, TLS, request cancellation, expiration handling, and provider response classification. The generic version-1 wake envelope contains only the opaque subscription UUID. No actor, cast text, account identity, signer or arbitrary URL is sent to the lock screen.

Migration 019 is additive and remains unapplied until qualified. The API deliberately returns unavailable unless a validated transport and configured delivery store are injected. No public endpoint can inject a social event. The initial implementation has no live event source or sender composition. Before activation, implement source reconciliation, cursor reset policy, bounded retention and stale-event expiration, rate limits, metrics and operational key rotation. Token/endpoint enrollment proof and rotation behavior must be qualified with the real transport.

## Platform boundaries and acceptance

| Target | Initial source | Required before native push is advertised |
| --- | --- | --- |
| Windows, macOS, Linux | Explicitly opt-in Qt tray fallback using existing badge polling while app runs | Native delivery adapters and receiver/activation integration; Windows packaging identity and WNS qualification; APNs entitlements on macOS; opt-in session receiver on Linux |
| Android | Shared protocol-scoped inbox and stale callback rejection | FCM (or approved alternative), OS permission and channels, token rotation, click handling, signed build and device lifecycle tests |
| iOS | Shared protocol-scoped inbox and stale callback rejection | APNs registration, provisioning/entitlements, permission, launch handling and device lifecycle tests |
| WASM/PWA | Service worker wake validation and same-origin page restoration | Browser opt-in and subscription lifecycle, Web Push sender/VAPID, authenticated inbox routing, browser/device tests |

The desktop fallback uses the existing polling interval, suppresses old notifications at startup and alerts while the process remains alive with an inactive window. It is not remote push and cannot wake a terminated process. The Web Push receiver currently focuses or opens the app page, not an individual cast. It suppresses application-generated notification content for invalid or revoked subscriptions; browser-level policy may differ. No browser subscription UI is enabled.

Native push is subject to OS permissions, force-stop/force-quit, power policies, connectivity, platform services and packaging. Never promise delivery under every termination mode. The release gate requires real signed artifacts, physical-device background/termination and activation tests, denied permission, account switch, logout, revocation, rotation, offline/retry, duplicate and privacy tests, plus measured CPU and battery behavior. Do not add a foreground service solely to simulate push.

References: [Android FCM receive](https://firebase.google.com/docs/cloud-messaging/android/receive), [Apple APNs](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns), [Windows push](https://learn.microsoft.com/en-us/windows/apps/windows-app-sdk/notifications/push-notifications/), [Web notificationclick](https://developer.mozilla.org/en-US/docs/Web/API/ServiceWorkerGlobalScope/notificationclick_event).
