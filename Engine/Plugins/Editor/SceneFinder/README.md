# Scene Finder

Enable **Scene Finder** in **Window → Plugins**. In the Level Editor, use the
existing **Outliner** search field. The Asset Table search is unchanged.

- Type a name, object type, or component (for example, `lamp`, `mesh`, or
  `type:light`). Separate terms with spaces to require all terms. Use `type:`
  when a word should match only type or component metadata, not an object name.
- Use **Up/Down** to highlight a result. Press **Enter**, or click a result, to
  select it and focus the editor viewport when the object has focusable bounds.
  The row shows its parent path so similarly named objects are easier to tell apart.
- Press **Esc** from search to clear it and return to the hierarchy. Disabling the
  plugin restores the default Outliner search.

Scene Finder searches the active editable level, not the contents of a placed
entity whose hierarchy is sealed. It does not write scenes, assets, or cameras.

Run the standalone matcher checks from the repository root:
`python3 Engine/Plugins/Editor/SceneFinder/Tests/run_smoke.py`.
