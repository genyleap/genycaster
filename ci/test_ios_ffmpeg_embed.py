"""Host-independent regression tests for the iOS FFmpeg bundle boundary."""

import importlib.util
from pathlib import Path
import plistlib
import tempfile
import unittest
from unittest.mock import patch


SCRIPT = Path(__file__).resolve().parents[1] / "properties/iOS/embed_ffmpeg.py"
SPEC = importlib.util.spec_from_file_location("embed_ffmpeg", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class EmbedFFmpegTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.bundle = self.root / "Genycaster.app"
        self.bundle.mkdir()
        self.source = self.root / "libavcodec.xcframework"
        self.source.mkdir()
        libraries = []
        for identifier, platform, variant, architectures in (
            ("ios-arm64", "ios", None, ["arm64"]),
            ("ios-arm64_x86_64-simulator", "ios", "simulator", ["arm64", "x86_64"]),
            ("macos-arm64", "macos", None, ["arm64"]),
        ):
            entry = {
                "LibraryIdentifier": identifier,
                "LibraryPath": "libavcodec.framework",
                "SupportedPlatform": platform,
                "SupportedArchitectures": architectures,
            }
            if variant:
                entry["SupportedPlatformVariant"] = variant
            libraries.append(entry)
            framework = self.source / identifier / entry["LibraryPath"]
            framework.mkdir(parents=True)
            (framework / "libavcodec").write_text(identifier)
            (framework / "alias").symlink_to("libavcodec")
        with (self.source / "Info.plist").open("wb") as stream:
            plistlib.dump({"AvailableLibraries": libraries}, stream)

    def test_device_and_both_simulator_architectures(self):
        for sdk, arch, expected in (
            ("iphoneos", "arm64", "ios-arm64"),
            ("/SDKs/iPhoneSimulator27.2.sdk", "arm64", "ios-arm64_x86_64-simulator"),
            ("iphonesimulator", "x86_64", "ios-arm64_x86_64-simulator"),
        ):
            with self.subTest(sdk=sdk, arch=arch):
                MODULE.embed_frameworks(self.bundle, sdk, arch, [self.source])
                result = self.bundle / "Frameworks/libavcodec.framework"
                self.assertEqual((result / "libavcodec").read_text(), expected)
                self.assertTrue((result / "alias").is_symlink())

    def test_bundle_root_and_framework_runpaths(self):
        MODULE.embed_frameworks(self.bundle, "iphonesimulator", "arm64", [self.source])
        executable = self.bundle / "Genycaster"
        executable.touch()
        commands = """Load command 1
          cmd LC_RPATH
      cmdsize 48
         path @executable_path (offset 12)
Load command 2
          cmd LC_RPATH
      cmdsize 56
         path @executable_path/Frameworks (offset 12)
"""
        paths = MODULE.executable_runpaths(commands)
        self.assertEqual(paths, ["@executable_path", "@executable_path/Frameworks"])
        for name in (
            "@rpath/Frameworks/libavcodec.framework/libavcodec",
            "@rpath/libavcodec.framework/libavcodec",
        ):
            dependencies = f"Genycaster:\n\t{name} (compatibility version 1.0.0, current version 1.0.0)\n"
            MODULE.verify_load_paths(
                self.bundle, executable, executable, paths, dependencies,
                {"libavcodec.framework"},
            )
        dependencies = "\t@rpath/Frameworks/libavcodec.framework/libavcodec (compatibility version 1.0.0, current version 1.0.0)\n"
        with self.assertRaisesRegex(ValueError, "unresolved bundled FFmpeg dependency"):
            MODULE.verify_load_paths(
                self.bundle, executable, executable, ["@executable_path/Frameworks"],
                dependencies, {"libavcodec.framework"},
            )

    def test_signs_nested_frameworks_before_app(self):
        frameworks = MODULE.embed_frameworks(
            self.bundle, "iphonesimulator", "arm64", [self.source]
        )
        with patch.object(MODULE.subprocess, "run") as run:
            MODULE.sign_simulator_bundle(self.bundle, frameworks)
            commands = [call.args[0] for call in run.call_args_list]
        self.assertEqual(commands[0][-1], str(frameworks[0]))
        self.assertEqual(commands[1][-1], str(self.bundle))
        self.assertEqual(commands[0][1:4], ["--force", "--sign", "-"])
        self.assertIn("--verify", commands[2])
        self.assertNotIn("--deep", commands[0])
        self.assertNotIn("--deep", commands[1])

    def test_rejects_wrong_device_architecture(self):
        with self.assertRaisesRegex(ValueError, "expected one"):
            MODULE.select_framework(self.source, "iphoneos", "x86_64")

    def test_rejects_non_ios_sdk(self):
        with self.assertRaisesRegex(ValueError, "Unsupported iOS SDK"):
            MODULE.select_framework(self.source, "macosx", "arm64")

    def test_invalid_source_does_not_modify_bundle(self):
        with self.assertRaises(FileNotFoundError):
            MODULE.embed_frameworks(
                self.bundle, "iphoneos", "arm64",
                [self.source, self.root / "missing.xcframework"],
            )
        self.assertFalse((self.bundle / "Frameworks").exists())


if __name__ == "__main__":
    unittest.main()
