#!/usr/bin/env bash
# A clean Ubuntu 24.04 container catches accidental dependence on a runner's
# Qt installation, linker search path, or developer packages. This is not a
# universal test of every Linux distro; Ubuntu 24.04 is the baseline contract.
set -euo pipefail

[[ $# -eq 2 ]] || { echo "Usage: $0 path/to/package.deb path/to/package.AppImage" >&2; exit 2; }
PACKAGE="$(realpath "$1")"
APPIMAGE="$(realpath "$2")"
test -s "$PACKAGE"
test -s "$APPIMAGE"
[[ "$(dirname "$PACKAGE")" == "$(dirname "$APPIMAGE")" ]] || {
  echo "AppImage and DEB must be in the same release directory" >&2
  exit 2
}
command -v docker >/dev/null || {
  echo "::error::Docker unavailable for fresh-install smoke test" >&2
  exit 1
}
DIRECTORY="$(dirname "$PACKAGE")"
CI_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
FILENAME="$(basename "$PACKAGE")"
APPIMAGE_FILE="$(basename "$APPIMAGE")"

# Keep diagnostics outside dist/: they must never enter the release artifacts.
DIAGNOSTICS="$PWD/build/ci-linux-render-diagnostics"
mkdir -p "$DIAGNOSTICS"
# Hosted CI retains bridge isolation. The local Ubuntu 25.10 ARM64 wrapper
# selects host networking because its Docker bridge cannot resolve Ubuntu
# package mirrors. Never accept an arbitrary network name from the environment.
case "${GENYCASTER_SMOKE_DOCKER_NETWORK:-bridge}" in
  bridge|host) ;;
  *) echo "Unsupported smoke Docker network mode" >&2; exit 2 ;;
