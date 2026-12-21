# Level Blueprint v1

Open the Blueprint icon before Terrain in the Level Editor, then select **Create Level Blueprint**.
The graph opens from the top **Level Blueprint** tab beside the level name, next to the engine logo.
It is stored inside the level, not assigned to a Player or prop. Click the level name to return to the viewport.

1. Select one object in the Outliner.
2. Right-click the graph and search **Add Reference to Selected Object**, or use **Add Selected Reference**.
3. Wire the reference's **Object** output to **Destroy Object**, and wire **On Level Start** to its execution input.
4. Compile, save the level, and Play. Stop restores the editable level.

The reference is scoped to the level and is remapped by the scene serializer, not looked up by name.
Duplicate names, reparenting and save/reopen do not redirect the binding. A deleted object is unresolved:
Compile shows a warning, and the destroy command does nothing to any replacement. The level root,
the graph owner, the structural viewport, and objects outside the level cannot be destroyed by its graph.

V1 runs **On Level Start** once per loaded level in standalone gameplay and Editor Play. The palette is
intentionally limited to startup, reference, destruction, validity checks, branching/sequencing and logging.
This is not co-op replication, session or lobby support. No separate plugin is required.

## Level interaction and timed flow

1. Add an **Interaction Area** over the switch, then select that area in the Outliner.
2. In Level Blueprint, right-click and choose **Add On Interact for Selected Area**. The resulting **On Interact** node only fires for that area and returns the **Interactor** and **Area** objects. It uses the project's named **Interact** binding, not the old hard-coded key fallback.
3. Wire **On Interact → Do Once → Set Timer**. Set a literal timer name, e.g. `OpenGate`, and the wait time. Wire **On Timer** with the same name to the actions to run, e.g. **Destroy Object**, and connect the barricade's **Level Object** reference to its Object pin. **Clear Timer** cancels a pending timer of that name.
4. **Variables** opens the Level graph's own variables: add a variable and search **Get** or **Set** with its name in the graph. Its authored default persists with the level; the running value belongs only to the current Play session.

The graph instance belongs to the loaded level. It doesn't start in Edit; Pause freezes level timers and Stop discards them and the running variable state. Re-entering Play starts fresh. Keep the switch and its referenced objects in this level. Missing or incompatible bindings are reported by Compile and don't match by name. Server-authoritative co-op is not included.
