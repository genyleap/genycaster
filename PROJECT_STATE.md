# GenyCaster durable engineering checkpoint

Last reconciled: **2026-11-19**, repository `genyleap/genycaster`, `main`.
Companion acceptance sources: [SPEC.md](SPEC.md), [PLAN.md](PLAN.md),
`docs/19-account-registration-test-plan.md` and GitHub issue comments.

## Release delivery preparation checkpoint (18 November 2026)

- Requested platforms: macOS Intel/ARM64; Windows x64/ARM64; Linux
  x86_64/ARM64; Android **arm64-v8a only**; site-only WASM on
  **genycaster.xyz**. The native GitHub Release assembler publishes
  only seven primary installation targets; WebAssembly is a site artifact
  and never a GitHub Release installer.
- Windows WebEngine failure is traced to Qt 6.140's independent Extensions
  repository. Pinned x64/ARM64 official paths and upstream SHA1-checked
  installer are implemented; real hosted Windows installation still needs
  verification. Original failed x86_64 run: 44375085212.
- The `app.genycaster.xyz` preview deployment is retired. The only
  intended public WebAssembly origin is `https://genycaster.xyz`;
  the original landing page remains at `/about/`. The canonical
  account API, Pro and Streak must use the same host-only session
  cookie and CSRF origin. Source changes do not establish that VPS,
  DNS or CDN decommissioning has completed.
