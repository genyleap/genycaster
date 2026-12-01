# Desktop notification pilot — no vendor push account

## 1. Local OS presentation (no server)

Build the default desktop Genycaster target, with GENYCASTER_ENABLE_APPLE_PUSH=OFF
and GENYCASTER_ENABLE_WINDOWS_PUSH=OFF. On macOS, the companion should be in
Contents/MacOS/GenycasterNotify beside Genycaster. On Linux and Windows it is
beside the main executable. Run it explicitly:

```sh
./GenycasterNotify --check
./GenycasterNotify --test-notification
```

On macOS use the actual bundle executable for the current native receiver diagnostics:

```sh
./Genycaster.app/Contents/MacOS/Genycaster --desktop-session-receiver --check
./Genycaster.app/Contents/MacOS/Genycaster --desktop-session-receiver --test-notification
```

The legacy companion binary is still staged for compatibility; the default macOS transport now dispatches the independent accessory process through the actual bundle executable before GUI initialization. The first command
reports private-storage, TLS support and local presentation availability; on macOS
it also reports dockHidden=true for the accessory-only companion.
The second requests a generic local notification and exits; it neither reads a
device binding nor contacts the server. A successful request does not guarantee
the OS displays a banner. Verify the banner visually and review OS notifications,
Focus/Do Not Disturb, and system tray settings if absent. Do not use a production
account to diagnose this local step.

## 2. Isolated server qualification

Use an isolated account-sync database and an administrative migration role;
apply the normal ordered migrations through 022, including 017–022. The API
role must have the documented restricted grants, not database-owner authority.
Run the notification HTTP, worker, transport and PostgreSQL lifecycle suites.
Create a private operator-owned config file (mode 0600). Generate a new 32-byte
encryption key with a cryptographically secure generator; retain it in protected
server storage. Never commit it or output it in logs. For the desktop pilot use
only the linux-session transport (the historical wire name), with its empty
options object. Set enrollment to ["linux-session"] and enrollmentPrincipals
to the exact authenticated network:decimal-FID of the test account. An empty
allowlist denies everyone; omission allows all eligible verified accounts to
enroll. This is an enrollment gate, not a revocation mechanism for previous
subscriptions. Explicitly revoke existing subscriptions if retiring a pilot.
Do not enable public enrollment until device QA succeeds.

Set GENYCASTER_PUSH_CONFIG_FILE to the protected path for both account-sync
and notification-worker, using the existing restricted database credentials.
Configure actual indexed notification sources for each tested network, not
unverified raw protocol endpoints. Start the worker separately. A desktop-only
pilot requires no Google, Apple or Microsoft credentials. A Buzz delivery is
transactional; external social activity requires a functioning source ingest.
No fake social-event injection is exposed.

## 3. Device acceptance

- Sign into the allowlisted account and open Settings → Notifications.
- Verify that Push notifications are on by default and the independent helper starts when supported and authorized. If permission is required, grant it using the Settings action.
- Quit the main application (not the companion). Send a real activity event
  from a second account; check the generic alert, then click it and verify
  authenticated Cast/Profile/inbox navigation.
- Quit from the status-item menu and verify both processes exit; reopen the app and verify delivery resumes.
- Disable Push notifications in Settings and repeat; check that the companion exits and no
  further local alert is presented. Repeat with account sign-out/revocation.
- Check idle CPU, resident memory, and network traffic. The current desktop
  receiver is bounded HTTPS polling, not native remote push, and requires a
  logged-in desktop session. Do not infer delivery while the computer is off
  or the helper is killed.

No production migration or deployment is implied by this runbook. APNs/WNS
remain optional; native iOS background push still requires Apple provisioning.
