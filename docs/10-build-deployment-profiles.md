# 10 — Build and Deployment Profiles

## Purpose

Provider and feature independence must be executable policy rather than documentation-only intent.

## Public v1 product and Mini App capability profile

The initial Release deliberately sets `FARCASTER_ENABLE_CHAT=OFF` and
`FARCASTER_ENABLE_WALLET=OFF` on every build target. These flags describe
optional **standalone product modules**, not the native custody/recovery
wallet, protocol message signer, or already implemented external EIP-1193
wallet integration used by supported Mini App runtimes. Both wallet security
boundaries and per-origin consent continue to be mandatory where applicable.

Android and iOS compose the shared C++ Mini App SDK runtime with native
Android WebView (AndroidX WebKit) and iOS WKWebView/UIKit adapters. Both use
the full application viewport, same-origin main-frame RPC, document-scoped
responses, isolated storage, bounded message rates and native teardown.
Android requires System WebView support for origin-scoped messaging,
document-start scripts and multi-profile isolation; older engines fail closed.
The native WalletConnect bundle is built from pinned dependencies and served
only from the token-bound local wallet approval page. Wallet approval still
requires a compatible external wallet and explicit consent. No recovery
phrase or signer key is exposed to Mini Apps.
CI enables the native SDK and verifies package contents. iOS CI remains an
unsigned device build, not an installable public release. Physical Android
and iOS launch, pairing, signing and lifecycle acceptance are required
before declaring full mobile parity.

## Android notification configuration

For an operator-provisioned local Android build, place the Firebase Android
`google-services.json` in the source checkout root once. The file is ignored
by Git. CMake selects the exact Genycaster client, generates the required
Android resource XML in the binary directory, and stages the existing FCM
service and independent JNI receiver. No per-kit XML generation is required.
Use `GENYCASTER_ANDROID_FCM_CONFIG` only to override the file location;
clear a previous legacy XML override to use automatic JSON discovery.

The official GitHub Android workflow receives the client-only JSON from
`ANDROID_FIREBASE_CLIENT_JSON`, validates it before preparing the toolchain,
requires FCM during configuration and audits the signed APK before uploading
it. Missing configuration blocks both official and manual Android CI artifacts.
Independent source builds without a client configuration remain supported.
Server authorization and enrollment are separate operational concerns;
service-account keys never belong in the source checkout or CI.

## Platform CMake ownership

Shared CMake checks remain at `cmake/` while target-specific toolchain,
transport dependency and bundle helpers live in each platform's single `cmake/platform/<target>/configure.cmake`.
Android Boost/OpenSSL/TLS logic belongs to Android alone; browser-specific
portable Boost logic belongs to WebAssembly; macOS bundle-case normalization
and the C++26 Apple SDK Objective-C++ compiler probe belong to macOS.
Changes specific to a target must stay inside that target's single
`configure.cmake`; the shared CMake composition retains only lifecycle
calls and common rules.

### Apple development with C++26 named modules

Genycaster requires a CMake generator with named-module dependency scanning.
The Xcode generator cannot build this graph; disabling scanning would break
the project-owned C++ modules. Both Apple CI jobs use Ninja and LLVM Clang,
while Xcode still supplies the Apple SDK, platform frameworks and signing tools.
Existing macOS IDE configurations using a working module-aware generator are
unchanged.

For the optional local Apple presets, install Ninja and LLVM (for example
`brew install ninja llvm`), select the installed Xcode, and export the paths to
your own Qt SDK:

```sh
export GENYCASTER_LLVM_ROOT="$(brew --prefix llvm)"
export GENYCASTER_QT_MACOS_ROOT="$HOME/Qt/6.12.1/macos"
export GENYCASTER_QT_IOS_DEVICE_ROOT="$HOME/Qt/6.12.1/ios"
export GENYCASTER_QT_IOS_SIMULATOR_ROOT="$HOME/Qt/6.12.1/ios_simulator"
```

