"""Host filesystem tests of the actual C copy engine; no console required."""
import pathlib
import subprocess
import sys
import tempfile
import unittest
import fcntl
import select
import time

EXE = sys.argv.pop(1)


class CopyTests(unittest.TestCase):
    def test_pause_discards_queued_and_preparatory_sessions(self):
        self.assertEqual(subprocess.run([EXE, '--pause-test']).returncode, 0)

    def test_lifecycle_detection(self):
        self.assertEqual(subprocess.run([EXE, '--state-test']).returncode, 0)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.src = self.root / 'source'
        self.dst = self.root / 'destination'
        self.src.mkdir()
        self.children = []

    def tearDown(self):
        for child in self.children:
            if child.poll() is None:
                child.terminate()
            child.wait(timeout=3)
            if child.stdout:
                child.stdout.close()
        self.tmp.cleanup()

    def owner(self, delay=0, timeout=3000):
        child = subprocess.Popen([EXE, '--reload-owner', str(self.root), str(timeout),
                                  str(delay), str(self.root / 'drained.log')],
                                 stdout=subprocess.PIPE, text=True)
        self.children.append(child)
        return child

    def ready(self, child):
        readable, _, _ = select.select([child.stdout], [], [], 4)
        self.assertTrue(readable, 'owner did not answer')
        self.assertEqual(child.stdout.readline().strip(), 'READY')

    def request_stop(self):
        token = (self.root / 'daemon.lock').read_text().split()[-1]
        (self.root / 'reload.request').write_text(token + '\n')

    def test_reload_waits_for_active_operation_then_takes_exclusive_lock(self):
        first = self.owner(delay=350)
        self.ready(first)
        started = time.monotonic()
        second = self.owner()
        self.ready(second)
        self.assertGreaterEqual(time.monotonic() - started, .3)
        self.assertEqual(first.wait(timeout=2), 0)
        self.assertEqual((self.root / 'drained.log').read_text(), 'DRAINED\n')
        # Old request belongs to the old instance and must not stop the new one.
        time.sleep(.12)
        self.assertIsNone(second.poll())
        with (self.root / 'daemon.lock').open('r+') as lock:
            with self.assertRaises(BlockingIOError):
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        self.request_stop()
        self.assertEqual(second.wait(timeout=2), 0)

    def test_reload_legacy_is_left_running_without_forced_termination(self):
        with (self.root / 'daemon.lock').open('w+') as legacy:
            fcntl.flock(legacy, fcntl.LOCK_EX)
            new = self.owner()
            self.assertEqual(new.stdout.readline().strip(), 'ERROR -2')
            self.assertEqual(new.wait(timeout=2), 1)
            self.assertEqual((self.root / 'daemon.lock').read_bytes(), b'')
            self.assertFalse((self.root / 'reload.request').exists())

    def test_reload_wrong_token_does_not_stop_owner(self):
        first = self.owner()
        self.ready(first)
        (self.root / 'reload.request').write_text('0' * 32 + '\n')
        time.sleep(.12)
        self.assertIsNone(first.poll())
        self.request_stop()
        self.assertEqual(first.wait(timeout=2), 0)

    def test_reload_timeout_does_not_launch_second_instance(self):
        first = self.owner(delay=450)
        self.ready(first)
        second = self.owner(timeout=100)
        self.assertEqual(second.stdout.readline().strip(), 'ERROR -4')
        self.assertEqual(second.wait(timeout=2), 1)
        self.assertEqual(first.wait(timeout=2), 0)

    def test_reload_only_one_updater_can_wait(self):
        first = self.owner(delay=450)
        self.ready(first)
        second = self.owner()
        for _ in range(100):
            if (self.root / 'reload.request').exists():
                break
            time.sleep(.005)
        third = self.owner()
        self.assertEqual(third.stdout.readline().strip(), 'ERROR -3')
        self.assertEqual(third.wait(timeout=2), 1)
        self.ready(second)
        self.assertEqual(first.wait(timeout=2), 0)
        self.request_stop()
        self.assertEqual(second.wait(timeout=2), 0)

    def run_copy(self):
        return subprocess.run([EXE, str(self.src), str(self.dst)]).returncode

    def test_nested_binary_empty_and_unicode(self):
        (self.src / 'perfil ação').mkdir()
        (self.src / 'perfil ação' / 'save.bin').write_bytes(bytes(range(256)) * 1000)
        (self.src / 'empty').touch()
        (self.src / 'empty-dir').mkdir()
        self.assertEqual(self.run_copy(), 0)
        self.assertEqual((self.dst / 'perfil ação' / 'save.bin').read_bytes(),
                         (self.src / 'perfil ação' / 'save.bin').read_bytes())
        self.assertEqual((self.dst / 'empty').stat().st_size, 0)
        self.assertTrue((self.dst / 'empty-dir').is_dir())

    def test_copy_works_with_small_stack(self):
        import resource
        (self.src / 'save.bin').write_bytes(bytes(range(256)) * 1024)
        def small_stack():
            resource.setrlimit(resource.RLIMIT_STACK, (64 * 1024, 64 * 1024))
        result = subprocess.run([EXE, str(self.src), str(self.dst)], preexec_fn=small_stack)
        self.assertEqual(result.returncode, 0)
        self.assertEqual((self.dst / 'save.bin').read_bytes(), (self.src / 'save.bin').read_bytes())

    def test_source_link_is_rejected(self):
        (self.src / 'escape').symlink_to('/etc/passwd')
        self.assertNotEqual(self.run_copy(), 0)
        self.assertFalse((self.dst / 'escape').exists())

    def test_previous_destination_is_not_overwritten(self):
        (self.src / 'save').write_bytes(b'new')
        self.dst.mkdir()
        (self.dst / 'save').write_bytes(b'previous')
        self.assertNotEqual(self.run_copy(), 0)
        self.assertEqual((self.dst / 'save').read_bytes(), b'previous')

    def test_destination_link_is_rejected(self):
        external = self.root / 'external'
        external.mkdir()
        self.dst.symlink_to(external, target_is_directory=True)
        (self.src / 'save').write_bytes(b'data')
        self.assertNotEqual(self.run_copy(), 0)
        self.assertFalse((external / 'save').exists())

    def test_missing_source_is_failure(self):
        self.src.rmdir()
        self.assertNotEqual(self.run_copy(), 0)

    def test_special_file_is_rejected(self):
        import os
        os.mkfifo(self.src / 'pipe')
        self.assertNotEqual(self.run_copy(), 0)

    def snapshot(self, name, title='PPSA12345', complete=True):
        folder = self.root / name
        folder.mkdir()
        (folder / 'manifest.txt').write_text(
            f'TRIGGER {title}\nRESULT ' +
            ('COPIED_AND_BYTE_VERIFIED\n' if complete else 'INCOMPLETE\n'))
        (folder / 'data').mkdir()
        (folder / 'data' / 'save').write_bytes(b'save')
        return folder

    def prune(self, keep):
        return subprocess.run([EXE, '--prune', str(self.root), 'PPSA12345', keep]).returncode

    def test_retention_replaces_only_same_title_after_verification(self):
        old = self.snapshot('PPSA12345-100-1')
        new = self.snapshot('PPSA12345-200-1')
        other = self.snapshot('PPSA67890-100-1', 'PPSA67890')
        partial = self.snapshot('PPSA12345-300-1.partial', complete=False)
        foreign = self.snapshot('PPSA12345-99-1', 'PPSA67890')
        original = self.root / 'original-save'
        original.write_bytes(b'original')
        (old / 'data' / 'link').symlink_to(original)
        self.assertEqual(self.prune(new.name), 0)
        self.assertFalse(old.exists())
        for preserved in [new, other, partial, foreign]:
            self.assertTrue(preserved.exists())
        self.assertEqual(original.read_bytes(), b'original')

    def test_retention_does_not_remove_old_when_new_is_incomplete(self):
        old = self.snapshot('PPSA12345-100-1')
        incomplete = self.snapshot('PPSA12345-200-1', complete=False)
        self.assertNotEqual(self.prune(incomplete.name), 0)
        self.assertTrue(old.exists())

    def test_retention_does_not_follow_snapshot_symlinks(self):
        old_target = self.root / 'outside'
        old_target.mkdir()
        (old_target / 'precious').write_bytes(b'keep')
        (self.root / 'PPSA12345-100-1').symlink_to(old_target, target_is_directory=True)
        new = self.snapshot('PPSA12345-200-1')
        self.assertEqual(self.prune(new.name), 0)
        self.assertEqual((old_target / 'precious').read_bytes(), b'keep')


unittest.main()
