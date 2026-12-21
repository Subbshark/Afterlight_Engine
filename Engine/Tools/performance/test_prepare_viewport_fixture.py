import json
from pathlib import Path
import tempfile
import unittest

import prepare_viewport_fixture as fixture


class ViewportFixtureChecks(unittest.TestCase):
    def test_large_floor_is_one_mesh_at_the_same_height_in_each_control(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / 'engine.json'
            manifest.write_text('{"format":"aeengine","version":"0.6.5"}')
            project_ids = set()
            for profile in fixture.PROFILES:
                for scene, kind, height in (('flat-box', 'cube', 0.0), ('thin-box', 'cube', 0.1),
                                            ('flat-plane', 'plane', 0.0)):
                    folder = root / f'{profile}-{scene}'
                    project = json.loads(fixture.prepare(folder, manifest, profile, scene).read_text())
                    self.assertEqual(project['rendererProfile'], profile)
                    self.assertNotIn(project['projectId'], project_ids)
                    project_ids.add(project['projectId'])
                    floor, = json.loads((folder / 'starter_scene.aestarter').read_text())['starterObjects']
                    self.assertEqual(floor['kind'], kind)
                    self.assertEqual(floor['scale'], [100.0, height, 100.0])
                    self.assertEqual(floor['position'], [0.0, -height * 0.5, 0.0])

    def test_same_geometry_for_all_three_profiles_and_empty_control(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / 'engine.json'
            manifest.write_text('{"format":"aeengine","version":"0.6.5+build.123"}')
            scenes = []
            for profile in fixture.PROFILES:
                folder = root / profile
                project = json.loads(fixture.prepare(folder, manifest, profile, 'floor-cube').read_text())
                self.assertEqual(project['rendererProfile'], profile)
                self.assertEqual(project['engineVersion']['build'], 123)
                self.assertEqual(project['applicationSettings']['windowWidth'], 1600)
                self.assertEqual(project['applicationSettings']['windowHeight'], 720)
                scenes.append(json.loads((folder / 'starter_scene.aestarter').read_text())['starterObjects'])
            self.assertEqual(scenes[0], scenes[1])
            self.assertEqual(scenes[0], scenes[2])
            self.assertEqual([node['name'] for node in scenes[0]], ['Floor', 'Cube'])
            empty = root / 'empty'
            fixture.prepare(empty, manifest, 'mobile', 'empty')
            self.assertEqual(json.loads((empty / 'starter_scene.aestarter').read_text())['starterObjects'], [])

    def test_small_two_cube_case_only_adds_one_identical_object(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / 'engine.json'
            manifest.write_text('{"format":"aeengine","version":"0.6.5"}')
            reference = None
            for profile in fixture.PROFILES:
                scenes = {}
                settings = []
                for scene in ('one-cube', 'two-cubes'):
                    folder = root / f'{profile}-{scene}'
                    project = json.loads(fixture.prepare(folder, manifest, profile, scene).read_text())
                    settings.append(project['applicationSettings'])
                    scenes[scene] = json.loads((folder / 'starter_scene.aestarter').read_text())['starterObjects']
                self.assertEqual(settings[0], settings[1])
                self.assertEqual(len(scenes['one-cube']), 1)
                self.assertEqual(len(scenes['two-cubes']), 2)
                self.assertEqual(scenes['one-cube'], scenes['two-cubes'][:1])
                first, second = scenes['two-cubes']
                self.assertEqual((first['kind'], first['scale'], first['rotationDegrees']),
                                 (second['kind'], second['scale'], second['rotationDegrees']))
                self.assertNotEqual(first['position'], second['position'])
                if reference is None:
                    reference = scenes
                self.assertEqual(reference, scenes)

    def test_existing_folder_and_bad_manifest_are_not_modified(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / 'engine.json'
            manifest.write_text('{}')
            with self.assertRaises(ValueError):
                fixture.prepare(root / 'new', manifest, 'mobile', 'empty')
            self.assertFalse((root / 'new').exists())
            manifest.write_text('{"format":"aeengine","version":"0.6.5"}')
            with self.assertRaises(FileExistsError):
                fixture.prepare(root, manifest, 'mobile', 'empty')
            self.assertFalse((root / 'viewport.aeproject').exists())


if __name__ == '__main__':
    unittest.main()