The presets are opt-in: they are enabled only when their required environment
variables are nonempty. This prevents an IDE opened without those variables
from importing a bogus /bin/clang++ compiler. Environment variables exported
in Terminal are not inherited by an already-running Qt Creator. To import
configured presets, launch the Qt Creator executable from that same shell;
existing project kits can retain their original generator and require separate
selection of the imported preset. The native Qt Creator iOS kit still uses
Xcode and is not made Ninja-compatible by importing presets.

Adjust Qt paths to the actual installation (the host Qt tools must match the
target Qt version). On the first iOS configure, CMake automatically downloads
SHA-256-pinned OpenSSL 3.5.9 and builds static libraries with the selected Apple
SDK and architecture. The build directory caches completed dependencies by SDK,
architecture, compiler and deployment target. Configure again reuses the cache.
An optional complete OPENSSL_ROOT_DIR override remains supported; incomplete
legacy paths fall back to the private cache. A link probe rejects a wrong target
archive. Boost headers are discovered or fetched automatically; host binaries
are never linked. macOS OpenSSL is not a valid iOS substitute.
The iOS client uses the existing Qt Network transport for Hypersnap and other
providers, just as Android does. The standalone desktop libcurl adapter is
not built for iOS; no libcurl installation is required.
For Qt Multimedia builds with the FFmpeg plugin, the executable links the Qt SDK's
five FFmpeg XCFrameworks using Qt's own CMake helper. With Ninja, an explicit
post-link step embeds only the iOS device or simulator slice selected by the
XCFramework manifest. The executable uses bundle-relative runpaths for both
Qt FFmpeg install-name layouts, without automatically generated SDK build-tree
paths. The post-build step inspects actual Mach-O dependencies and signs the
simulator frameworks and app inside-out, verifying the resulting signature.
The iOS bundle declares a native LaunchScreen storyboard when no explicit
launch configuration exists, avoiding legacy iPhone viewport letterboxing.
Ninja compiles the storyboard with ibtool, and actool compiles its logo image
from the shared transparent superellipse launch artwork. UIKit displays the centered 96-point mark on
the system background before Qt starts, with no artificial startup delay. The iOS Qt window incubates the shell asynchronously
and retains the same mark until the shell is ready. The startup log records font,
controller, window and first-frame timings; it does not measure pre-main launch time.
Both resources are installed before simulator or physical-device signing.
Ninja simulator builds also embed XML and DER simulated entitlements in the
executable, using only the app's own Keychain group. These are not device
provisioning entitlements. Physical device signing remains profile-managed.
Ninja compiles AppIcon with Apple actool and merges the generated icon metadata
into the bundle before framework/app signing. No manually generated icons are required.
No host FFmpeg installation is used. Device distribution
still requires signing the embedded frameworks and the application bundle.

```sh
cmake --preset macos-arm64
cmake --build --preset macos-arm64
# Use macos-x86_64 for Intel, with matching native dependencies.

cmake --preset ios-device
cmake --build --preset ios-device
cmake --preset ios-simulator
cmake --build --preset ios-simulator
```

For a standard local Qt installation, `cmake --preset ios-device-local` and
`cmake --build --preset ios-device-local` automatically locate the device SDK,
matching host tools and Homebrew LLVM. Use a fresh preset build directory;
setting a development team on a macOS kit does not make it an iOS kit.
For Qt Creator custom device kits, set `GENYCASTER_LOCAL_IOS_DEVICE:BOOL=ON`
in the initial CMake configuration, with Ninja or Ninja Multi-Config and a
fresh build directory. Do not add this option to a macOS or simulator kit.
The explicit switch selects the same local toolchain before `project()` even
if Qt Creator passes empty Qt prefix and qmake cache values. A development
team is signing metadata, not a target selector.
For a nonstandard Qt installation, set `GENYCASTER_QT_IOS_DEVICE_ROOT`.
Local device builds sign with a valid Apple Development identity in the local
Keychain and a matching non-expired development profile from the Xcode profile
cache. The existing kit development team is honored. Set
`GENYCASTER_IOS_DEVELOPMENT_TEAM`, `GENYCASTER_IOS_DEVICE_UDID` or
`GENYCASTER_IOS_PROVISIONING_PROFILE` only to disambiguate local credentials.
If no suitable profile exists, use Xcode automatic signing once for the same
bundle ID and registered device; the build never creates or revokes account
credentials. Nested frameworks are signed before the application, after all
bundle resources are installed. An unsigned CI build remains supported via
`GENYCASTER_IOS_SIGN_DEVICE=OFF`.

