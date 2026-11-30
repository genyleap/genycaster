#!/usr/bin/env bash
# Replace Qt 6.12's vendor-built Android FFmpeg shared objects with a
# deterministic FFmpeg 9.0.2 build linked for 16 KiB Android pages.
# Never patch ELF PT_LOAD headers or weaken the final APK alignment gate.
# CI uses an isolated SDK; local use is explicit and backs up original libraries.
set -euo pipefail

: "${QT_ROOT_DIR:?Qt 6.12 Android arm64 SDK is required}"
: "${ANDROID_NDK_ROOT:?Android NDK matching Qt SDK is required}"
: "${RUNNER_TEMP:?A fresh work directory is required}"
: "${GITHUB_WORKSPACE:?Genycaster checkout is required}"
local_rebuild="${GENYCASTER_LOCAL_FFMPEG_REBUILD:-0}"
if [[ "${GITHUB_ACTIONS:-}" != true && "$local_rebuild" != 1 ]]; then
  echo "Local SDK changes require GENYCASTER_LOCAL_FFMPEG_REBUILD=1"; exit 1
fi
: "${ANDROID_API:?Android API target is required}"

[[ "$ANDROID_API" == "28" ]] || { echo "::error::FFmpeg Android target API differs"; exit 1; }
[[ -f "$QT_ROOT_DIR/lib/cmake/Qt6/Qt6Config.cmake" ]] || {
  echo "::error::No official Qt Android SDK"; exit 1;
}
case "$(uname -s)" in
  Linux) host_tag=linux-x86_64 ;;
  Darwin) host_tag=darwin-x86_64 ;;
  *) echo "Unsupported Android NDK host"; exit 1 ;;
esac
toolchain="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/$host_tag/bin"
cc="$toolchain/aarch64-linux-android${ANDROID_API}-clang"
cxx="$toolchain/aarch64-linux-android${ANDROID_API}-clang++"
readelf="$toolchain/llvm-readelf"
[[ -x "$cc" && -x "$cxx" && -x "$readelf" ]] || {
  echo "::error::Missing Android arm64 NDK compiler/ELF audit tools"; exit 1;
}
for tool in curl tar make python3; do command -v "$tool" >/dev/null; done
verify_sha256() {
  python3 - "$1" "$2" <<'PY_HASH'
import hashlib
import sys

expected, path = sys.argv[1:]
digest = hashlib.sha256()
with open(path, "rb") as source:
    for block in iter(lambda: source.read(1024 * 1024), b""):
        digest.update(block)
actual = digest.hexdigest()
if actual != expected:
    raise SystemExit(f"SHA-256 mismatch: expected {expected}, got {actual}")
print(f"SHA-256 verified: {path}")
PY_HASH
}
# macOS ships Bash 3.2 and BSD userland.
find_original() {
  original_count=0
  original_path=
  while IFS= read -r candidate; do
    original_count=$((original_count+1))
    original_path="$candidate"
  done < <(find "$QT_ROOT_DIR" \( -type f -o -type l \) -name "$1.so" -print)
}
resolve_original() {
  python3 -c 'from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve(strict=True))' "$1"
}
QT_ROOT_DIR="$(resolve_original "$QT_ROOT_DIR")"
cd "$GITHUB_WORKSPACE"

# Qt 6.12.1's FFmpeg media backend is linked against FFmpeg 9.0.2.
# Pin the source tarball to its independently published SHA-256; do not
# download or pick whichever FFmpeg happens to be the latest this week.
version=9.0.2
expected=8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e
work="$RUNNER_TEMP/genycaster-ffmpeg-16k"
[[ ! -e "$work" ]] || { echo "::error::FFmpeg staging directory already exists"; exit 1; }
mkdir -p "$work"
archive="$work/ffmpeg-$version.tar.xz"
if [[ -n "${GENYCASTER_FFMPEG_ARCHIVE:-}" ]]; then
  # Reuse only an explicitly selected source archive; the pinned digest
  # below is mandatory for both cached and freshly downloaded bytes.
  cp "$GENYCASTER_FFMPEG_ARCHIVE" "$archive"
else
  curl --proto '=https' --tlsv1.2 --fail --location --retry 3 --progress-bar \
    "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" -o "$archive"
fi
verify_sha256 "$expected" "$archive" || {
  echo "::error::Untrusted FFmpeg source digest"; exit 1;
}
tar -xJf "$archive" -C "$work"

