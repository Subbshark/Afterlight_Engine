# Asset Doctor

Experimental editor utility, off by default. Enable **Asset Doctor** from **Window → Plugins**, then open **Tools → Asset Doctor** and choose **Scan Current Level**.

The scan reads the active Level's last saved file and checks its assigned mesh, mesh material, primitive material, UI image texture and prefab source IDs against the project's asset database and filesystem. It distinguishes an unregistered asset ID from a missing or unverified registered path. For assigned mesh and primitive materials it also follows authored PBR texture slots and material graph texture overrides. Findings name the object, material file, and texture slot. A material that could not be inspected is flagged rather than treated as clean. It does not traverse material inheritance, next-pass materials, shader graphs' default textures, prefab contents, or other indirect dependencies. It does not modify files, save/import assets, or offer automatic fixes.

Search by object, material, slot, file path, or ID. Space-separated terms all have to match; ASCII letters are case-insensitive. Filter to direct references or material textures. Results are paged; the scan retains up to the first 1,024 findings and reports the full count separately if truncated. Hover a finding's reason for its path or a suggested next step.

**Select object** selects a unique live object with the same name and reference. It is not offered for unnamed objects or when the level has unsaved edits, and refuses if the context changed or the match is ambiguous. A scan with issues is not a claim that every reference in the project was inspected. File reads and dependency checks run in the background, with cancellation between work units. There is one scan at a time, a 16 MiB scene size limit, 512 KiB per material and a 64 MiB combined material read budget. Shared materials and resolved GUIDs are cached; texture counts are per owning object/slot.

After AEBT has prepared third-party dependencies, run `python3 Engine/Plugins/Editor/AssetDoctor/Tests/run_smoke.py` from the repository root.
