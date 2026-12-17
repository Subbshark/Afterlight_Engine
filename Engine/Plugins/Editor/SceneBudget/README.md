# Scene Budget

Enable **Scene Budget** in **Window → Plugins**, then choose **Tools → Scene Budget → Scan Current Level**. This editor-only plugin is off by default and does not depend on enabling Asset Doctor. The scan reads the last saved Level in Edit mode. It never changes a file, uploads an asset to the GPU, or changes any render profile.

- **Compatibility / Mobile / Forward+** change advisory review thresholds, not renderer quality. Mesh thresholds are 25,000 / 50,000 / 200,000 placed triangles per unique mesh asset. Texture thresholds are 1,024 / 2,048 / 4,096 px on the longest edge. These are starting points for an authoring review, not hardware limits.
- Rows rank by the threshold ratio, then stored file size. Mesh cost uses indexed triangles × saved uses, without visibility or LOD. Texture dimensions count each unique asset once; the binding count includes saved material slots and UI images. File size is not resident memory. The report does not measure FPS, rendering time or draw calls.
- Uses the saved Level's directly assigned meshes and UI textures, plus texture slots and graph texture overrides in assigned materials. It does not walk prefab contents, mesh-embedded material defaults, material inheritance, shader default textures or runtime-spawned objects. Native assets use bounded header reads; PNG/JPEG headers are inspected under a fixed read budget. Unsupported or missing metrics are shown as unavailable, not zero cost.
- **Select** tries to select a named referring live object only while the same saved Level is open and unmodified, refusing ambiguous matches. More than one valid use can share an asset; the row identifies which owner is used for the selection.
- Scanner I/O is bounded and cancellable, and only one saved-level scan runs at once across Scene Budget and Asset Doctor. The plugin includes only public PluginSDK headers. Its public inspection service can be used by other editor plugins without changing their renderer or project files.

Run `python3 Engine/Plugins/Editor/SceneBudget/Tests/run_smoke.py` for saved-reference, bounded metadata, and ranking checks.