The simulator preset defaults to x86_64, as documented for Qt 6.12's official
simulator SDK. For an arm64 simulator Qt build use
`cmake --preset ios-simulator -DCMAKE_OSX_ARCHITECTURES=arm64` with a fresh build tree (OpenSSL is selected automatically). Choose the architecture from the actual Qt
libraries, not the host CPU alone. A generator, compiler, SDK or architecture
change requires a fresh binary directory; do not reuse an Xcode cache.

Qt Creator's documented Qt 6 iOS integration supports the Xcode generator
only. The Ninja presets are a command-line build path, not a claim of working
IDE iOS deployment/debugging. After building a simulator bundle, inspect its
Info.plist and executable, then use Xcode's simulator tools:
`xcrun simctl install booted /path/to/Genycaster.app` and
`xcrun simctl launch booted com.genyleap.genycaster`.
The simulator runtime must match the app architecture. Device installation
requires valid signing and provisioning; the unsigned CI archive is not
installable. Native asset catalog output, signing, and on-device launch still
require native qualification; a successful Ninja configure/build alone does
not establish those results.

## Platform property ownership

Platform-specific packaging assets live under [`properties/`](../properties/README.md)
(Windows `.rc.in`, Android manifest and resources, iOS AppIcon, macOS ICNS,
Linux desktop/icon and WebAssembly PWA manifest). The shared Qt source and
runtime composition stay in `ui/` and `src/`; packaging metadata must not be
mistaken for separate platform implementations. CMake consumes these paths
from the repository root, and the icon generator verifies their deterministic
contents against the canonical source raster.

## Native executable identity

The CMake target remains `genycaster`, while built native application files are
named `Genycaster`: `Genycaster.app` (Apple platforms), `Genycaster.exe`
(Windows), and `Genycaster` (Linux/NixOS). The Linux `.desktop` launcher uses
`Exec=Genycaster`, with the original lowercase icon and desktop-file IDs.
This is a **case-sensitive file name** change, not a new application identity:
existing bundle/package identifiers, user data directories and translation IDs
remain unchanged. On macOS, CMake also sets `MACOSX_BUNDLE_BUNDLE_NAME=Genycaster`
(`CFBundleName` in `Info.plist`). An Apple-only post-build step repairs the
*physical* capitalization of a legacy `genycaster.app` directory left by
case-insensitive volumes after the executable was renamed. It uses a safe
two-stage rename, never deletes app contents, and does nothing on fresh builds.
The macOS release gate checks both `CFBundleName` and `CFBundleExecutable`.

The Android Qt native-library target and browser WebAssembly deployment
continue to use their existing lowercase resource names. In particular,
`genycaster.html`, `genycaster.js`, and `genycaster.wasm` are public web asset
paths and must not be renamed as part of native packaging changes.

## Installable desktop packages and update transports

Release jobs package each desktop target for its **native CPU architecture**
(`x86_64` and `arm64`), using the exact runtime that was compiled:

| Platform | Primary installation | Additional distribution |
| --- | --- | --- |
| macOS | `GenyCaster-v...-macos-<arch>.dmg` | `GenyCaster-selfupdate-v...-macos-<arch>.tar.gz` |
| Windows | `GenyCaster-v...-windows-<arch>.exe` (CPack/NSIS) | `GenyCaster-selfupdate-v...-windows-<arch>.zip` |
| Linux | `GenyCaster-v...-linux-<arch>.AppImage` | `GenyCaster-v...-linux-<arch>.deb`, AppImage `.zsync` |

