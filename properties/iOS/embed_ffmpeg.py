"""Embed Qt's shipped FFmpeg XCFramework slices in a Ninja-built iOS bundle."""

import argparse
from pathlib import Path
import plistlib
import shutil


def select_framework(xcframework: Path, sdk: str, arch: str) -> Path:
    """Select the iOS platform variant and architecture from Apple's manifest."""
    sdk_name = Path(sdk).name.lower()
    if sdk_name.startswith("iphonesimulator"):
        variant = "simulator"
    elif sdk_name.startswith("iphoneos"):
        variant = None
    else:
        raise ValueError(f"Unsupported iOS SDK: {sdk}")

    with (xcframework / "Info.plist").open("rb") as stream:
        libraries = plistlib.load(stream)["AvailableLibraries"]

    matches = [
        library
        for library in libraries
        if library["SupportedPlatform"] == "ios"
        and library.get("SupportedPlatformVariant") == variant
        and arch in library["SupportedArchitectures"]
    ]
    if len(matches) != 1:
        raise ValueError(
            f"{xcframework}: expected one {sdk_name}/{arch} slice, got {len(matches)}"
        )

    library = matches[0]
    framework = (
        xcframework / library["LibraryIdentifier"] / library["LibraryPath"]
    )
    if (
        framework.suffix != ".framework"
        or not framework.is_dir()
        or not framework.resolve().is_relative_to(xcframework.resolve())
    ):
        raise ValueError(f"Invalid framework in {xcframework}: {framework}")
    return framework


def embed_frameworks(bundle: Path, sdk: str, arch: str, sources: list[Path]) -> None:
    if not bundle.is_dir() or bundle.suffix != ".app":
        raise ValueError(f"Expected a built iOS app bundle: {bundle}")
    # Validate every source before modifying the bundle.
    frameworks = [select_framework(source, sdk, arch) for source in sources]
    if len({framework.name for framework in frameworks}) != len(frameworks):
        raise ValueError("Duplicate FFmpeg framework names")
    destination = bundle / "Frameworks"
    destination.mkdir(exist_ok=True)
    for framework in frameworks:
        target = destination / framework.name
        if target.is_symlink():
            raise ValueError(f"Refusing symlink framework destination: {target}")
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(framework, target, symlinks=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bundle", required=True, type=Path)
    parser.add_argument("--sdk", required=True)
    parser.add_argument("--arch", required=True, choices=("arm64", "x86_64"))
    parser.add_argument("--frameworks", required=True, nargs="+", type=Path)
    args = parser.parse_args()
    embed_frameworks(args.bundle, args.sdk, args.arch, args.frameworks)


if __name__ == "__main__":
    main()
