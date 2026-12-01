import copy
import hashlib
import unittest
from ci.sync_latest_release import checked_assets, SUFFIXES


def fixture(tag="v2.3.4"):
    prefix="https://github.com/genyleap/genycaster/releases/download/"+tag+"/"
    names=[]
    for platform, arches in SUFFIXES.items():
        for suffix in arches.values():
            names.append("GenyCaster-"+tag+"-"+suffix)
            if platform=="linux":
                names.append("GenyCaster-"+tag+"-"+suffix.replace(".AppImage",".deb"))
    sums=("\n".join(hashlib.sha256(n.encode()).hexdigest()+"  "+n for n in names)+"\n").encode()
    assets=[{"name":n,"state":"uploaded","size":len(n),"digest":"sha256:"+hashlib.sha256(n.encode()).hexdigest(),"browser_download_url":prefix+n} for n in names]
    assets.append({"name":"SHA256SUMS","state":"uploaded","size":len(sums),"digest":"sha256:"+hashlib.sha256(sums).hexdigest(),"browser_download_url":prefix+"SHA256SUMS"})
    return {"tag_name":tag,"published_at":"2025-01-01T00:00:00Z","draft":False,"prerelease":False,"assets":assets},sums


class LatestReleaseTests(unittest.TestCase):
    def test_future_stable_release_sizes_dates_and_linux_alternatives(self):
        release,sums=fixture()
        native,landing=checked_assets(release,sums)
        self.assertEqual(native["release"]["version"],"2.3.4")
        self.assertEqual(native["release"]["publishedAt"],release["published_at"])
        self.assertEqual(len([r for os in native["platforms"].values() for r in os.values()]),7)
        self.assertTrue(native["platforms"]["linux"]["x64"]["deb"]["url"].endswith(".deb"))
        self.assertGreater(native["platforms"]["windows"]["arm64"]["size"],0)
        self.assertIsNone(landing["platforms"]["ios"]["version"])

    def test_invalid_assets_and_drafts_never_become_downloads(self):
        release,sums=fixture()
        for key,value in [("draft",True),("prerelease",True),("tag_name","v2.3.4-beta1")]:
            bad=copy.deepcopy(release);bad[key]=value
            with self.assertRaises(ValueError):checked_assets(bad,sums)
        for key,value in [("digest","sha256:"+"0"*64),("browser_download_url","https://evil.invalid/a"),("size",0)]:
            bad=copy.deepcopy(release);bad["assets"][0][key]=value
            with self.assertRaises(ValueError):checked_assets(bad,sums)
        bad=copy.deepcopy(release);bad["assets"].pop(0)
        with self.assertRaises(ValueError):checked_assets(bad,sums)
        with self.assertRaises(ValueError):checked_assets(release,sums+b"bad")
