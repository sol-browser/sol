"""The uBlock Origin lock gives the official extension ID (scripts/fetch_ublock.py)."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import fetch_ublock  # noqa: E402


class UBlockLockTest(unittest.TestCase):
    def setUp(self):
        self.lock = json.loads((ROOT / "cmake/ublock.lock.json").read_text(encoding="utf-8"))

    def test_key_gives_locked_id(self):
        self.assertEqual(fetch_ublock.extension_id(self.lock["manifest_key"]),
                         "fkgkibajhfbepljeaefdnfnegdcjomkh")
        self.assertEqual(self.lock["extension_id"], "fkgkibajhfbepljeaefdnfnegdcjomkh")

    def test_download_is_pinned(self):
        self.assertTrue(self.lock["url"].startswith("https://github.com/gorhill/uBlock/releases/download/"))
        self.assertIn(self.lock["version"], self.lock["url"])
        self.assertRegex(self.lock["sha256"], r"^[0-9a-f]{64}$")

    def test_prepared_archive_contains_the_versioned_cache(self):
        archive = ROOT / '.cache' / self.lock['archive']
        if not archive.is_file():
            self.skipTest('The pinned source archive has not been fetched')
        with tempfile.TemporaryDirectory() as directory:
            prepared = Path(directory)
            patch = fetch_ublock.PATCH.read_text(encoding='utf-8').encode('utf-8')
            fetch_ublock.prepare(archive, self.lock, prepared, patch)
            manifest = json.loads((prepared / 'manifest.json').read_text(encoding='utf-8'))
            self.assertEqual(manifest['version'], self.lock['version'])
            self.assertEqual(fetch_ublock.extension_id(manifest['key']), self.lock['extension_id'])
            storage = (prepared / 'js/storage.js').read_text(encoding='utf-8')
            self.assertIn("'selfie/staticSol1/'", storage)
            self.assertIn('network?.token !== token || cosmetic?.token !== token', storage)
            # Like upstream since 1.77, scriptlet resources load before the engines.
            self.assertLess(storage.index('await µb.loadRedirectResources();', storage.index("'selfie/staticSol1/'")),
                            storage.index('staticNetFilteringEngine.fromSelfie(network.value)'))
            # The full-URL malware and phishing variants hung Google results
            # (docs/ublock-origin.md); the catalog names the domain-only ones.
            catalog = json.loads((prepared / 'assets/assets.json').read_text(encoding='utf-8'))
            self.assertIn('urlhaus-filter-agh-online.txt', catalog['urlhaus-1']['contentURL'][0])
            self.assertIn('phishing-filter-agh.txt', catalog['curben-phishing']['contentURL'])


if __name__ == "__main__":
    unittest.main()
