"""Host-independent regression tests for the iOS FFmpeg bundle boundary."""

import importlib.util
from pathlib import Path
import plistlib
import tempfile
import unittest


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