The macOS DMG is assembled with `macdeployqt`; the Windows installer
includes the deployed `windeployqt`/QtKeychain/vcpkg runtime, a GenyCaster
Desktop shortcut, a Start Menu entry, and a matching uninstaller. The Windows
stage is scanned before packaging: Qt SDK-only `bin/include/lib/mkspecs/qmltooling`
folders are removed; the executable, every bundled DLL and QML plugin
are checked for the selected Windows PE architecture (`x86_64` or `arm64`).
Windows executable properties include publisher/copyright/trademark data;
the NSIS agreement contains the Genyleap publisher notice followed by the
**complete, unchanged GPLv3 license**, with third-party notices installed
alongside the app. The architecture-matched Microsoft Visual C++ Redistributable
(`vc_redist.x64.exe` or `vc_redist.arm64.exe`) is required in the staged
package and its Microsoft Authenticode signature is checked before packaging.
NSIS runs that prerequisite with Microsoft-recommended quiet/no-restart flags
on a clean installation, handles an existing/newer runtime and a restart
requirement, and refuses to pretend a failed prerequisite was installed.
This is essential: `windeployqt` merely copies the redistributable and does
not execute it. Linux AppImage and DEB use the same `linuxdeploy` AppDir.
OS-provided system libraries are intentionally managed by the OS rather than
replacing critical system libraries in the package.

**macOS CI compatibility:** The application targets macOS 15+ while building
with C++26 and Xcode 26. GitHub's macOS 26 Homebrew OpenSSL bottles may have
a minimum deployment version of macOS 26 and must not be statically linked
into an app claiming macOS 15 support. The macOS CI job instead downloads the
SHA-256-pinned OpenSSL 3.5.9 source release, compiles a static per-architecture
OpenSSL with `MACOSX_DEPLOYMENT_TARGET=15.0`, and asserts CMake resolves its
`libssl.a` and `libcrypto.a` from that isolated prefix. The built app's
architecture is validated using `lipo <executable> -verify_arch <architecture>`
before packaging the DMG. No warning or minimum deployment version is
silently changed to make the linker pass.

**Linux deployment dependencies:** The Qt Multimedia GStreamer backend
requires `libgstplay-1.0.so.0`, provided by Ubuntu's
`libgstreamer-plugins-bad1.0-0`. Both native Linux architectures install
this dependency before packaging; CI checks `ldd` on Qt's GStreamer plugin
**before** compiling the large C++26 application to avoid wasting build
minutes on an incomplete packaging environment.

**Update transport vs. update installation:** GenyConnect's existing desktop
self-update files are copies of the native executable/DMG, not differential
binary patches. GenyCaster's `ci/package_selfupdate.py` outputs independent
runtime archives with a per-file SHA-256 manifest and a full-artifact
checksum. These snapshots are **not installable update patches**: their
manifest explicitly declares `installAction: unsupported`. The current
`UpdateController` only downloads official architecture-compatible
GitHub Release installer artifacts with SHA-256 verification and asks the
user to open the OS installer. It checks the cached file **again** before
opening it, and on Windows gracefully closes the running GenyCaster process
after launching the NSIS installer so Windows can replace the application.
It **does not** apply a Windows/macOS archive in-place or replace running
executables without an OS installer. A separate privileged/elevated
updater, signature and rollback checks are required before advertising
automatic patch installation. Linux also publishes `.zsync` metadata,
which enables block-level delta transfers when used by a compatible
zsync client; the built-in Qt updater does not yet consume it.

**Single desktop instance:** Windows, macOS and Linux use an OS-user-specific
`QLockFile` and a local `QLocalServer`. Launching a second copy activates the
first window rather than opening a second database/signer runtime. A bounded
HTTPS `--open-url` payload is passed over the same user-only IPC channel and
dispatched through the primary window's existing navigation after setup is
ready. Test modes remain independent. This behavior still requires a native two-launch smoke
test on each host OS; the Linux build server cannot prove Windows foreground
activation behavior.

**Release ownership and publication:** Version-tag pushes on main trigger the
mandatory release matrix. Every required package and transport must exist
before `softprops/action-gh-release` publishes the validated localized
`release-notes/v<tag>.md` using the ephemeral `github.token` with
`contents: write`, creating the Release as `github-actions[bot]` rather
than a developer's personal token. Prerelease tags remain prereleases;
stable tags create normal Releases after all required jobs pass. Manual
`workflow_dispatch` builds cannot publish. Unsignable iOS CI archives and
NixOS build manifests are not misrepresented as production installers.

