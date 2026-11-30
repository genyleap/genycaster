"""Host-independent checks of the simulator-only Keychain entitlement contract."""
from pathlib import Path
import plistlib
import unittest

ROOT = Path(__file__).resolve().parents[1] / "properties/iOS"


class SimulatorEntitlementsTest(unittest.TestCase):
    def test_private_app_group_only(self):
        bundle_id = "com.genyleap.genycaster"
        template = (ROOT / "SimulatorEntitlements.plist.in").read_text()
        entitlements = plistlib.loads(
            template.replace("@_genyBundleId@", bundle_id).encode()
        )
        self.assertEqual(entitlements, {
            "application-identifier": bundle_id,
            "keychain-access-groups": [bundle_id],
        })

    def test_linker_embeds_both_formats_only_for_simulator(self):
        cmake = (ROOT / "SimulatorEntitlements.cmake").read_text()
        guard = cmake.index('if(_genySigningSdk MATCHES "^iphonesimulator")')
        self.assertGreater(cmake.index("-sectcreate __TEXT __entitlements"), guard)
        self.assertGreater(cmake.index("-sectcreate __TEXT __ents_der"), guard)
        self.assertIn("add_dependencies(genycaster genycaster_simulator_entitlements)", cmake)
        self.assertNotIn("codesign", cmake)
        self.assertIn("LINK_DEPENDS", cmake)


if __name__ == "__main__":
    unittest.main()
