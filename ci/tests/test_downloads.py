import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest


CI = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('downloads', CI / 'prepare-downloads.py')
downloads = importlib.util.module_from_spec(spec)
spec.loader.exec_module(downloads)
COMMIT = 'a' * 40


class DownloadsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.artifacts = self.root / 'artifacts'
        self.output = self.root / 'downloads'
        for label, distro, extension in downloads.TARGETS:
            root = self.artifacts / f'notaker-{distro}-x86_64'
            root.mkdir(parents=True)
            # Identical upstream filenames must not collide across distributions.
            package = root / f'notaker-0.1.0{extension}'
            package.write_bytes(distro.encode())
            (root / 'SHA256SUMS').write_text(f'{downloads.digest(package)}  {package.name}\n')
        self.nix = self.artifacts / 'notaker-nixos-x86_64'
        self.nix.mkdir()
        (self.nix / 'notaker-x86_64-linux.nar.zst').write_bytes(b'example NAR')
        (self.nix / 'store-path.txt').write_text('/nix/store/' + '0' * 32 + '-notaker-0.1.0\n')

    def prepare(self, commit=COMMIT):
        downloads.prepare(self.artifacts, self.output, commit, 'barrulus/notaker', '123')

    def test_distinct_packages_manifest_and_nix_bundle(self):
        self.prepare()
        for _, distro, extension in downloads.TARGETS:
            self.assertEqual((self.output / f'notaker-{distro}-x86_64{extension}').read_bytes(), distro.encode())
        manifest = (self.output / 'SHA256SUMS').read_text().splitlines()
        self.assertEqual(len(manifest), 7)
        for line in manifest:
            digest, name = line.split('  ')
            self.assertEqual(hashlib.sha256((self.output / name).read_bytes()).hexdigest(), digest)
        with tarfile.open(self.output / 'notaker-nixos-x86_64.tar') as archive:
            self.assertEqual(archive.getnames(), ['notaker-x86_64-linux.nar.zst', 'store-path.txt'])
            self.assertEqual(archive.extractfile('store-path.txt').read(), (self.nix / 'store-path.txt').read_bytes())
        self.assertEqual(json.loads((self.output / 'source.json').read_text())['commit'], COMMIT)
        self.assertIn('/actions/runs/123', (self.output / 'release-notes.md').read_text())

    def test_missing_package_stops_preparation(self):
        next(self.artifacts.rglob('*.deb')).unlink()
        with self.assertRaisesRegex(ValueError, 'exactly one'):
            self.prepare()
        self.assertFalse(self.output.exists())

    def test_ambiguous_package_stops_preparation(self):
        package = next(self.artifacts.rglob('*.rpm'))
        package.with_name('another.rpm').write_bytes(b'other')
        with self.assertRaisesRegex(ValueError, 'exactly one'):
            self.prepare()

    def test_corrupt_package_stops_preparation(self):
        next(self.artifacts.rglob('*.deb')).write_bytes(b'corrupted')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.prepare()
        self.assertFalse(self.output.exists())

    def test_missing_nix_metadata_stops_preparation(self):
        (self.nix / 'store-path.txt').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing Nix'):
            self.prepare()

    def test_invalid_nix_path_stops_preparation(self):
        (self.nix / 'store-path.txt').write_text('/tmp/notaker\n')
        with self.assertRaisesRegex(ValueError, 'Invalid Nix'):
            self.prepare()

    def test_existing_output_is_not_mixed_with_new_build(self):
        self.prepare()
        with self.assertRaisesRegex(ValueError, 'must be empty'):
            self.prepare()

    def test_invalid_commit_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'full Git commit'):
            self.prepare('main')

    def publish(self, mode='missing', commit=COMMIT):
        fake = self.root / 'bin'
        fake.mkdir(exist_ok=True)
        gh = fake / 'gh'
        gh.write_text('''#!/usr/bin/env python3
import json, os, sys
args = sys.argv[1:]
with open(os.environ['GH_TEST_LOG'], 'a') as log:
    log.write(json.dumps(args) + '\\n')
mode = os.environ['GH_TEST_MODE']
if args[0] == 'api' and args[1].endswith('/releases/tags/development'):
    if mode in ('missing', 'orphaned', 'error'):
        print('gh: Forbidden (HTTP 403)' if mode == 'error' else 'gh: Not Found (HTTP 404)', file=sys.stderr)
        sys.exit(1)
    print(json.dumps({'immutable': mode == 'immutable'}))
elif args[0] == 'api' and '/compare/' in args[1]:
    print(mode)
elif args[0] == 'api' and '/matching-refs/' in args[1] and mode == 'orphaned':
    print('b' * 40)
''')
        gh.chmod(0o755)
        log = self.root / 'gh.log'
        env = {**os.environ, 'PATH': str(fake) + os.pathsep + os.environ['PATH'],
               'GH_REPO': 'barrulus/notaker', 'GH_TEST_LOG': str(log), 'GH_TEST_MODE': mode}
        result = subprocess.run(['bash', str(CI / 'publish-downloads.sh'), str(self.output), commit],
                                env=env, text=True, capture_output=True)
        calls = [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []
        return result, calls

    def test_first_release_has_all_assets_and_tested_target(self):
        self.prepare()
        result, calls = self.publish()
        self.assertEqual(result.returncode, 0, result.stderr)
        create = next(call for call in calls if call[:2] == ['release', 'create'])
        self.assertEqual(create[create.index('--target') + 1], COMMIT)
        self.assertEqual(len([arg for arg in create if arg.startswith(str(self.output))]), 9)
        self.assertIn('--prerelease', create)

    def test_new_build_replaces_assets_before_moving_tag(self):
        self.prepare()
        result, calls = self.publish('ahead')
        self.assertEqual(result.returncode, 0, result.stderr)
        uploads = [call for call in calls if call[:2] == ['release', 'upload']]
        self.assertEqual(len(uploads), 8)
        self.assertTrue(uploads[-1][3].endswith('/SHA256SUMS'))
        patch = next(call for call in calls if call[:3] == ['api', '--method', 'PATCH'])
        self.assertGreater(calls.index(patch), calls.index(uploads[-1]))

    def test_orphaned_tag_cannot_mislabel_first_release(self):
        self.prepare()
        result, calls = self.publish('orphaned')
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(all(call[0] == 'api' and '--method' not in call for call in calls))

    def test_old_rerun_does_not_mutate_release(self):
        self.prepare()
        result, calls = self.publish('behind')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(calls), 2)
        self.assertTrue(all(call[0] == 'api' and '--method' not in call for call in calls))

    def test_api_failure_does_not_try_to_create_release(self):
        self.prepare()
        result, calls = self.publish('error')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(len(calls), 1)

    def test_immutable_or_diverged_release_is_not_changed(self):
        self.prepare()
        for mode in ('immutable', 'diverged'):
            with self.subTest(mode=mode):
                (self.root / 'gh.log').unlink(missing_ok=True)
                result, calls = self.publish(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertTrue(all(call[0] == 'api' and '--method' not in call for call in calls))

    def test_mismatched_commit_never_reaches_github(self):
        self.prepare()
        result, calls = self.publish(commit='b' * 40)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [])

    def test_corrupt_release_asset_never_reaches_github(self):
        self.prepare()
        (self.output / 'notaker-debian-13-x86_64.deb').write_bytes(b'corrupted')
        result, calls = self.publish()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [])


if __name__ == '__main__':
    unittest.main()
