# GenyCaster — Development Roadmap

**Status snapshot:** November 2026 · **Product:** Beta · **Release tag:** v1.0.0 (public prerelease)

This page tracks **implementation** independently from **qualification and release readiness**. Features that already work are not labeled “In progress” merely because cross-platform hardening or a broader release test matrix remains. A source implementation does not imply a released or fully tested capability on every platform.

## Status key

| Status | Definition |
|---|---|
| **Complete (source scope)** | The phase's stated baseline is implemented in source with supporting code/tests. This does **not** certify all platforms, live services, signer security or release artifacts. |
| **In progress** | Part of the phase's core implementation scope is incomplete or still gated, not merely awaiting final release tests. |
| **Planned** | Requirements and acceptance criteria exist, but the full feature or validation program has not been completed. |
| **Concept** | An exploration or placeholder only; not advertised as an available capability. |

## At a glance

| Phase | Scope | Source implementation | Source evidence | Remaining qualification / release work |
|---|---|---|---|---|
| **01** | Shared C++ core and architectural boundaries | **Complete** | Named modules, domain/capability ports, build and architecture checks | Preserve dependency and ownership rules |
| **02** | Local-first reads and multi-node routing | **Complete** | SQLite state, read adapters, HyperSnap-preferred routing, selectable node profiles | Offline, cursor and multi-node fault-injection acceptance |
| **03** | Identity, signer and social-write pipeline | **Complete (baseline only)** | OpenProof authentication, separate native protocol identity, sealed continuity, independent cloud-device authority, canonical writes and durable outbox | **Partially implemented:** confirmed native Farcaster signup now initiates verified OPP SIWF enrollment; confirmed HyperSnap signup can create/resolve an OPP wallet account by SIWE, but **HyperSnap FID is NOT linked**. Existing-account-first linking, resumed enrollments and platform qualification remain |
| **04** | Social interface, media and localization | **Complete** | Cast feeds, threads, profiles, rich media, adaptive Qt Quick, i18n/l10n | Navigation/media stability, accessibility, device/browser and GPU frame-time acceptance |
| **05** | Mini Apps and wallet integration | **In progress** | Discovery, embedded host and runtime-specific wallet adapters | Consent isolation, expiry/revocation and cross-platform security parity |
| **06** | Widgets, GENY integration and account extras | **Complete** | Reorderable widgets, assets, GenyPulse, Geny Pro service policy and app-owned state | Live service verification, source accuracy and entitlement lifecycle tests |
| **07** | Native Apps catalog/runtime | **Concept** | Navigation entry and Coming Soon view | Design sandbox, permissions, install/update model |
| **08** | Independent nodes and derived discovery | **In progress** | Raw reads, bounded Following, node profiles and probes | Self-hosted read/write coverage and provenance at scale |
| **09** | Performance and platform qualification | **Planned** | Build targets and measurement methodology exist | Publish reproducible performance and device-level release matrix |
| **10** | Public-source and release readiness | **In progress** | Documentation, community policies, source CI and release tooling | License/SBOM, security review and reproducible target artifacts |
| **11** | Optional future protocol extensions | **Concept** | Architectural extension points | Capability proposal, ADR, threat model and tests |

### Phase 01 — Core architecture

**Complete · source foundation.** A C++26 application core defines protocol-neutral domain entities, capability contracts, commands, queries, routing and persistence ports. Qt Quick is the presentation layer; protocol adapters and storage implementations sit behind explicit boundaries.

**Evidence:** `src/`, `CMakePresets.json`, `ci/check_architecture.py` and [architecture decisions](adr/). **Keep passing:** provider-free core builds, dependency checks and module/toolchain verification.

### Phase 02 — Local-first data and protocol routes

**Complete — source implementation.** Cached canonical snapshots are available independently of a fresh network response. Read routes prefer HyperSnap by default while permitting Snapchain/compatible nodes for supported operations; local-derived views explicitly mark incomplete coverage.

**Remaining:** long-feed performance, source-affine pagination, offline/restart behavior, provider health, account isolation and route switching under failure. **Qualification gate:** changing eligible providers does not mix continuation tokens or corrupt a cached feed, and no partial result is claimed as globally complete.

### Phase 03 — Account identity and signed interaction

**Complete — baseline source implementation.** Authentication, custody approval, protocol signers and provider submission are separate authorities. Canonical messages and an account-scoped durable outbox support the write pipeline.