**Public update-feed prerequisite:** As long as `genyleap/genycaster` remains
**private**, its GitHub Releases API and assets are not accessible to an
unauthenticated desktop client. Do not put a GitHub PAT or organization secret
inside the application. Before claiming end-user automatic updates, either
publish public releases or mirror signed release artifacts and metadata into a
publicly accessible, authenticated distribution service. The Windows/macOS
runtime snapshots currently carry `installAction: unsupported`: they are
transport snapshots, not installed update patches; no version-delta patch
applicator is shipped. Linux `.zsync` is produced but is not yet consumed
by the in-app updater.

New unnotarized macOS public preview DMGs use a persistent self-signed
identity and are explicitly labeled `selfsigned-UNNOTARIZED`. Historical
`adhoc-UNNOTARIZED` DMGs remain unchanged; Gatekeeper may block either after download.
Windows SmartScreen can likewise warn about an unknown publisher. Neither
mode should be described as trusted-publisher signed or Apple-approved.
Successful CI packaging alone does not establish retail release readiness.

## Current verification presets

### `core-debug`

Provider-free Debug core with tests and no Qt requirement.

### `strict-self-hosted`

Same provider-free core with `FARCASTER_SELF_HOSTED_ONLY=ON`. `configuredDeploymentProfile()` must report `StrictSelfHosted` and routing tests prove managed providers are ineligible under strict policy.

### `minimal-core`

All optional product composition flags are disabled. The flags are compiled into `farcaster.application.configuration.configuredFeatures()`; no empty feature libraries are created merely to represent them.

### `provider-auth`

Headless compatibility-auth profile. It keeps the read provider disabled, enables `FARCASTER_ENABLE_COMPATIBILITY_PROVIDERS`, builds the SIWF adapter and its contract tests, and does not require Qt. This profile exists so authentication can be verified independently from the graphical composition and independently from live read-provider availability.

### `secure-signer`

Headless protocol-signer profile. It keeps read/auth providers and Qt disabled while enabling `FARCASTER_ENABLE_PROTOCOL_SIGNING`. On macOS this composes the Keychain/OpenSSL Ed25519 vault boundary; on platforms without an implemented secure vault the adapter compiles but returns `Unsupported` rather than persisting secrets insecurely.

### `ui-debug`

Qt Quick debug surface with tests. Requires Qt 6.12+ and must additionally pass strict QML lint and warning-fatal smoke verification. Use `cmake --preset ui-qt612-debug` and `cmake --build --preset ui-qt612-debug` on the Genycaster build server to select the version-pinned `/opt/genycaster/Qt/6.12.0/gcc_64` host toolchain and GCC 16. The `ui-debug` preset is retained for generic development, but it also requires Qt 6.12 or newer; do not reuse a Qt 6.11 CMake build directory because compiler module artifacts are toolchain-specific. The preset explicitly compiles the Hypersnap adapter because it is the only implemented live-read UI provider in the current checkpoint.

### Fresh IDE/default UI configuration

`FARCASTER_BUILD_UI=ON` now defaults `FARCASTER_ENABLE_HYPERSNAP_PROVIDER=ON`. Core-only presets still set both UI and provider support OFF explicitly. A runnable UI with provider support explicitly disabled fails at configure time instead of producing an executable whose first read can never route. Strict-self-hosted UI composition is also rejected until a self-hosted read adapter is implemented; the provider-free strict core preset remains valid.


### Android arm64-v8a OpenSSL (Qt 6.12)

