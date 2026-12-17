# Traversal source backup

This is a backup branch, not a release or a gameplay pass. Start with a clean checkout of this branch (Terrain base `9c17a94`). The Catch and foot-contact helpers and their tests are already committed. To restore the recovered runtime changes locally:

```sh
git apply --check recovery/airborne-catch-runtime.patch
git apply recovery/airborne-catch-runtime.patch
git apply --check recovery/ground-route-stance.patch
git apply recovery/ground-route-stance.patch
```

The first patch restores the older static airborne Catch. The second opts ground-origin routes into foot contact only for explicitly marked clips, with `Traversal Toe Left:<bone name>`, `Traversal Plant Left`, and `Traversal Release Left` (or Right). The foot must confirm the route’s real static support. Root motion and the capsule route are unchanged. This does not restore W+Space pull-up, hand release/settle, or the test scene and retargeted clips from the previous gameplay recording.

The older Catch baseline passed 7 focused tests and linked the Linux Editor with a clean headless startup. The stance helper passed 10 focused tests and the ground-route integration passed C++ syntax and patch application. The combined version has not been verified in Editor Play. No third-party assets or binaries are stored here.
