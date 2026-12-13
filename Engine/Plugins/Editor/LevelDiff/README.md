# Level Diff

Enable the experimental plugin in **Window → Plugins**. Open **Level Diff** beside the Level viewport's gizmo controls, or **Tools → Level Diff**. The toolbar displays just the icon on narrow layouts. This does not add a control to the Entity Editor or Play transport.

1. **Capture Baseline** reads the active Level's last saved file into memory, or **Open Baseline…** lets you pick an older `.aescene` from the project file picker. Choose a version of the same Level. The panel identifies the saved timestamps for the captured and compared versions.
2. After saving your intended changes, click **Compare**. Unsaved edits are excluded. Find objects with a case-insensitive multiword search by name, component, or change type, and filter by **Added**, **Removed**, **Changed**, or **Unmatched**.
3. Review the suggested first changed object, or select another row. Select a property to expand its saved **Before** and **After** previews. Filtering keeps the selected object when it is still visible; **Clear** resets both filters. **Select in Level** is available for a unique live object in the current clean Level, not for removed or unmatched objects. If the save changes, compare again before selecting.

Level files use traversal-local IDs that can shift between saves. V1 pairs objects with the same unique nonempty name in both files. It never pairs by local ID or guesses a rename: a rename appears as a removal and an addition. Duplicate/unnamed identities and unverified entity references are reported as unmatched, not silently paired. Matching by name cannot tell if an object was replaced by a different object with the same name. Entity reference properties named `*LocalId` or `*LocalIds` are translated to unique object names before comparison. Arrays are displayed in saved order. No changes are written to the Level, baseline, asset registry or version control. There is no automatic save or revert.

The in-memory baseline is scoped to the active Level path and editor session; picking or capturing another baseline replaces it. Background reads are cancellable, with a 16 MiB limit per Level, 100,000 objects per file, up to 1,024 displayed rows (totals remain exact), and up to 64 displayed field changes per object. Truncated text is a display preview, not a saved value.

After AEBT has prepared dependencies, run `python3 Engine/Plugins/Editor/LevelDiff/Tests/run_smoke.py` from the repository root.
