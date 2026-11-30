"""Sign the completed iOS development bundle using local Apple credentials."""
import argparse
from dataclasses import dataclass
from datetime import datetime, timezone
import hashlib
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile


@dataclass(frozen=True)
class SigningProfile:
    path: Path
    team: str
    application_id: str
    identity: str
    expires: datetime
    exact: bool
    keychain_group: str
    aps_environment: str = ""


def utc(value: datetime) -> datetime:
    return value.replace(tzinfo=timezone.utc) if value.tzinfo is None else value


def allows(pattern: str, value: str) -> bool:
    return pattern == value or (pattern.endswith("*")
                                and "*" not in pattern[:-1]
                                and value.startswith(pattern[:-1]))


def eligible_profile(path: Path, profile: dict, identities: set[str], bundle_id: str,
                     team: str, device: str, now: datetime) -> SigningProfile | None:
    entitlements = profile.get("Entitlements", {})
    teams = profile.get("TeamIdentifier", [])
    actual_team = entitlements.get("com.apple.developer.team-identifier", "")
    expires = profile.get("ExpirationDate")
    devices = profile.get("ProvisionedDevices", [])
    if (not actual_team or actual_team not in teams or (team and team != actual_team)
            or "iOS" not in profile.get("Platform", [])
            or entitlements.get("get-task-allow") is not True
            or not isinstance(expires, datetime) or utc(expires) <= now
            or not devices or (device and device.upper() not in {d.upper() for d in devices})):
        return None
    pattern = entitlements.get("application-identifier", "")
    prefix, separator, _ = pattern.partition(".")
    if not separator or prefix not in profile.get("ApplicationIdentifierPrefix", []):
        return None
    app_id = prefix + "." + bundle_id
    if not allows(pattern, app_id):
        return None
    group = app_id
    if not any(allows(p, group) for p in entitlements.get("keychain-access-groups", [])):
        return None
    fingerprints = sorted({hashlib.sha1(cert).hexdigest().upper()
                           for cert in profile.get("DeveloperCertificates", [])
                           if isinstance(cert, bytes)} & identities)
    if not fingerprints:
        return None
    return SigningProfile(path, actual_team, app_id, fingerprints[0], utc(expires),
                          pattern == app_id, group, entitlements.get("aps-environment", ""))


def identity_hashes() -> set[str]:
    output = subprocess.check_output(
        ["/usr/bin/security", "find-identity", "-v", "-p", "codesigning"], text=True
    )
    return {match.upper() for match in re.findall(
        r'(?mi)^\s*\d+\)\s+([A-Fa-f0-9]{40})\s+"(?:Apple Development|iPhone Developer):[^"]+"',
        output)}


def profiles(explicit: Path | None) -> list[Path]:
    if explicit:
        if not explicit.is_file():
            raise ValueError("Explicit provisioning profile does not exist")
        return [explicit]
    home = Path.home()
    directories = (home / "Library/Developer/Xcode/UserData/Provisioning Profiles",
                   home / "Library/MobileDevice/Provisioning Profiles")
    return sorted({p for directory in directories for p in directory.glob("*.mobileprovision")
                   if p.is_file()})


def choose_profile(paths: list[Path], identities: set[str], bundle_id: str,
                   team: str = "", device: str = "", push: bool = False) -> SigningProfile:
    if not identities:
        raise ValueError("No valid Apple Development signing identity in Keychain. "
                         "Add your Apple Account in Xcode and create a development certificate.")
    matches = []
    now = datetime.now(timezone.utc)
    for path in paths:
        try:
            data = subprocess.check_output(
                ["/usr/bin/security", "cms", "-D", "-i", str(path)], stderr=subprocess.DEVNULL
            )
            candidate = eligible_profile(path, plistlib.loads(data), identities,
                                         bundle_id, team, device, now)
            if candidate and (not push or (candidate.exact and candidate.aps_environment == "development")):
                matches.append(candidate)
        except (subprocess.CalledProcessError, plistlib.InvalidFileException, ValueError, TypeError):
            continue
    if not matches:
        raise ValueError(f"No valid development provisioning profile for {bundle_id}. "
                         "Use Xcode automatic signing to register this bundle ID and iPhone, "
                         "then build again. The profile must include the device and a local "
                         "Apple Development certificate.")
    if len({p.team for p in matches}) != 1:
        raise ValueError("Multiple signing teams match; set GENYCASTER_IOS_DEVELOPMENT_TEAM.")
    return max(matches, key=lambda p: (p.exact, p.expires, str(p.path)))


