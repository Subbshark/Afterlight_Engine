# Prefab Overrides

Enable **Prefab Overrides** in **Window → Plugins**, then select a placed entity prefab root in
the Level Outliner. Open **Prefab Overrides** at the top of the right-side Inspector. Search the
Inspector for “Overrides”, “Intensity” or “Color” to find the section.

The first version compares **root light intensity and linear RGB color** with the last saved
source. Position, name, hierarchy, and other components aren't in scope. The Reset next to a
changed value only edits that property on the selected instance. Use the editor's Undo/Redo,
then save the level if desired. No action in this panel writes to the prefab asset.

In the Level Outliner, turn on **Overrides** next to search to list comparable instances whose
root light intensity or color differs from the saved prefab. This combines with the current name
search or with Scene Finder when enabled. Unsupported properties are not searched. Unverifiable
instances are counted separately from clean ones. Resetting the last matching value removes that
row but does not clear the Inspector selection; Undo can bring the row back.

Reset is unavailable during Play, with a locked or multiple selection, while a property edit is
in flight, if the source has changed or is missing, if the light types differ, or if the
instance already carries persisted override records whose meaning the panel doesn't interpret.
The comparison uses a host-owned, bounded snapshot; sources above 512 KiB are reported as
unsupported. Use **Recheck** to inspect a replacement even if its timestamp was preserved.
The host rechecks actual file bytes before every Reset. Undo and Redo use local snapshots and
do not read the source again.

The plugin only registers supported fields through the versioned public SDK. The host owns
the Inspector section, the source and selection checks, and the property history transaction.

## Collision Inspector

The same **Prefab Overrides** toggle also enables the read-only **Collision Inspector** for a
single level object, including objects that aren't prefab instances. It lives in the same
right-side Inspector and never changes overrides or physics settings. Use the viewport's
**Show Collision** option for wireframes.

Inspect the collider shape and source, overlap-only areas, and whether the selected object's
mask and the player's mask both accept the other layer. **Layers compatible** is only a mask
check, not proof of physical contact. In Edit the player is the current Play candidate; in
Play it is the possessed player. **Editor Play only** identifies a temporary capsule the host
added for the Play session; it is not saved or a promise about the packaged game.

Both sections are enabled through the public Plugin SDK. No separate Collision plugin is installed.