Android NDK does not provide OpenSSL. Genycaster requires a target-architecture
OpenSSL 3.5.9 or newer when building its native Qt Android client; do not use
Homebrew/macOS OpenSSL, a host `Boost_DIR`, or an unversioned system Android
`libcrypto.so`. The Android job in `.github/workflows/ci.yml` downloads
the pinned OpenSSL 3.5.9 source and its SHA-256 checksum, cross-compiles
against the pinned NDK 30/API 28, packages `libcrypto_3.so` and `libssl_3.so`,
verifies AArch64 ELF headers and dependencies, and deploys them through
`QT_ANDROID_EXTRA_LIBS`. This is part of the authoritative CI build;
there is no separate project-maintained OpenSSL bootstrap script.
`GENYCASTER_ANDROID_OPENSSL_ROOT` remains an optional input for local
Android cross-builds that already have a correctly prepared target OpenSSL
prefix. The required package is assembled automatically by GitHub Actions.

For a local Qt 6.12.1 Android kit, the vendor FFmpeg libraries may import a
different OpenSSL symbol version even when both renamed TLS libraries load.
A startup failure such as `libavformat.so: cannot locate symbol BN_free`
requires rebuilding FFmpeg against the exact target OpenSSL prefix, not
renaming or patching ELF files. Use the existing
`ci/build_android_ffmpeg_16k.sh` from the repository root with
`GENYCASTER_LOCAL_FFMPEG_REBUILD=1`, `QT_ROOT_DIR` pointing to the Android
kit, `ANDROID_NDK_ROOT` pointing to its matching NDK, `ANDROID_API=28`,
`GITHUB_WORKSPACE` pointing to the checkout, and `RUNNER_TEMP` pointing to
a new retained working directory. To reuse a previously downloaded FFmpeg
source archive, set `GENYCASTER_FFMPEG_ARCHIVE` to its absolute path; the
pinned SHA-256 is still verified before extraction using Python on both
macOS and Linux. The script expects OpenSSL under
`build/android-deps`. It validates SONAME, 16 KiB alignment and versioned
OpenSSL imports before replacing FFmpeg, and stores the original SDK
libraries in the work directory's `genycaster-ffmpeg-16k/original-sdk`.
Reconfigure the same Android kit and rebuild/repackage the APK. The
script does not change the desktop Qt kit. Local macOS execution still
requires device verification.

### Android test configuration

Android client configurations default `FARCASTER_BUILD_TESTS=OFF` so APK
builds do not create unrelated desktop-style unit and contract executables.
Old Qt Creator caches retaining `FARCASTER_BUILD_TESTS=ON` are automatically
reset to `OFF` for Android APK builds. To opt into dedicated Android device
tests, set `GENYCASTER_ANDROID_ENABLE_TESTS=ON` and
`FARCASTER_BUILD_TESTS=ON` explicitly. Tests reuse `Boost::headers`, and the
Hypersnap curl-specific contract suite is omitted when the curl transport
is not compiled for that target. Linux CI test selection is unchanged.

### Android C++26 module threading consistency

Qt for Android adds `-pthread` to compilation of Qt-consuming translation
units. The Android Clang module scanner/PCM loader rejects a named-module
interface built without that mode when a Qt client imports it with `-pthread`
(`POSIX thread support was disabled in PCH file but is currently enabled`).
Genycaster applies `-pthread` to **all Android C++ targets**, including the
Qt-free module producers and Qt UI importers, before any subdirectories are
configured. This leaves the Linux/macOS/WASM compiler flags unchanged. When
switching to this revision, reconfigure the Android kit so CMake regenerates
module compile commands; the affected modules are then rebuilt automatically.

### Android Boost.JSON headers

Android compiles Boost.JSON directly from `boost/json/src.hpp` and only needs
portable Boost headers. `cmake/platform/Android/configure.cmake` creates the
`Boost::headers` interface target before providers are configured, avoiding
Qt Creator's host-only `find_package(Boost)` package-manager interception.
If suitable Boost 1.75+ headers are available via Homebrew, only their
headers are used (never host compiled libraries); otherwise the official
SHA-256-pinned Boost 1.89.0 header distribution is fetched into the CMake
build cache. To override header discovery without linking native libraries,
set `GENYCASTER_ANDROID_BOOST_INCLUDE_DIR` to a directory containing
`boost/json/src.hpp`, `boost/json.hpp`, and `boost/version.hpp`.

