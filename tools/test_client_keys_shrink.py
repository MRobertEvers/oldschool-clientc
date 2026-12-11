"""tools/client_keys_shrink.py: the client-keys list only shrinks."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import client_keys_shrink  # noqa: E402

HEADER = "// header line one\n// header line two\n"


class Shrink(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = self.dir.name
        self.list = os.path.join(d, "list.txt")
        self.found = os.path.join(d, "found.txt")
        self.equal = os.path.join(d, "found.txt.equal")
        with open(self.list, "w") as f:
            f.write(HEADER + "loc category a\nloc op3 b\nnpc param:attackrate c\n")

    def tearDown(self):
        self.dir.cleanup()

    def run_with(self, found, equal=()):
        with open(self.found, "w") as f:
            f.writelines(e + "\n" for e in found)
        with open(self.equal, "w") as f:
            f.writelines(e + "\n" for e in equal)
        return client_keys_shrink.main(["--list", self.list, "--found", self.found,
                                        "--equal", self.equal])

    def text(self):
        with open(self.list) as f:
            return f.read()

    def test_removal_rewrites_with_header(self):
        self.assertEqual(self.run_with(["npc param:attackrate c", "loc category a"]), 0)
        self.assertEqual(self.text(), HEADER + "loc category a\nnpc param:attackrate c\n")

    def test_addition_refused_and_nothing_written(self):
        before = self.text()
        self.assertEqual(self.run_with(["loc category a", "loc name z"]), 1)
        self.assertEqual(self.text(), before)

    def test_restated_line_refused(self):
        before = self.text()
        self.assertEqual(self.run_with(["loc category a"],
                                       ["loc op3 b\tserver/scripts/x.loc"]), 1)
        self.assertEqual(self.text(), before)

    def test_unchanged_is_fine(self):
        self.assertEqual(self.run_with(["loc category a", "loc op3 b",
                                        "npc param:attackrate c"]), 0)

    def test_empty_list(self):
        self.assertEqual(self.run_with([]), 0)
        self.assertEqual(self.text(), HEADER)


if __name__ == "__main__":
    unittest.main()
