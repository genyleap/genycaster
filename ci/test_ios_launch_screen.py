"""Configure the actual iOS package template with a host-only CMake fixture."""
from pathlib import Path
import plistlib
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CONFIGURE = ROOT / "properties/iOS/Configure.cmake"


class IOSLaunchScreenTest(unittest.TestCase):
    def configure(self, metadata):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "properties/iOS/Assets.xcassets").mkdir(parents=True)
            (root / "main.cpp").write_text("int main() { return 0; }\n")
            (root / "Info.plist.in").write_bytes(plistlib.dumps(metadata))
            (root / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.30)\n"
                "project(IOSPackageFixture LANGUAGES CXX)\n"
                "add_executable(genycaster main.cpp)\n"
                'set_target_properties(genycaster PROPERTIES '
                'MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in")\n'
                f'include("{CONFIGURE.as_posix()}")\n'
            )
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(root / "build")],
                check=True, capture_output=True, text=True,
            )
            return plistlib.loads(
                (root / "build/GenycasterMobileInfo.plist.in").read_bytes()
            )

    def test_default_launch_screen_and_device_families(self):
        result = self.configure({"CFBundleIdentifier": "com.genyleap.genycaster"})
        self.assertEqual(result["UILaunchScreen"], {})
        self.assertEqual(result["UIDeviceFamily"], [1, 2])
        self.assertIn("UISupportedInterfaceOrientations~ipad", result)
        self.assertEqual(
            result["NSAppTransportSecurity"]["NSExceptionDomains"],
            {"127.0.0.1": {"NSExceptionAllowsInsecureHTTPLoads": True}},
        )

    def test_explicit_launch_screen_is_preserved(self):
        result = self.configure({"UILaunchScreen": {"UIColorName": "BrandBackground"}})
        self.assertEqual(result["UILaunchScreen"], {"UIColorName": "BrandBackground"})

    def test_explicit_storyboard_is_preserved(self):
        result = self.configure({"UILaunchStoryboardName": "LaunchScreen"})
        self.assertEqual(result["UILaunchStoryboardName"], "LaunchScreen")
        self.assertNotIn("UILaunchScreen", result)


if __name__ == "__main__":
    unittest.main()