**Authentication hardening (26 November 2026):** source implements sealed local continuity, independent cloud-device keys, bounded revalidation and retirement outbox; migrations 017–018, Account API and WASM were deployed in compatibility mode. Apple Keychain runtime passed on macOS; Linux QtKeychain compiled, but real OS-vault runtime acceptance on Linux, Windows, Android and iOS remains open. Production challenge/unknown-device/replay rejection passed for both protocols; real account enrollment, restore and logout across all targets, browser rendering acceptance, and principal-scoped cache/outbox audit remain open. Global strict mode remains gated on migration of existing clients. This is not a third-party security audit. See [ADR 0019](adr/0019-independent-authentication-authorities.md).

**Remaining:** platform vault acceptance, explicit signer scope/expiry/revocation, approval on sensitive operations, restart and ambiguous-outcome reconciliation. **Cross-protocol identity convergence remains partial:** confirmed new Farcaster FIDs now initiate the existing independently verified OPP SIWF custody ceremony, upgrading to a canonical account only after successful backend verification. Confirmed new HyperSnap FIDs can establish an independent OPP ethereum-wallet account using SIWE, but the native FID is NOT linked to it. OpenProof has no verified HyperSnap native-FID provider. Existing Genyleap identities authenticated via a different provider require explicit account-first connection, never silent merging. Interrupted enrollment and all-platform restart/resume qualification remain open. **Security/qualification gate:** no plaintext-key fallback, unauthorized signature, forged OPP enrollment or duplicate write on network retries is possible under the verified threat model. See [OpenProof and Services](OPENPROOF_AND_SERVICES.md).

### Phase 04 — Native social experience

**Complete — source feature set.** Qt Quick implements Home, Explorer, public Channels directory, joined-channel discovery, scoped channel reading, casts, conversations, profiles, rich media, notifications, composer, search, appearance and localization. Public channel browsing is separate from the signed composer picker; publishing to a channel still requires provider-verified membership. Channel join/leave mutations are not advertised without a supported authenticated protocol write.

**Remaining:** reliable navigation back to the exact cast and scroll offset, steady media rendering, touch/keyboard accessibility, RTL support and real GPU frame-time acceptance. **Qualification gate:** representative device/browser tests demonstrate stable UX and measured frame performance.

### Phase 05 — Mini Apps and wallet permissions

**In progress.** Mini App discovery, hosted sessions and runtime-specific
external-wallet integrations exist in source. The **initial public release**
defers standalone Chat and Wallet product modules but keeps native custody,
signer authorization, external EIP-1193 and WalletConnect on supported hosts.
Android and iOS now compose native WebView/WKWebView SDK transports and
an isolated WalletConnect approval surface in source. Device qualification,
external wallet compatibility and signed iOS distribution remain open.
Standalone Chat/Wallet are subsequent-release work.

**Remaining:** installed-host wallet approval and revoke testing, origin/session/account/chain isolation,
consent expiry, navigation/disconnect revocation, hostile content handling and
native versus WASM parity tests. **Done when:** one Mini App cannot inherit
another's approval, reconnecting does not silently authorize signing, and every
advertised v1 host matches its declared capability scope.

### Phase 06 — Context widgets and GENY product services

**Complete — source feature set.** Users can reorder built-in context widgets: assets, GenyPulse activity, calendar, market and suggestions. GENY balances on Base can be displayed for verified Farcaster wallets. The account service evaluates GENY Pro eligibility server-side from verified wallet balances, not from a local UI indicator.

**Remaining:** data-source resilience, cross-device product-state correctness, server authorization and entitlement lifecycle tests. **Operational qualification gate:** unavailable data is labeled correctly and no unverified balance, badge or client-supplied claim upgrades permissions. GENY functionality is optional and does not change the Farcaster domain.

### Phase 07 — Native Apps

**Concept.** The application displays a Native Apps category with a Coming Soon placeholder. It does **not** currently provide a verified native app marketplace, package format or sandboxed host.

**Before implementation:** specify packaging, code-signing, permission model, platform boundaries, lifecycle, discovery, distribution and updates. The status cannot change to In progress until an approved capability/ADR exists.

### Phase 08 — Independent nodes and discovery

**In progress.** Node profiles, raw protocol reads, capability probes and bounded local/remote derived feeds are implemented in source.

**Remaining:** independent read/write operation tests, complete network coverage limits, self-hosted setup, provider provenance and safe switching. **Done when:** every advertised self-hosted capability is demonstrated without a hidden dependency on a managed index, and writing is tested against a compatible validator.

### Phase 09 — Performance and platform verification

**Planned acceptance program.** The repository has macOS, Windows, Linux, Android, iOS and WebAssembly build targets, but their existence is not certification of each distributable.

