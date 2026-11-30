"""Host-only signing policy tests; no Apple keys or devices required."""
from datetime import datetime, timedelta, timezone
import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    "sign_device", Path(__file__).resolve().parents[1] / "properties/iOS/sign_device.py")
module = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = module
spec.loader.exec_module(module)


class DeviceSigningTest(unittest.TestCase):
    def setUp(self):
        self.now = datetime.now(timezone.utc)
        self.cert = b"test-certificate"
        self.identity = hashlib.sha1(self.cert).hexdigest().upper()
        self.bundle = "com.genyleap.genycaster"
        self.data = {
            "TeamIdentifier": ["TEAM"], "Platform": ["iOS"],
            "ExpirationDate": self.now + timedelta(days=7),
            "ProvisionedDevices": ["DEVICE"],
            "ApplicationIdentifierPrefix": ["PREFIX"],
            "DeveloperCertificates": [self.cert],
            "Entitlements": {"application-identifier": "PREFIX.*",
                             "com.apple.developer.team-identifier": "TEAM",
                             "keychain-access-groups": ["PREFIX.*"],
                             "get-task-allow": True},
        }

    def select(self, team="TEAM", device="DEVICE", identities=None):
        return module.eligible_profile(Path("profile.mobileprovision"), self.data,
            {self.identity} if identities is None else identities, self.bundle,
            team, device, self.now)

    def test_wildcard_is_expanded_to_app_specific_entitlements(self):
        profile = self.select()
        self.assertIsNotNone(profile)
        self.assertEqual(module.entitlements(profile), {
            "application-identifier": "PREFIX." + self.bundle,
            "com.apple.developer.team-identifier": "TEAM",
            "keychain-access-groups": ["PREFIX." + self.bundle],
            "get-task-allow": True})
        self.assertFalse(profile.exact)

    def test_push_requires_explicit_development_profile(self):
        with self.assertRaises(ValueError):
            module.entitlements(self.select(), True)
        self.data["Entitlements"]["application-identifier"] = "PREFIX." + self.bundle
        self.data["Entitlements"]["aps-environment"] = "development"
        profile = self.select()
        self.assertNotIn("aps-environment", module.entitlements(profile))
        self.assertEqual(module.entitlements(profile, True)["aps-environment"], "development")
        self.data["Entitlements"]["aps-environment"] = "production"
        with self.assertRaises(ValueError):
            module.entitlements(self.select(), True)

    def test_rejects_wrong_team_device_and_identity(self):
        self.assertIsNone(self.select(team="OTHER"))
        self.assertIsNone(self.select(device="OTHER"))
        self.assertIsNone(self.select(identities=set()))

    def test_rejects_expiry_distribution_and_wrong_bundle(self):
        self.data["ExpirationDate"] = self.now - timedelta(seconds=1)
        self.assertIsNone(self.select())
        self.data["ExpirationDate"] = self.now + timedelta(days=1)
        self.data["Entitlements"]["get-task-allow"] = False
        self.assertIsNone(self.select())
        self.data["Entitlements"]["get-task-allow"] = True
        self.data["Entitlements"]["application-identifier"] = "PREFIX.other"
        self.assertIsNone(self.select())

    def test_nested_signing_precedes_app_and_verification(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bundle = root / "Genycaster.app"
            framework = bundle / "Frameworks" / "libavcodec.framework"
            framework.mkdir(parents=True)
            profile_path = root / "profile.mobileprovision"
            profile_path.write_bytes(b"profile")
            profile = module.eligible_profile(profile_path, self.data, {self.identity},
                                               self.bundle, "TEAM", "DEVICE", self.now)
            with patch.object(module.subprocess, "run") as run, patch.object(module, "verify") as verify:
                module.sign_bundle(bundle, profile)
                self.assertEqual(run.call_args_list[0].args[0][-1], str(framework))
                self.assertEqual(run.call_args_list[1].args[0][-1], str(bundle))
                self.assertIn("--generate-entitlement-der", run.call_args_list[1].args[0])
                self.assertNotIn("--deep", run.call_args_list[1].args[0])
                verify.assert_called_once_with(bundle, profile, False)
            self.assertEqual((bundle / "embedded.mobileprovision").read_bytes(), b"profile")

    def test_identity_selection_excludes_distribution(self):
        output = ('  1) ' + self.identity + ' "Apple Development: Example"\n'
                  '  2) ' + 'A' * 40 + ' "Apple Distribution: Example"\n')
        with patch.object(module.subprocess, "check_output", return_value=output):
            self.assertEqual(module.identity_hashes(), {self.identity})


if __name__ == "__main__":
    unittest.main()
