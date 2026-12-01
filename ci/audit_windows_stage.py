#!/usr/bin/env python3
"""Audit a deployable Windows runtime tree before CPack builds the installer.

windeployqt may copy host-side Qt SDK directories alongside runtime plugins.
Those development headers, import libraries and command-line tools are not
runtime dependencies. Qt's actual plugin directories and qml/ are preserved.
The architecture audit reads PE COFF headers without third-party packages.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import struct

DEVELOPMENT_DIRECTORIES = ("bin", "include", "lib", "mkspecs", "qmltooling")
RUNTIME_DLLS = ("Qt6Core.dll", "Qt6Gui.dll", "Qt6Qml.dll", "Qt6Quick.dll",
                "Qt6Multimedia.dll", "Qt6Network.dll", "Qt6Widgets.dll", "qt6keychain.dll")
PE_MACHINES = {"arm64": 0xAA64, "x86_64": 0x8664}


def pe_machine(path: Path) -> int:
    with path.open("rb") as stream:
        header = stream.read(64)
        if len(header) < 64 or header[:2] != b"MZ":
            raise ValueError(f"Invalid PE DOS header: {path}")
        offset = struct.unpack_from("<I", header, 0x3C)[0]
        if not 64 <= offset <= 16 * 1024 * 1024:
            raise ValueError(f"Invalid PE header offset: {path}")
        stream.seek(offset)
        coff = stream.read(6)
        if len(coff) != 6 or coff[:4] != b"PE\x00\x00":
            raise ValueError(f"Invalid PE signature: {path}")
        return struct.unpack_from("<H", coff, 4)[0]


def audit(stage: Path, arch: str, *, clean: bool = True) -> int:
    if arch not in PE_MACHINES:
        raise ValueError(f"Unsupported Windows target: {arch}")
    if not stage.is_dir():
        raise ValueError(f"Missing Windows runtime stage: {stage}")
    if clean:
        for name in DEVELOPMENT_DIRECTORIES:
            directory = stage / name
            if directory.is_symlink():
                raise ValueError(f"Unexpected SDK directory symlink: {directory}")
            if directory.is_dir():
                # Never silently discard a runtime DLL merely because the
                # deployment tool unexpectedly nested it in an SDK folder.
                # A matching runtime DLL must already be deployed at the
                # application root before this subtree can be discarded.
                for candidate in directory.rglob("*"):
                    if (candidate.is_file()
                            and candidate.suffix.lower() in {".dll", ".exe"}
                            and not (stage / candidate.name).is_file()):
                        # windeployqt copies the qmltooling SDK's Qt Creator
                        # debugger helpers even in a release deployment.
                        # They are not loadable production runtime plugins.
                        # Keep the exemption narrow: all other binary files in
                        # SDK-only subtrees still fail the staging audit.
                        debugger_tool = (
                            name == "qmltooling"
                            and candidate.parent == directory
                            and candidate.suffix.lower() == ".dll"
                            and candidate.name.lower().startswith("qmldbg_")
                        )
                        if not debugger_tool:
                            raise ValueError(
                                f"Unstaged runtime executable or DLL in SDK directory: {candidate}")
                shutil.rmtree(directory)

    if (stage / "GenycasterNotify.exe").exists():
        raise ValueError("Obsolete GenycasterNotify.exe must not be packaged")
    for name in ("Genycaster.exe", *RUNTIME_DLLS, "platforms/qwindows.dll"):
        if not (stage / name).is_file():
            raise ValueError(f"Runtime dependency missing: {name}")
    if (stage / "sqldrivers").exists() or (stage / "Qt6Sql.dll").exists():
        raise ValueError("Unused Qt SQL plugin or library staged on Windows")
    # Native SQLite C API is the application database engine. It is distinct
    # from QtSql and must remain packaged on vcpkg dynamic-link Windows builds.
    if not any(path.is_file() and "sqlite" in path.name.lower()
               and path.suffix.lower() == ".dll" for path in stage.iterdir()):
        raise ValueError("Required native SQLite runtime DLL missing on Windows")
    if not (stage / "qml").is_dir():
        raise ValueError("Qt QML modules missing from Windows runtime")
    # A valid installer can still fail before first paint if windeployqt missed
    # the QML plugins imported by Main.qml. Audit the actual staged payload.
    for module, plugin in (
        ("QtQuick/Controls", "qtquickcontrols2plugin.dll"),
        ("QtQuick/Controls/Basic", "qtquickcontrols2basicstyleplugin.dll"),
    ):
        directory = stage / "qml" / module
        if not (directory / "qmldir").is_file() or not (directory / plugin).is_file():
            raise ValueError(f"Qt QML runtime plugin missing: {module}/{plugin}")
    if not (stage / "multimedia/ffmpegmediaplugin.dll").is_file():
        raise ValueError("Windows runtime missing Qt FFmpeg Multimedia backend")
    # windeployqt puts the official Microsoft redistributable beside the app.
    # NSIS runs it to satisfy clean OS installations; never rely on the
    # developer's machine already having the VC runtime installed.
    redist = stage / ("vc_redist.arm64.exe" if arch == "arm64"
                      else "vc_redist.x64.exe")
    if not redist.is_file() or redist.stat().st_size <= 0:
        raise ValueError(f"Missing Windows {arch} VC runtime redistributable")
    for name in DEVELOPMENT_DIRECTORIES:
        if (stage / name).exists():
            raise ValueError(f"SDK-only directory packaged in installer: {name}")

    binaries = sorted(path for path in stage.rglob("*")
                      if path.is_file() and path.suffix.lower() == ".dll")
    binaries[:0] = [stage / "Genycaster.exe"]
    for path in binaries:
        machine = pe_machine(path)
        if machine != PE_MACHINES[arch]:
            raise ValueError(
                f"Wrong Windows PE architecture in {path.relative_to(stage)}: "
                f"0x{machine:04x}, expected 0x{PE_MACHINES[arch]:04x}"
            )
    print(f"Verified {len(binaries)} Windows {arch} PE runtime binaries")
    return len(binaries)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", type=Path)
    parser.add_argument("arch", choices=tuple(PE_MACHINES))
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    audit(args.stage, args.arch, clean=not args.verify_only)


if __name__ == "__main__":
    main()
