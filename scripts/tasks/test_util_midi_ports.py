"""util.deluge_port_indices: the dbt tools' (loadfw, sysex logging, MIDI clock) pick of the Deluge's MIDI port (#573)."""

import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import util

MAC = ["Deluge Port 1", "Deluge Port 2", "Deluge Port 3"]


def pick(names, other):
    err = io.StringIO()
    with contextlib.redirect_stderr(err):
        return util.deluge_port_indices(names, other), err.getvalue()


class DelugePortIndices(unittest.TestCase):
    def test_foreign_output_is_ignored(self):
        got, err = pick(MAC + ["Deluge Engine"], MAC)
        self.assertEqual(got[-1], 2)
        self.assertNotIn(3, got)
        self.assertIn("Deluge Engine", err)

    def test_all_paired_unchanged(self):
        self.assertEqual(pick(MAC, MAC)[0], [0, 1, 2])

    def test_no_pairing_falls_back_to_every_deluge_name(self):
        # A host that names directions differently keeps the old pick.
        self.assertEqual(
            pick(["Deluge MIDI Out 1", "Other"], ["Deluge MIDI In 1"])[0], [0]
        )

    def test_other_direction_unknown(self):
        self.assertEqual(pick(MAC + ["Deluge Engine"], None)[0], [0, 1, 2, 3])


if __name__ == "__main__":
    unittest.main()