**Measure:** cold launch, cached warm launch, time to first cast/media, 100-cast frame time p50/p95/p99, memory, return-to-cast accuracy, Mini App startup and WASM download/compile time. **Done when:** real-device results, identical workloads, exact release identifiers and evidence are published following [Performance](PERFORMANCE.md).

### Phase 10 — Public-source and release engineering

**In progress.** Public introduction, security and contribution policies, architecture, docs index and source-level tests are present.

**Remaining:** delete non-core/one-off reports, replace real deployment URLs in *documentation examples* with reserved example domains, verify dependencies and notices, scan reachable Git history for secrets, and pass release/package acceptance. **Done when:** a clean repository, complete licensing review and reproducible target artifacts are demonstrable.

### Cross-platform notification delivery — v1.2.0

**Complete (core source scope); feature freeze, qualification open.** See [ADR 0020](adr/0020-notification-delivery.md) and [#40](https://github.com/genyleap/genycaster/issues/40). The shared delivery ledger, scoped subscriptions, retry/deduplication, receiver policy, in-process desktop notification delivery, indexed ingestion, notification settings, category/source filters and desktop unread reconciliation form the implemented baseline. Migration 022 and the worker/API are deployed in a restricted, single-account desktop pilot using HyperSnap as the indexed source. Actual local banner delivery on macOS has been observed. This desktop transport is bounded HTTPS pull in the authenticated running Genycaster process (including Close-to-Tray), not APNs/WNS remote push. Full Quit stops delivery. No general enrollment or public push release is claimed.

The core feature set is frozen; correctness and qualification changes remain in scope. Release hardening adds process-local notification admission limits and explicit single-executable DEB/Windows/macOS packaging gates. The release gate stays open:

- [ ] Validate the current macOS build, including cold/warm reopen, explicit tray Quit, sign-out, account switching, notification-click routing, and unread reconciliation.
- [ ] Validate packaged Linux and Windows receivers on both supported architectures, desktop permissions, suspend/resume, offline recovery and complete Quit.
- [ ] Configure and validate Android FCM and supported browser/PWA Web Push; document iOS native APNs signing/provisioning as an explicit capability prerequisite, and qualify optional native APNs/WNS only where distribution supports them.
- [ ] Verify device revocation, token expiry/rotation, retries, duplicate/out-of-order events, denied permissions and multi-device read state in real sessions.
- [ ] Complete the privacy controls and supported conversation event integration; generic lock-screen payloads remain the default. Independent Farcaster indexed delivery is deferred; source availability must reflect actual configured providers.
- [ ] Measure receiver CPU/RAM/network/battery on representative devices, verify worker restart persistence, rate limits and realistic multi-user capacity before widening enrollment.
- [ ] Run the release build/test/package matrix and record evidence per platform. Keep unsupported paths visibly gated.

Do not treat a core source freeze as fulfillment of all #40 acceptance criteria.

### Private conversations — deferred

**Planned; deferred until notification release qualification is complete.** See [#41](https://github.com/genyleap/genycaster/issues/41). Private messaging is an optional extension with its own verified messaging identity, peer/device trust, encrypted local state and transport capability. No direct-message transport is assumed to be part of public Farcaster or HyperSnap reads. Evaluate existing interoperable mechanisms and established end-to-end encrypted transports before selecting one. The first milestone is a documented capability and identity matrix with cross-platform SDK evidence, threat model, local encrypted cache and offline behavior design; implementation must not expose account custody or protocol signing keys to a messaging relay. Groups and attachments follow the secure one-to-one baseline. No release date or transport interoperability is asserted at this stage.

### Phase 11 — Optional future capabilities

**Concept.** New protocol features, messaging or real-time experiences require a separate capability contract, privacy/security model and ADR before public release promises. Cryptographic functionality must use reviewed protocols rather than custom schemes.

## Moving a phase forward

1. **Concept → Planned:** scope, ownership, user value and testable acceptance criteria are approved.
2. **Planned → In progress:** owning code and regression tests exist; incomplete paths are visibly gated.
3. **In progress → Complete (source scope):** the described baseline implementation and its applicable source tests exist. Open security, operational or platform-qualification work remains explicitly listed rather than silently implying release readiness.
4. **Complete → Released:** separate platform-specific packaging, signing, deployment, security and operational acceptance checks succeed. This is a release decision, not an automatic outcome of merging code.

No percentages or completion dates are implied without a traceable measurement or delivery plan. Status changes require evidence, not only a UI screenshot.

See [Features](FEATURES.md), [Architecture](ARCHITECTURE.md), [Security](../SECURITY.md) and [Build/CI](../ci/README.md).
