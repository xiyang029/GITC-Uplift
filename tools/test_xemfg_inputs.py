"""Regression checks for latest-release updates, integrity and launch compatibility."""
import io
import json
import shutil
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

import fetch_xemfg_release as fetch
import prepare_xemfg_inputs as prepare


class LatestReleaseTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.cache = Path(self.temporary.name)
        self.urls = {}
        self.requests = []
        self.publish('v9.0.0', b'first release')
        self.mock = patch.object(fetch, 'download', side_effect=self.download)
        self.mock.start()
        self.addCleanup(self.mock.stop)

    def publish(self, tag, dll):
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, 'w') as package:
            package.writestr('MFGUnlocker.dll', dll)
            package.writestr('../must-not-extract.txt', 'unexpected file')
        name = f'MFGUnlocker-{tag}.zip'
        archive = archive.getvalue()
        checksums = f'{fetch.sha256(archive)}  {name}\n{fetch.sha256(dll)}  MFGUnlocker.dll\n'.encode()
        self.release = {
            'id': tag, 'tag_name': tag, 'draft': False, 'prerelease': False,
            'published_at': '2026-12-07T00:00:00Z', 'html_url': f'https://example.test/{tag}',
            'assets': [
                {'name': name, 'id': tag, 'browser_download_url': 'zip', 'digest': 'sha256:' + fetch.sha256(archive)},
                {'name': 'SHA256SUMS.txt', 'id': 'sums', 'browser_download_url': 'sums',
                 'digest': 'sha256:' + fetch.sha256(checksums)},
            ],
        }
        self.urls = {
            f'https://api.github.com/repos/{fetch.REPOSITORY}/releases/latest': json.dumps(self.release).encode(),
            f'https://api.github.com/repos/{fetch.REPOSITORY}/commits/{tag}': json.dumps({'sha': 'a'*40}).encode(),
            'zip': archive, 'sums': checksums,
        }
        for name in fetch.CONTRACT_FILES:
            self.urls[f'https://raw.githubusercontent.com/{fetch.REPOSITORY}/{"a"*40}/source/native/xess/{name}'] = b'# static source'

    def download(self, url):
        self.requests.append(url)
        return self.urls[url]

    def test_existing_dll_does_not_pin_old_release(self):
        asi = fetch.fetch_latest(self.cache)
        self.publish('v9.1.0', b'newer release')
        fetch.fetch_latest(self.cache)
        self.assertEqual(asi.read_bytes(), b'newer release')
        self.assertEqual(fetch.read_cached(asi)['tag'], 'v9.1.0')
        self.assertFalse((self.cache.parent/'must-not-extract.txt').exists())

    def test_same_release_checks_latest_without_rewriting_inputs(self):
        asi = fetch.fetch_latest(self.cache)
        timestamp = asi.stat().st_mtime_ns
        self.requests.clear()
        fetch.fetch_latest(self.cache)
        self.assertEqual(len(self.requests), 1)
        self.assertTrue(self.requests[0].endswith('/releases/latest'))
        self.assertEqual(asi.stat().st_mtime_ns, timestamp)

    def test_bad_download_preserves_previous_release(self):
        asi = fetch.fetch_latest(self.cache)
        self.publish('v9.1.0', b'newer release')
        self.urls['zip'] += b'corrupt'
        with self.assertRaisesRegex(ValueError, 'ZIP'):
            fetch.fetch_latest(self.cache)
        self.assertEqual(fetch.read_cached(asi)['tag'], 'v9.0.0')

    def test_corrupt_cached_dll_is_detected_and_refetched(self):
        asi = fetch.fetch_latest(self.cache)
        asi.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'receipt'): fetch.read_cached(asi)
        fetch.fetch_latest(self.cache)
        self.assertEqual(asi.read_bytes(), b'first release')

    def test_offline_receipt_does_not_call_network(self):
        asi = fetch.fetch_latest(self.cache)
        self.requests.clear()
        fetch.read_cached(asi)
        self.assertEqual(self.requests, [])
        (self.cache/'source/cuda/cuda_layers.h').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'source contract'): fetch.read_cached(asi)

    def test_network_failure_does_not_silently_reuse_old_cache(self):
        fetch.fetch_latest(self.cache)
        with patch.object(fetch, 'download', side_effect=OSError('network unavailable')):
            with self.assertRaisesRegex(OSError, 'network unavailable'): fetch.fetch_latest(self.cache)


class ContractTests(unittest.TestCase):
    def test_upstream_python_is_read_without_execution(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder)/'contract.py'
            source.write_bytes(b'raise RuntimeError("must not run")\nNAME="value"\nVALUES=[NAME, 104]\n')
            self.assertEqual(prepare.literals(source)['VALUES'], ['value', 104])

    def test_launch_contract_changes_are_not_compatible(self):
        original = prepare.compact_cpp((prepare.LOCAL_CUDA/'cuda_layers.h').read_text())
        contract = prepare.launch_contract(original)
        for before, after in (('16,16,1,8,16,1,0,47728', '16,16,1,16,16,1,0,47728'),
                              ('(1u<<10)', '(1u<<11)'),
                              ('x*layer.intelW', 'x*layer.tileW'),
                              ('z==layer.groupsZ', 'z==1'),
                              ('uint16_ttileW,tileH;', 'uint16_ttileH,tileW;')):
            with self.subTest(change=before):
                self.assertIn(before, original)
                self.assertNotEqual(contract, prepare.launch_contract(original.replace(before, after)))

    def test_invalid_pe_and_dxbc_are_rejected(self):
        for image in (b'', b'MZ', b'MZ' + bytes(100)):
            with self.assertRaises((ValueError, prepare.struct.error)): prepare.resources(image)
        with self.assertRaisesRegex(ValueError, 'DXIL'): prepare.validate_dxbc(b'DXBC' + bytes(40))

    @unittest.skipUnless((fetch.DEFAULT_CACHE/'release-info.json').is_file(), 'no fetched release cache')
    def test_incompatible_release_is_rejected_even_with_valid_receipt(self):
        with tempfile.TemporaryDirectory() as folder:
            cache = Path(folder)/'cache'
            cache.mkdir()
            shutil.copyfile(fetch.DEFAULT_CACHE/'MFGUnlocker.dll', cache/'MFGUnlocker.dll')
            shutil.copytree(fetch.DEFAULT_CACHE/'source', cache/'source')
            info = json.loads((fetch.DEFAULT_CACHE/'release-info.json').read_text())
            name = 'cuda/xefg_cuda_params.h'
            path = cache/'source'/name
            changed = path.read_bytes().replace(b'constants[12]', b'constants[14]')
            path.write_bytes(changed)
            info['source_sha256'][name] = fetch.sha256(changed)
            (cache/'release-info.json').write_text(json.dumps(info))
            with self.assertRaisesRegex(ValueError, 'launch ABI'):
                prepare.release_contract(cache/'MFGUnlocker.dll')

    @unittest.skipUnless((fetch.DEFAULT_CACHE/'release-info.json').is_file(), 'no fetched release cache')
    def test_actual_release_resources_and_host_contract(self):
        asi = fetch.DEFAULT_CACHE/'MFGUnlocker.dll'
        _, manifest, shaders, cuda = prepare.release_contract(asi)
        payloads = {fetch.sha256(data): data for data in prepare.resources(asi.read_bytes()).values()}
        prepare.validate_payloads(payloads, manifest, shaders, cuda)
        del payloads[cuda['PINNED_FATBIN']]
        with self.assertRaises(KeyError): prepare.validate_payloads(payloads, manifest, shaders, cuda)


if __name__ == '__main__': unittest.main()
