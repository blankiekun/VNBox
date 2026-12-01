"""prof-symbols.py names a module from the last zip that has it, as the overlay (jp.zip) replaces the root fs's file."""
import importlib.util, io, os, unittest, zipfile

spec = importlib.util.spec_from_file_location("prof_symbols", os.path.join(os.path.dirname(__file__), "prof-symbols.py"))
prof = importlib.util.module_from_spec(spec)
spec.loader.exec_module(prof)


def zip_of(*names):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for n in names:
            z.writestr(n, n)
    return zipfile.ZipFile(buf)


class Modules(unittest.TestCase):
    def test_later_zip_wins(self):
        root = zip_of("opt/wine/lib/wine/i386-unix/win32u.so", "lib/libc.so.6")
        jp = zip_of("opt/wine/lib/wine/i386-unix/win32u.so")
        found = prof.modules([root, jp])
        self.assertIs(found["win32u.so"][0], jp)
        self.assertIs(found["libc.so.6"][0], root)

    def test_first_entry_within_a_zip(self):
        root = zip_of("a/x.so", "b/x.so")
        self.assertEqual(prof.modules([root])["x.so"][1], "a/x.so")


if __name__ == "__main__":
    unittest.main()
