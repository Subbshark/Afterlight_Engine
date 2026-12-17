# Reconstructed Catch pull-up

Apply after the two earlier patches (see [restore order](README.md)):

```sh
git apply --check recovery/catch-pull-up-reconstruction.patch
git apply recovery/catch-pull-up-reconstruction.patch
```

While genuinely hanging, hold forward and press Jump fresh (W + Space by default). Interact retains priority for drop. Markerless clips, blocked paths and invalid ledges must leave the character hanging. This version supports a static box ledge and matching authored root motion. The Catch-only blend needs normal locomotion on its fallback branch.

On the same retargeted clip, author `Catch Hold` and `Pull Up End`. Optional `Pull Up Settle` and `Pull Up Hands Release` specify the recovery tail and end of the initial hand-IK fade. For foot contact, mark `Pull Up Toe Left:<exact toe bone>`, `Pull Up Plant Left`, and `Pull Up Release Left` (or Right). A final unpaired plant can hold through settle. Test the visible hand release, live capsule collision, planted feet, and normal locomotion at the first step.

This is the reconstructed source, not the exact original gameplay scene/clip. The source stack applied cleanly; syntax and 22 focused tests passed. The full rebuilt Editor and authored Play verification were pending at the time of this backup. No binary, licensed animation files or footage are committed.
