# Asset Doctor

Experimental editor utility, off by default. Enable **Asset Doctor** from **Window → Plugins**, then open **Tools → Asset Doctor** and choose **Scan Current Level**.

The scan reads the active Level's last saved file and checks its assigned mesh, mesh material, primitive material, UI image texture and prefab source IDs against the project's asset database and filesystem. It distinguishes an unregistered asset ID from a missing or unverified registered path. It does not read indirect dependencies inside assets, validate file contents, modify files, save/import assets or offer automatic fixes.

**Select object** selects a unique live object with the same name and reference. It is not offered for unnamed objects or when the level has unsaved edits, and refuses if the context changed or the match is ambiguous. A scan with issues is not a claim that every reference in the project was inspected. Scans run on demand, with a 16 MiB saved-scene bound and at most 96 displayed rows; the total issue count still includes rows not shown.

After AEBT has prepared third-party dependencies, run `python3 Engine/Plugins/Editor/AssetDoctor/Tests/run_smoke.py` from the repository root.
