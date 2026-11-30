#!/usr/bin/env python3
"""Reject Android package identity and official signing regressions before upload."""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import zipfile

# Public certificate fingerprint independently extracted from the published
# v1.0.256 and repaired v1.0.512 APKs. Never pin a CI-test signing key.
RELEASE_CERT = "fa8dde80eeafc84760403da1f1977c443c8234a8ef238c02ff7645ae946b3ab1"
PACKAGE = "com.genyleap.genycaster"


def validate(badging: str, signing: str, version: str, official: bool) -> None:
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:-(?:alpha|beta|rc)[1-9]\d*)?", version)
    if not match:
        raise ValueError("Invalid release version")
    major, minor, patch = map(int, match.groups())
    package = re.findall(r"^package: (.+)$", badging, re.M)
    if len(package) != 1:
        raise ValueError("Missing or ambiguous APK package metadata")
    fields = re.findall(r"(?<![A-Za-z0-9_])(name|versionCode|versionName)='([^']+)'", package[0])
    data = dict(fields)
    if len(fields) != 3 or len(data) != 3 or data.get("name") != PACKAGE:
        raise ValueError("Unexpected APK package identity")
    if (major, minor, patch) > (1, 0, 512):
        if major > 2099 or minor > 999 or patch > 999:
            raise ValueError("Version exceeds Android versionCode encoding")
        expected_code = major * 1000000 + minor * 1000 + patch
        if data["versionName"] != version or data["versionCode"] != str(expected_code):
            raise ValueError(f"Unexpected APK version metadata; expected {version}/{expected_code}")
    if re.findall(r"^sdkVersion:'([^']+)'$", badging, re.M) != ["28"]:
        raise ValueError("Unexpected APK minimum SDK; expected API 28")
    if re.findall(r"^native-code:\s*(.*?)\s*$", badging, re.M) != ["'arm64-v8a'"]:
        raise ValueError("Unexpected APK native ABI; expected arm64-v8a only")
    digests = re.findall(
        r"^Signer #\d+ certificate SHA-256 digest: ([0-9a-fA-F]{64})$",
        signing, re.M)
    if len(digests) != 1:
        raise ValueError("Expected exactly one verified APK signer")
    if official and digests[0].lower() != RELEASE_CERT:
        raise ValueError("Official APK certificate differs from published release identity")
    if not official and digests[0].lower() == RELEASE_CERT:
        raise ValueError("Diagnostic APK unexpectedly uses official release identity")
    print(f"PASS: APK identity, version {data['versionName']}/{data['versionCode']}, API 28, ABI and signer policy")


def validate_fcm(manifest: str, resources: str, names: set[str]) -> None:
    for component in ("GenyPushService", "GenyPushPermissionActivity", "GenyPushOpenActivity"):
        if not re.search(r'"(?:com\.genyleap\.genycaster\.|\.)?' + component + r'"', manifest):
            # Also accept unquoted names in the structural fixture.
            if PACKAGE + "." + component not in manifest:
                raise ValueError("Missing Android FCM component: " + component)
    for marker in ("com.google.firebase.MESSAGING_EVENT", "android.permission.POST_NOTIFICATIONS"):
        if marker not in manifest:
            raise ValueError("Missing Android FCM manifest declaration: " + marker)
    for key in ("google_app_id", "gcm_defaultSenderId", "google_api_key", "project_id"):
        if not re.search(r"string/" + key + r"\b", resources):
            raise ValueError("Missing Android Firebase resource: " + key)
    if "lib/arm64-v8a/libgenycaster_push_receiver.so" not in names:
        raise ValueError("Missing independent Android FCM JNI receiver")
    print("PASS: Android FCM manifest, client resources and independent receiver")



def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--official", choices=("true", "false"), required=True)
    parser.add_argument("--build-tools", type=Path, required=True)
    parser.add_argument("--require-fcm", action="store_true")
    args = parser.parse_args()
    badging = subprocess.check_output(
        [str(args.build_tools / "aapt"), "dump", "badging", str(args.apk)],
        text=True, timeout=60)
    signing = subprocess.check_output(
        [str(args.build_tools / "apksigner"), "verify", "--verbose", "--print-certs", str(args.apk)],
        text=True, timeout=120)
    validate(badging, signing, args.version, args.official == "true")
    if args.require_fcm:
        aapt = str(args.build_tools / "aapt")
        manifest = subprocess.check_output([aapt, "dump", "xmltree", str(args.apk),
                                            "AndroidManifest.xml"], text=True, timeout=60)
        resources = subprocess.check_output([aapt, "dump", "resources", str(args.apk)],
                                             text=True, timeout=60)
        with zipfile.ZipFile(args.apk) as apk:
            validate_fcm(manifest, resources, set(apk.namelist()))



if __name__ == "__main__":
    main()