- No repository-level GitHub Actions signing Secrets were returned by the
  repository inspection. Tagged release gates now check required macOS
  Developer ID/notary and Android keystore credentials before expensive
  toolchain builds. Do not tag or claim a public release until actual
  secrets, signed package verification, live/installed qualification and
  native HyperSnap OPP linking (#4) are complete.

## Initial-public-release scope checkpoint (18 November 2026)

- The v1 contract explicitly **defers the standalone Chat and Wallet
  product compositions**. Both are set OFF in all five public Release target
  families (Linux, macOS, Windows, Android and WebAssembly); core native
  custody/recovery and external wallet authorizers are separate and remain.
  The release feature verifier explicitly fails if EIP-1193 native bridge
  wiring, browser WalletConnect or the Mini App Ethereum facade is removed.
- Android v1 **public-only Mini App preview** is explicitly named by
  `GENYCASTER_ANDROID_MINIAPP_SCOPE=public-only` on the Android Release
  configuration; CMake rejects a falsely claimed privileged SDK. The QML
  origin gate must remain intact with no privileged wallet/signer bridge.
  Do not promote this to a fully qualified Android SDK in release notes.
- Local release-scope validation after these changes: **strict feature gate
  PASS**, 88 Python Release/package tests PASS, 58 focused Node Mini App/wallet
  tests PASS, 44/44 server-acceptance source checks PASS, architecture, CI,
  localization and 183-QML guards PASS. This **does not** assert signed
  installers, real-device smoke, official Windows/macOS/Linux release status
  or OpenProof verified HyperSnap FID linking. No hosted CI was dispatched
  solely for this product-scope change; remaining blockers #4/#5/#6/#9
  require their respective acceptance evidence.

## Verified baseline

- Latest exact uint64 signer-session proof:
  `7bc7ab71` (canonical decimal full uint64 FIDs, including >2^53,
  in challenge issue/proof/HyperSnap cookie restoration; BigInt-backed
  namespace bounds; reject lossy JSON numeric registry FIDs). Independently
  re-ran the full Account Sync suite: **125 total / 124 PASS / 1 SKIP /
  0 FAIL**. This is a native *signer session*, not a verified OpenProof
  `hypersnap-native` ownership link; #4 remains OPEN.
- Latest backend/native issuer hardening:
  `a38716f7dba9b469bda6136f0f9bfb253ce615b2` (stored Farcaster
  cookies must have the independently trusted issuer; HyperSnap native
  account FIDs must begin at `2^32`, named explicitly in C++ and server;
  this does not imply OpenProof cross-protocol linkage). Full Account Sync
  suite: **122 PASS / 1 SKIP / 0 FAIL**; 26/26 focused Node tests, native
  Qt 6.12 GCC16/C++26 principal test compiled + ran PASS.
- Latest signed-GCC16 PPA outage fallback:
  `180bb2156189a789863209f4638604ef8623fc42` (x86_64 plus ARM64
  pinned micromamba); `5ababde944d8285f3238b037c74782d47a4e0665`
  (also invoke fallback if signed APT GCC packages themselves time out).
  83/83 CI/Release Python tests and shell syntax PASS; hosted x86
  compiler/packaging result still under investigation.
- Latest protocol-scoped account cookie security correction:
  `26642ee4d7a95fb8675f109c7ac1a1fe59d141a8` (server account proof and
  cookie GET now disclose verified issuer+subject, browser validates the
  exact OpenProof/Farcaster tuple before granting a signer session, Qt native
  accepts only exact canonical issuer/subject/FID pairs). Tests: full Account
  Sync **122 PASS / 1 SKIP / 0 FAIL**; 13/13 focused account proof tests PASS;
  native Qt 6.12 / C++26 principal unit **compiled and executed PASS**;
  architecture, CI source and 183-QML design guards PASS. This is NOT
  HyperSnap-to-OpenProof native FID linking; issue #4 is still OPEN.
- Latest PWA wallet offline public-asset allowlist:
  `8ebce4d4b99cdd84dbc833a55205339f3ea7f627` (same-origin
  `genycaster-walletconnect.mjs`; wallet/session/secret routes excluded).
- Latest wallet silent-session race hardening:
  `aa6a1dc1282e6c84f9bf1562784f74b5a0fcec93` (reject delayed RPC
  results following topic, approved account, approved methods or chain change).
- Latest browser WalletConnect security and completeness fix:
  `8a8a18db09a231f8f870e0e446d2d5528458a4e3`.
  Replaced the unnecessary Reown AppKit/EthereumProvider dependency with
  pinned `@walletconnect/universal-provider@2.26.0`, an explicit fail-closed
  EIP-1193 event/chain adapter, the missing lazy SDK CMake bundle, and a
  missing-asset package fail gate. Native WalletConnect end-to-end remains
  unverified on a physical wallet.
- Latest native PoW/WASM boundary correction:
  `8e89d54c1c6229db066d07c0674097f9c19c8090`
  (guarded browser native registration preparation against OpenSSL imports).
- Latest browser-native custody ABI isolation:
  `e1e5c43b46c19a0a0df6f040e81f2c4cb47d3dfe`
  (WASM fail-closed non-signing controller; no OpenSSL/custody module import,
  browser-native QML ABI remains registered; strict release gate unchanged).
- Patched Quick Auth dependency chain:
  `9a06626fed542e00fa44ecba670138a80cda3f38` (explicit upstream
  `@farcaster/quick-auth@0.1.0`, Zod 4.6.7 and runtime test).
- Latest verified Home/Mobile UI regression remediation:
  `e89c6e1dec204ed5453423cc58e904a4ce6bd21d` (50/50 focused Node tests).
- Browser wallet async-consent security commit:
  `5c724735e588bda19a6b88b09d75422f3a427d6f`.
- Latest tested UI Neon gate remediation: `cc2b2f57381575d55b2f3462426ccff6593e0787`
  (Magazine-only GPU surface and quiet custom accent control contracts).
- Previous CI gate regression fix: `98934849b374b190bf6375871f1f049104a712bc`
  (one-line profile link checks exclude the separately wrapping tooltip).
- Latest verified mobile wallet link hardening commit:
  `27b285aca0129599475bd4f8599a67b5b9d10036`
  (reject bracketed IPv6, numeric/private authority, internal suffixes and
  trailing-root-dot DNS, retaining valid internationalized HTTPS DNS names).
- Root checkpoint documents committed as `fca31db4cf1a887de2d25aad29aee1c32d1fbf48`;
  strict root-file acceptance updated in `74bd5a18`.
- Earlier direct-main Release gate hardening:
  `aba3f1bf654b73747f51fea3286b0b9ebce741c7`.
- HyperSnap exact native uint64 FID/height merge:
  `35550e73ce9447e2650e99e4f7dab21346c053ce` (PR #39).
- Repository was tracking `origin/main` after `7bc7ab71`.
  Re-check HEAD/upstream and local edits before subsequent engineering work.

## Completed and locally verified in the latest execution

- Browser Mini App wallet uses an incrementing authorization epoch to reject
  delayed account-connect, privileged read and signature results after consent,
  chain or principal changes. Successful EIP-2255 revoke also invalidates the
  origin grant; failed revoke does not. Individual origin approvals remain required.
- `node --test tests/wasm/wallet_async_revocation_20261118.test.mjs`:
  **7/7 PASS** (including revoke, stale sign, regrant and initial account event).
- `node --test tests/wasm/miniapp_wallet_provider.test.mjs`: **30/30 PASS**.
  Re-verified after `27b285ac` with the new IPv6/internal authority,
  root-dot and IDNA handoff tests: combined browser wallet tests
  (`miniapp_wallet_provider.test.mjs` + `wallet_async_revocation_20261118.test.mjs`)
  **37/37 PASS**. The original unsafe IPv6/root-dot URLs were reproduced
  before patching (mobile handoff incorrectly returned two wallet links).
- Combined wallet origin/security tests:
  `node --test tests/wasm/wallet_origin_revocation_contract_20261118.test.mjs
  tests/wasm/wallet_canonical_origin_contract_20261118.test.mjs
  tests/wasm/wallet_async_revocation_20261118.test.mjs`: **13/13 PASS**.
- `python3 -m unittest ci/test_release_feature_contract.py
  ci/test_release_workflow_integrity.py`: **13/13 PASS**.
- `ci/check_architecture.py`: PASS;
  `ci/check_ui_design.py`: PASS (183 QML files);
  `ci/verify_ci.py`: PASS.
- The new JS wallet adversarial test is wired into
  `.github/workflows/ci.yml` and `ci/server_acceptance.py`.
- Root document allowlist now explicitly includes only the three expected
  checkpoint files; `ci/verify_ci.py` and 13/13 Release/workflow tests PASS
  after the `74bd5a18` correction.
- CI/profile test reproduction and repair: `ci.test_linux_distro_assets`
  originally failed due to checking a nested tooltip's `Text.WrapAnywhere`
  and obsolete GridLayout `columns` against the actual ColumnLayout. After
  the `98934849` correction, the **same 83/83 hosted preflight Python
  unit-test matrix passed locally**.
- A second hosted CI attempt exposed two obsolete Neon source assertions.
  The `cc2b2f57` correction passes the exact four-file hosted Neon
  regression command **23/23**, plus 11/11 focused Magazine/Settings
  tests, architecture, CI source policy, and 183-QML design audit.
- A broader independent Home/Mobile/Wallet/Android WebView test batch initially
  failed three obsolete Home/Card/Drawer source assertions (47/50). The
  `e89c6e1d` correction retains actual Home shortcut semantics and separate
  Search, ambient Neon activity cards, and Qt Drawer edge-consistent corner/
  inset geometry. The complete targeted suite then **50/50 PASS**.
  No real-device visual or security E2E implied.
- `e1e5c43b` isolates the browser-native custody compatibility ABI and
  refuses mnemonic creation/restore/export/signing. Static source boundaries,
  async wallet consent tests, all QML checks and release/CI guards passed:
  **40/40 Node**; **13/13 Python release/workflow**, UI design **183 QML**.
  No native OpenSSL methods or custody module are compiled in this WASM
  controller. WebAssembly compilation and artifact upload are now **CI
  verified** by run #44349790738 at `8e89d54c` (not a browser E2E).
- Quick Auth upstream override is independently npm-installed and tested:
  **7/7 PASS**, `npm audit --omit=dev` **0 findings** for that package.
  `.github/workflows/ci.yml` enforces the runtime test before Qt setup.
- Reown dependency chain to the vulnerable Zod 3 has been removed from the
  source lockfile by `8a8a18db`, leaving Zod **4.6.7 only** in the
  new WalletConnect universal-host dependency graph. The adapter source,
  mocked pairing, session reuse/abort, relay-independent EIP-1193 events
  and package completeness: **49/49 targeted Node tests PASS**.
  Independent WASM package/release fixtures **22/22 PASS**, Release/workflow
  unit tests **13/13 PASS**, CI and architecture guards PASS, and the design
  guard audited **183 QML**. Both first-party JS assets were actually built
  with esbuild (~503/515 KiB) in an isolated staged npm install. There is
  **no real-wallet/browser-installed E2E evidence**; the new hosted Web run
  is still pending.
- `aa6a1dc1` rejects stale relay RPC responses if WalletConnect loses its
  approved session, silently changes session topic, EVM account or selected
  network before a signature/read returns. New adversarial tests, existing
  consent suites and actual esbuild compilation passed:
  **52/52 wallet tests**, native-independent JS check PASS.
- `8ebce4d4` admits only the same-origin lazy public WalletConnect module
  in the PWA Service Worker allowlist, retaining the private URL exclusion:
  **26/26 WalletConnect/PWA asset tests PASS**, syntax/source guards PASS.
- Five additional source guards were verified on `8a8a18db`: async
  resources, data storage, media uploads, vNext release and deployment
  boundaries all PASS.
- **No native/browser installed-device wallet E2E** or new full hosted CI
  has been claimed for these commits.

## Open blockers

- GenyCaster [#4](https://github.com/genyleap/genycaster/issues/4):
  verified OPP native HyperSnap FID link remains absent; server dependency
  [OpenProof #52](https://github.com/genyleap/openproof/issues/52) open.
- GenyCaster [#5](https://github.com/genyleap/genycaster/issues/5):
  source architecture/UI guards green; strict full acceptance/native visual
  evidence remains incomplete.
- GenyCaster [#6](https://github.com/genyleap/genycaster/issues/6):
  funded registrations, all-platform installed runtime, OS signing and release
  acceptance unverified. **Backend-first deployment requirement:** account-sync
  must return `issuer` and `subject` in verified cookie/proof responses
  before shipping stricter native/browser clients (older service responses
  fail closed). See `docs/OPENPROOF_AND_SERVICES.md`. No production service
  was deployed during this execution.
- GenyCaster [#9](https://github.com/genyleap/genycaster/issues/9):
  the revised **v1** feature gate PASSES on `2b92bc62`: standalone Chat and
  Wallet are explicitly deferred, external EIP-1193/WalletConnect remains
  required, and Android Mini Apps are public-HTTPS-only without privileged
  bridge. Broader future feature parity and real-device acceptance remain
  OPEN; do not claim privileged Android signer/SDK support.
- **Zero OPEN GitHub Dependabot alerts** verified on 2026-11-18 after
  `8a8a18db` via `gh api repos/genyleap/genycaster/dependabot/alerts`.
  Both Zod alerts [Quick Auth #1 and host SDK #2] are now **fixed** (host
  source lock has only Zod 4.6.7). The Picomatch advisory
  GHSA-fc5q-39xc-vjpf was withdrawn at 2026-11-18T15:38:56Z and
  disappeared from active GitHub findings. An earlier scratch *global*
  Zod-major override was rejected as incompatible and never shipped.
  npm advisory caches may still show withdrawn picomatch; GitHub has 0 open.

## Hosted CI evidence (not current-HEAD release qualification)

- Historical macOS ARM64 workflow
  [#43176994046](https://github.com/genyleap/genycaster/actions/runs/43176994046)
  **SUCCESS** at `5b37b436` on 2026-11-12, not today's HEAD.
- Linux x86_64 [#44370887947](https://github.com/genyleap/genycaster/actions/runs/44370887947)
  **SUCCESS** on `a38716f7`: compiler/bootstrap, native build, packaging and
  artifact job complete. This is older than the v1 feature-scope commit.
- Windows x86_64 [#44375085212](https://github.com/genyleap/genycaster/actions/runs/44375085212)
  **FAIL** on `79a99565`: Qt WebEngine extension setup used the regular
  Qt 6.12 `Updates.xml` index, which does not carry Qt WebEngine 6.140.
  No Windows compiler step was reached. Windows ARM64 remains unqualified.
- macOS ARM64 [#44375093726](https://github.com/genyleap/genycaster/actions/runs/44375093726)
  **CANCELLED** at `79a99565`; no completed same-commit macOS acceptance.
- Repair on `main`: `c4212d87` and `757884da` install Qt WebEngine
  6.140 from the official separate extension archives, preserving upstream
  checksum validation and required runtime checks. `36c479b4` selects
  the **native** Windows ARM64 feed (`windows_arm64`, not the Windows x64-host
  cross-compiled feed), matching the native ARM64 base Qt kit.
  `f9bc8c21` and `b6007d9e` guard the exact x86_64/ARM64 archive
  selection in preflight tests. **No hosted Windows CI has run after these
  fixes**; do not report Windows PASS without a fresh supported run.
- Targeted Web CI run [#44334629613](https://github.com/genyleap/genycaster/actions/runs/44334629613)
  on `27b285ac` **failed** in the gate at obsolete Python profile URL
  layout assertions. WebAssembly job was skipped.
- Targeted Web CI run [#44335501229](https://github.com/genyleap/genycaster/actions/runs/44335501229)
  on `98934849` **failed** at two stale Neon source assertions in
  `neon_video_surface_coverage.test.mjs`. WebAssembly job was skipped.
- Targeted Web CI run [#44336446437](https://github.com/genyleap/genycaster/actions/runs/44336446437)
  on `cc2b2f57`: **gate PASS**, **WASM build failed** scanning
  `ui/app/identity/native_wallet.cpp`: `openssl/crypto.h` missing.
  Root cause: OpenSSL-backed native custody source was added to the
  executable even though the WebAssembly protocol-signing module is absent.
- Targeted Web CI run [#44344815130](https://github.com/genyleap/genycaster/actions/runs/44344815130)
  on `e1e5c43b`: **gate PASS**, **WASM failed** at
  `native_prepare.cpp` importing missing OpenSSL-based
  `farcaster.platform.custody_recovery`.
- Targeted Web CI run [#44349790738](https://github.com/genyleap/genycaster/actions/runs/44349790738)
  on `8e89d54c`: **SUCCESS** including secure-deployment preflight,
  Qt Multimedia WebAssembly source build, full Qt/C++26 browser app compile,
  browser packaging and artifact upload. This establishes a build baseline,
  **not browser wallet runtime E2E**.
- Targeted Web CI run [#44354415384](https://github.com/genyleap/genycaster/actions/runs/44354415384)
  on `8a8a18db`: **SUCCESS** including source gate, Qt Multimedia / C++26
  browser build, first-party lazy WalletConnect SDK packaging and Artifact
  `GenyCaster-web-wasm` (145,358,226 compressed artifact bytes). This
  verifies that SHA, not the later account-session hardening in `26642ee4`.
- Targeted Android arm64-v8a [#44361231825](https://github.com/genyleap/genycaster/actions/runs/44361231825)
  on `07d2b68e`: **SUCCESS**, including Android build toolchain, APK
  configuration/package step and Artifact
  `GenyCaster-android-arm64-v8a` (54,562,190 artifact bytes).
  This is NOT real-device installation or privileged Android Mini App host.
- Targeted Android arm64 [#44366606796](https://github.com/genyleap/genycaster/actions/runs/44366606796)
  on `26642ee4`: **source gate PASS; job CANCELLED** while compiling
  C++/QML object 1268/1415 at 2026-11-18T18:22:42Z, before the APK
  artifact step. The job log reports only "The operation was canceled."
  (no compiler diagnostic or confirmed cancellation cause). Do not
  characterize this as a passing APK nor assume a compiler failure.
- Targeted Linux x86_64 [#44366618826](https://github.com/genyleap/genycaster/actions/runs/44366618826)
  on `26642ee4`: **source gate PASS, native package FAIL** at "Install Linux
  build and deployment tools". The signed Canonical GCC16 PPA
  `ppa.launchpadcontent.net` returned HTTP 503; the legacy
  `ppa.launchpad.net` hostname failed TLS certificate verification.
  The installer appropriately refused an unsigned/wrong compiler; no
  Linux compile or package failure was reached.
- Root cause and safe remedial source: the previous installer provided
  a pinned verified native GCC16 conda-forge fallback **only for ARM64**.
  The expanded script now supports Ubuntu x86_64 with an independently
  SHA256-pinned micromamba 2.9.0-0 x86 binary, exact GCC16.2.0 native
  packages, same Ubuntu sysroot/GLIBC check, SQLite link, C++26 module and
  native-headers smoke. Both x86 and ARM retain signed PPA first and
  strict TLS; the fallback was **not yet runtime-tested on a hosted x86
  runner**. `bash -n` PASS, 83/83 Linux/matrix/Release policy unit
  tests PASS, architecture + CI guards PASS.
- First repaired Linux x86 CI [#44368695933](https://github.com/genyleap/genycaster/actions/runs/44368695933)
  at `180bb215`: **FAIL**, again in toolchain preparation. The PPA
  recovered its signed InRelease and Packages index after transient HTTP
  503, but the 288 MB GCC16 APT download was too slow and
  `timeout 180s apt-get install` exited **124**. No C++ code compiled.
  The next scoped correction routes *this separate package-download
  failure* into the same verified native GCC16 fallback (both architectures).
  Shell syntax, 4/4 targeted source tests, CI and architecture guards PASS.
  A fresh hosted run is required to establish actual compiler availability.
- Targeted Linux x86_64 [#44370887947](https://github.com/genyleap/genycaster/actions/runs/44370887947)
  at `a38716f7`: **SUCCESS** after fallback repairs, including native
  Linux packaging. It does not qualify a newer main SHA or installed-user
  system smoke by itself.
- Second targeted Android arm64 [#44371457383](https://github.com/genyleap/genycaster/actions/runs/44371457383)
  at `c0dce6fb` CANCELLED during Android SDK provisioning (unconfirmed
  cancellation cause). It did **not** reach native compilation or APK
  artifact; do not repeat without understanding cancellation/runners.
- Targeted WebAssembly [#44371998350](https://github.com/genyleap/genycaster/actions/runs/44371998350)
  at `c0dce6fb`: **preflight PASS, Web job CANCELLED** during Qt
  Multimedia WASM toolchain setup (no compiler or packaging failure
  established; no artifact). The prior successful artifact remains from
  `8a8a18db`, not current account-cookie security code. A rerun should
  follow investigation of repeated hosted cancellation, not blind repetition.
- No successful all-target CI, notarized/signed release or post-security-change
  installed-device tests are evidenced. Source-only checks and a successful
  gate do **not** authorize a version tag.

## Exact next executable tasks

1. Android [#44366606796](https://github.com/genyleap/genycaster/actions/runs/44366606796)
   was cancelled during compilation; a later targeted
   [#44371457383](https://github.com/genyleap/genycaster/actions/runs/44371457383)
   was cancelled during tool provisioning. Neither produced an APK, cause
   unconfirmed. The earlier [#44361231825](https://github.com/genyleap/genycaster/actions/runs/44361231825)
   succeeded on prior SHA. Investigate cancellation source before paying for
   another full Android runner; real-device app/miniapp remains unverified.
2. Linux x86_64 [#44370887947](https://github.com/genyleap/genycaster/actions/runs/44370887947)
   is complete and SUCCESS on `a38716f7`; preserve its artifacts/evidence.
   Qualify Linux ARM64 and any newer exact-head release builds separately,
   without duplicating the already successful earlier x86 job.
3. WebAssembly [#44371998350](https://github.com/genyleap/genycaster/actions/runs/44371998350)
   was cancelled during Qt Multimedia installation (preflight PASS, no
   fresh WASM artifact); previous Web [#44354415384](https://github.com/genyleap/genycaster/actions/runs/44354415384)
   succeeded at older `8a8a18db`. Do not assume the current cookie
   policy is compiled in Web until a new successful same-SHA targeted
   build. Investigate recurring workflow cancellations before rerun.
   Verify browser cookie scope with a real wallet and deploy Account Sync
   backend **before** distributing these clients.
4. Security dependency graph is 0 open. Preserve patches and verify
   macOS/Windows/Android/Linux installed runtimes before release.
5. Honor the approved v1 scope: defer standalone Chat/Wallet and Android
   privileged host, while retaining external-wallet authorization and the
   Android public-HTTPS-only Mini App viewer. Finish actual OpenProof
   HyperSnap native-FID verification (#4) and installed-device testing.
6. Qualify Windows x86_64 and ARM64 from current `main` after the pinned
   WebEngine installer repair, then macOS Intel/ARM64 and Linux ARM64.
   Preserve earlier successful WASM/Android artifacts; no redundant builds.
   The authorized full-matrix budget gate still applies to an `all` run.
   Keep #4/#5/#6/#9 open until the required live identity, signing,
   installed-runtime and security acceptance evidence exists.

No paid registration, irreversible on-chain write, production server mutation,
signing/notarization or public release has been performed by this checkpoint.

## 2026-11-28 — Metal pre-main-pass investigation / continuation checkpoint

- Last confirmed published main: 0cf30420 (after 1c0e9fba). Prior dedicated checks 7/7, supplementary 19/19; full 30-test rerun and extended flick test were not completed under shared host contention. No sanitizer result was obtained.
- Hardware trace genycaster-stalls-v10.log: Apple M1, Metal, 3120x1880, 60 Hz. Frame 2409 starts 45952.681 ms; total 189.05 ms, preMainPass 169.238 ms, sync 0.908 ms, newMediaTicket false. Frame 2410 115.631 ms; frame 2414 65.3468 ms; frame 2417 74.2112 ms. UpdateRequest 223.942 ms overlaps the cluster. No incubation, binding-loop or dispatcher warning in this trace. Feed-only hydration diagnostics detailChanged=false/pendingChanged=false confirm latest bridge changes are active. Published reference batch durations 1.01675, 1.78629, 1.94663, 1.80592, 3.13883 ms (median 1.80592 ms).
- Inspected exact published rendering_controller.cpp and NeonReflectionSource.qml, AppShell.qml. Public QQuickWindow hooks measure CPU elapsed before main pass, not exclusive GPU time or per-layer timing. Reflection capture has three stages at unchanged native extent/format, already uses bounded motion refresh. No proof that the 169 ms span is caused exclusively by NEON; do not change visual fidelity or port kit architecture. Need per-layer/RHI evidence on physical Metal device (Qt scenegraph render timing in separate run; Metal System Trace if needed).
- Server blocker: one CPU, 3.8 GiB RAM, root filesystem ~97% used, load 4, both allowed active process sessions occupied by /opt/playarc and /opt/resonance builds. Git status/remote shell timed out; read-only GitHub source inspection works. Do not terminate unrelated builds or evade session limits. No new production patch or benchmark claimed in this checkpoint.
- Resume: verify clean worktree and exact HEAD; rerun full 30-case CTest suite from cache, then complete extended flick regression. Investigate long preMainPass with hardware trace and isolate confirmed contributor before production changes. Acceptance: no material correctness regression, no lifecycle warnings, repeatable device pacing/latency evidence, verified relevant build/test/sanitizer results. Hardware acceptance remains open.

### Continuation check — 2026-11-28
Both previous competing sessions ended, but their slots are now occupied by NEON integration and PlayArc qualification builds. Host: 1 CPU, load 4.15, available memory ~0.85 GiB, disk 97% used. Retry of git status/log and cached CTest inventory timed out. No new production changes or verified tests. Preserve prior checkpoint; do not interrupt unrelated sessions.

### Continuation — live reference identity and measured delegate geometry
- Baseline 0cf30420 cached suite: 30/30 passed (49.46 s). Extended real QML flick fixture: three consecutive passes, 32 actual moving retirements per run, 47/48/48 admissions, max 35 slots, one retirement per moving transaction; settled-jump medians 116.775/109.675/110.6 ms. No controlled device speedup claimed.
- Reproduced equal-count reference media change retaining the same revision; fixed with one compact monotonic C++ token per live transaction, assigned only to changed rows including nested replies; duplicate and unrelated updates inert. General provider snapshot revision semantics unchanged. Bridge regression and snapshot fixtures passed three times each.
- Reproduced 40 redundant Feed height estimates for 40 reaction changes, fixed to zero when measured content is ready; Profile fixture exposed stale 600px reservation for 120px measured reused content, corrected to 120px. Profile reaction changes now invoke zero estimates and dynamic growth to 210px remains correct. Three repeat real Qt/QML fixture passes. NEON, blur/reflection quality and GPU capture architecture unchanged.
- Post-change cached full suite 30/30 (35.65 s), supplemental Node 25/25. Separate GCC 16.2 ASan/UBSan build of five relevant targets succeeded. LeakSanitizer cannot complete due to host ptrace/seccomp restrictions (child signal 31); leak checks explicitly disabled for repeat ASan/UBSan execution. A stale 200ms single-shot from first publication batch interrupted the second under instrumentation; replaced with independently started/stopped 5s watchdog, preserving exact assertions. Latest instrumented feed_rows_model, profile_bridge_snapshot, presentation_row_notifications all passed. Instrumented masonry passed once (32 moving retirements) but intermittently fails warm-pool nonempty assertion at line 345, with Qt animation driver warning; no sanitizer memory report seen, root cause still open. Instrumented 20,000-case viewport_work_budget exceeds explicit 30s timeout in -O0 Debug. Do not claim full sanitizer acceptance. Qt binaries themselves are uninstrumented.
- Remaining acceptance: investigate instrumented warm-pool determinism, run full retirement randomized invariant with adequate instrumentation budget, leak-capable host verification, and physical Metal per-pass tracing of 189ms stall. Linux software/OpenGL fixture cannot isolate Apple GPU driver timing. No full product/platform build or deployment performed.

### Continuation — idle warm-pool invalidation and instrumented qualification
- Starting HEAD 0addd93f clean. Native revision-only fast path skipped parked rows; added dedicated viewportInvalidated signal and existing coalesced admission timer connection. No hidden dataChanged, geometry rebuild or synchronous destruction on a parked revision change. Actual QML fixture retires stale parked identity while idle and admits fresh revision on reverse scroll.
- Previous intermittent fixture assumed source index 18 always crossed the retention boundary and waited only for the target card. New independent warm-pool phase seeds its known fixture heights after cold-jump timings, waits for the prefetch runway and settled incubation, then selects a destination from the actual geometry in the parking interval. Release model and QML lifecycle passed three times each; 4 original objects reused, 42 admissions and 32 removals during real flick each run, 35–36 peak slots. Cold-jump medians 130.202–135.748 ms; differing host/workload, not a controlled speedup.
- Updated three outdated source-contract expectations in masonry_measured_layout_regressions.test.mjs (retiring/hidden and incubation sample guards, velocity-based admission and batched native insertion/removal, existing separate Profile filter ActionButton introduced by d820249b); supplemental 6/6 passed. No Profile filter or NEON production UI change.
- Cached Release and GCC 16.2 Debug ASan/UBSan rebuilds completed. Increased only the randomized test liveness watchdog to 180s, retained all 20,000 scenarios/assertions. Full selected instrumented suite 5/5 passed in 52.54s: viewport_work_budget 35.44s, masonry_lifecycle 10.08s, feed_rows_model 3.77s, profile_bridge_snapshot 0.21s, presentation_row_notifications 3.03s. The instrumented QML fixture reused 4 objects, retired stale parked revision, 42 moving admissions/32 retirements, max 34 slots. No ASan/UBSan report in this run. LeakSanitizer still disabled (ptrace restriction); Qt libraries not instrumented. Existing feed model test emitted Qt invalid type id 4097 warning; not a sanitizer finding. Hardware Metal and full product/platform qualification remain open. No release/deployment.
- Final requalification: three additional consecutive instrumented Magazine lifecycle passes (28.26s total), each reused four original objects and retired the stale parked revision, 32 moving retirements per run. Cached full Release suite 30/30 passed in 49.24s, including real OpenGL software-RHI reflection and shader checks. Relevant Linux fixture acceptance complete; no leak or physical Metal performance acceptance claimed.

### Continuation — Explorer presentation regression from user video and new Metal trace
- User supplied a 40.73 s screen recording and a new genycaster-stalls-v10.log (Apple M1, Metal, 3120x1880, 60 Hz). Video shows partial route construction, overlapping loading surfaces, delayed cards and long empty Magazine columns; video/app timestamps are not synchronized. Trace: Explorer Loader 3.883 s; 306 logged stall frames, worst 689.258 ms (pre-main 499.361 ms, main 125.667 ms, sync 57.686 ms, no new media ticket), only 12 with new media tickets. Median logged pre-main 24.545 ms. 56 reported P95 windows, median 36.84 ms. No incubation or teardown warning in this trace. CPU elapsed hooks do not prove GPU attribution; screen recording adds an uncontrolled load.
- RouteSurfaceLoader now gates its nested Loader on Ready, separates the loading indicator, and retains in-flight retained routes. Magazine no longer runs competing card/skeleton fades; Ready cards remain measurable, with paint and input gated until committed geometry. Initial Feed skeletons are placed in the scrolling footer, with populated pagination using a single viewport progress line; Profile populated footer extent is invariant across busy transitions. RefreshIndicator uses XAnimator. Profile checks shortest-column extent and separates Magazine layout from viewport restoration.
- Chronological unfiltered Magazine can request continuation while moving; native FeedRowsModel::appendContinuation validates exact existing prefix and unique stable suffix and emits only insertion, staging payloads first. Non-append changes remain deferred; projection scope includes local topic/signer/app/visual filters. Cached Release suite passed 30/30 before final scope/guard refinement; three actual QML lifecycle repeats passed with 4 reused cards, 42 motion admissions, 32 motion retirements, max 35 slots, median destination readiness 110.279–115.655 ms (synthetic fixture, not Metal speedup). Final QML/native continuation test checks two actual inserted rows and retained prefix object; final cached Release suite 30/30 passed in 44.45 s, including the QML/native continuation test. Supplemental Node return/continuation tests 6/6, semantic deadline targeted 1/1 after updating pre-existing stale cache-clear source assertion. No NEON migration, visual quality reduction, full app build, deploy or release. Previous sanitizer qualification does not cover these new edits.

### Continuation — VSync delivery diagnostics and bounded renderer costs
- Baseline 387a270e. User-confirmed visual improvement; latest Metal log on Apple M1/60 Hz had two logged stalls (41.2634 ms startup, 17.8618 ms feed entry), Explorer loader 114.486 ms, Profile 468.885 ms, swap-interval P95 up to 36.3761 ms. Different workloads, not controlled A/B. Gap attribution cannot be inferred from swap intervals alone.
- RenderingController now records bounded opt-in motionFrameGap with interval, refresh budget, prior swap-to-begin, begin-to-swap, sync/pre-main/main CPU spans. Motion epoch changes even between swaps; visibility epoch and refresh change reset attribution; no extra render requests, VSync override, private RHI or NEON changes. Synthetic 35 ms pre-begin gap and idle/stop-restart exclusion pass. Static telemetry no longer notifies on frame interval changes; native test verifies zero static signals and one interval signal for 85-frame burst. Final software/OpenGL pacing tests 2/2 passed.
- Native Masonry separates slow retirement and replacement admission using previously freed slot credits. No same-turn admission after 5 ms deadline consumed; next transaction inserts one nearest identity without another removal; existing bound and hidden retirement semantics preserved. Simulated 12 ms observer test passes. Actual QML Magazine three repetitions passed: medians 109.106/110.890/109.786 ms, max 132.048/138.498/113.232 ms, 35 max slots, 4 reused identities, 42 motion admissions/32 removals each; native continuation and stale parked revision preserved. Synthetic host results not controlled hardware speedup. Potential latency tradeoff one scheduling turn after slow eviction.
- Native opaque Icon path uses existing alpha-preserving local QtSvg provider and standard Image nodes, eliminates per-icon MultiEffect construction. Android retains alpha-aware native path, browser and nonopaque desktop tints retain prior MultiEffect. Initial pixel experiment rejected semitransparent conversion (max channel delta 111; forcing opaque still 103). Production Icon.qml with actual RHI compared 2 SVGs x 4 tints, max channel delta 0 for all 8; test verifies renderer selection. Icon fixture 2/2 passed. Native Qt6::Svg link added; no product/package build executed. Linux fixture cannot prove Metal GPU savings. No reduction in NEON, media or reflection fidelity.
- Ready Timeline/Profile skeletons release their subtrees; inactive Profile footer no longer constructed; removed permanently hidden legacy sort and topic controls after verifying current filter sheet provides same actions. Real Qt ListView fixture verifies no retained skeleton item, unchanged geometry and reuse. Release full fixture 30/30 (31.57 s), plus final pacing 2/2 after epoch refinement. Supplemental Node suites 17/19; two pre-existing stale native packaging assertions (Android package path now variable in properties/Android/Configure.cmake, interaction dialog fullScreen: root.compact) verified against HEAD and not changed. Existing Qt invalid type 4097 warning persists. ASan/UBSan targeted rebuild succeeded and all four selected tests passed in 29.74 s (20,000-case viewport budget 17.48 s, real Magazine lifecycle 7.57 s, native feed model 1.63 s, software pacing 3.06 s), with no reported ASan/UBSan error. LeakSanitizer remains disabled because of server ptrace restriction; Qt itself is not instrumented. No CI/release/deployment or hardware acceptance claimed.

### Continuation — Cast pointer routing and Metal gap attribution
- New 37 s Apple M1 trace from 1e32ff99 features: 48 pacing windows median 17.4957 ms, max 33.4334, 37 at most 18 ms, 27 no interval over 125% budget. 18 stall reports, worst 173.642 ms at 14.676 s outside motion, pre-main 113.524 ms; later route transition at 35.167 s sync 104.182 ms. Two motionFrameGap reports 33.5254/33.2614 ms with 31.6913/31.2212 ms before begin, 1.83408/2.04021 ms begin-to-swap, 5 suppressed in second report. Evidence for delayed frame start, not definitive cause or physical scanout. Qt timer/vsync mode transitions near heavy clusters; no warnings. Eleven slow-retirement records zero inserts. No speculative pacing changes; future investigation of route/driver scheduling and pre-main costs remains open.
- Root cause click regression: default native system text selection uses TextEdit without bodyActivated, while custom RichInlineTextItem already emits it. Added passive DragThreshold tap to native path with selection/link/long-press exclusion. Shared CastItem openConversation guards movement and empty identity; excerpt RichText opts in, with anchor routing retained; card padding tap excludes entire content layout to avoid interference with controls and media. No change to NEON or text selection setting.
- Production QML handler runtime fixture uses actual TextEdit/RichText and real Qt mouse delivery, mocked navigation/other controls, offscreen popup substitution. Five behavioral tests plus init/cleanup passed (7/7); native plain/link, selection dismissal/drag, right/hold/motion/missing ID, excerpt, padding/button/nested tap. Six supplemental JS assertions pass. Registered in full and standalone CTest; full cached Release suite passed 31/31 in 59.34 s. No full app/Metal/mobile test or release.

### Continuation — separate rich Loader startup from Magazine publication
- Baseline 572675ac clean; latest Apple M1 log (turn81file0) ~36 s, 3 stall reports, worst 41.7306 ms startup, 46 pacing windows, max P95 33.9055 ms. At 22.187 s layout 73.4345 ms includes publishMs 64.7687 ms, eviction 4.91671 ms, planning 0.018083 ms; gap 67.0332 ms mostly before next frame begin. 401 from res.cloudinary.com separate, not investigated in this scope. Aggregate publishMs cannot prove which observer dominated. Physical VSync cause remains open.
- Red/green real QML fixture: previous rowsInserted observer saw active rich Loader and failed at line 292; split Slot shells from rich Loader startup. Initially one per timer regressed (157.214/156.766/158.768 ms), three-per-timer 125.255/148.565/160.294 ms; refined to coalesced Qt.callLater first start and 16 ms continuation when publication or activation consumes 5 ms soft deadline or batch remains. Native steady-clock admissionClockMs, max 3, viewport distance and source-index order, no per-slot queued callback, skip retiring/hidden, do not cancel started incubations. Height estimates deferred on stable/revision changes. New separate roleMs, insertMs, moveMs (moves now included in aggregate publishMs) plus magazine.startCard diagnostics. No NEON, cache/retention capacity, VSync or visual quality change.
- Baseline actual fixture 3/3 medians 111.365/111.345/110.108 ms. Final 3/3 medians 121.330/121.778/121.226 ms (roughly one additional 10 ms, not a speedup), 117 inspected inserted slot shells with both Loaders inactive each run, 4 warm objects, 42 motion admissions/32 retirements, max35–36 slots, preserved continuation and stale revision test. Native feed model 3/3 (existing invalid type id 4097 warning); supplemental 12/12 including injected 12ms start and priority/budget. Final cached Release 31/31 passed in 33.63 s; targeted rebuilt ASan/UBSan model and actual QML lifecycle 2/2 passed in 10.46 s without reported sanitizer error (LeakSanitizer disabled due to host restriction; Qt libraries themselves uninstrumented). Device test required to attribute original 64ms and qualify actual latency benefit. No product build/deploy/release.

### 2026-11-29 — Prepare v1.1.0 stable and split Intel release qualification
- User approved proceeding toward v1.1.0 and explicitly requested avoiding the historical macOS Intel CI failure. CMake version 1.1.0, stable channel retained; canonical release JSON/Markdown validated for all 12 locales. Existing published v1.0.512 and its downloads are untouched until qualification/publication.
- Historical Intel run 45892658849 compiled/deployed/signed on macos-26-intel but failed the combined headless startup stage. Recovery run 45898006459 succeeded on macos-15-intel with its preserved signed x86_64 bundle. macOS 15 SDK is not used to compile C++26. Main workflow now builds/signs both architectures with the macOS 26 SDK, audits Intel and uploads its signed archive with exact commit/version/mode and SHA256 inventory. Separate macos_intel_qualification runs on macos-15-intel, downloads only the current run artifact, verifies provenance, architecture, signatures and persistent identity, requires real startup before and after read-only DMG mounting using the same proven test-only backend, retries transient verify/detach issues, preserves diagnostics and publishes the Intel installer/selfupdate transport only after success. No backend/VSync override in shipped app. Both publish and refresh jobs require Intel qualification. No reused historical binary, no recompile on the smoke runner, no skipped integrity test.
- Local strict server acceptance initially found stale source contracts and documentation mismatches from recent performance work. Aligned explicit channel route, bounded scalar serialization/cache budgets, icon and direct raster rendering contracts, stable bounded profile header, QML source registry (MediaZoomViewport), documented existing private Qt boundary headers and Doxygen spacing; standalone fixtures require C++26. Browser VM harness models the two animation-frame reveal gate; 23/23 WASM startup tests pass. Full source acceptance PASS, then 125 gate unit tests PASS, 40 release/signing/refresh tests PASS, and 50 targeted tests including a host-only Android version prototype PASS before integration. The Android prototype was discarded in favor of concurrent origin/main d20069d5, which preserves historical manifest identity and verifies current version/ABI/API/official signer with stronger tests. Checksum-verified previous public APK actually reports versionName 1.0/versionCode 1; 1.1.0 now targets versionCode 1001000. macOS bundle version set explicitly from PROJECT_VERSION and checked before deployment. Source guards are not cross-platform compilation or device acceptance. Rebuild targeted C++26 fixtures and recheck integrated commit before dispatch. No production deployment or release yet.
- Incremental C++26 rebuild of actual rendering controller/feed model/Magazine fixtures completed; five targeted CTest tests passed (software/OpenGL pacing, native rows, Magazine lifecycle and cast click; 12.41 s). Qt optional TaskTree/Vulkan header warnings remain; full platform product build still pending. Integrate concurrent main without force-push.
