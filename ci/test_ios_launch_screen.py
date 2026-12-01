"""Configure the actual iOS package template with a host-only CMake fixture."""
from pathlib import Path
import plistlib
import os
import shutil
import json
import xml.etree.ElementTree as ET
import subprocess
import sys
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
        self.assertEqual(result["UILaunchStoryboardName"], "LaunchScreen")
        self.assertNotIn("UILaunchScreen", result)
        self.assertEqual(result["UIDeviceFamily"], [1, 2])
        self.assertIn("UISupportedInterfaceOrientations~ipad", result)
        self.assertEqual(
            result["NSAppTransportSecurity"]["NSExceptionDomains"],
            {"127.0.0.1": {"NSExceptionAllowsInsecureHTTPLoads": True}},
        )

    def test_storyboard_centers_existing_brand_asset_on_system_background(self):
        directory = CONFIGURE.parent
        document = ET.parse(directory / "LaunchScreen.storyboard").getroot()
        self.assertEqual(document.get("launchScreen"), "YES")
        # Interface Builder requires this archive metadata even when the XML
        # itself parses successfully on a non-Apple host.
        self.assertRegex(document.get("toolsVersion", ""), r"^\d+(\.\d+)*$")
        self.assertRegex(document.find("./dependencies/plugIn").get("version", ""),
                         r"^\d+(\.\d+)*$")
        image = document.find(".//imageView")
        self.assertEqual(image.get("image"), "GenycasterLaunchMark")
        self.assertEqual(image.get("contentMode"), "scaleAspectFit")
        self.assertEqual({c.get("firstAttribute"): c.get("constant")
                          for c in image.findall("./constraints/constraint")},
                         {"width": "96", "height": "96"})
        self.assertEqual({c.get("firstAttribute") for c in document.findall(".//constraint")
                          if c.get("firstItem") == image.get("id")}, {"centerX", "centerY"})
        self.assertIsNotNone(document.find(".//color[@systemColor='systemBackgroundColor']"))
        asset = json.loads((directory / "LaunchLogoContents.json").read_text())
        self.assertEqual(asset["images"][0]["filename"], "LaunchLogo.svg")
        self.assertTrue(asset["properties"]["preserves-vector-representation"])
        svg = ET.parse(ROOT / "ui/assets/branding/genycaster-launch.svg").getroot()
        self.assertEqual(len(svg.findall("{http://www.w3.org/2000/svg}path")), 3)

    @unittest.skipUnless(sys.platform == "darwin", "requires Apple Interface Builder")
    def test_native_storyboard_compiles_for_device_and_simulator(self):
        for sdk in ("iphoneos", "iphonesimulator"):
            with self.subTest(sdk=sdk), tempfile.TemporaryDirectory() as directory:
                output = Path(directory) / "LaunchScreen.storyboardc"
                subprocess.run(
                    ["xcrun", "--sdk", sdk, "ibtool", "--minimum-deployment-target", "18.0",
                     "--target-device", "iphone", "--target-device", "ipad",
                     "--compile", str(output), str(CONFIGURE.parent / "LaunchScreen.storyboard")],
                    check=True, capture_output=True, text=True,
                )
                self.assertTrue((output / "Info.plist").is_file())

    def test_launch_resources_precede_signing(self):
        cmake = CONFIGURE.read_text()
        self.assertLess(cmake.index("LaunchScreen.cmake"), cmake.index("AppIcon.cmake"))
        self.assertLess(cmake.index("AppIcon.cmake"), cmake.index("FFmpeg.cmake"))
        self.assertLess(cmake.index("FFmpeg.cmake"), cmake.index("DeviceSigning.cmake"))
        launch = (CONFIGURE.parent / "LaunchScreen.cmake").read_text()
        self.assertIn("ibtool", launch)
        self.assertIn("LaunchScreen.storyboardc", launch)
        self.assertIn("LINK_DEPENDS", launch)
        self.assertIn("genycaster-launch.svg", launch)
        assets = (CONFIGURE.parent / "AppIcon.cmake").read_text()
        self.assertIn('list(APPEND _iconCatalogs "${_genyLaunchCatalog}")', assets)

    @unittest.skipUnless(shutil.which("ninja"), "requires Ninja")
    def test_incremental_ninja_recreates_deleted_storyboard(self):
        # Use the real platform CMake rule, but a deterministic ibtool double.
        # No Apple SDK, Qt or application relink is necessary for this test.
        for generator in ("Ninja", "Ninja Multi-Config"):
            with self.subTest(generator=generator), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                brand = root / "ui/assets/branding"
                brand.mkdir(parents=True)
                shutil.copyfile(ROOT / "ui/assets/branding/genycaster-launch.svg",
                                brand / "genycaster-launch.svg")
                (root / "main.cpp").write_text("int main() { return 0; }\n")
                (root / "CMakeLists.txt").write_text(
                    "cmake_minimum_required(VERSION 3.30)\n"
                    "project(LaunchStage LANGUAGES CXX)\n"
                    "set(IOS TRUE)\n"
                    "set(_genyDefaultLaunchScreen TRUE)\n"
                    "add_executable(genycaster MACOSX_BUNDLE main.cpp)\n"
                    f'include("{(CONFIGURE.parent / "LaunchScreen.cmake").as_posix()}")\n'
                )
                tool = root / "xcrun"
                tool.write_text(
                    "#!" + sys.executable + "\n"
                    "import os, pathlib, sys\n"
                    "if os.environ.get('MOCK_IBTOOL_NO_OUTPUT'): sys.exit(0)\n"
                    "out = pathlib.Path(sys.argv[sys.argv.index('--compile') + 1])\n"
                    "out.mkdir(parents=True, exist_ok=True)\n"
                    "(out / 'Info.plist').write_text('fixture compiled storyboard')\n"
                )
                tool.chmod(0o755)
                env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"])
                build = root / "build"
                configure = ["cmake", "-S", str(root), "-B", str(build),
                             "-G", generator, "-DCMAKE_SYSTEM_NAME=Darwin",
                             "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY",
                             "-DCMAKE_OSX_SYSROOT="]
                result = subprocess.run(configure, env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                command = ["cmake", "--build", str(build), "--config", "Release",
                           "--target", "genycaster_ios_launch_screen"]
                def compile_storyboard():
                    result = subprocess.run(command, env=env, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    return result.stdout
                stage = build / "ios-launch-screen"
                output = stage / "LaunchScreen.storyboardc"
                self.assertIn("Compiling native", compile_storyboard())
                self.assertTrue((output / "Info.plist").is_file())
                self.assertNotIn("Compiling native", compile_storyboard())
                # Reproduce the user's stale complete marker and missing output.
                (stage / "complete").touch()
                shutil.rmtree(output)
                self.assertIn("Compiling native", compile_storyboard())
                self.assertTrue((output / "Info.plist").is_file())
                shutil.rmtree(output)
                failed = subprocess.run(command, env=dict(env, MOCK_IBTOOL_NO_OUTPUT="1"),
                                        capture_output=True, text=True)
                self.assertNotEqual(failed.returncode, 0)
                self.assertIn("ibtool did not produce", failed.stdout + failed.stderr)
                self.assertIn("Compiling native", compile_storyboard())
                self.assertTrue((output / "Info.plist").is_file())

    def test_explicit_launch_screen_is_preserved(self):
        result = self.configure({"UILaunchScreen": {"UIColorName": "BrandBackground"}})
        self.assertEqual(result["UILaunchScreen"], {"UIColorName": "BrandBackground"})

    def test_explicit_storyboard_is_preserved(self):
        result = self.configure({"UILaunchStoryboardName": "LaunchScreen"})
        self.assertEqual(result["UILaunchStoryboardName"], "LaunchScreen")
        self.assertNotIn("UILaunchScreen", result)


if __name__ == "__main__":
    unittest.main()
