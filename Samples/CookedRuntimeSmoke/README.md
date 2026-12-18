# Cooked native runtime smoke fixture

This small cooked project has a camera, a cube, one material and a 4x4 texture. The Linux release job checks that this cooked content still boots in the runtime.
The separate Android device smoke can package it with `--cooked-project` and check
rendered pixels, native touch, surface recovery, and persistence across restart.

It was generated through the real authoring/cooking tools, rather than assembled by the APK builder:

```sh
build/Engine/Runtime/Pack/ae_asset_workload --create-smoke-fixture /tmp/smoke-source
build/Engine/Runtime/Pack/ae_pack --cook-only --cook android \
  --project /tmp/smoke-source/sample.aeproject --output /tmp/smoke-cooked
```

Copy only `sample.aeproject`, `.aeassetdb`, `cooked.json`, and `content/` into this directory when
regenerating. The runtime executable is built separately; it is not checked in. Keep the generated
GUID catalog and the scene/material references together. `runtimeFiles` deliberately includes the
hidden catalog, which Android asset packaging must preserve.

For memory/loading measurements use the full `--create-fixture` workload instead. This fixture
proves correctness and is not a representative performance workload.