esac
docker run --rm --user 0:0 --network "${GENYCASTER_SMOKE_DOCKER_NETWORK:-bridge}" \
  --mount "type=bind,src=$DIRECTORY,dst=/release,readonly" \
  --mount "type=bind,src=$CI_DIRECTORY,dst=/ci,readonly" \
  --mount "type=bind,src=/etc/ssl/certs/ca-certificates.crt,dst=/run/genycaster-apt-ca.pem,readonly" \
  --mount "type=bind,src=$DIAGNOSTICS,dst=/diagnostics" \
  --env "GENYCASTER_DEB=$FILENAME" \
  --env "GENYCASTER_APPIMAGE=$APPIMAGE_FILE" \
  ubuntu:24.04 bash -euc '
    export DEBIAN_FRONTEND=noninteractive
    # Use the runner trust store for TLS bootstrap in minimal Ubuntu images.
    # The package archive signatures are still checked by APT.
    apt_options=(-o Acquire::Retries=1 -o Acquire::http::Timeout=15 -o Acquire::https::Timeout=15 -o Acquire::https::CaInfo=/run/genycaster-apt-ca.pem -o APT::Update::Error-Mode=any)
    dependencies=("/release/$GENYCASTER_DEB" xvfb xauth python3-pil libgl1-mesa-dri)
    cp /etc/apt/sources.list.d/ubuntu.sources /tmp/genycaster-ubuntu.sources
    mirrors=(default)
    if [ "$(dpkg --print-architecture)" = amd64 ]; then mirrors=(azure default); fi
    test "$(id -u)" = 0
    echo "Container package installer: $(id)"
    indexed=0
    for mirror in "${mirrors[@]}"; do
      cp /tmp/genycaster-ubuntu.sources /etc/apt/sources.list.d/ubuntu.sources
      sed -i "s|http://|https://|g" /etc/apt/sources.list.d/ubuntu.sources
      if [ "$mirror" = azure ]; then
        sed -i "s|https://archive.ubuntu.com/ubuntu|https://azure.archive.ubuntu.com/ubuntu|g; s|https://security.ubuntu.com/ubuntu|https://azure.archive.ubuntu.com/ubuntu|g" /etc/apt/sources.list.d/ubuntu.sources
      fi
      echo "APT HTTPS mirror: $mirror — refreshing signed indexes"
      if timeout --kill-after=5s 90s apt-get "${apt_options[@]}" update; then
        indexed=1
        break
      fi
      echo "Ubuntu mirror index refresh failed or timed out: $mirror" >&2
    done
    test "$indexed" = 1
    # A local DEB is not a repository package. Downloading it in a separate
    # APT invocation can leave ambiguous archive paths and lock state.
    # One normal transaction resolves dependencies and installs the exact
    # read-only release package, with standard APT signature verification.
    echo "Installing release package and dependencies in one transaction"
    stat -c "%A %u:%g %n" /var/lib/dpkg /var/lib/dpkg/lock-frontend /release/"$GENYCASTER_DEB"
    timeout --kill-after=5s 240s apt-get "${apt_options[@]}" install -y --no-install-recommends "${dependencies[@]}"
    dpkg-query -W -f="\${Status}" genycaster | grep -qx "install ok installed"
    test -x /opt/genycaster/AppRun
    # These libraries are system-managed, but the DEB MUST pull them in:
    # OpenGL/GLVND, ALSA and PulseAudio. A clean desktop install must not
    # depend on unrelated developer packages from the CI runner.
    for package in libopengl0 libasound2t64 libpulse0; do
      dpkg-query -W -f="\${Status}" "$package" | grep -qx "install ok installed"
    done
    for soname in libOpenGL.so.0 libasound.so.2 libpulse.so.0; do
      ldconfig -p | grep -F "$soname" >/dev/null
    done
    # The main executable check missed Qt plugin dependencies. Scan every
    # deployed ELF so one failed run lists ALL missing shared libraries.
    python3 /ci/audit_linux_clean_install.py /opt/genycaster/usr
    # Qt must come from the installer, not from an independently installed
    # distro package. Test the full QML startup on a blank user environment.
    if dpkg -l libqt6quick6 2>/dev/null | grep -q "^ii "; then
      echo "Fresh container unexpectedly installed a separate Qt runtime" >&2
      exit 1
    fi
    export XDG_RUNTIME_DIR=/tmp/genycaster-xdg
    mkdir -p "$XDG_RUNTIME_DIR"
    chmod 700 "$XDG_RUNTIME_DIR"
    QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl LIBGL_ALWAYS_SOFTWARE=1 \
      QML_DISABLE_DISK_CACHE=1 \
      timeout 45s xvfb-run -a env \
        -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH \
        -u QML_IMPORT_PATH -u QML2_IMPORT_PATH -u LD_LIBRARY_PATH \
        /opt/genycaster/AppRun --smoke-test \
        --settings-path=/tmp/genycaster-smoke-settings.ini
    echo "Clean Ubuntu 24.04 Qt/QML installer smoke: PASS"
    # Loading the QML root alone cannot detect a broken OpenSSL dlopen pair.
    # Verify that the installed app actually has a usable Qt TLS socket.
    QT_QPA_PLATFORM=xcb timeout 20s xvfb-run -a env \
      -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH \
      -u QML_IMPORT_PATH -u QML2_IMPORT_PATH -u LD_LIBRARY_PATH \
      /opt/genycaster/AppRun --check-tls
    echo "Clean Ubuntu 24.04 Debian Qt TLS preflight: PASS"
    # AppImage must work independently of system Qt, too. The type-2
    # extractor avoids FUSE requirements in unprivileged containers.
    APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl LIBGL_ALWAYS_SOFTWARE=1 \
      QML_DISABLE_DISK_CACHE=1 \
      timeout 45s xvfb-run -a env \
        -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH \
        -u QML_IMPORT_PATH -u QML2_IMPORT_PATH -u LD_LIBRARY_PATH \
        "/release/$GENYCASTER_APPIMAGE" --smoke-test \
        --settings-path=/tmp/genycaster-appimage-smoke.ini
    echo "Clean Ubuntu 24.04 AppImage Qt/QML startup smoke: PASS"
    APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=xcb timeout 20s xvfb-run -a env \
      -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH \
      -u QML_IMPORT_PATH -u QML2_IMPORT_PATH -u LD_LIBRARY_PATH \
      "/release/$GENYCASTER_APPIMAGE" --check-tls
    echo "Clean Ubuntu 24.04 AppImage Qt TLS preflight: PASS"
    # QML object creation can pass with an entirely black Qt Quick surface.
    # Render a real offscreen frame and reject uniform/blank captures.
    for target in deb appimage; do
      if [ "$target" = deb ]; then
        program=/opt/genycaster/AppRun
      else
        program="/release/$GENYCASTER_APPIMAGE"
      fi
      QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl LIBGL_ALWAYS_SOFTWARE=1 \
        QML_DISABLE_DISK_CACHE=1 APPIMAGE_EXTRACT_AND_RUN=1 \
        timeout 45s xvfb-run -a env \
          -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH \
          -u QML_IMPORT_PATH -u QML2_IMPORT_PATH -u LD_LIBRARY_PATH \
          "$program" --visual-test --snapshot "/diagnostics/genycaster-$target.png" \
          --snapshot-delay-ms=2800 \
          --settings-path="/tmp/genycaster-$target-visual.ini"
      python3 - "$target" <<'"'"'PY'"'"'
from PIL import Image
from pathlib import Path
import sys
path = Path("/diagnostics/genycaster-" + sys.argv[1] + ".png")
with Image.open(path) as image:
    rgb = image.convert("RGB")
    width, height = rgb.size
    if width < 320 or height < 240:
        raise SystemExit(f"Invalid rendered window size: {rgb.size}")
    samples = {rgb.getpixel((x * (width - 1) // 31,
                             y * (height - 1) // 23))
               for y in range(24) for x in range(32)}
    if len(samples) < 12:
        raise SystemExit(f"Black/blank Qt Quick frame: {sys.argv[1]} ({len(samples)} colors, RGB={next(iter(samples))})")
    print(f"Linux {sys.argv[1]} software-rendered frame: PASS ({len(samples)} sampled colors)")
PY
    done
  '
