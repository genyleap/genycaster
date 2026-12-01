# Desktop notification pilot — single application process

The default desktop build (GENYCASTER_ENABLE_APPLE_PUSH=OFF and
GENYCASTER_ENABLE_WINDOWS_PUSH=OFF) uses the running Genycaster application
for bounded HTTPS session delivery. No separate notification executable is
built or installed. Linux uses D-Bus, macOS UserNotifications, and Windows
the existing system tray.

## Isolated server qualification

Use an isolated account-sync database and administrative migration role; apply
the normal ordered migrations through 023. Use the restricted API role and
run HTTP, worker, transport, preview and PostgreSQL lifecycle tests.
Use an operator-owned config file (mode 0600) and a securely generated
encryption key. Never log the key. Configure only qualified sources and an
explicit principal allowlist with the historical linux-session transport.
Both API and worker must use the same configuration. Do not widen enrollment
or inject synthetic production activity to test the client.

## Desktop acceptance

- Open Genycaster and sign in to an allowlisted test account. Verify Settings
  reports the supported transport and enabled subscription.
- Send real activity from a second test account. Verify native banner, unread
  badge, localized generic default and authenticated click routing.
- Close to tray or minimize; repeat delivery and activation. Check that the
  main process remains alive and that there is exactly one app status item
  where the desktop supports one.
- Explicitly Quit (tray menu, keyboard shortcut or OS Quit). Confirm the
  application exits and no new desktop alert is delivered by a local receiver.
  Reopen and verify inbox/read-state reconciliation and resumed delivery.
- Disable notifications, revoke the device, switch accounts and sign out.
  Verify no subsequent alert exposes stale account data.
- Enable private previews explicitly; check consent revocation, generic fallback,
  OS lock-screen settings, bounded image decoding and localization.
- Verify CPU, resident memory and network overhead while visible and hidden.
  No separate executable, mount lifetime dependency or process-dead delivery
  guarantee applies to the default desktop transport.

On Windows, the Qt tray API confirms a presentation attempt, not actual OS
visibility. On macOS and Linux verify the native banner and activation
independently of badge changes. Optional provisioned native APNs/WNS and
mobile/browser delivery follow their own platform acceptance gates.
