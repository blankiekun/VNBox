#!/usr/bin/env python3
"""compare.py's host-vs-guest verdict: python3 tools/wined3d/conformance/test_compare.py"""
import os, subprocess, sys, tempfile, unittest

COMPARE = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'compare.py')


def run(guest, host):
    with tempfile.TemporaryDirectory() as d:
        paths = []
        for name, text in (('guest.log', guest), ('host.log', host)):
            paths.append(os.path.join(d, name))
            with open(paths[-1], 'w') as f:
                f.write(text)
        return subprocess.run([sys.executable, COMPARE, *paths], capture_output=True, text=True, check=True).stdout


def log(ok, fail=0, skip=0):
    return f'### BEGIN 0 test_f\n### END 0 test_f ok={ok} fail={fail} todofail=0 todo=0 skip={skip} ms=1\n'


class CompareTest(unittest.TestCase):
    def test_same(self):
        self.assertIn('worse on host: 0 functions', run(log(120), log(120)))

    def test_host_skips_early(self):
        self.assertIn('worse on host: 1 functions', run(log(120), log(4, skip=1)))

    def test_host_runs_under_half(self):
        self.assertIn('worse on host: 1 functions', run(log(120), log(50)))

    def test_small_ok_drop_is_not_worse(self):
        self.assertIn('worse on host: 0 functions', run(log(120), log(110)))

    def test_more_failures(self):
        self.assertIn('worse on host: 1 functions', run(log(120), log(119, fail=1)))


if __name__ == '__main__':
    unittest.main()
