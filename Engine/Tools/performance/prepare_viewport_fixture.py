#!/usr/bin/env python3
"""Create a disposable Level benchmark project with no third-party model or material assets."""

import argparse
import json
from pathlib import Path
import re

PROFILES = ('compatibility', 'mobile', 'forward_plus')
SCENES = ('empty', 'floor-cube')
VERSION = re.compile(r'(\d+)\.(\d+)\.(\d+)(?:\+build\.(\d+))?')


def prepare(root, manifest, profile, scene):
    if profile not in PROFILES or scene not in SCENES:
        raise ValueError('unknown renderer profile or scene')
    engine = json.loads(manifest.read_text())
    label = engine.get('version') if isinstance(engine, dict) else None
    version = VERSION.fullmatch(label) if isinstance(label, str) else None
    if not version or engine.get('format') != 'aeengine':
        raise ValueError('expected a staged engine.json with an Afterlight engine version')
    numbers = dict(zip(('major', 'minor', 'patch', 'build'),
                       (int(value or 0) for value in version.groups())))
    if any(not 0 <= n < 2**32 for n in numbers.values()):
        raise ValueError('engine version number out of range')
    project = {
        'format': 'aeproject', 'schemaVersion': 1, 'revision': 1,
        'projectId': f'viewport-regression-{scene}', 'displayName': f'Viewport Regression: {scene}',
        'engineVersion': numbers, 'contentRoot': 'content', 'settingsPath': 'project.aesettings',
        'assetDatabasePath': '.aeassetdb', 'startupScenePath': 'main.asset',
        'rendererProfile': profile,
        'applicationSettings': {
            'windowWidth': 1600, 'windowHeight': 720, 'windowMode': 'windowed',
            'windowResizable': True, 'portableUserData': True,
        },
        'productMetadata': {
            'name': 'Viewport Regression', 'shortName': 'viewport-regression',
            'version': '1.0.0', 'buildNumber': 0,
        },
    }
    # Keep the Level editor's default orbit and preview light in both controls. A flat BoxMesh3D,
    # rather than a new shader or asset, matches the two-mesh reproduction.
    objects = {
        'format': 'aestarter', 'schemaVersion': 1,
        'starterObjects': [] if scene == 'empty' else [
            {'kind': 'cube', 'name': 'Floor', 'position': [0.0, -0.1, 0.0],
             'rotationDegrees': [0.0, 0.0, 0.0], 'scale': [20.0, 0.2, 20.0]},
            {'kind': 'cube', 'name': 'Cube', 'position': [0.0, 0.5, 0.0],
             'rotationDegrees': [0.0, 0.0, 0.0], 'scale': [1.0, 1.0, 1.0]},
        ],
    }
    root.mkdir()  # Never overwrite an existing project, even an empty directory.
    (root / 'content').mkdir()
    project_path = root / 'viewport.aeproject'
    project_path.write_text(json.dumps(project, indent=2) + '\n')
    (root / 'starter_scene.aestarter').write_text(json.dumps(objects, indent=2) + '\n')
    return project_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine-manifest', type=Path, required=True)
    parser.add_argument('--profile', choices=PROFILES, required=True)
    parser.add_argument('--scene', choices=SCENES, required=True)
    parser.add_argument('--output', type=Path, required=True, help='new directory with existing parent')
    args = parser.parse_args()
    try:
        print(prepare(args.output, args.engine_manifest, args.profile, args.scene))
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
