#!/bin/sh
# Verify complete signed bundles; preserve OS trust and installer consent.
set -eu
[ "$#" -eq 4 ] || exit 2
pid=$1
package=$2
target=$3
expected=$4

case "$pid" in *[!0-9]*|"") exit 2 ;; esac
[ "$pid" -gt 0 ] || exit 2
case "$target" in /*/Genycaster.app) ;; *) exit 3 ;; esac
case "$package" in /*.dmg) ;; *) exit 3 ;; esac
case "$expected" in *[!0-9a-f]*|"") exit 3 ;; esac
[ "${#expected}" -eq 64 ] || exit 3
[ -d "$target" ] && [ ! -L "$target" ] || exit 4
[ -f "$package" ] && [ ! -L "$package" ] || exit 4
parent=$(dirname "$target")
statusFile="$(dirname "$package")/genycaster-native-update.status"
mount=
work=
stage=
backup=
mounted=0
installed=0
outcome=success
cleanup() {
    if [ "$installed" -eq 0 ] && [ -n "$backup" ] && [ -d "$backup" ]; then
        [ ! -e "$target" ] || /bin/rm -rf "$target" || return 1
        /bin/mv "$backup" "$target" || return 1
    fi
    if [ -n "$work" ]; then /bin/rm -rf "$work" || return 1; fi
}
finish() {
    result=$?
    trap - EXIT HUP INT TERM
    if [ "$mounted" -eq 1 ]; then /usr/bin/hdiutil detach -quiet "$mount" || true; fi
    if [ -n "$mount" ]; then /bin/rmdir "$mount" 2>/dev/null || true; fi
    cleanup || result=15
    if [ "$result" -eq 0 ]; then
        printf '%s\n' "$outcome" > "$statusFile"
    else
        printf 'failed:%s\n' "$result" > "$statusFile"
    fi
    exit "$result"
}
trap finish EXIT
trap 'exit 130' HUP INT TERM

[ "$(/usr/bin/shasum -a 256 "$package" | /usr/bin/awk '{print $1}')" = "$expected" ] || exit 5
tries=0
while kill -0 "$pid" 2>/dev/null; do
    tries=$((tries + 1))
    [ "$tries" -lt 240 ] || exit 6
    sleep 0.25
done

mount=$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/genycaster-mount.XXXXXX")
/usr/bin/hdiutil attach -quiet -readonly -nobrowse -mountpoint "$mount" "$package"
mounted=1
candidate="$mount/Genycaster.app"
[ -d "$candidate" ] && [ ! -L "$candidate" ] || exit 7

identifier=com.genyleap.genycaster
newid=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$candidate/Contents/Info.plist")
oldid=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$target/Contents/Info.plist")
[ "$newid" = "$identifier" ] && [ "$oldid" = "$identifier" ] || exit 8
/usr/bin/codesign --verify --deep --strict "$candidate" || exit 9

# The release pin is public and must agree with CI's persistent identity.
# Signature continuity is not Apple trust. A rejected Gatekeeper assessment
# must lead to an explicit Finder installation, never a silent replacement.
requirement='identifier "com.genyleap.genycaster" and certificate leaf = H"7545ecaf068e733273640ef6b64dec2adbdbaae2"'
manual_install() {
    /usr/bin/hdiutil detach -quiet "$mount" || exit 16
    mounted=0
    /usr/bin/open "$package" || exit 14
    outcome=manual
}

packageName=$(basename "$package" | tr '[:upper:]' '[:lower:]')
case "$packageName" in
    *-selfsigned-unnotarized.dmg)
        /usr/bin/codesign --verify --strict -R "=$requirement" "$candidate" || exit 11
        if ! /usr/bin/codesign --verify --deep --strict "$target" ||
           ! /usr/bin/codesign --verify --strict -R "=$requirement" "$target" ||
           ! /usr/sbin/spctl --assess --type execute "$candidate" ||
           [ ! -w "$parent" ]; then
            manual_install
            exit 0
        fi
        ;;
    *)
        /usr/sbin/spctl --assess --type execute "$candidate" || exit 10
        oldteam=$(/usr/bin/codesign -dv --verbose=4 "$target" 2>&1 | /usr/bin/sed -n 's/^TeamIdentifier=//p')
        newteam=$(/usr/bin/codesign -dv --verbose=4 "$candidate" 2>&1 | /usr/bin/sed -n 's/^TeamIdentifier=//p')
        if [ -z "$oldteam" ] || [ "$oldteam" = "not set" ] ||
           [ "$oldteam" != "$newteam" ] || [ ! -w "$parent" ] ||
           ! /usr/bin/codesign --verify --deep --strict "$target"; then
            manual_install
            exit 0
        fi
        ;;
esac

# Unique private staging directory on the target volume; keep the predecessor
# until verification and LaunchServices handoff succeed.
work=$(/usr/bin/mktemp -d "$parent/.genycaster-update.XXXXXX")
stage="$work/Genycaster.app"
backup="$work/previous.app"
/usr/bin/ditto "$candidate" "$stage"
/usr/bin/codesign --verify --deep --strict "$stage" || exit 12
/bin/mv "$target" "$backup"
/bin/mv "$stage" "$target"
/usr/bin/codesign --verify --deep --strict "$target" || exit 13
/usr/bin/open "$target" || exit 14
installed=1
exit 0