# Link FFmpeg HTTPS support to the same OpenSSL 3.5.9 already verified
# for the Genycaster Android APK, without introducing a second TLS ABI.
openssl_include="$GITHUB_WORKSPACE/build/android-deps/include"
openssl_libs="$GITHUB_WORKSPACE/build/android-deps/lib"
[[ -f "$openssl_include/openssl/opensslv.h" &&
   -s "$openssl_libs/libssl_3.so" &&
   -s "$openssl_libs/libcrypto_3.so" ]] || {
  echo "::error::Android OpenSSL dependency not staged"; exit 1;
}
mkdir -p "$work/openssl-link"
ln -s "$openssl_libs/libssl_3.so" "$work/openssl-link/libssl.so"
ln -s "$openssl_libs/libcrypto_3.so" "$work/openssl-link/libcrypto.so"

(
  cd "$work/ffmpeg-$version"
  ./configure \
    --prefix="$work/install" \
    --libdir="$work/install/lib" \
    --disable-doc --disable-programs --disable-debug \
    --enable-shared --disable-static --enable-pic \
    --enable-network --enable-pthreads --enable-cross-compile \
    --target-os=android --arch=aarch64 --cpu=armv8-a \
    --enable-jni --enable-mediacodec --enable-neon \
    --enable-openssl \
    --cc="$cc" --cxx="$cxx" \
    --strip="$toolchain/llvm-strip" \
    --sysroot="$toolchain/../sysroot" \
    --ar="$toolchain/llvm-ar" --nm="$toolchain/llvm-nm" --ranlib="$toolchain/llvm-ranlib" \
    --extra-cflags="-I$openssl_include" \
    --extra-ldflags="-L$work/openssl-link -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384"
  make -j 4
  make install
)

# A clean official Qt Android SDK may ship only androidmediaplugin.
# If the FFmpeg plugin OR its five required libraries are absent, build
# matching Qt Multimedia, not an unrelated binary or a native fallback.
plugin="$QT_ROOT_DIR/plugins/multimedia/libplugins_multimedia_ffmpegmediaplugin_arm64-v8a.so"
plain_plugin="$QT_ROOT_DIR/plugins/multimedia/libplugins_multimedia_ffmpegmediaplugin.so"
needs_module=0
if [[ ! -s "$plugin" && ! -s "$plain_plugin" ]]; then needs_module=1; fi
for component in avcodec avformat avutil swscale swresample; do
  if [[ ! -s "$QT_ROOT_DIR/lib/lib$component.so" ]]; then needs_module=1; fi
done
if [[ "$needs_module" == 1 ]]; then
  if [[ "$local_rebuild" == 1 ]]; then
    echo "Install the matching complete Qt Multimedia Android kit first"; exit 1
  fi
  : "${QT_HOST_PATH:?Matching native Qt 6.12.1 host tools are required}"
  qt_version=6.12.1
  [[ "${QT_VERSION:-$qt_version}" == "$qt_version" ]] || {
    echo "::error::Qt Multimedia source version differs from CI Qt version"; exit 1;
  }
  # Require a target kit and its matching host tools; never install
  # private Multimedia ABI artifacts into another Qt version.
  test -x "$QT_ROOT_DIR/bin/qt-cmake"
  test -d "$QT_HOST_PATH"
  module_archive="$work/qtmultimedia-$qt_version.tar.xz"
  curl --proto '=https' --tlsv1.2 --fail --location --retry 3 --silent --show-error \
    "https://download.qt.io/official_releases/qt/6.12/$qt_version/submodules/qtmultimedia-everywhere-src-$qt_version.tar.xz" -o "$module_archive"
  verify_sha256 '5a125bc2bede8c6512296e0f3204a9922741fd144fcae7d4a66b3c007bb125e3' "$module_archive"
  mkdir -p "$work/qtmultimedia-source"
  tar -xJf "$module_archive" -C "$work/qtmultimedia-source" --strip-components=1
  "$QT_ROOT_DIR/bin/qt-cmake" -S "$work/qtmultimedia-source" -B "$work/qtmultimedia-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release "-DQT_HOST_PATH=$QT_HOST_PATH" \
    "-DCMAKE_INSTALL_PREFIX=$QT_ROOT_DIR" \
    "-DANDROID_ABI=arm64-v8a" "-DANDROID_PLATFORM=android-$ANDROID_API" \
    "-DANDROID_NDK=$ANDROID_NDK_ROOT" "-DANDROID_SDK_ROOT=$ANDROID_HOME" \
    "-DFFMPEG_DIR=$work/install" -DQT_DEPLOY_FFMPEG=ON -DFEATURE_ffmpeg=ON \
    -DQT_BUILD_TESTS=OFF -DQT_BUILD_EXAMPLES=OFF \
    "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384"
  cmake --build "$work/qtmultimedia-build" --parallel 4
  cmake --install "$work/qtmultimedia-build"
  echo "Built matching Qt Multimedia because the SDK lacked a complete FFmpeg backend"
