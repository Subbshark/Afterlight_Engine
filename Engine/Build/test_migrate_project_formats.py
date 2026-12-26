import json
from pathlib import Path
import tempfile
import unittest

from migrate_project_formats import AE, MAGIC, MigrationError, upgrade


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def asset(path, kind, document):
    payload = document if isinstance(document, bytes) else json.dumps(document).encode()
    write(path, AE.pack(MAGIC, 1, kind, 0, len(payload)) + payload)


def read_asset(path):
    return json.loads(path.read_bytes()[AE.size:])


class FormatMigrationTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "old"
        (self.source / "content" / "Maps").mkdir(parents=True)
        self.project = self.source / "Afterlight.aeproject"
        self.output = self.root / "validated"
        write(self.project, json.dumps({"format": "aeproject", "projectId": "keep-me",
            "contentRoot": "content", "startupScenePath": "Maps/Main.aescene"}).encode())
        asset(self.source / "content/Maps/Main.aescene", 1, {"entities": [], "name": "Maps/Main.aescene",
             "levelGraph": "Graph.aebp", "widget": "content/UI/Hud.acpp"})
        asset(self.source / "content/Maps/Graph.aebp", 18, {"parentKind": "Level",
             "nodes": [{"levelPath": "Maps/Main.aescene"}]})
        asset(self.source / "content/UI/Hud.acpp", 2, {"entities": [], "widgetGraph":
              json.dumps({"event": "ButtonClicked", "destination": "../Maps/Main.aescene"})})
        asset(self.source / "content/Hero.asset", 5, b"opaque binary mesh")
        asset(self.source / "content/Pose.asset", 20, {"databaseId": "KeepGeneric"})
        asset(self.source / "content/SharedRig.asset", 13, {"joints": [{"name": "Spine"}]})
        write(self.source / ".aeassetdb", json.dumps({
            "0000000000000001": str(self.source / "content/Hero.asset"),
            "0000000000000002": "content/Hero.asset#Walk",
            "0000000000000003": "content/Pose.asset",
        }).encode())
        write(self.source / "Plugins/Example/Example.plugin", b'{"id":"Example"}')

    def test_dry_run_leaves_original_and_identity_intact(self):
        before = self.project.read_bytes()
        result = upgrade(self.project, None)
        self.assertEqual(result["renames"]["content/Hero.asset"], "content/Hero.amodel")
        self.assertNotIn("content/Pose.asset", result["renames"])
        self.assertEqual(self.project.read_bytes(), before)
        self.assertFalse(self.output.exists())

    def test_upgraded_copy_preserves_guids_and_nested_paths(self):
        (self.source / "content/Empty").mkdir()
        before = {p.relative_to(self.source): p.read_bytes() for p in self.source.rglob("*") if p.is_file()}
        upgrade(self.project, self.output)
        manifest = json.loads((self.output / self.project.name).read_text())
        self.assertEqual(manifest["projectId"], "keep-me")
        self.assertEqual(manifest["startupScenePath"], "Maps/Main.alevel")
        graph = read_asset(self.output / "content/Maps/Graph.albp")
        self.assertEqual(graph["nodes"][0]["levelPath"], "Maps/Main.alevel")
        scene = read_asset(self.output / "content/Maps/Main.alevel")
        self.assertEqual(scene["levelGraph"], "Graph.albp")
        self.assertEqual(scene["name"], "Maps/Main.aescene")
        self.assertEqual(scene["widget"], "content/UI/Hud.awg")
        widget = read_asset(self.output / "content/UI/Hud.awg")
        self.assertEqual(json.loads(widget["widgetGraph"])["destination"], "../Maps/Main.alevel")
        self.assertEqual(json.loads((self.output / ".aeassetdb").read_text()), {
            "0000000000000001": "content/Hero.amodel",
            "0000000000000002": "content/Hero.amodel#Walk",
            "0000000000000003": "content/Pose.asset",
        })
        self.assertEqual((self.output / "content/Hero.amodel").read_bytes(), before[Path("content/Hero.asset")])
        self.assertEqual((self.output / "content/Pose.asset").read_bytes(), before[Path("content/Pose.asset")])
        self.assertTrue((self.output / "Plugins/Example/Example.aplug").is_file())
        self.assertTrue((self.output / "content/Empty").is_dir())
        self.assertEqual(upgrade(self.output / self.project.name, None)["renames"], {})
        for name, data in before.items():
            self.assertEqual((self.source / name).read_bytes(), data)

    def test_collision_casefold_stops_without_output(self):
        asset(self.source / "content/HERO.amodel", 5, b"another model")
        with self.assertRaisesRegex(MigrationError, "collision"):
            upgrade(self.project, self.output)
        self.assertFalse(self.output.exists())

    def test_opaque_user_source_reference_requires_manual_review(self):
        write(self.source / "scripts/example.lua", b'Play("content/Hero.asset#Walk")')
        with self.assertRaisesRegex(MigrationError, "manual edit"):
            upgrade(self.project, self.output)
        self.assertFalse(self.output.exists())

    def test_refuses_in_place_and_existing_destination(self):
        with self.assertRaises(MigrationError):
            upgrade(self.project, self.source)
        self.output.mkdir()
        with self.assertRaises(MigrationError):
            upgrade(self.project, self.output)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_suspect_asset_is_not_renamed_blindly(self):
        asset(self.source / "content/Bad.aebp", 5, b"not a graph")
        with self.assertRaisesRegex(MigrationError, "disagree"):
            upgrade(self.project, self.output)
        self.assertFalse(self.output.exists())