def entitlements(profile: SigningProfile, push: bool = False) -> dict:
    # Only request the application's required base entitlements; never
    # blindly copy the profile's complete capability allowlist.
    result = {"application-identifier": profile.application_id,
            "com.apple.developer.team-identifier": profile.team,
            "keychain-access-groups": [profile.keychain_group],
            "get-task-allow": True}
    if push:
        if not profile.exact or profile.aps_environment != "development":
            raise ValueError("APNs requires an explicit Push-enabled development profile")
        result["aps-environment"] = "development"
    return result


def nested_code(bundle: Path) -> list[Path]:
    # Current Qt iOS bundle contains embedded frameworks, not extensions.
    if any(bundle.rglob("*.appex")) or any(bundle.rglob("*.app")):
        raise ValueError("Nested application/extension requires its own signing profile")
    result = [p for p in bundle.rglob("*")
              if not p.is_symlink() and (p.suffix == ".framework" and p.is_dir()
                                         or p.suffix == ".dylib" and p.is_file())]
    if any(not p.resolve().is_relative_to(bundle.resolve()) for p in result):
        raise ValueError("Embedded code escapes the application bundle")
    return sorted(result, key=lambda p: (-len(p.parts), str(p)))


def verify(bundle: Path, profile: SigningProfile, push: bool = False) -> None:
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict",
                    "--verbose=2", str(bundle)], check=True)
    # Verify the actual leaf certificate, not just that a signature exists.
    requirement = 'certificate leaf = H"' + profile.identity + '"'
    subprocess.run(["/usr/bin/codesign", "--verify", "-R=" + requirement,
                    str(bundle)], check=True)
    signed = subprocess.check_output(["/usr/bin/codesign", "-d", "--entitlements",
                                      ":-", str(bundle)], stderr=subprocess.DEVNULL)
    actual = plistlib.loads(signed)
    expected = entitlements(profile, push)
    if (any(actual.get(k) != v for k, v in expected.items())
            or actual.get("aps-environment") != expected.get("aps-environment")):
        raise ValueError("Signed entitlements do not match the development profile")


def sign_bundle(bundle: Path, profile: SigningProfile, ensure: bool = False, push: bool = False) -> None:
    embedded = bundle / "embedded.mobileprovision"
    if embedded.is_symlink():
        raise ValueError("Refusing a symlink provisioning destination")
    if ensure and embedded.is_file() and embedded.read_bytes() == profile.path.read_bytes():
        try:
            verify(bundle, profile, push)
            return
        except (subprocess.CalledProcessError, ValueError, plistlib.InvalidFileException):
            pass
    nested = nested_code(bundle)
    shutil.copy2(profile.path, embedded)
    command = ["/usr/bin/codesign", "--force", "--sign", profile.identity, "--timestamp=none"]
    for item in nested:
        subprocess.run([*command, str(item)], check=True)
    with tempfile.TemporaryDirectory(prefix="genycaster-sign-") as tmp:
        entitlement_file = Path(tmp) / "development.plist"
        entitlement_file.write_bytes(plistlib.dumps(entitlements(profile, push)))
        subprocess.run([*command, "--generate-entitlement-der", "--entitlements",
                        str(entitlement_file), str(bundle)], check=True)
    verify(bundle, profile, push)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--sdk", required=True)
    parser.add_argument("--team", default="")
    parser.add_argument("--device", default="")
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--ensure", action="store_true")
    parser.add_argument("--push", action="store_true")
    args = parser.parse_args()
    try:
        if args.bundle.suffix != ".app" or not args.bundle.is_dir():
            raise ValueError("Expected a built iOS application bundle")
        info = plistlib.loads((args.bundle / "Info.plist").read_bytes())
        if not Path(args.sdk).name.lower().startswith("iphoneos"):
            raise ValueError("Only physical iPhoneOS bundles may use development signing")
        bundle_id = info["CFBundleIdentifier"]
        profile = choose_profile(profiles(args.profile), identity_hashes(), bundle_id,
                                 args.team, args.device, args.push)
        sign_bundle(args.bundle, profile, args.ensure, args.push)
        print("Genycaster iOS: development signature verified")
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Genycaster iOS signing: {error}\n")


if __name__ == "__main__":
    main()
