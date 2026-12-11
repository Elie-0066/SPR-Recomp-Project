#!/usr/bin/env python3
"""tools/build_game.py refresh_old_sources: a release archive dates its files 1980, so a newer release extracted over an
older one must still rebuild what changed. Run: python tests/build_game_sources_test.py"""
import contextlib
import io
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import build_game  # noqa: E402

OLD = 315532800 + 3600   # 1980-01-01


class RefreshOldSources(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.runtime, self.out = Path(tmp.name) / 'runtime', Path(tmp.name) / 'out'
        (self.runtime / 'ui').mkdir(parents=True)
        self.out.mkdir()

    def release(self, **files):
        for name, text in files.items():
            p = self.runtime / f'{name}.c'
            p.write_text(text)
            os.utime(p, (OLD, OLD))

    def run_it(self):
        with contextlib.redirect_stdout(io.StringIO()):
            build_game.refresh_old_sources(self.runtime, self.out)

    def fresh(self, name):
        return time.time() - (self.runtime / f'{name}.c').stat().st_mtime < 600

    def test_first_build_without_objects(self):
        self.release(a='1')
        self.run_it()
        self.assertTrue((self.out / 'obj' / 'sources.json').is_file())

    def test_objects_of_a_release_before_the_record(self):
        (self.out / 'obj').mkdir()
        self.release(a='1')
        self.run_it()
        self.assertTrue(self.fresh('a'))

    def test_only_the_changed_file_is_dated_again(self):
        (self.out / 'obj').mkdir()
        self.release(a='1', b='1')
        self.run_it()
        self.release(a='1', b='2')   # the next release, extracted over the first
        self.run_it()
        self.assertFalse(self.fresh('a'))
        self.assertTrue(self.fresh('b'))
        self.release(a='1', b='3')   # and one more
        self.run_it()
        self.assertTrue(self.fresh('b'))

    def test_a_checkout_is_left_alone(self):
        (self.runtime / 'a.c').write_text('1')
        self.run_it()
        self.assertFalse((self.out / 'obj').exists())


if __name__ == '__main__':
    unittest.main()
