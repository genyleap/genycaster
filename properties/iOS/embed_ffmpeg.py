"""Embed Qt's shipped FFmpeg XCFramework slices in a Ninja-built iOS bundle."""

import argparse
from pathlib import Path
import plistlib
import shutil
import re
import subprocess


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


def embed_frameworks(bundle: Path, sdk: str, arch: str, sources: list[Path]) -> list[Path]:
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
    return [destination / framework.name for framework in frameworks]


def executable_runpaths(load_commands: str) -> list[str]:
    return re.findall(
        r"(?m)^[ \t]*cmd LC_RPATH\s*\n[ \t]*cmdsize \d+\s*\n[ \t]*path (.+?) \(offset \d+\)",
        load_commands,
    )


def verify_load_paths(
    bundle: Path, executable: Path, binary: Path, runpaths: list[str],
    dependencies: str, framework_names: set[str],
) -> None:
    def expand(value: str, loader: Path) -> Path | None:
        for token, directory in (
            ("@executable_path", executable.parent),
            ("@loader_path", loader.parent),
        ):
            if value == token:
                return directory
            if value.startswith(token + "/"):
                return directory / value[len(token) + 1:]
        return None

    for line in dependencies.splitlines():
        match = re.match(r"\s+(.+?)\s+\(compatibility version ", line)
        if not match:
            continue
        name = match.group(1)
        if not any(f"/{framework}/" in name for framework in framework_names):
            continue
        candidates = []
        if name.startswith("@rpath/"):
            relative = name.removeprefix("@rpath/")
            for runpath in runpaths:
                directory = expand(runpath, binary)
                if directory is not None:
                    candidates.append(directory / relative)
        else:
            path = expand(name, binary)
            if path is not None:
                candidates.append(path)
        if not any(
            path.is_file() and path.resolve().is_relative_to(bundle.resolve())
            for path in candidates
        ):
            raise ValueError(f"{binary.name}: unresolved bundled FFmpeg dependency {name}")


def validate_frameworks(bundle: Path, executable: Path, arch: str,
                        frameworks: list[Path]) -> None:
    def otool(option: str, binary: Path) -> str:
        return subprocess.check_output(
            ["xcrun", "otool", "-arch", arch, option, str(binary)], text=True
        )

    executable_paths = executable_runpaths(otool("-l", executable))
    names = {framework.name for framework in frameworks}
    # The executable's @loader_path is the executable directory, even for
    # dependencies referenced by a framework lower in the load chain.
    inherited = [
        p.replace("@loader_path", "@executable_path", 1)
        if p.startswith("@loader_path") else p for p in executable_paths
    ]
    binaries = [executable, *(f / f.stem for f in frameworks)]
    for binary in binaries:
        paths = executable_runpaths(otool("-l", binary))
        verify_load_paths(
            bundle, executable, binary, paths + inherited, otool("-L", binary), names
        )


def sign_simulator_bundle(bundle: Path, frameworks: list[Path]) -> None:
    # Ninja has no Xcode Embed & Sign phase. Sign nested code first, then
    # seal the complete simulator bundle. Never use a distribution identity
    # or apply ad-hoc signing to an iphoneos device build here.
    for item in [*frameworks, bundle]:
        subprocess.run(
            ["codesign", "--force", "--sign", "-", "--timestamp=none", str(item)],
            check=True,
        )
    subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=2", str(bundle)],
        check=True,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bundle", required=True, type=Path)
    parser.add_argument("--executable", required=True, type=Path)
    parser.add_argument("--sdk", required=True)
    parser.add_argument("--arch", required=True, choices=("arm64", "x86_64"))
    parser.add_argument("--frameworks", required=True, nargs="+", type=Path)
    args = parser.parse_args()
    frameworks = embed_frameworks(args.bundle, args.sdk, args.arch, args.frameworks)
    validate_frameworks(args.bundle, args.executable, args.arch, frameworks)
    if Path(args.sdk).name.lower().startswith("iphonesimulator"):
        sign_simulator_bundle(args.bundle, frameworks)


if __name__ == "__main__":
    main()