fi
[[ -s "$plugin" || -s "$plain_plugin" ]] || {
  echo "::error::Qt FFmpeg media plugin missing after SDK preparation"; exit 1;
}
# Verify the replacement is ABI-compatible with the SDK BEFORE changing it.
# In particular, never install Android libraries whose SONAME differs from
# the Qt Multimedia FFmpeg media plugin's originally selected ABI.
libs=(libavutil libavcodec libavformat libavfilter libavdevice libswscale libswresample)
count=0
for base in "${libs[@]}"; do
  find_original "$base"
  [[ $original_count -le 1 ]] || {
    echo "::error::Ambiguous Qt-provided $base libraries"; exit 1;
  }
  [[ $original_count == 1 ]] || continue
  candidate="$work/install/lib/$base.so"
  [[ -s "$candidate" ]] || { echo "::error::FFmpeg replacement missing $base"; exit 1; }
  original_real="$(resolve_original "$original_path")"
  [[ "$original_real" == "$QT_ROOT_DIR/"* ]] || {
    echo "::error::Qt FFmpeg symlink points outside SDK"; exit 1;
  }
  old_soname="$("$readelf" -d "$original_real" | sed -n 's/^.*SONAME.*\[\([^]]*\)\].*$/\1/p')"
  new_soname="$("$readelf" -d "$candidate" | sed -n 's/^.*SONAME.*\[\([^]]*\)\].*$/\1/p')"
  if [[ -z "$old_soname" || "$old_soname" != "$new_soname" ]]; then
    echo "::error::Qt FFmpeg SONAME incompatibility in $base: old=$old_soname new=$new_soname"
    exit 1
  fi
  # Check the actual rebuilt ELF PT_LOAD geometry BEFORE replacing any Qt
  # binary. A 16 KiB max-page-size link flag alone is not sufficient.
  python3 - "$candidate" "$base" <<'PY'
import sys
from pathlib import Path
from ci.verify_platform_package import validate_android_elf_alignment

lib = Path(sys.argv[1])
validate_android_elf_alignment(lib.name, lib.read_bytes())
PY
  python3 - "$readelf" "$candidate" "$openssl_libs" <<'PY_CHECK'
import sys
from pathlib import Path
from ci.audit_android_native_linkage import audit_ffmpeg_openssl
audit_ffmpeg_openssl(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]))
PY_CHECK
  ((count+=1))
done
[[ "$count" -ge 5 ]] || { echo "::error::Qt SDK has no recognized FFmpeg ABI"; exit 1; }

# Back up the originals outside the SDK before explicit local replacement.
if [[ "$local_rebuild" == 1 ]]; then
  mkdir -p "$work/original-sdk"
  for base in "${libs[@]}"; do
    find_original "$base"
    if [[ "$original_count" == 1 ]]; then
      original_real="$(resolve_original "$original_path")"
      relative="${original_real#"$QT_ROOT_DIR/"}"
      mkdir -p "$work/original-sdk/$(dirname "$relative")"
      cp -p "$original_real" "$work/original-sdk/$relative"
    fi
  done
  echo "Original Qt FFmpeg libraries backed up to $work/original-sdk"
fi

# Replace each verified shared library only after all checks pass.
# Its final Android APK is independently inspected, not trusted by name.
for base in "${libs[@]}"; do
  find_original "$base"
  if [[ $original_count == 1 ]]; then
    original_real="$(resolve_original "$original_path")"
    install -m 0755 "$work/install/lib/$base.so" "$original_real"
  fi
done
for component in avcodec avformat avutil swscale swresample; do
  test -s "$QT_ROOT_DIR/lib/lib$component.so" || {
    echo "::error::Required Qt FFmpeg library lib$component.so absent"; exit 1;
  }
done
echo "Rebuilt ${count} Qt FFmpeg shared libraries with 16 KiB linker alignment"