The precompiled Qt for Android SDK must itself have the `ssl` feature
compiled in. Packaged OpenSSL shared objects only satisfy *runtime* TLS
libraries; they cannot enable QSslSocket or QNetworkReply SSL APIs in a Qt
Network binary that was built without this feature. Inspect the Android kit's
`include/QtNetwork/qtnetwork-config.h` for `QT_FEATURE_ssl` (1 means enabled;
-1 means disabled). **CMake now refuses Android UI builds when this feature
is absent**, including local Qt Creator Release/Debug kits. For a macOS Qt kit:

```sh
grep QT_FEATURE_ssl "$HOME/Qt/6.12.0/android-arm64-v8a/include/QtNetwork/qtnetwork-config.h"
```

If it reports `-1`, the SDK's QtNetwork binary was built without TLS; no
change to the application's `OPENSSL_ROOT_DIR`, `QT_ANDROID_EXTRA_LIBS`,
`qtnetwork-config.h`, or CMake gate can repair that binary.

For reproducible release candidates, **GitHub Actions is the authoritative
Android toolchain**. Its Android job installs Qt 6.12.0, verifies the SDK's
compiled-in TLS feature, builds Android AArch64 OpenSSL, packages the APK and
checks mandatory runtime libraries. Development-machine Qt recovery scripts
are intentionally not part of the project. If an independently installed Qt
SDK reports `-1`, use a compatible Qt for Android build with SSL enabled,
following [Qt's source-build guide](https://doc.qt.io/qt-6.12/android-building.html);
do not replace libraries or edit feature headers. Merely bundling
`libssl_3.so` or `libcrypto_3.so` cannot enable SSL in a disabled SDK.
Qt Network adapters also check that the TLS backend is usable at
runtime, and certificate errors are never ignored. Node diagnostics report
HTTP status and Qt network error in Android Logcat without logging secrets;
a cold-emulator HTTPS probe has an 8-second timeout to avoid false offline
results. The default HyperSnap `/v1/info` route must still return a valid
`version` and `shardInfos` payload before a node is marked healthy.

Android icon SVGs use an alpha-preserving QtSvg rasterizer and native tint,
instead of relying on Qt Quick MultiEffect's GPU colorization path that can
produce solid-square artifacts on Android renderers. The desktop/Web path
remains unchanged. A standalone Qt 6.12 test in `tests/icon_raster` checks
shape transparency, tint and rejection of invalid SVG resource paths.

`Qt6Keychain >= 0.17` is a separate Android Keystore-backed signer-vault
requirement. If the effective backend remains `unavailable`, signed-write
flows must remain disabled. Release validation should enable
`FARCASTER_REQUIRE_SECURE_SIGNER_VAULT=ON` and verify packaged libraries,
the ABI, and actual device startup/signing. A successful CMake configure is
not evidence that an APK has been built, signed, or tested.

## Future provider-policy profiles

Once real adapters exist, deployment policy may express:

```text
Standard:
  preferred protocol provider allowed
  self-hosted providers allowed
  compatibility providers optional

Private:
  privacy-acceptable protocol providers only
  compatibility providers disabled unless explicitly allowed

Strict Self-Hosted:
  public managed providers disabled
  compatibility providers disabled
  self-hosted/local services only
```

## Required future provider independence tests

When the relevant adapters exist, CI must prove removal/disablement without core redesign:

```text
NO_MANAGED_BACKEND
NO_HYPERSNAP
SELF_HOSTED_ONLY
```

Until those adapters exist, the stronger Phase 2 statement is that the core has **zero production provider implementation dependency at all**.

## Missing capability behavior

If no eligible provider exists for an optional capability:

- unrelated functionality continues;
- local cached state remains available;
- UI shows unavailable/disabled state where applicable;
- no hidden fallback to a managed backend is permitted.

Native mobile WalletConnect approval is hosted in a separate full-screen native WebView, restricted to the exact tokenized loopback session. The application opens a wc: URI only on a user gesture from that trusted surface. Wallet pairing, app handoff and transaction approval still require a compatible external wallet. Android requires current System WebView with multi-profile and document-start support; iOS requires normal application signing and device acceptance. No private keys are passed to either WebView.
