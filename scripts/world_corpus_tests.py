"""Verify that world preservation checks fail before a changed input goes unnoticed."""

import tempfile
import unittest
from pathlib import Path
from unittest import mock

import world_corpus


class WorldCorpusTests(unittest.TestCase):
    """Checks that the inventory detects every change to a world's files and indexes."""

    def setUp(self) -> None:
        """Create a world with one indexed record per format."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        # World folder that each test changes.
        self.root = Path(temporary.name)
        for extension in world_corpus.FORMATS:
            folder = self.root / extension
            folder.mkdir()
            index_bytes = f"named-file.{extension}\r\n$\r\n".encode()
            (folder / "index").write_bytes(index_bytes)
            (folder / f"named-file.{extension}").write_bytes(b"record\xff~  \r\n")

    def verify_tree(self, manifest: Path) -> None:
        """Check the world's current files against manifest."""
        records = world_corpus.inventory(self.root)
        world_corpus.verify(records, manifest)

    def record_tree(self) -> Path:
        """Save the world's inventory and return the manifest's path."""
        records = world_corpus.inventory(self.root)
        content = world_corpus.render(records)
        manifest = self.root / "snapshot.json"
        manifest.write_text(content, encoding="utf-8")
        return manifest

    def test_versioned_fixtures_match_all_seven_formats(self) -> None:
        root = Path(__file__).resolve().parents[1] / "tests/fixtures/persistence/world"
        self.assertEqual(root, world_corpus.TEST_WORLD)
        actual = world_corpus.inventory(root)
        world_corpus.verify(actual, world_corpus.FIXTURE_MANIFEST)
        for extension in ("wld", "mob", "obj", "zon", "shp", "scr", "mdl"):
            self.assertIn(f"{extension}/index", actual)
            self.assertTrue(any(name.endswith("." + extension) and entry["indexed"]
                                for name, entry in actual.items()), extension)

    def test_fixtures_keep_bytes_a_world_writer_must_preserve(self) -> None:
        room = (world_corpus.TEST_WORLD / "wld/11.wld").read_bytes()
        self.assertIn(b"\r\n", room)
        self.assertIn(b"\n", room.replace(b"\r\n", b""))
        self.assertIn(b"  \r\n", room)
        self.assertIn(b"caf\xe9", room)
        zone = (world_corpus.TEST_WORLD / "zon/11.zon").read_bytes()
        self.assertIn(b"\n= ", zone)
        self.assertIn(b"\n* ", zone)

    def test_detects_changes_to_bytes_and_inventory(self) -> None:
        folder = self.root / "wld"
        record = folder / "named-file.wld"
        unindexed = folder / "spare.wld"
        unindexed.write_bytes(b"unused\n")
        original = world_corpus.inventory(self.root)
        manifest = self.record_tree()
        self.assertFalse(original["wld/spare.wld"]["indexed"])
        self.verify_tree(manifest)
        for content in (b"record\xff~  \n", b"record\xff~\r\n", b"record?~  \r\n"):
            record.write_bytes(content)
            with self.assertRaisesRegex(ValueError, "named-file.wld"):
                self.verify_tree(manifest)

        record.write_bytes(b"record\xff~  \r\n")
        (folder / "index").write_bytes(b"spare.wld\nnamed-file.wld\n$\n")
        with self.assertRaisesRegex(ValueError, "wld/index"):
            self.verify_tree(manifest)
        (folder / "index").write_bytes(b"named-file.wld\r\n$\r\n")
        unindexed.unlink()
        with self.assertRaisesRegex(ValueError, "spare.wld"):
            self.verify_tree(manifest)

    def test_detects_index_order_when_membership_and_line_endings_are_unchanged(self) -> None:
        index = self.root / "wld/index"
        (index.parent / "other.wld").write_bytes(b"other\n")
        index.write_bytes(b"named-file.wld\r\nother.wld\r\n$\r\n")
        manifest = self.record_tree()
        index.write_bytes(b"other.wld\r\nnamed-file.wld\r\n$\r\n")
        with self.assertRaisesRegex(ValueError, "wld/index"):
            self.verify_tree(manifest)

    def test_incomplete_directory_scan_fails_instead_of_omitting_unindexed_records(self) -> None:
        with mock.patch.object(Path, "iterdir", side_effect=PermissionError("cannot list")):
            with self.assertRaisesRegex(PermissionError, "cannot list"):
                world_corpus.inventory(self.root)

    def test_changed_names_cannot_inject_log_lines(self) -> None:
        manifest = self.root / "snapshot.json"
        manifest.write_bytes(b'{"untrusted\\n::message": {}}')
        with self.assertRaises(ValueError) as error:
            world_corpus.verify({}, manifest)
        self.assertIn(r"untrusted\n::message", str(error.exception))

    def test_refuses_bad_indexes_empty_files_and_redirected_records(self) -> None:
        (self.root / "shp/index").write_bytes(b"$\n")
        with self.assertRaisesRegex(ValueError, "Empty index for shp"):
            world_corpus.inventory(self.root)

        (self.root / "shp/index").write_bytes(b"named-file.shp\n$\n")
        index = self.root / "obj/index"
        original = index.read_bytes()
        index.write_bytes(b"../esc.obj\n$")
        with self.assertRaisesRegex(ValueError, "Invalid filename"):
            world_corpus.inventory(self.root)

        for content in (b"named-file.obj\n", b"missing.obj\n$",
                        b"named-file.obj\nnamed-file.obj\n$", b"$\nnamed-file.obj", b"$\n"):
            with self.subTest(content=content), self.assertRaises(ValueError):
                index.write_bytes(content)
                world_corpus.inventory(self.root)

        index.write_bytes(original)
        record = self.root / "obj/named-file.obj"
        record.write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "Empty"):
            world_corpus.inventory(self.root)
        record.unlink()
        record.symlink_to(self.root / "wld/named-file.wld")
        with self.assertRaisesRegex(ValueError, "regular file"):
            world_corpus.inventory(self.root)


if __name__ == "__main__":
    unittest.main()
