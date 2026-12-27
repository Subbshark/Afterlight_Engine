# Interactive effects: implementation audit and roadmap
## 2026-12-26 source audit
The existing asset graph, CPU SoA state, GPU-compatible subset, deterministic seed, fixed substep, LOD, soft sprites, flipbook interpolation, ribbons, mesh renderer and bounded particle lights are valuable; reuse them. Wind, Curl Noise, Vortex, Point Attractor and Orbit compile into operations, but the CPU update switch silently ignores them. Restore these controls before adding visual features. Collision: Physics handles primitive volumes but only the standalone editor preview submits those volumes, using local transforms rather than parent-resolved transforms. Game and Level/Entity authoring must share one collector. Existing budget controls cap/emission-scale authored effects; the runtime's quality should follow the effective rendering profile, rather than requiring separate assets for low devices.

## Implementation order
1. Execute compiled velocity/position forces: finite bounded wind steering, analytic divergence-free low-cost curl field, tangential vortex with inward force, finite-radius attraction and deterministic orbit. Preserve existing asset schema and graph pin semantics. Compare fixed-seed particle state before/after and exact directions in tests.
2. Share scene collision extraction, actual world scale/pose, skip disabled and unsupported complex shapes. Track per-collider motion and reject teleports from causing enormous velocities. Submit volumes only when an active effect uses collision or object wake, filter per effect by its live bounds plus influence range, cap closest candidates by quality. Respond to a moving surface in relative velocity. Add opt-in Object Wake to steer smoke/fire by nearby moving objects, not a global force on unrelated effects. No claim of Navier–Stokes fluid simulation.
3. Feed emitter velocity in Level/Entity preview, and stable profile-driven particle, light and collision work budgets. Keep world-space smoke trailing and local-space effects attached. No automatic collision on unrelated decorative effects. Manual moving-object fire and smoke, stationary and fast motion checks with Low/High comparisons, measured frame timing.
4. Lit translucent particles and a soft-scattering approximation with scene lights, bounded light count, quality tiers and unlit fallback; use existing renderer and real shader paths. Audit support in both GL and Vulkan before enabling any new renderer feature. Low tier should avoid extra full-screen volume passes. Later: depth-aware distortion and high-tier volumetric shadowing, texture/flipbook authoring and smoother trail sampling. Never advertise universal hardware performance without measurements.

No new external dependency, no hardcoded effect names or scene mappings, no new plugin or duplicate simulation path. Existing asset playback must continue. Tests and actual native editor verification required; record limitations as each stage lands.

### Low-tier crowded-scene refinement
A distance-only shared shortlist could fill all eight Low slots with static colliders, hiding a moving prop even inside its wake radius. Reserve up to one quarter of the same bounded shortlist for the nearest moving colliders only when an effect uses Object Wake, then fill remaining slots with the nearest collision candidates. Wake-only effects omit static colliders altogether. Preserve deterministic distance ordering and total per-particle cap; test a crowded floor and moving prop together.
Authoring viewport and standalone graph preview must also follow the effective renderer profile, so low-tier authoring does not misrepresent the game particle budget. The 12,000 Low budget is a soft spawn-scaling threshold, not a strict instantaneous live limit.

## Cached gas sprite flipbooks (next visual stage)
The working particle motion is independent from its appearance; untextured sprites still use the old radial fallback and can resemble dots or overexposed blobs. Bake a deterministic bounded 2D gas field (advected density and heat, buoyancy, turbulence, velocity projection) into two reusable 4 x 4 RGBA sprite atlases on demand, once per device. Density becomes opacity; heat maps to an emissive red/orange/yellow color ramp; smoke uses a lightweight baked density gradient. This is a native procedural gas bake, not a realtime 3D fluid solver. The normal sprite renderer uses its existing texture/flipbook path with fractional frame interpolation. Preserve authored texture overrides and old graph assets; built-in atlas paths are explicit, validated sprite-only choices, no dependency or shader/SDK ABI change. Applied to new Fire/Smoke templates, whose particles still inherit motion and use scene collider wake. Low uses the same appearance and bounded live particle budgets, no full-screen volume pass, no fluid solver per frame. Cache texture handles until renderer destruction. Tests: deterministic bake, each cell's transparent border, alpha/detail and temporal variation, valid built-in or rejected unknown/mismatched flipbook asset, render bridge emits fractional frames, frame and live-low tier verification. Actual editor Play and honest visual limits before declaring quality.

## Gravity spill effect and compact embers
User feedback on the live Level capture: long pointed sparks look unnatural. New fire embers use compact spherical billboards, restrained emissive energy, and only a tiny optional stretch when velocity facing is chosen. The new Spill Fire preset is a three-emitter graph: falling burning droplets with authored downward gravity, `CollisionPhysics` kill-on-hit and collision events; impact-driven low, spreading flame sprites and rising smoke (no autonomous spawn in the children). Reuse the same gas atlases, actual scene colliders, wake and quality controls. The emitter is placed above a collidable surface. No floor collider means no impact fire, not a magic horizontal floor or guessed height. This is a visual game effect, not physical liquid/combustion simulation, fuel transport, or a damage system. No body-specific mappings. All settings editable in the graph. Verify floor contact, no pre-impact children, no floor no child sprites, lateral spread and smoke rise at Low and High. Create the preset instance manually from the editor asset creator, not a generated scene.
Spill regression exposed a real collision flaw: a falling droplet can cross the center of a thin box within the 30 Hz substep, and endpoint-only penetration resolves it toward the underside. Add a bounded relative-motion slab sweep for expanded box colliders, resolve entry face before overlap fallback; preserve initial-overlap correction. No claim of complete CCD for sphere/capsule/triangle mesh or multi-obstacle TOI ordering. Test the actual falling emitter on the thin floor, and repeat no-floor control.

## Collision completeness and bounded work
The user's next Level feedback is that particles must not pass through collision. Every new interactive fire emitter (including embers and spill smoke) must use real Collision Physics. Complete continuous segment entry for sphere and capsule as well as expanded boxes: choose earliest entry over the bounded collider shortlist, then resolve initial overlaps. Use the actual stored previous particle position, and evaluate authored orbit position before collision so the orbit cannot undo contact. Preserve existing 0.25 particle radius scale as default; expose RadiusScale for visual size and use larger authored radii for new smoke/fire. Remove the silent tail of untested live particles: cap new collision-active particles per emitter at 2,000/8,000/16,384 by quality, still resolve all existing particles on a profile transition until they naturally expire. Primitive collisions remain an approximation (one swept entry plus overlap correction, no triangle-mesh surface or angular continuous collision); sprites are translucent billboards with depth fade, not exact fluid surfaces. Verify fast particles hitting thin boxes, spheres and rotated capsules; no collision controls should still pass. Test actual visible mesh, not merely debug wireframe.
Initial-overlap continuation: a particle already within the expanded collider can move inward and exit the far side in one substep. Resolve an inward start against its nearest surface at time zero; permit outward escape (normal velocity outward) without a spurious hit. This matters when an obstacle is inserted into a running plume. Regress both directions rather than trapping initially overlapping particles.

## Verification and remaining limits (2026-12-26)
- Final exact native Linux Debug AETests build and run: 7,390 tests, 7,101 passed, 289 skipped, zero failures. Focused VFX/renderer/graph suite: 114 passed, including deterministic gas bake/atlas cache lifetime, template graph roundtrip, fractional frame extraction, low-tier firelight bound, actual scene collider world scale/motion, wake near/far/stationary and crowded Low, spill waiting for real floor then spreading/rising smoke (no-floor control), thin floor sweep, fast box/sphere/rotated capsule contact, earliest entry and bounded Low capacity, initial overlap inward/outward. AEditor Linux Debug build successful. All five engineering check scripts and whitespace checks passed. Earlier intermittent async renderer/Blueprint timing failures were isolated and passed on retry; final full run had none.
- Native editor manual evidence: asset picker Level and Entity live placement and Game Play; new Fire/Smoke atlas and scene-light response, rounded embers; actual collider drag in Level; Compatibility and Forward+ with the same fire asset (scrubbed to 2.01 s: 33 vs 72 live particles, each with one light); Spill Fire drops from Y=2 m and creates surface flame and smoke after real floor collision, emits along moved source; visible slab intercepts falling droplets, then floor fire begins when slab moved aside; rising fire/smoke blocked by visible plate and released when plate moves away; final native Low insertion into running plume. Recordings are native viewport captures, not synthetic scenes. Preview renderer profile restored to Forward+ after test.
- The gas atlas is a cached two-dimensional field, not realtime volumetric illumination or liquid spreading. Per-particle centroid/primitive radius and depth-aware translucent sprite render are approximations; no arbitrary triangle/skinned-mesh collision, exact angular CCD, multi-impact continuous residual-time solver, or universal no-intersection guarantee at bounded collider limits. Moving surface translation affects collisions and wake, not angular wake. Low global budget is a soft spawn-scaling target, and collision-active per-emitter spawn caps bound work; existing particles remain collision-tested while changing quality. The native cloud software-rendered editor does not establish physical Low PC/Android/Windows frame rates. Platform visual certification and richer volumetric/deep-shadow options remain separate work.

## Soft contact and smoke lighting refinement
The existing translucent sprite shader already samples opaque scene depth, reconstructs view-space depth, clips hidden fragments and fades intersections by authored SoftDistance (meters). Keep that single path and the baked platform shader unchanged; expose the control more clearly, tune new fire and smoke presets, and verify against real surfaces. This is independent of physical collision and must not substitute for it. Preserve old assets' values.
Add an opt-in third Sprite Renderer Lighting mode (0 Unlit, 1 existing center scattering, 2 Smoke volume approximation). For mode 2, build a bounded per-batch density grid from live particle opacity and area, and estimate direct-light transmission by sampling toward the strongest selected light. Modulate direct light only, leaving ambient, authored alpha and dynamics unchanged. Use a smoothed density field and bounded ray steps: Compatibility 8-grid/4 steps, Mobile 12-grid/6 steps, Forward+ 16-grid/8 steps. No added screen pass, shader ABI or shared mutable simulation state. The approximation is local to a batch; it does not calculate shadows cast by opaque meshes, full volumetric radiative transport or inter-emitter shadowing. Existing mode 1 and GPU-compatible unlit path remain intact. Test shadow direction, alpha preservation, empty/sparse smoke, old mode, and editor property selection. Verify native Level and Editor Play at normal speed with Low and high profiles.

### Light selection counterexample
The camera-ranked active-light list has up to sixteen entries, but the old VFX collection stopped at the profile budget before looking at the plume. A bright short-range point light near the camera and outside the smoke range could exclude a relevant smoke-side point light in Compatibility; on higher tiers index zero could also be the wrong self-shadow key. Keep all bounded active-light candidates from the renderer, then rank finite candidates by estimated light influence on each illuminated batch's bounds prior to the 1/2/4 per-particle cap. Directional lights are distance independent; local lights outside the batch's bounds cannot spend a slot. Rank using the existing attenuation and conservative cone influence; retain stable tie order. Use the top-ranked contributing light for Smoke Volume transmission, keep ambient unchanged and existing profile ray/grid budgets. Test a fixed plume with an irrelevant bright, out-of-range lamp inserted first, for one-light and four-light profiles. Global active-light list is still view-culled at sixteen; do not claim arbitrary scene-light completeness.

### Verification (smoke lighting and ranked lights)
Exact Linux Debug full run after light-ranking change: 7,393 tests, 7,104 passed, 289 skipped, zero failed. Focused suite: 205 total, 198 passed, 7 skipped (windowed OpenGL/compute tests without display); both SmokeVolumeShadowsFollowLightAndPreserveOpacity and SmokeVolumeRanksRelevantLightBeforeProfileCap passed. AEditor Debug build and all five prescribed engineering checks passed. Manual native AEditor: selected saved SmokeCollision asset, set Sprite Renderer Lighting to Smoke volume and Soft intersection to 0.55 m through the inspector. Recorded the final ranked build under Forward+ and Compatibility with the visible overhead collision slab initially intercepting fire/smoke, then manually moved away; rising plume visible. The Low lighting uses fewer lights and samples and appears darker in the test scene. The extra out-of-range lamp case was verified by the new deterministic unit regression, not by placing two lamps in a native scene. The current shader's soft-fade path is reused, not a new shader; no isolated pixel A/B or hardware frame-rate benchmark. Local per-batch optical-depth approximation, not full 3D volume, opaque geometry shadow casting or cross-emitter self-shadow. No Windows/Android visual test.

### Compatibility smoke brightness regression
Native Low clip showed the entire plume switching between bright grey and near black as the single selected light alternated between the preview sun and the flickering local firelight. The camera list has both lights; the per-batch nearest-bound score changes as the plume grows and the authored firelight lifetime cycles. Fix the selection contract: reserve the strongest contributing directional light as a stable base/key when available, then fill remaining slots by local contribution (or remaining directional lights). Compatibility uses at most two lights (one stable base, one local) with its existing smaller density grid and four ray samples; Mobile remains two, Forward+ four. This is a bounded light cost, not history smoothing or forcibly freezing firelight. Smoke behind the local light's range must retain the same directional brightness even as the firelight fades; lower smoke still responds to local tint. Test the fading-light counterexample and repeat actual same Compatibility level before declaring fixed.

Compatibility regression verification: exact full Linux Debug 7,394 tests, 7,105 passed, 289 skipped, zero failures; focused 199 passed/7 skipped including CompatibilitySmokeKeepsDirectionalBaseWhenLocalLightFades. AEditor and all five checks passed. Fresh 16-second native Compatibility Level take, same saved FireCollisionLab scene, same preview sun/sky and framing, actual slab moved off the plume. Compared the same upper-plume screen crop of the old and fixed native recordings at one-second intervals, after slab removal: old t=6–11 seconds had five samples with 97th-percentile grayscale at background level 61 and one bright sample 123; fixed t=6–15 seconds had ten visibly grey smoke samples, percentile 103–145 (background around 61). This is direct visual evidence of removal of the repeated whole-plume black/bright switching, not a claim of fixed random particle trajectories or exact matched pixels. Natural density and brightness variation remains, and local firelight still flickers. Low is still bounded to a maximum of two per-particle light evaluations and smaller optical-depth grid/ray counts. No hardware benchmark or Windows/Android certification.

## Local Heat Distortion renderer
User approved transparent hot-air shimmer with a feathered radius, not a glass ball. Existing water and post-process refraction are not local particle heat effects. Add a new appended Heat Distortion Renderer module using actual particle state and radius (m), intensity (screen pixels), turbulence (world spatial frequency), speed (age phase) and soft intersection (m), plus opacity from the existing particle color channel. CPU extraction emits a capped separate heat draw list, local space resolved to world, invalid/zero candidates do not draw. New Heat Haze asset preset and low-strength heat renderer on new Fire template; no automatic migration of saved assets. The renderer expands visible camera-plane billboards into one dynamic vertex buffer, caps 32/64/128 visible quads by Compatibility/Mobile/Forward+, scales displacement by quality, stable nearest selection and back-to-front premultiplied compositing. Do not allocate the shared scene-color backdrop or schedule the extra copy on frames with no visible, enabled effect. Reuse the water backdrop target and its copy path after water/transparency and before ordinary sprites; never sample the active framebuffer attachment. Fragment shader checks opaque scene depth, softly attenuates near surface, rejects displaced samples in front of the heat, and uses continuous animated world-space ripple with radial feather; no color or solid glass geometry. Build both embedded GLSL and matching baked SPIR-V through existing shader rewrite/compiler; avoid new runtime dependency and do not claim full physical refraction or transparent-surface depth ordering. Verify headless extraction and culling/quality/zero-intensity, shader parity and actual native Level and Game with contrast/occluder and both profiles, preserved smoke/collision.

### Heat candidate overflow refinement
Native Forward+ and Compatibility Play showed the intended background shimmer and an opaque foreground bar remained stationary. The original 256-command extraction limit was applied in active-instance order before view culling, so earlier irrelevant emitters could starve a visible heat source. Retain the hard memory ceiling and inspect all valid CPU candidates using a bounded max heap: prioritize projected view-axis proximity with conservative radius support, then squared camera distance, with deterministic numeric tie breaks. For an invalid camera forward, use distance alone. Do not reject candidates solely on the approximate view cone, because projection/aspect is not known to extraction. Actual frustum culling and per-profile draw budgets remain in the rendering stage. Test both creation orders with more than 256 lateral candidates and a centered source. This is a view-relevance proxy, not exact occlusion or projected-frustum ranking at the extraction boundary.

### Verification and limits
- The new HeatHaze asset was authored in the native Particle System Editor, with a live test of 34 particles and 34 drawn. The renderer node exposes Intensity, Radius, Soft Intersection, Speed and Turbulence. No additional sprite is required.
- Native Level/Game fixture HeatHazeLab was created by selecting HeatHaze in the ParticleEmitter3D asset picker, disabling the separate smoke emitter, reshaping the backdrop, adding a foreground bar, camera and directional light through the editor. In Forward+ and Compatibility uncut ~12-second native gameplay takes, the backdrop edge visibly wavers while the sampled foreground bar edge remains stationary. With the same Compatibility scene and Intensity set to 0 through the native inspector, two captures separated by 2 seconds were pixel-identical. Intensity was restored to 8 and the fixture saved. The original FireCollisionLab was restored byte for byte.
- The final overflow regression retained the centered source in both spawn orders with more than 256 candidates. Exact Linux build: 222 focused tests, 213 passed, 9 skipped; full regression 7,398 tests, 7,109 passed, 289 skipped, 0 failures; AEditor Linux Debug and all five engineering checks passed. The final rebuilt Editor reopened HeatHazeLab and displayed real shimmer and stable foreground geometry in Forward+ and Compatibility.
- The isolated shader compiled to valid baked SPIR-V; Vulkan runtime and Windows/hardware performance are not established by the Linux virtual-display test. Compatibility has reduced edge antialiasing and displacement strength. This is screen-space refraction of the captured backdrop, not full volumetric thermodynamics or a transparent depth-order solver. The rank proxy is deliberately bounded, so when very many relevant candidates overlap the camera axis the budget can still omit some; exact frustum and depth checks are later in rendering, not in extraction. No extra copy is scheduled with zero intensity or no visible valid candidates. Smoke, collision and prior authored assets remain independent.

## GPU Particle Simulation — capability-aware resident backend
User approved activating existing emitter CPU/GPU/Auto controls after the Heat Distortion baseline. This is not a new node. The authored CPU target must remain unchanged. Existing GPU compute code has a useful resident sprite buffer, but the compiler currently rejects GPU and maps Auto to CPU, and native preview paths never select GPU. Before activation, close observed parity gaps: world-space spawn origin, newborn integration within the same substep, capacity headroom before spawning, deterministic identity, quality tier spawn scaling/cap, world distance/frustum throttling, and the simulation clock (including pause/stop and multi-view draw reuse). Do not silently drop modules or allow CPU sub-emission into a GPU-owned target. The first supported subset stays deliberately small: world-space sprite, supported spawn scheduling and verified constant/default spawn attributes, supported Gravity/Drag only; unsupported graphs including the current colliding fire, smoke, heat, lit and multi-renderer presets remain CPU. A backend failure before ownership transfer leaves the CPU emitter intact; device loss or failed resident dispatch must act on valid ownership, not restart from stale CPU arrays.

Use the existing compute resource store and SDK-independent VFX ownership; per-world driver should select GPU before a substep, then step GPU in the exact same substep sequence as the CPU world, observing owner position and effective spawn scale. Store draw state independent of stepping, so paused Game/Editor and multiple viewports can draw the same resident buffer without advancing simulation twice. Retain GPU leases through submit, retire old generations safely, and bound resource reservation per profile/global budget; no per-step particle-state readback. Active GPU counts must be clearly identified as capacity/reservation or a validated diagnostic sample, not fabricated live counts. Compatibility profile deliberately uses CPU, hardware and program support are validated before successful transfer, and existing desktop GL-only restriction remains until tested backend coverage exists. Native editor diagnostics expose authored/effective target and fallback reason; verify in manual preview and Level/Game. Use phased tests for input/ABI, reference CPU vs resident compute, overflow, lifecycle, fallback, pause/stop, non-origin emitters, and retained draw. Only mark each supported module when actual behavior is verified; extend useful spawn options without invalidating old authoring or collision. Keep the heat final backup intact, run exact Linux full AETests, AEditor and Handoff checks, native visual tests, and disclose actual platform/feature limits.

### Native verification follow-up
The actual VFX Editor showed both CPU and resident GPU sprites moving identically. The existing renderer counter also increments for CPU-uploaded SSBO indirect draws, so presenting it as "GPU draws" can mislead authors about the simulation backend. Keep the underlying renderer counter unchanged and label it "Indirect draws". The preview label is ordinarily single-line; render its per-emitter ownership rows and summary as separate lines so fallback explanations and counters are readable. Ownership status, not indirect rendering, identifies GPU simulation.

### Verified limits and evidence
The native Linux OpenGL compute path was exercised with 9 actual graphical tests, including the authored Auto world path, paused multi-view reuse, constant spawn attributes and CPU reference state over moving owners and substeps. Headless tests skip graphical cases; they are counted separately. The native VFX Editor authored and reopened a constant-velocity cyan stream in Auto mode, then explicitly played it on CPU. The manually saved Level placed two instances, including an offset second owner: both used resident GPU simulation in Forward+ and explicit CPU fallback in Compatibility, with visibly equivalent streams. The full regression suite passed with 7,112 successes and 292 skips, and the focused VFX suite had 183 successes and 10 skips. No physical GPU performance, Windows, Android, or Vulkan runtime claim is made from Mesa software OpenGL. Real GPU compatibility remains limited to the verified constant world-space sprite subset; alpha-sorted, lit, collision, ribbon, mesh, heat, gas flipbook and unsupported attribute/operation graphs stay on CPU. Particle reservation is capacity, not live GPU count. Device loss after transfer cannot reconstruct the last GPU state and retires it honestly; before transfer, CPU simulation continues. These constraints preserve existing effects rather than silently dropping modules. Future work can widen the compatible operation set and actual hardware coverage.

## Hybrid Flow — shared interactive gas velocity field
The current Wind, Curl Noise and Object Wake are individually evaluated analytically per particle; the cached gas atlas animates appearance independently. They cannot transport a moving object's wake to neighboring smoke after it passes. Add one opt-in Particle Update module, Fluid Flow, not a replacement for existing authored modules. The existing asset fixed bounds define the simulation domain, with world-space center/extent resolved from owner transform. Controls: Wind Velocity, Coupling, Buoyancy, Turbulence and Wake Strength. Only one active Fluid Flow module per emitter (explicit compiler error for duplicates). For Medium and High, store one deterministic, bounded per-emitter 8³/12³ velocity/heat field. Deposit a bounded representative sample of live particle positions and velocity as heat/momentum sources; semi-Lagrangian backtrace transports velocity/heat, finite decay and buoyancy/curl drive coherent flow, a fixed Jacobi pressure correction reduces divergence; selected Box/Sphere/Capsule volumes voxelize solid cells, including moving boundary velocities. Particle forces sample the field, not the renderer; actual solid particle exclusion still uses the existing swept Collision Physics module. Field coordinates are world-space even for a local-space particle program; moving domain samples previous world positions, large jumps reset safely. Low, exhausted world field budget or unsupported GPU emitter use CPU analytic wind/buoyancy/curl/wake and existing cached sprites; no low grid allocation or extra screen pass. Cap allocated/advanced fields to four Medium/eight High per world in deterministic active-slot order, and cap per-emitter source samples to 256. Existing assets remain unchanged; author a new hybrid smoke/fire example manually in the native editor. The simulation is a small interactive flow approximation, not a physically exact high-resolution volumetric combustion or liquid solver. Existing Sprite Renderer smoke lighting and heat haze remain separate. Test deterministic replay, source transport/persistence, moving and solid boundary flow, finite state and bounded allocations, low and budget fallback, local/world transforms, real collision, reset/teleport and serialized graph parameters. Compare real native Level and Game with fixed framing/exposure, Low and Forward+, and moving colliders; do not claim actual device FPS without hardware measurement.

### Field budget visibility refinement
An active-slot-only allocation can reserve every High field for offscreen or non-emitting instances before a visible plume is stepped. Rank candidates by the actual frame frustum/range and live-particle state first, prefer resident fields within the same relevance class, then distance and slot order. Only retain the best four/eight candidates, distribute available fields within relevance classes, and revoke non-admitted fields before any allocation. This preserves the strict field cap and avoids priority churn from tiny camera motion. Within an instance, live emitters receive fields before dormant ones. Headless/no-camera remains deterministic. Test the same centered plume created before or after eight offscreen effects. Do not alter existing particle frustum or spawn-budget scheduling.

### Hybrid Flow verification and honest limits
Exact native Linux Debug build and full run: 7,412 tests, 7,120 passed, 292 skipped, zero failures. Focused suite 201 tests, 191 passed, 10 graphical skips. The native virtual-display OpenGL GPU regression separately ran all nine tests successfully. AEditor build and five engineering checks passed; visible-plume budget test passes in both creation orders. Module catalog roundtrip includes all 49 module kinds. Fluid regression verified persisted and advected heat, local moving boundary influence after the object leaves, solid voxel mask, high/low wind and swept solid collision, rotated local/world agreement, per-world caps and downgrade deallocation, deterministic replay, explicit GPU CPU fallback and duplicate-module validation.

Native manual Editor: duplicated SmokeCollision as HybridSmoke, added and connected the Fluid Flow update node after the existing size-over-life operation; disabled legacy Curl Noise/Object Wake on that emitter, retained real Collision Physics, gas sprite atlas and smoke lighting. Authored bounds narrowed to [-2,-0.5,-2] / [2,4,2] m and set spawn rate 65/s, buoyancy 3.5, coupling 2.8, turbulence 1.7, wake 6 and wind X=0.6. Duplicated FireCollisionLab as HybridFlowLab, selected HybridSmoke beside the unchanged FireCollision effect, added a real directional light and fixed rear-facing camera framing (Y=2.1, Z=4.8, pitch -12 degrees). Both floor and moving visible slab have enabled primitive collider components. The slab was manually dragged into and out of the plume during live Level editing, separately on Forward+ and Compatibility; in both profiles the visible plume was interrupted beneath the solid slab and resumed after release. Captured uncut ~16s editing and ~12s Game Play in the same saved scene/profile framing. The High shared field produces a fuller, billowing plume; Low analytic fallback is thinner and rises higher (the upper plume can leave this camera's frame). These are different quality-tier simulations, not matched trajectories. Original FireCollisionLab was not modified. The flame in this lab is the previously verified fire effect beside the new hybrid smoke, rather than a separately authored hybrid flame preset. Native sample demonstrates smoke, while the same opt-in module applies to any suitable particle emitter (including future fire skill). No direct physical hardware FPS evidence or claim of exact fluid obstacle topology: solid voxel mask is coarse, thin surfaces can be under-resolved and particle collision remains the swept primitive path. No volumetric combustion rendering, temperature calibration, liquid free surface, mesh-accurate or multi-emitter flow coupling. Existing field ranking remains bounded and may use analytic fallback under budget pressure. No Windows or Vulkan runtime verification.

## Elemental Skill: Cinder Rings (original fire-ring spell)
The uploaded visual reference is a gathering red/orange ground ring, several upright rolling rings traveling across the floor, showered sparks, and a glowing residual fire line. The current Torus sprite cloud cannot render an unbroken arc (random points, billboard gaps), and Ribbon Renderer connects particle IDs rather than drawing a coherent oriented ring. Add two general data-driven modules without replacing existing assets: Spawn Transform (offset plus axis-angle rotation of sampled local spawn position/velocity; explicit CPU fallback) and Arc Renderer (planar radial strip per moving live particle, authored Axis, Radius, Width, ArcDegrees, Noise, NoiseSpeed, CoreTint, Emissive, SoftDistance, Blend, Segments, optional texture/material). Existing InitialRotation/InitialSpin controls arc phase; radius/width/arc are evaluated from each particle's own normalized age. Generate feathered multi-band vertices with periodic width/radial variation and endpoint fade for partial arcs. Reuse the existing translucent ribbon vertex buffer, depth-aware shader, material resolution and additive/alpha paths; no new fullscreen pass or hardcoded game asset mapping. Bound arc work independently by profile and camera relevance; retain full critical ring count at Low, reduce tessellation and decorative particles using emitter cap, not by scaling single-particle bursts to zero. No visual ring surface collision claim: center particle can use existing collision; individual sparks/flame use actual swept collision, and demo is a non-obstructed magical floor effect. Use existing gas flame/smoke sprites, bounded scene light emitters, gravity/drag, optional Fluid Flow and heat distortion. Build an editable native Cinder Rings starter preset with meaningful timed emitters: initial sigil, three advancing rotating upright rings, separate spark and textured flame fragments, staged ground trails and dissipating smoke. The asset is a one-shot (repeat by replay); the author will manually create/select it through native Editor, tune and test in a level with fixed exposure, dark neutral prototype floor and a neutral prop to verify real colored local light. No copied assets or external-render substitution. Verify arc geometry, closed seams, depth-respecting pipeline, bounds/quality cap, spawn transform default/no regressions, exact timing and reset, serialization, prefabs and native Game/Low. Document actual visual limits and platform coverage.

### Native Cinder Rings verification: one-shot activation and material readiness

The first native Level Play demonstrated moving arcs, emissive particle lighting and the
neutral lighting witness, but exposed two unrelated lifecycle errors. A non-looping system
was automatically spawned again after the world retired the finished instance; Auto Play
must instead mean one successful activation for a one-shot. Retain a per-entity record of
successful non-looping activation (not a global timer), rearm on an explicit false-to-true
emission or Auto Play change, asset/seed change, or scene restart. A failed load may still
retry; looping effects preserve the existing continuous behavior. Apply the same rule in
the independent editor scene preview. Tests cover natural retirement, multiple subsequent
updates without replay, explicit reactivation, asset change and editor preview.

The native material picker also exposed a renderer assertion while creating and assigning
a material in the same frame. A missing CPU payload may mean an asynchronous first load,
not malformed material. Defer GPU resource preparation until a payload exists, preserving
validation of a ready payload and existing caller handling of a missing resource. Verify
native material assignment/reopen and regression coverage for pending material loading.

Visual review of the first native play: the arc silhouette reads clearly, but the pale
ground and narrow overexposed filaments hide the textured flame. Tune the starter preset
toward orange-red midtones, a broader irregular outer flame ring, short-lived flame
fragments and a denser persistent ground strip. Keep the three critical ring bursts and
low quality limits unchanged. The level witness material and light direction are adjusted
in the native editor rather than by fabricating an image or video.

### Aimed world-space arcs

The second native level test verified the stronger fire and a single completed cast in
Forward+ and Compatibility (12.5 seconds each), but an additional 90-degree yaw cast
reproduced a real mismatch: emitted velocity and sprite positions rotated, whereas
world-space arc normals remained authored in world axes, so the rolling circles appeared
edge-on. Keep existing world-space assets compatible. Arc Renderer gains an explicit
axis-space setting: 0 uses simulation axes (legacy); 1 uses the particle's captured
emitter orientation at birth for world-space particles. Local particles continue to
follow the owner transform. Allocate the birth quaternion only for emitters with this
opt-in, maintain it across spawn, swap-remove, clear and reset, and reject GPU ownership
as needed by the existing attribute/renderer gate. Already-fired particles must remain
detached when the emitter turns; only new births follow the new heading. Cinder Rings
opts in. Tests inspect actual ring vertices before and after owner rotation, the new
cast-aligned plane and unchanged simulation-axis default.

Verification: the Linux Debug AETests build and complete run passed (7,130 passed,
292 skipped, no failures). Focused suite: 201 passed, 10 skipped; the windowed
OpenGL run passed all 10. AEditor and all five repository checks passed. The new
birth-orientation regression verifies world-space geometry from two different
owner headings in a single emitter and the legacy default. Native Editor Game Play
was captured without cuts at identity and 90-degree yaw in Forward+, and identity
in Compatibility: visible rolling ring planes follow launch direction, with one
cast, ground fire and eventual retirement. The yaw test was restored to identity
in the saved project. The effect is stylized planar arc geometry, not a full fluid
simulation or exact collision surface; decorative particle collision remains
separate. Existing world particles do not turn with later owner transforms.
These are Linux software OpenGL observations, not Windows or physical low-end
hardware performance measurements.

## Astral Rupture (original layered energy effect)
The new visual reference emphasizes a grounded ignition, rising gold/blue light
filaments, an orbiting bright core, a long directed luminous stream and a ground
shockwave. An authored sequence of existing rings, sprites, lights and collision
is sufficient for most layers; the existing ribbon renderer connects unrelated
particle centers or histories and cannot guarantee one continuous energy shaft.
Append a generic Beam Renderer module (no serialized renumbering). Each live
particle owns a beam origin, Axis, AxisSpace (legacy simulation vs captured emitter
frame), Length and Width evaluated per particle, tapered feathered core and
animated Noise/NoiseSpeed, CoreTint, Emissive, SoftDistance, Segments, Blend,
texture and material. Generate crossed strips around a normalized axis, with
continuous bounded width and deterministic age-dependent flutter. Reuse the
translucent ribbon pass and shared arc/beam budget; rank a beam using its
midpoint and conservative bounding radius, not only origin. Clamp geometry
inputs, reject invalid/nonfinite values and unsupported math wires, preserve
GPU compatibility fallback. The beam is cosmetic world geometry, not a physical
collision surface or gameplay ray. Sparks and dust retain swept collision.
Build an editable one-shot Astral Rupture preset using staggered bright gold
and blue layers, shape and light modules, rising cascade, several orbit rings,
directed stream and timed impact/dissipation. Low quality must retain all
critical single-particle beams and rings while reducing decorative count and
tessellation. No third-party game assets or sound. Native editor authoring,
asset picker, save/reopen, Forward+ and Compatibility Game Play will be the
visual judge; tests cover geometry extent, bounded complexity, authoring
round-trip, orientation, phase timings and natural reset/retirement.

### Native first-play visual refinement
The first full verified native cast has a readable seal, gold/blue rising filaments,
orbit, directed stream and impact; it remains thinner and sparser than the desired
layered spectacle. The witness prop lies across the shaft and makes it look as
though a cosmetic beam should collide. Move the witness off the path in the copy
of the level. Preserve the existing generic renderer; revise only authored preset
parameters: broader and thicker orbital bands, more distinct azure core and side
filaments, a wider luminous core halo, rapidly expanding crossed hemispherical
arches and a short soft flash at impact. More compact round scatter replaces
long stretched spark needles; keep separate coherent beam filaments for the
energy silhouette. Leave the budget and retirement behavior bounded and retest
the new exact preset in both native quality settings.

Final R2 validation: Linux Debug AETests build and full run passed, 7,134 passed,
292 skipped, zero failures. Focused 205 passed with 10 skipped; 10 windowed GL
tests passed. AEditor and five repository checks passed. The new beam geometry,
captured orientation, common budget, one-shot phase and retirement regressions
passed. Actual Editor creation and native picker placement produced a 26-emitter
8.5-second one-shot. Uncut Forward+ and Compatibility playback show ignition,
rising filaments, bright orb, orbit bands, gold/blue shaft, impact flash and dome
outlines, glitter and dissipation. Two simultaneous instances (52 authored
emitters) in Compatibility were played until retirement; shared profile caps
deliberately reduce geometric details. The native scene witness is off the beam
path. This is a stylized crossed-strip beam, arc outlines and particles, not
screen-filling volumetric fluid, physical ray, or an exact recreation of an
external visual. Only Linux software OpenGL verified; capture used measured
wall-clock frame timing (not a physical hardware performance benchmark).

## VFX Material Graph V1 — reusable surface modulation
The existing .ashd graph already has UV, Time, math, noise, texture and named
parameters with an editable Shader Material workflow. Particle rendering currently
resolves a material's tint, emissive and albedo but never evaluates its graph.
Reuse the same graph compiler/editor/material asset rather than creating a second
graph language. An active Shader Material assigned to Sprite, Ribbon, Arc or
Beam Renderer may supply a fragment graph: multiply the existing texture,
particle color, geometry feather and material tint by graph Base Color and
Opacity and add graph Emissive (tinted by particle color); retain existing depth,
soft intersections, camera fade, particle alpha and renderer-selected blend
pipeline. Graph UV and global Time feed animation; graph named parameters retain
per-material overrides. Allow up to four named graph texture samplers, separately
bound from the sprite texture/flipbook and scene depth so graph UV sampling can be
independent. Reuse compiled graph snippet and generate a bounded cached shader
variant for each blend and vertex path (CPU fallback, SSBO, GPU-resident sprite).
Use real world position, geometric normal and view/camera position; reject
object-space/tangent-only inputs and wired PBR/vertex displacement outputs which
cannot be faithfully evaluated by this V1 pass. Graph invalid/async/unsupported
states retain the original particle material and log actionable diagnostics;
never substitute silent no-op success or change old assets. Compiled graphs are
cached per material with graph dependency invalidation on reload; shader variant
cache bounded, reset on reload and destroy, no per-frame disk compilation. The
existing built-in shader source/bytecode remain unchanged: splice explicitly
verified declarations and evaluation hooks into a unique graph-only fragment
source. Render graph material variants only through supported runtime shader
compilation; native Linux OpenGL verified, other backends must be tested separately.
A new editable Flow Graph preset (UV tiling/scroll, two noise layers, dissolve
threshold, emissive strength) is created alongside Shader Materials by a native
picker action without overwriting any graph. Use data-driven authoring and
normal graph editor rather than a special-case fire/beam shader. Test graph
validation, texture/parameter binding, variant source generation, resource
invalidation, old graph-free material path, native game visual A/B; full build,
tests and Handoff checks. Screen refraction remains separate Heat Distortion
Renderer; true volumetric lighting and full PBR material outputs are not part of
this initial particle fragment graph path.

Windowed pixel regression exposed a stale named-parameter cache after a direct
AssetManager reload: unlike HotReload, the direct reload does not announce a
start event. For an already cached VFX graph material, the successful load
completion itself must also invalidate that cache. This is bounded by the
existing material cache and does not require per-frame file reads or polling.

Native project verification found that the authored picker stores a portable
content-relative name, but the runtime renderer registers it relative to the
project root instead. This is invisible in a flat-folder test fixture and
silently uses fallback appearance. Resolve validated renderer resource paths
once when compiling the transient ParticleProgram, with the same content-root
first lookup used for validation; use an absolute normalized identity for
existing resources in a supplied project context. Preserve authored paths and
built-in sprite URIs, and keep legacy root-relative lookup. Test real Content
subfolders, including colliding root filenames, across all supported surfaces
and actual GL pixels after reload. Do not claim the earlier fallback recording
as graph-enabled.

Verification: exact Linux Debug AETests build and full run passed (7,140 passed,
293 skipped, zero failures); 244 focused tests passed and 12 skipped. Eleven
windowed GL tests passed, including actual pixel changes on Sprite and Beam after
material parameter reload in a real project Content subdirectory, plus GPU
simulation regression. AEditor and all five repository checks passed. An earlier
unrelated asynchronous instancing test failed once but passed eight isolated
repetitions and the subsequent full suite. The native Editor created one .ashd
and one .astd via Beam's picker; the existing graph editor changed FlowSpeed from
0.42 to 1.20 and saved. Three Astral beam emitters share this material and the
separate FlowFire sprite uses it with its unchanged gas flipbook. After the
content-root correction, the small Fire preview displays Graph draws: 1 with the
material selected and running particles. No missing material/graph diagnostics
in the corrected native session. Forward+ and Compatibility Level Play retain
Astral phases and retire the one-shot; visible variation is authored in the
flowing mask/emission, not a new geometric effect. Low profiles still obey
existing particle and geometry budgets. Native Linux software OpenGL only;
physical low-end hardware, other native backends, full PBR and graph-driven
refraction or per-particle age remain unverified/outside this V1.

## Local particle volume lighting V1 (opt-in)
Existing Lighting=2 is a bounded per-batch particle density grid with one key
light's optical-depth attenuation at the sprite center. Global froxel fog and
its directional shadow path already exist; do not duplicate them. Existing
sprites shade a flat quad, so the plume cannot model light transport through an
individual puff. Add a distinct Lighting=3 (Volume lighting) for camera-facing
translucent sprites. Keep 0/1/2 and all old asset defaults unchanged. Retain the
existing CPU batch self-shadow/scene light tint and use a bounded fragment
variant to integrate local spherical density along each viewing chord (4 samples
Mobile, 8 Forward+); Beer-Lambert view transmittance and light-path attenuation
with adjustable density, anisotropy, and shadow strength. Derive a world-space
basis and radius from UV/world derivatives, preserve authored flipbook/graph
opacity and RGB, apply geometry depth clipping and existing intersection fade.
Select key light by the existing batch influence ranking; sample only the real
matching directional caster's cascade textures (6–8, separate from graph maps
2–5), declare those shadow resources as reads in the VFX render pass. Point and
spot illumination uses the existing local attenuation and interparticle grid,
not new point/spot shadow maps. Integrate the volume variant with the existing
bounded dynamic graph shader cache; if unavailable, fall back to ordinary graph
plus CPU smoke lighting. Compatibility retains mode 2's cheap CPU approximation;
non-camera-facing and opaque sprites also fall back. Expose mode and three
bounded author controls in the existing Sprite Renderer, not a duplicate graph
or particle sim. Add draw diagnostics (actual submitted volume variants), pure
transport/variant tests, mode propagation, GL pixel A/B with a light and an
opaque caster, and regression of graph-free, graph, CPU and Low behavior. This
is ray integration over local particle proxies, not a global sparse 3D density
texture, light transport between unrelated emitters, or physical volumetric GI.

Verification: exact Linux Debug AETests build and full run passed (7,142 passed,
294 skipped, zero failures). Focused 246 passed, 13 skipped. All twelve actual
windowed OpenGL tests passed, including the real pixel test in which a lateral
opaque box is moved using the SceneGraph transform API into the directional
light path and the center smoke luminance falls below 90% of the unoccluded
value; volume diagnostics remain nonzero. Compatibility keeps the old cheap
smoke draw and submits zero volume variants. The first GL fixture had changed a
local field without marking its world transform dirty; corrected it to actually
move the box and assert the world pose, with the pixel threshold unchanged.
AEditor build and five repository checks passed. In the saved native
FireCollisionLab example, manually added a directional light with shadows,
repositioned the existing slab into a side caster, adjusted the gameplay camera,
and recorded the original smoke mode followed by Volume lighting. The fire
emitter is unchanged and contributes its existing scene light. The native smoke
asset's preview visibly reports Volume draws: 1 with Lighting=Volume lighting,
and shows the three authoring controls. Recorded Forward+ and Compatibility real
Play and a continuous Editor viewport take moving the opaque wall up/out of the
plume's light path then back. Actual GL pixel regression establishes the opaque
shadow change; the live plume also changes shape naturally so the recordings
are a qualitative comparison. No per-pixel scene shadow on Low; ordinary
point/spot illumination is supported by the existing cheap light grid, not new
point/spot shadow-map transport. Actual local sphere ray integration still uses
sprite density/color textures and existing center-plane soft intersection; no
full 3D combustion, cross-emitter volume integration, arbitrary density-field
ray tracing, or physical low-end-device benchmark. Linux software OpenGL only.

## Resident GPU particle update coverage V2
The current executable GL resident kernel handles literal point spawn, gravity,
drag, age retirement and one unlit additive/cutout Sprite Renderer. The GPU
compatibility gate deliberately rejects age color/size, animation frames, curl,
wind and any real collision, lit or alpha-sorted graph. This leaves most authored
energy/sparks/fire effects on CPU even if their only missing behavior is a
curve or flipbook. Extend the runtime-only std430 ABI to preserve immutable
spawn color and size and the visual frame; version and test the exact layout.
Reuse the CPU's 256-sample baked color gradient and scalar curves, upload them
once as a bounded immutable lookup buffer (binding 7) retained by the same
resource lease, never read particle state back per frame. ColorOverLife and
SizeOverLife sample the PRE-integration normalized age, multiply original spawn
values, RotationRate updates spin prior to integration, SpriteFlipbook and
built-in gas atlases match CPU normalized age/fps behavior. Support one literal
CurlNoise and one literal Wind module with the existing bounded analytic curl
field and quality harmonic; use the existing scheduler emitter phase, which
advances during stopping exactly as the CPU's surviving particle update does. Existing Owner and spawn transform semantics remain. No
per-particle random curves, dynamic user parameters, complex order-dependent
speed/velocity operations, arbitrary particle spawn shapes, scene collision,
alpha sorting, multi-renderer or scene-lit GPU claim in this revision. These
remain on CPU so no behavior is silently missing. Keep the global capacity and
per-tier birth caps; reserve GPU storage by actual rounded capacity (state ABI
expands, so report same budgets not universal memory/performance guarantees).
Test CPU reference including migration of already-aged particles, curve samples,
flipbook frame, curl/wind quality and stopped clocks, GL resident draw and
resource lifetime, and actual native Auto/Compatibility stress. Preserve
Volume Lighting and Material Graph, no effect-specific hardcoded content.

Verification so far: exact Linux Debug AETests compiled, 248 focused
tests passed (14 graphics-dependent skips), and 13 windowed OpenGL tests
passed, including the authored CPU/GPU comparison after four CPU warmup
steps across both normalized-frame and FPS-mode flipbooks. This compares
particle identity, position, velocity, lifetime, color, size, spin, frame
and original spawn baselines; the immutable table and particle seed upload
counts are exactly one. The existing volume shadow/Low, material graph
and sprite image regressions also pass in the same build. Asset syntax is
unchanged; the extra state is private to this compute kernel.

The supported subset still requires one unlit additive/cutout sprite and
literal world-space spawn. Incompatible programs retain CPU simulation before
transfer, including collision, spatial gas flow, multi-renderer, alpha-sorted
and scene-lit effects. Compatibility profile newly created emitters remain
CPU-owned; this revision does not migrate an already-resident live emitter
back to CPU during a quality-profile change. The resident state grows from
80 to 112 bytes per particle plus one 8 KiB lookup per emitter; the global
reservation gate accounts for actual rounded particle capacity, not measured
GPU time or a universal hardware memory budget. No physical low-end GPU,
Windows or Vulkan compute benchmark is claimed.

Final exact full Linux Debug suite: 7,144 passed, 295 skipped, zero failures
(7,439 total). AEditor built and all five handoff checks passed. In the
native editor, manually added and wired Size Over Life, Curl Noise, Color
Over Life, Rotation Rate and Wind to the previously authored GpuStream
particle asset, edited the size curve, spin, forces, spawn size/rate/tint and
selected the baked fire sheet with frame blending. Preview explicitly
reported GPU resident ownership, not merely an indirect draw. Both native
Level emitters reported GPU resident in Forward+ and CPU fallback in a fresh
Compatibility Play, while the authored effect continued to move. Recorded
12 seconds of actual Play in each profile. The example is a deliberately
simple deterministic unlit streaming effect, not a randomized fluid flame
or collision benchmark. Prior collision and volume paths remained CPU-owned
and the existing windowed image regressions passed.

## GPU Spawn V3 — ordered deterministic birth operations (design)
Reuse authored spawn modules and the existing resident dispatch. Keep the constant-path ABI behavior for old graphs/direct dispatch; when a graph contains random spawn attributes or a spatial shape, pack its ordered compiled birth operations into a bounded immutable std430 table next to the age lookup table. Version the dispatch parameters for the operation count, emitter PCG stream, and owner quaternion. Expand PCG32 using two 32-bit words so desktop compute does not require 64-bit integer extensions. Use the identical CPU particle ID/seed and draw order, including point sampling and shape normal-speed addition versus velocity assignment. Support finite literal sphere, hemisphere, box, cone, cylinder and torus geometry including surface mode, literal normal speed, constant/random lifetime, vector velocity, color, scalar/vector size, rotation and spin. Retain conservative CPU fallback for parameter/wire/curve spawn inputs, unsupported transforms/modules, non-world space, collision, lit/alpha-sorted sprites, invalid dimensions and unbounded graphs. Keep owner rotation and position at birth; no change to legacy CPU random streams or serialized assets. Test CPU/GPU births by ID, seeded repeatability, rotated owner, surface/volume geometry, invalid inputs and the actual native Editor. No per-particle upload or readback in normal simulation.

Development verification: the exact compute kernel was compiled and executed on native Linux OpenGL 4.5 (Mesa software). An isolated shader/CPU sampler comparison covered 1,536 births (six shapes, two surface settings, two emitter streams) and 23,040 position, velocity, size, color, lifetime and angle components with a rotated/translated owner. Maximum absolute difference was 4.77e-7, zero failures at 2e-5 tolerance. This is a direct kernel check, not yet the full runtime, graphical Editor or physical GPU performance test.

Full suite initial run exposed an existing renderer fixture readiness race: the direct-only indirect-instancing test waited a fixed count of yields, not elapsed time; asset readiness failed once in the suite and once in 20 isolated repetitions (different asset handles), before draw assertions. The fixture now uses a bounded monotonic deadline with a brief sleep and immediate terminal failure diagnostics; fatal fixture failures stop the dependent draw assertions. Production renderer behavior and expected draw counts are unchanged. Full suite and repeated tests will be rerun.

Final regression and native editor evidence (Linux): clean AETests built 1,553 translation units and Rust with the pinned compiler. After the fixture-only fix, all 300 repeated instancing cases passed and the complete 7,441-test suite returned 7,145 passes, 296 skips, zero failures. The 14 real windowed OpenGL cases passed (11 GPU emitter tests including ordered random births across two emitters, plus three material/volume/sprite regressions); the five policy checks and AEditor build passed. Native editor manually authored a radius-0.45 sphere, lifetime 0.70–1.50, size 0.25–0.85 and randomized velocity (-1.10,1.40,-0.80) to (1.10,3.30,0.80) into the saved V2 sample. Preview reported GPU resident and one indirect draw; fresh Forward+ Play recorded both instances resident. Fresh Compatibility Play logged both instances falling back to CPU and rendered varied births. Both are uncut 12-second native screen captures on Mesa software GL. Live asset reload during the editor session logged a resource ownership fallback for existing level instances; fresh Play correctly reacquired the GPU path. No claim of live profile migration or live asset reload recovery, exact visual equivalence between profiles, collision on GPU, full stock Fire module coverage, packaging/cooker verification, physical GPU performance, Vulkan or Windows verification. The sample uses an existing built-in gas flipbook and visual reference blocks without collision.

## GPU VFX V4 — bounded swept primitive collision (design)
Reuse Collision: Plane and Collision: Physics, existing CPU primitive snapshot/quality selection and authored parameters instead of inventing a second collision system. The V5 dispatch parameter ABI carries one explicit collision operation and up to 32 world collider records selected by the existing world pass (8/16/32 profile cap); upload only the populated prefix of the existing three-slot parameter ring. Store no extra per-particle lanes: the pre-integration resident position is the previous position. GPU applies the same semi-implicit integration, earliest expanded-box/sphere/capsule segment hit, then deterministic ordered overlap resolution and relative surface-velocity bounce/friction. Plane uses the existing signed-distance projection. Apply age/lifetime loss and kill-on-hit with no event readback. Keep the existing CPU collision spawn caps. Accept one literal collision operation per emitter, atlas/age updates and randomized births; reject duplicate or varying collision controls, depth collision, event/subemitters, local space, unsupported rendering. Normal simulation uploads only selected collider/dispatch parameters, never per-particle arrays. Dynamic collider translation uses current snapshot as in CPU; rotating surface velocity, exact mesh collision, general multi-hit time-of-impact integration and swept collider acquisition beyond authored fixed bounds are outside this version. Validate CPU/GPU particle identity and positions/velocity/lifetime, fast thin boxes, oriented capsules/spheres, initial overlap, kill/life loss, profile fallback, empty/invalid snapshot, and native Play with real collider volumes. Maintain V3 and CPU-only paths without changes.

Initial exact native suite: AETests build and 212 focused checks passed
(16 window-only skips); 15 of 16 actual OpenGL cases passed. At an authored
100 m/s impact against a rotated capsule, GPU/CPU reflected velocity differed
by 0.0000401 m/s (about 1.6 ppm of the reflected velocity), with matching
particle identity/count, position, lifetime and all other attributes. The
collision-specific reference tolerance for velocity is 0.0001 m/s (0.1 mm/s);
all position/state limits and other GPU tests retain their original 2e-5
absolute tolerance. No solver logic or collision response was changed by
this test correction. Rerun the entire graphics and native suite.

Final verification (Linux Debug): focused 212 passed, 16 skipped for
windowed access; all 16 actual OpenGL cases passed, including 13 resident
simulation tests and three existing material/volume/sprite image tests.
Full AETests: 7,147 passes, 298 skips, zero failures (7,445 total).
AEditor built; all five handoff checks passed. In the native Particle
System Editor, manually connected Collision: Physics after Wind in a V3
GPU-capable graph with six update modules. The preview compiled with zero
issues and reported resident GPU simulation and one indirect draw. In the
Level Editor, manually resized an existing solid box to a 2.5 × 0.08 × 2.4 m
ceiling at y=1.4 m. Fresh Forward+ Play reported both emitters GPU resident.
A 12-second uncut capture shows upward particles colliding below the ceiling
and moving around its edge. Disabling only its collider while leaving the
mesh visible makes the same effect pass through it (8-second comparison).
Restored enabled collision and saved the level. Fresh Compatibility Play
reported both emitters CPU fallback and preserved collision (12-second
capture). The sample is a collision diagnostic, not a final realistic flame
effect; sprite quads can overlap the surface visually beyond their authored
collision radius. All recordings are actual software OpenGL, not physical
GPU performance, Windows, Vulkan or packaged-runtime validation. Existing
native save-game serialization warning is unrelated to the collision path;
authored level asset saving persisted successfully.

## GPU VFX V5 — owner velocity and bounded object wake (design)
Keep the existing authored Inherit Owner Velocity and Object Wake modules,
world transform and collider collection. Extend the ordered birth table
with an appended stable opcode for the scale, sampling literal or seeded
random values in CPU order. Accumulate scales and apply the owner's
world-space linear velocity after rotating the local spawn velocity. Existing
particles do not inherit again. Version the dispatch block to ABI 6 with two
new 16-byte lanes (owner velocity and wake radius/strength/acceleration
cap), leaving all old fields in place before the collider array. Reuse the
same bounded, quality-selected collider records for wake-only and combined
wake/collision graphs. Evaluate actual primitive surface distance for
oriented boxes, spheres and capsules, ignore stationary colliders, sum
relative velocity with squared falloff and clamp the resulting acceleration
as the CPU does. One literal wake module is supported; variable controls,
duplicate wakes, local-space and unrelated unsupported modules remain CPU.
Keep ordinary births and collision behavior unchanged; no new per-particle
storage/readback, no extra collider query. Test seed order with random
inheritance and rotated/moving owner, moving versus static surfaces,
multiple shapes, radius/cap, combined physics collision and wake, invalid
dispatch and old fallbacks; verify actual native Play. This is bounded
analytic airflow coupling, not rotational/angular wake or a fluid solver.

Automated verification (Linux Debug): V5 focused suite 214 passes, 18
window-only skips; all 18 real OpenGL tests pass, including the new analytic
wake cap/static-surface test and CPU/GPU comparison across three primitive
shapes with and without collision, randomized inheritance scales, rotating
and translating owner, and moving-then-stopped collider. Full AETests:
7,149 passed, 300 skipped, zero failures (7,449 total). Initial test fixture
required separate trace lines and an explicit Initial Spin module to
populate the full-lane reference snapshot; no production changes or relaxed
numeric assertions were required. All five handoff checks passed. Native
Editor Play verification is tracked separately.

Final native verification: AEditor built successfully. In the actual
Particle System Editor, manually connected Inherit Owner Velocity after
Initial Color (scale 1) and Object Wake after Collision Physics (radius
1.8 m, strength 12, cap 30 m/s²); preview compiled without issues, resident
GPU and indirect draw. Created a Physics Prop entity through the native
editor, Rigid3D with gravity disabled and X velocity 1.2 m/s, a visible cube
with redundant child collision disabled, and a child particle emitter
0.65 m above the root. Used the asset picker; placed the entity at
(-2.4, 0.65, 0) and moved the preceding collision ceiling clear of its path.
Fresh Forward+ Play showed a moving emitter and prop passing through the
stationary plumes with three GPU-resident emitters. Recorded eight uncut
seconds; disabled only the wake module and repeated fresh Play for another
eight seconds, visibly changing the plumes' dispersion. Re-enabled wake and
recorded eight seconds in fresh Compatibility Play (all three CPU fallback).
The captures are visual diagnostics, not a synchronized pixel comparison
or hardware frame-rate benchmark. The CPU/GPU numeric comparison above
is the controlled equivalence evidence. Velocity inheritance is at birth
only and the wake is linear moving-surface coupling; stationary-center
angular motion, arbitrary mesh collision, and fluid simulation remain
outside this milestone. No Windows, Vulkan or physical-GPU benchmark.

## GPU VFX V6 — camera-dependent rendering (design)
Split rendering into verifiable increments while preserving the V5 resident
simulation and draw ABI. The existing CPU alpha path sorts within each
emitter/renderer batch, not globally across all transparent materials. V6A
must reproduce this ordering on the GPU at render time, independently of
simulation, including paused and multiple camera views. For the first bounded
implementation use up to 4,096 active slots per alpha emitter and a shared-memory
bitonic key/index network. Derive the active power-of-two from the existing
GPU indirect instance count, pad inactive lanes, sort far-to-near by the
same camera-relative projected depth, break ties by stable particle ID, and
gather into an independent sprite SSBO. The draw uses the original indirect
command and leaves particle/compaction order untouched. Use retained scratch
resources and explicit storage/indirect barriers before the translucent pass;
no per-particle CPU transfer or readback. Unsupported larger alpha emitters
and dimensions remain CPU-owned rather than silently drawing unsorted. Test
non-power-of-two counts, negative depths, ties, zero/full count, reversed
camera, repeat render while paused, and exact source state preservation.
Existing opaque/additive paths remain unchanged.
V6B must carry bounded scene-light selection and smoke shading into resident
rendering, retaining unshadowed ambient and non-key lights when the selected
directional key is shadowed. Do not claim exact GPU smoke self-shadow until
its density model is implemented and compared. V6C must generate resident
ribbon geometry by particle ID order and camera facing, not compaction order;
preserve authored trail limit, width, UV distance, degenerate segments,
and CPU fallback for unsupported renderers/controls. Each slice gets exact
graphics regression and a native manual test before the next slice. Retain
the same asset controls and names; no global transparency ordering or
physical-GPU performance claim without separate validation.

V6A development verification: the exact new compute shader compiled with
glslang and executed in a real native Mesa OpenGL 4.5 context. The raw kernel
probe compared 39,124 assertions (nine counts from 0 through 4096, negative
depths, identity ties, forward/reverse and radial fallback cameras, repeated
views, source sprite and indirect-command preservation) with zero failures.
This is isolated kernel evidence, not the native runtime or pixel regression.
The resource preflight occurs before GPU ownership transfer, using per-emitter
retained scratch and a version-1 48-byte view parameter block. Renderer
submission uses view-sorted scratch only; the original particle and draw
buffers are retained. A new native graphics test renders overlapping red/blue
half-alpha sprites from opposite orthographic cameras, with unsorted control
and no simulation advancement between views.

Initial full native GL pass: 20/21 cases passed, including the opposite-camera
actual pixel/negative-control test and authored resident migration. The remaining
test found radial fallback ties ordered differently by CPU/GPU square-root
rounding in the dense lattice. Radial sorting now compares squared distances,
which gives the same geometric ordering without square-root rounding and keeps
identity tie-breaking deterministic. All exact sprite byte comparisons, projected
depth tests and preservation checks remain; rerun the full regression sequence.

V6A final automated verification: focused 215 passed, 21 window-only
skips; all 21 actual OpenGL cases passed (18 resident GPU tests and 3 existing
graphics regressions). The opposite-view actual pixel test reverses the
nearer red/blue layer dominance with sorting, while unsorted negative control
cannot satisfy both sides; simulation IDs, pose, age and dispatch count stay
unchanged. Full 7,453 tests: 7,150 passed, 303 skipped, zero failures.
AEditor built and all five handoff checks passed. Native Graph Editor manually
changed the V5 sample's Sprite Renderer Blend to 1 (alpha), Sprite Source to
Baked Gas Smoke, kept Lighting Unlit, and saved the asset. Preview compiled
with zero issues, GPU resident and one indirect draw; fresh Forward+ Play
rendered all three smoke emitters with the moving object. Eight-second uncut
diagnostic captured and inspected. Per-emitter sort is not global transparency
ordering, lit smoke and ribbons are separate V6 slices, and the supported
capacity is bounded to 4,096 particles per alpha emitter. This is actual Mesa
software GL; not physical-device performance or Windows/Vulkan validation.

## GPU VFX V6B — bounded scene scattering and smoke density (design)
Start from the verified V6A alpha sort. Support the existing Center Scattering
(1) and Smoke Volume center lighting (2) controls on native resident GPU
emitters up to 4,096 slots. Keep the source 48-byte sprite record and
simulation ABI unchanged. A separate view preparation compute pass consumes
the sorted sprite stream for alpha, or unsorted resident stream for other
blends, and writes a retained lit sprite SSBO; no repeated lighting of the
simulation source. Version the view lighting parameter block and carry the
same bounded scene light context, profile budget, grid resolution and ray
steps as the CPU. Compute the actual visible-particle bounding box on GPU
with a deterministic reduction (ignore alpha-zero rows), rank the same
available local/directional candidates before the profile cap, and select a
stable directional key. For smoke, splat nonnegative optical density into
the existing 16^3 trilinear grid using fixed-point 2^18 atomics (bounded
maximum accumulated mass 2^31 at 4096 × 2, clamp each final cell to 8). March
only toward the selected key and attenuate that key alone; ambient and other
lights remain unshadowed. Match CPU pack/unpack and phase/range/cone model,
preserve every non-color lane and alpha, and validate exact/quantized parity,
repeated camera views, zero/one particles, dry/opaque smoke and mixed lights.
Resource allocation/compile must be preflighted before GPU ownership.
Unlit, oversized, non-native and unsupported graphs retain their existing
paths. Local volume ray transport (lighting mode 3) stays CPU until its key
contribution splitting and shadow-map integration are validated independently.
The candidate list is still bounded and view-selected; it is not arbitrary
all-scene light coverage. No density texture simulation or physical GPU
benchmark claim. A subsequent V6B slice addresses local volume transport's
current whole-color shadow multiplication and V6C handles ribbons.

V6B development raw shader verification: glslang compiled the view lighting
kernel and actual Mesa OpenGL 4.5 executed it for 0, 1, 64 and 4,096 particles
with center and smoke lighting. 49,950 analytic assertions passed, including
fixed-point self-shadowing (60/64 and 3,840/4,096 shadowed red-key particles),
unaffected blue non-key and green ambient contributions, exact alpha and
non-color lanes, source preservation, and repeatability. This is isolated
kernel evidence; native CPU parity, integration, full tests and Editor Play
remain pending.

V6B1 native automated verification: 216 focused cases passed (23
window-only skips), all 23 actual OpenGL cases passed, including exact
source/non-color retention, quantized center lighting parity, and authored
GPU migration with mode 3 remaining CPU. The first full run had one failure
in the existing wall-clock-based LevelBlueprint timer lifecycle test at its
final destruction assertion. Six isolated repetitions passed unchanged;
the complete rerun passed 7,151 of 7,456 cases, 305 skipped, zero failures.
No timing thresholds or production timer code were changed. All five
handoff checks passed. The native Editor verification follows separately.

V6B1 native Editor verification: AEditor built successfully. In the previous
verified diagnostic project, the Sprite Renderer Lighting dropdown was
manually changed from Unlit to Smoke volume (mode 2), saved, and previewed
with GPU residency, capacity 1,000 and one indirect draw. Forward+ fresh
Play showed three active resident smoke streams with directional light,
collision and a moving prop. Compatibility fresh Play rendered the same
authored asset through CPU fallback; restored Forward+ afterward. Both
eight-second uncut screen recordings were inspected; no GPU lighting
preparation failures in native log. This validates the native path and
fallback, not global light coverage, full volume transport, hardware
performance, mobile/Windows/Vulkan or the screenshot's visual fidelity as a
production smoke asset. Mode 3 local-volume key-only transport is next.

## GPU VFX V6B2 — local volume transport, key-only attenuation (design)
Local Volume (3) currently multiplies the entire packed center illumination
by fragment transport, incorrectly shadowing ambient and other lights. Keep
existing center smoke density and select the same stable key first. Derive
per-channel key fraction from the difference between bounded total light
and separately bounded fill, divided by bounded total, after grid key
transmission; clamp to [0,1]. This preserves the exact old center color at
unit transport, never attenuates unrelated fill, and defines saturated or
zero channels without division by zero. The analytic local chord continues
to affect opacity independently. Multiply base color only by
`1 + fraction * (transport - 1)`; material emissive stays separate.
Keep the 48-byte source and lit sprite ABI intact. A render-only V2 sidecar
of vec4 fractions, aligned to sorted instance order, supplies the vertex
shader; CPU attribute fallback packs three normalized 8-bit fractions into
the existing numeric spare frame lane, not non-finite bit patterns. CPU
keys remain uniform values. GPU compute additionally writes two vec4
header lanes describing the selected key position/type and direction;
no CPU readback or per-particle uniform updates. The generated volume shader
is a separate vertex/fragment variant; use a matching shadow-map key
comparison on GPU and preserve render graph cascade dependencies. Invalid
or unsupported volume variant uses center lighting instead of an unbound
sidecar. Compatibility retains CPU center fallback. Test pure fill/key
separation and saturation, sorted CPU/GPU fraction parity and exact
non-color/alpha lanes, real graphics colored-light occlusion + negative
control, fallback and native Editor Play. Limited to existing bounded
candidate set, local ellipsoid transport, no global fluid scattering.

V6B2 shader and graphics verification: generated volume vertex variants
(SSBO and fallback attribute), fragment and V2 compute compiled with
software shader validation. Actual native OpenGL compute executed all
three lighting modes over 0, 1, 64 and 4,096 slots, with 112,411 assertions
and zero failures, including selected-key header, fraction parity in a
colored-light setup, unchanged green ambient and blue non-key contributions,
source/alpha/non-color preservation and repeatability. The native test
binary built after the final renderer acceptance gate was compiled;
217 focused passed, 24 skipped, and all 24 windowed graphics tests passed.
The new actual GPU volume pixel regression verifies both indirect and volume
draws, red key attenuation under opaque shadow, and preservation of green
and blue channel means within two byte values. Existing CPU local-volume
shadow and Compatibility fallback, mode 3 authored GPU migration, and
sorted particle/fraction parity also passed. All five handoff checks passed;
full suite and native Editor Play verification follow.

V6B2 final automated and native verification: full 7,458 tests, 7,152
passed, 306 skipped, zero failures; AEditor built and all five checks
passed. Native Sprite Renderer Lighting was manually changed to Volume
lighting (3), saved and played, preview showed GPU resident capacity 1000,
one indirect draw and one volume draw, zero compile issues. Fresh Forward+
Play and fresh Compatibility fallback both rendered the authored asset in
the moving-prop diagnostic, with uncut eight-second recordings inspected.
Restored Forward+; no GPU smoke lighting view preparation warning. This is
bounded local sprite-volume transport under software OpenGL, not physical
volumetric fluid scattering or a device benchmark. Ribbons remain next.

## GPU VFX V6C — resident ribbon geometry (design)
Support exactly one authored Ribbon Renderer in an otherwise compatible
world-space GPU emitter, capped at 4,096 slots. Keep CPU ribbon extraction,
other renderer types, multi-renderer and nonliteral controls on existing
paths. Before ownership migration, preflight per-emitter retained compute
pipeline, version-1 camera/trail parameter block, segment SSBO and separate
indexed-indirect draw command. Sort resident particle indices by monotonic
ID, never by GPU compaction order; choose the newest authored Trail Length.
One bounded workgroup scans valid adjacent pairs in that order, accumulates
physical length for tiled UV, compacts only finite nondegenerate segments,
then emits six-vertex-equivalent endpoint/side/color/frame records in
parallel. The graphics variant reconstructs the same camera-facing quad
from each segment, using the existing material fragment and soft depth.
Do not mutate or read back source particle state or sprite indirect counts.
Retain leases across drawing and execute compute outside render passes.
Degenerate paths and zero/one particle produce zero indirect instances.
Verify shuffled IDs, capped trails, invalid/identical points, opposite
view, UV/color/width, repeated output and source preservation; actual
native graphics pixels, authored migration, fallback and manual trail Play.
This is single-emitter strip geometry, not arbitrary connected trail
groups, global transparency sorting or physical-GPU timing evidence.

Ribbon UV review found the existing shared sprite fragment clamped the
longitudinal U coordinate through the sprite flipbook helper; on a 1x1
default texture it also used a radial/square particle shape. For both CPU
and GPU ribbon variants, sample the authored texture with repeating
longitudinal U and clamp only the cross-section; on the 1x1 fallback use a
smooth cross-section feather (not a radial billboard). Preserve the
unwrapped UV for material graphs, scene depth, alpha, tint and emissive.
CPU ordinary sprite variants are unchanged.

V6C regression gate found a second occurrence of the pre-existing
LevelBlueprint timer test's wall-clock wait failure (same assertion as
V6B1). Blueprint timers advance by engine delta (clamped to 100 ms per
frame), not wall time. The test's 330 ms wall wait is not a guarantee of
330 ms game-clock input when the scheduler stalls. Correct only the test
fixture: accumulate the actual completed frame delta to the requested
duration, with a five-second wall watchdog so a broken clock still fails.
Retain all timer lifecycle assertions and the original logical durations;
production timer, animation and VFX code are unchanged by this correction.
Run the original regression and complete suite again.

V6C scope review: the CPU ribbon draw list also carries authored arc and
beam geometry. Applying the connected-trail repeating/feather shader to
that entire list could silently alter prior authored effects. Mark only
actual connected Ribbon Renderer extraction as a connected trail; select
the corrected variant only for those CPU batches. Arc/beam batches retain
their exact prior graph or built-in shader path. GPU connected ribbons
always use the new variant. This is a scope guard rather than a redesign
of existing effects. The repeating U anchor is tail-relative: evicting
oldest points can change phase of a patterned trail; a persistent
distance anchor would be a distinct future control.

V6C final scoped automated verification: generated GPU and CPU ribbon
vertex/fragment variants and compute shader compiled; actual Mesa GL
isolated probes passed 100,448 assertions (zero failures), including
4,096 nondegenerate points producing exactly 4,095 segments, degenerate
pairs, cap, reverse view, source and indirect preservation. Scoped build
passed 218 focused tests, 26 window-only skips; all 26 actual GL tests
passed. The connected-trail pixel test asserts an indirect ribbon draw
and visible output beyond U=1, with dark outside pixels. The authored
ribbon migrates to GPU and an oversized ribbon stays CPU. New extraction
regression confirms only connected ribbons select the new shader, and
Cinder/Astral/Beam outputs retain the legacy path. Corrected timer
fixture passed all ten isolated repetitions and the complete suite:
7,153 of 7,461 tests passed, 308 skipped, zero failures. Both historical
failed full logs retained, no production timer changes. All five
handoff checks passed; native Editor verification follows.

V6C native acceptance: AEditor built. In the saved diagnostic project the
Sprite Renderer was manually deleted and Ribbon Renderer connected to Render;
authored width 0.17, Trail Length 128, alpha blend, emissive 1.1, point-like
sphere radius 0.001, zero initial/owner velocity, fixed size 0.8 and cyan
color. Disabled the two stationary emitters (camera kept) and unnecessary
wind/wake for a clear moving-prop trail; collision remains on. Preview
compiled with zero issues, GPU resident capacity 1000, one indirect draw.
Fresh Forward+ Play and fresh Compatibility CPU fallback produced the
visible cyan connected strip following the translating prop; six-second
uncut screen recordings inspected. Restored Forward+. No GPU ribbon
preparation warnings. This is a native connected-trail diagnostic with
software GL, not arbitrary per-particle histories, physically benchmarked
GPU performance, nor a new cinematic effects library.

## GPU VFX V7 — collision/death event bridge (design)
Reuse the existing Event On Collision and Event On Death authoring;
one valid event route of each kind, literal positive count and resolved
target index. Source stays resident on supported desktop compute, target
remains the existing CPU sub-emitter (including local-space transform and
quality/collision spawn caps); this is a bounded hybrid event bridge, not
GPU-to-GPU birth dispatch. Keep Compatibility and unsupported graphs CPU.
Restrict resident event sources to 512 particle slots and reserve at most
four event sources globally; no self-target or incoming-event GPU source.
Use an opt-in simulation shader variant sharing the ordinary simulation
source and the existing storage binding 7: immutable lifetime-table
prefix plus version-1 route/counter header and 2*capacity compact 32-byte
event records. Each accepted invocation can emit at most one collision
and one death record; accepted source+spawn count <= capacity, so bounded
storage has no normal overflow. Record each collision at resolved position,
including kill-on-hit; death after collision or normal expiry, once per
particle. Sort collected records by stable particle ID and kind before
routing; no dependence on compaction order. Counter/records readback is
a deliberate bounded synchronous opt-in bridge (not a normal per-particle
readback), only for these event sources; report its cost and retain CPU
fallback for larger effects. Queue at the existing before-substep hook,
then consume after CPU emitters have advanced, preserving target spawn
origin, caps and timing; CPU events remain first in mixed capacity
contention. Existing non-event shader, 112-byte particle state, dispatch
block and sprite/ribbon data unchanged. Preflight shader and retained
event table before GPU ownership, refuse malformed routes and caps, do not
silently discard or duplicate pending records on failed readback.
Tests: real GPU collision/no-collision/death/combined expiry, exact one-shot
events and source IDs/positions, capacity/reset, invalid routing, CPU
receiver counts and world/local positions, two sources, fallback and actual
native Editor impact/secondary particle Play. No physical GPU throughput
claim; fully device-resident event-target spawning remains a later backend
enhancement.

V7 integration gate: the raw shader and direct GL event tests passed, but
the first authored-world test failed closed on its first collision. CPU
particle IDs legitimately start at zero (the direct seed fixtures had
started at one); the decoder mistakenly treated zero as invalid. Accept
zero as a stable ID, reject duplicate ID/kind using an explicit previous
record flag, and retain the authored-world test plus a zero-ID decoder
regression. Do not declare V7 complete until all gates pass again.

V7 corrected automated gate: 7,154 native tests passed, 311 skipped,
zero failed (7,465 discovered); all 29 windowed graphics tests passed
on actual Mesa OpenGL, including 512 sources with 1,024 records in a
single step and authored GPU-source/CPU-recipient parity (world and local
receivers, zero ID, no duplicate events, four-source admission and CPU
fallback). Independent raw GLSL probe: 38,196 assertions, zero failures.
The original failed authored-world test is retained in the regression
suite. Event-source admission remains capped at four per world and 512
slots each. Profile the synchronous header reads even during quiet armed
periods, separately from payload reads during impacts; compare forced CPU
and Auto at matched quality with one and four sources before proposing a
hardware policy. No throughput improvement is asserted by these tests.

V7 native acceptance: AEditor Linux Debug built; five Handoff checks
and whitespace check passed. Manually created ImpactFire via the native
Spill Fire wizard, kept Collision → Surface Flames (3) and connected
Death → Impact Smoke (1); source Auto, world, 160 cap. Graph compiled
with 0 issues. Preview displayed Falling Droplets GPU resident
(capacity 160), 276 CPU flame particles and 109 CPU smoke particles at
the observed instant. Native Forward+ Play showed impact flame on the
solid slab and smoke; Compatibility Play retained CPU collision and
secondary effects. Two continuous eight-second 1280×720 recordings,
nominal 15 fps on Mesa software rendering. Saved Forward+ native sample,
extracted ZIP into a fresh project directory and verified actual Play
with resident source and visible impact effect. Original Spill Fire
graph with two collision routes remains CPU; no authored semantics
altered. Effect is a diagnostic, not a universal performance claim.

## GPU VFX V8 — bounded admission and adaptive distance LOD (design)
The existing soft global budget only reduces spawn rate after a frame
has exceeded the limit; an unbounded burst can still cross the limit,
secondary event births bypass the multiplier, and GPU admission checks
resident memory separately from CPU particles. Existing quality
tiers, per-emitter caps, collision caps, quarter-rate off-frustum
simulation, and bounded fluid/ribbon/volume resources remain.

Use one conservative world particle budget: CPU live particles plus
actual allocated resident GPU slots (not a fabricated live count or
the unrounded requested capacity). Keep the actual reservation in
the instance's emitter ownership metadata, initialized from a successful
RHI handoff; direct CPU preview/standalone VfxInstance remains unlimited
unless assigned a budget. At world spawn/warm-up and hot reload, limit
each new instance to available global headroom. Each tick allocate a
temporary absolute instance cap = its existing charge + global free
slots; after advancing update global charge by the observed delta.
Before regular/per-distance/burst CPU births and CPU event-recipient
births, clamp to that cap including pre-spawn deaths and the current
charge. GPU resource-store admission must reserve rounded capacity
in both the current instance cap and global world budget before
migration; GPU births stay within an already charged allocation.
Never kill existing particles just because a budget was lowered:
block new CPU growth/reservations until headroom returns; retain
existing GPU storage and existing quality-spawn throttling. Do not
silently switch a live GPU emitter to CPU.
Prioritize visible, nearby instances when allocating constrained
headroom; rotate equal-relevance order deterministically to avoid
permanent slot-ID starvation. Preserve existing offscreen quarter-rate
clock. Smoothly fade normal spawn rate over the last 40 percent
of authored cull distance (disabled if no authored cull distance).
Previously spawned particles retain lifetime/position; their collision
or death cues remain eligible for bounded secondary births. Report
effective budget, charged CPU/GPU slots, and denied births/reservations
through world statistics/diagnostics; no silent count fabrication.
Tests: hard limit under burst/rate/distance/event spike, warm-up and
quality downgrade/raise, no killing until natural expiry, deterministic
fairness and near/far fade, mixed CPU+rounded GPU admission and
V7 event recipients under pressure, existing VFX and PoseDrive suite,
real crowded native Editor Forward+/Compatibility Play. This is
count-based bounding and distance LOD, not a physical GPU-time adaptive
quality controller or a quantified performance gain; measure platform
costs separately in V10.

V8 automated acceptance: exact AETests Linux Debug build succeeded,
7,157 passed, 313 skipped, zero failed (7,470 discovered). Focused
VFX/particle suite 214 passed and 27 skipped; all 31 actual Mesa OpenGL
graphics tests passed. Hard budget tests exercise CPU rate and burst,
warm-up, event receivers, reduced cap without instant deletion,
recovery, equal-relevance round-robin admission, and half-density
at 80% of authored distance cull radius. Actual mixed GPU test reserves
64 slots for an authored 48 capacity: with 40 CPU live particles the
100-slot budget correctly denies migration; 110-slot budget admits
104 charged slots. Actual GPU death-event source reserves 16 against
a total budget of 20 and the CPU receiver admits exactly four, denying
the remaining births rather than overrunning the cap. All prior
PoseDrive and VFX regressions passed. Native Editor validation follows.

V8 native acceptance: AEditor Linux Debug and five Handoff checks
passed. In native UI, two additive diagnostic emitters were authored:
Auto and CPU, each 16,000 authored max and 9,000 births/s. Collision
on these streams was disabled to isolate world admission; a separate
ImpactFire placement retains swept collision and secondary event
effects. Forward+ VFX preview displayed 16,384 actual GPU reserved
slots plus 9,303 live CPU particles, 25,687 / 200,000 charge.
Compatibility preview displayed 6,013 and 5,838 live CPU particles,
11,851 / 12,000 charge, zero GPU slots, 13,231 denied births. Both
stream emissions remain visible; the count cap does not proportionally
delete already-living particles. Native Level Play in Forward+ and
Compatibility showed both the crowded plume and impact fire/smoke,
with source resident and fallback status verified in logs. Two
continuous eight-second 1280×720 recordings (nominal 15 fps, software
OpenGL). Restored Forward+, exported the native project ZIP, extracted
to a fresh directory and verified real Play again. This is a stress
and correctness diagnostic, not a physical GPU/Windows performance
benchmark or a final art asset.

## GPU VFX V9 — scalable resident flow fields (design)
The existing CPU Fluid Flow module provides a bounded 8³/12³ field,
heat, advection and pressure projection, plus analytic Low fallback.
Extend this same authored module, rather than create a cosmetic
duplicate or change its CPU behavior. Eligible enabled world-space
emitters use one literal Fluid Flow module, bounded particle capacity,
and existing supported GPU update/render operations. Incompatible,
event-source + fluid combinations, parameter curves, wires, local
space and unsupported platforms retain the full CPU implementation.
Resident fields share the world relevance budget and have a separate
bounded retained allocation cap; no unbounded allocation on camera
changes, no per-particle or per-cell CPU readback during Play.
Use existing shader storage binding 7 for a versioned lifetime-table
prefix + optional field payload, mutually exclusive with event bridge.
Field is persistent device data, separate from rendering: fixed
8³ Medium/12³ High isotropic voxel grid, ping-pong velocity/heat,
solid mask, bounded integer source accumulators, divergence,
pressure ping-pong. Each real simulation substep: clear accumulators,
deposit prior live GPU particles' bounded velocity and normalized heat
into cells using deterministic fixed-point reductions, advect previous
grid, apply controls and moving solid boundaries, solve divergence
with fixed Jacobi iterations, project, sample new grid trilinearly
in particle update. First step/teleport/extent or tier changes safely
reset persistent data; source birth affects field on the next substep
rather than forcing a particle readback or changing the spawn scheduler.
Analytic fallback for unadmitted fields remains bounded; no arbitrary
claims of exact CPU/GPU trajectory equality or full volumetric density
rendering. Reuse all existing CPU and GPU lighting and particle limits.
Scene snapshots currently track translation only; add a normalized,
shortest-arc quaternion difference for bounded angular velocity, reject
teleports and invalid samples. Use linear + angular tangent surface
velocity for Object Wake and moving fluid boundaries, on CPU and GPU.
Keep swept collision's documented translational geometry approximation;
rotating continuous time-of-impact is not solved by this change.
Tests: shader layout and bounded field admission, actual OpenGL
clear/deposit/advection/pressure projection/heat/wake and repeated
steps, deterministic reductions and no unsupported path regression,
scene angular sampling including sign flip/teleport, real native smoke
with moving/rotating collider, Compatibility analytic/CPU fallback.
Complete AETests, AEditor, five checks, native manual tests and
recoverable patch before V10 platform profiling. No physical-GPU
speedup claim until measured.

V9 implementation refinement: the bounded grid uses a single cooperative
128-lane workgroup per emitter, with coherent SSBO barriers between
integer reductions, advection, divergence, each Jacobi iteration and
projection. This avoids a series of CPU-side dispatch calls and retains
independent field state; workgroup sizing is a bounded correctness
choice, not a measured hardware optimization. Fluid parameters occupy
the existing per-step parameter ring (v8 dispatch, 352-byte header +
32×80-byte collider records, 2912-byte maximum). Four retained GPU
fields per world, 4096 particle slots per fluid source and active
8³/12³ budget; each field payload 186624 bytes plus lifetime prefix.
The original event kernel is a separate variant. The prior particle
buffer contributes to the field once per step, integer sums remain
within signed 32-bit range. Raw GLSL compiled for all three simulation
variants and the field kernel; native Mesa raw probe 29,136 checks,
zero failures, 4096 deposited sources at both sizes, exact repeated
reduction, persistent heat after source removal, angular-only boundary
wake, and subsequent resident particle integration. Full engine
integration gates still pending.

V9 verification (Linux Debug): all 215 focused cases passed (30 skipped
without a graphics context); 34 actual OpenGL integration cases passed;
full AETests 7,158 passed, 316 skipped, zero failed. AEditor and the
five source/build checks passed. Actual authored Editor scene smoke on
Forward+ reported 1,728 fluid cells, all GPU-resident, 1,024 reserved
particle slots, zero CPU particles, and no compile issues. Compatibility
reported CPU fallback, zero GPU slots and zero grid cells (analytic
flow). Two uncut eight-second recordings show the same moving and
rotating rigid prop interacting with smoke in each profile. These are
Mesa software-rendered diagnostics, not device performance benchmarks.
Limitations remain: no exact rotating continuous collision, fully
rendered volume density, fluid/event combination on GPU, or physical
hardware performance certification.

## V10 - production profiling, diagnostics and packaging (design)

Preserve V1–V9 capabilities, PoseDrive and Editor authoring. The VFX
profiler currently measures CPU tick/emitter scopes but reports no GPU
time. Add opt-in bounded nonblocking timestamp pairs around actual
resident simulation command groups, harvest only complete groups;
report unavailable rather than zero on unsupported/pending/overflow
frames. A GPU metric measures simulation dispatch time, not GPU render
or presentation time. Expose completed frame age, timed dispatch count,
CPU world tick, event readback count/time and budget pressure separately.
Never add active-particle readback to profiling; reuse existing event
readback. Profiling disabled must not create queries or change simulation.
Test query lifecycle, bounded overflow, repeated enable/disable,
CPU fallback and actual OpenGL timestamps; use representative stress
scenes, report sample counts and percentiles honestly. Test exact-fit
event budget versus one extra CPU receiver slot so reported demand and
admitted births remain distinguishable. Prioritize correctness over a
hardware speedup claim.

Cooker must accept only recognized builtin VFX flipbook texture aliases
without requiring an external asset, and continue validating all other
texture/mesh/material GUIDs and paths. Reject unknown builtin aliases
and use of recognized aliases for non-texture references. Add a
round-trip cook test; build AEPack and AERuntime and launch an actual
cooked sample through the supported Linux runtime. Check device/backend
fallback and validate other target manifests where supported. Windows,
Android and physical low-end validation require the real toolchains or
hardware; do not call a Linux software-rendered run a hardware benchmark.
Keep changes local, reversible, test full suite, Editor, checks, and
rebuild reusable native sample and cumulative patch.

V10 initial validation: the first build and 290 focused tests passed,
40 skipped without graphics; 32 resident-emitter OpenGL cases passed,
including native timestamp lifecycle and exact-fit (128 slots) versus
129-slot event admission. The cooker round-trip validates both engine
flipbook aliases, and rejects invalid/non-texture aliases. Additional
coverage explicitly exceeds the 32-pair timing capacity and verifies
simulation continues, a discarded profile sample and later recovery.
The diagnostic benchmark uses 60 measured same-quality ticks for
CPU/Auto, one/four sources and quiet/death-event loads. It reports host
wall time, native GPU timestamp intervals and event bridge time
separately, with a test-only GL finish after each timed host tick. No
performance threshold is asserted, since the available software GL
renderer is not representative of physical devices. The editor exposes
separate concise metric rows rather than overloading the header or
placing an asynchronously completed GPU result on a different CPU
sample. A paused profiler preserves the displayed snapshot.

The first actual 1280×720 Editor layout revealed the existing diagnostics
header clipped the debugger/profiler tabs behind the inspector. Keep a
separate compact row for Log, Debugger and Profiler below the title,
with the status hidden in Profiler; preserve the existing splitter
layout and show CPU-live/authored-capacity columns honestly. This is a
usability correction, not a change to profile or simulation timing.

The first final benchmark caught a test-fixture error: the event case
requested 1,024 source slots, but V7's bounded GPU event bridge supports
at most 512 per source (four sources per world). The backend correctly
selected CPU fallback. Compare forced CPU and Auto at the same supported
512-slot event capacity, keeping the quiet benchmark at 1,024; do not
relax the production admission limit or report fallback as GPU timing.
The separate exact-budget and overflow-recovery tests already passed.

V10 corrected focused and native graphics validation: 290 passed,
42 skipped without graphics; 38 windowed cases passed, including bounded
query overflow/recovery and all eight 60-sample profiling workloads.
The event benchmark observed 1,199 records / 60 bridge calls for one
resident source and 4,796 / 240 for four, with zero bridge calls in CPU
or quiet cases. No GPU timing is fabricated for CPU mode. The four-
source event workload's host p95 was 3.625 ms CPU versus 21.945 ms Auto
on Mesa software OpenGL; Auto GPU simulation p95 7.318 ms and event
bridge p95 5.382 ms are distinct intervals. This environment is useful
for correctness, not physical GPU speed; do not claim an acceleration.
All 12 native sample projects cooked for Linux; the fire showcase also
cooked for Windows and Android, preserving both built-in texture aliases.
Real Linux standalone exports (from the complete runtime template) ran
fire/smoke, resident fluid, and Compatibility CPU fallback and all exited
successfully after bounded frame tests. An explicit Vulkan request failed
window-system surface support and fell back to OpenGL 4.5 Mesa llvmpipe;
there is no native Vulkan VFX residency or real Windows/Android runtime
verification here. The demonstration footage is actual standalone Play,
not an offline render or a hardware framerate measurement.

The final headless suite exposed an existing montage integration fixture
that samples a real-time puff only inside a 30 ms window, allowing a slow
frame to skip the assertion despite the notification being delivered.
Give the two test-only emitters distinct names and observe their actual
program identities and lifetime across ticks, rather than accepting any
active effect in a narrow wall-clock window. Keep the hand attachment,
live emission, montage state, and final drain assertions. This changes
only the test; it does not alter runtime notification or VFX behavior.

Final native test validation: the corrected montage test passed 20
independent fresh-process runs (in-process repetition reuses the scratch
directory; not a production failure). Final AETests Linux Debug: 7,159
passed, zero failed, 320 skipped (7,479 registered). AEditor Linux Debug
built successfully and all five handoff checks passed, including 36
build-tool tests. Native Forward+ profiler displayed the separated
Log/Debugger/Profiler controls, 1,728 GPU flow cells and 1,024 reserved
slots, CPU world tick 7.068 ms and completed GPU interval 10.153 ms
across three dispatches, age one frame, with pause freezing the sample.
A separate fresh Compatibility editor launch displayed 94 CPU-live
particles (92 drawn), budget 94/12,000, zero GPU cells/slots, 0.434 ms
CPU world tick and explicitly unavailable GPU timestamp. Native
live renderer-profile switching was not accepted as proof: the first
switch produced a stale menu and save serialization warnings, so the
two supported profiles were verified via independent launches; live
switching/save serialization remains outside this VFX milestone.

## V10 editor workspace usability follow-up
The approved preview-first mockup replaces fixed three-way split sizes and
always-visible nested workspaces with proportional columns, a tall preview,
Graph/Emitter Stack tabs, compact emitter list/hierarchy tab, optional
preview/graph focus and collapsible inspector/diagnostics. Keep existing
transport, graph authority, undo, compiler, profiler, and runtime behavior;
hide stats overlay unless requested, and do not draw a hidden preview.
Use the existing AssetThumbnail component and searchable project-index
picker for typed Texture, Material and Mesh slots; native envelope kind
disambiguates .asset files. Keep built-in Sprite flipbooks in the picker,
including their grid settings, and preserve existing references without
manual string entry. Use host-owned graph node bodies for real asset
selection and thumbnail, not a new simulation pin; graph round trips
retain asset strings, including detached modules. All selections go through
the normal editor edit transaction and validate the current document.
Verify layout at 1280x720 and resized/focus states, actual picker selection,
save/reopen and native regression; no simulation changes or remote writes.
The sprite source picker also treats atlas settings as one undoable edit.
On transition from a built-in flipbook to a custom/static texture, reset
rows, columns and frame blending to descriptor defaults. Undo restores
the prior authored atlas (not merely the texture path); redo and
save/reopen preserve the complete selection.

Native inspection found that proportional Box columns measure children at the
parent width before arranging them at the final narrower width. A dual-axis
ScrollBox then retains the oversized measured width, clipping all Inspector
values. Add an opt-in vertical fit mode to ScrollBox which measures the
content at the actual viewport width (reserving its vertical scrollbar when
needed), clamps horizontal offset to zero, and leaves existing scroll
consumers unchanged. Verify the arranged field rectangle and vertical
overflow in a headless layout regression, then repeat native inspection.

Renderer thumbnails increased node dimensions beyond the old fixed spacing.
Resolve intersections using the measured node bounds when generating an
unplaced graph, without moving existing authored positions. Provide an
explicit Tidy action for existing graphs: deterministic horizontal separation
in stable position/id order, preserving connections and the authored
vertical coordinates. The normal edit transaction makes Tidy undoable.
The native narrow graph also demonstrated that the always-on minimap obscures
the renderer asset controls. Default the minimap off and retain an explicit
overview-map toggle on the graph toolbar; the user can enable it when needed.
Final compact (963x589) inspection uncovered a clipped Frame text label
after adding the overview-map toggle. Use the existing Frame icon and an
accessible name/tooltip instead of a redundant text label in the narrow
graph toolbar; this preserves the action and avoids the collision.

Native editor validation (Linux Debug, software OpenGL): opened the authored
FireShowcase asset via the Asset Browser; selected Sprite Renderer in the
Emitter Stack, created a Flow Material through the node's native picker,
and verified the matching native material preview in both the node and
Inspector. Searching "M_VfxFlow" returned the project material, not the
shader asset. Removing and reassigning it changed both views; preview
statistics showed one material-graph draw. Selecting the built-in smoke
texture changed the live effect and both thumbnail views; Undo restored
the fire texture and effect. Save and a fresh launch retained the material
and texture references. Tidy separated the measured renderer bounds and
retained the connection to the Render chain; the optional map was toggled
on/off in native Editor. The Inspector reflowed at a real 963x589 window,
and an outer corner drag grew it to 1118x653. Actual Play, Graph/Stack,
Graph Focus, preview maximize, search and the Profiler drawer worked.
These checks are native editor interactions, not synthetic screenshots.

The full responsive/minimap build passed 7,164 tests, zero failures, 320
skipped; 40 targeted tests passed, AEditor built and all five handoff
checks passed. Existing native material thumbnails are used; arbitrary
custom shader execution inside the thumbnail is not claimed. No Windows,
physical low-end GPU performance or packaged VFX regression was retested
for these editor-only changes. The example is a relative-path native
project; no simulation changes or remote repository writes were made.

Final compact-toolbar revision: fresh Linux Debug build, 40/40 focused
tests, full 7,164 passed/zero failed/320 skipped, AEditor and all five
handoff checks passed. A fresh native Editor launch at 963x589 showed
the complete Frame icon, map toggle, Tidy, Graph/Stack, preview and
stacked material Inspector without the prior clipped Frame label; actual
Frame and Play controls operated and the saved material was present.

## Drop & Play placement and instance-control audit
The existing ParticleEmitter3D inspector already supports the native
Particle System picker and dragging a valid asset into its VFX Asset
field. The scene preview and EngineCore runtime already reconcile
emitting, auto-play, seed, owner transform and one-shot lifetime. Keep
these mechanisms and the existing templates. Two workflow gaps remain:
the shared Asset Browser viewport/outliner placement dispatch expressly
excludes Particle System assets; authored per-placement parameter overrides
are not represented in ParticleEmitterComponent, although typed VfxWorld
setters and asset parameter definitions already exist.

Phase A: route a project-relative, validated Particle System envelope
through the existing centralized object creation/history transaction.
Initialize the new ParticleEmitter3D asset path and display name before
taking the creation snapshot, not a second edit that could leave an empty
emitter after Undo. Preserve the shared drop world position, selected
parent rules, editor preview, one-shot behavior, and scene-save metadata.
Reject an invalid asset/path before mutation. Expose the same operation
through the Asset Browser's native placement menu. Do not add a second
particle simulation or templates.

Phase B: expose only the asset's declared user parameters at each authored
ParticleEmitter3D placement. Use the same typed ParticleUserParameter
representation (Float, Vector, Color+alpha, Bool, Int), a bounded
64-entry named override list on the authored component, and the existing
metadata-backed whole-component Undo/Redo and scene serialization
mechanism. Missing fields in old documents inherit the asset defaults.
Reject duplicate names, non-finite data, malformed types and out-of-range
integer overrides; stale names or mismatched types do not bind. A changed
asset path clears the old placement's overrides in the same edit
transaction. The Inspector presents the declared types and reset-to-default
controls, not text paths or hardcoded parameter labels.

Use separate per-VfxWorld-slot authored overrides and existing imperative
script overrides (script wins if both target the same parameter). Apply
validated initial values before Initialize's existing warm-up Reset,
not via another warm-up or late setter, including on hot reload. Changed
authored settings recompute parameter storage without restarting a live
instance, disturbing other placements or changing the shared asset.
Existing particles that have already baked birth values retain them;
subsequent births and live parameter operations use the new settings.
Do not rearm a completed one-shot on property edits. The same path serves
scene preview and game runtime. Existing GPU admission decides residency;
parameter-bound emitters may legitimately use the CPU fallback.

### Drop & Play verification
- Linux Debug full suite: 7,169 passed, 320 skipped, zero failures.
  Focused: 74 passed, including placement/history, typed serialization,
  runtime/world layer precedence, pre-warm application and editor preview.
  AEditor build and all five project checks succeeded.
- Actual Level Editor: manually dragged existing fire and smoke from Asset
  Table, used native Undo/Redo, created a Fire-based asset with a Float
  parameter bound to Spawn Rate, placed two instances, changed one from
  80 to 12 and confirmed the other retained 80. Both saved in the scene.
  Created Astral Rupture through the template menu and dropped it into
  that level. Recorded 17 seconds of uninterrupted actual Play in each of
  Forward+ and Compatibility with the same saved scene, concurrent fire,
  smoke, skill effects and moving physics prop. Both recordings show the
  expected effect phases and a continuing fire/smoke loop after the cast.
- Actual Entity Editor: dragged the parameter-bound asset onto a child
  component, changed its value to 30, saved, closed and reopened the
  entity; the same asset, child relationship and value persisted. A second
  viewport drop created a correctly typed Smoke emitter. Native
  screenshots and recordings accompany the test project.
- Limits: this is a Linux software-rendered OpenGL validation at 1280x720
  with nominal 15 fps screen capture, not a GPU/physical low-end benchmark
  or Windows/Vulkan/package validation. The parameter-bound asset is CPU
  admitted; its typed runtime overrides are verified independently.
  Entity Inspector persistence is verified; no claim that every entity
  preview mode or every parameter type was visually tested. No PoseDrive
  code was changed by this audit; full suite passed, but no separate
  simultaneous locomotion/VFX pacing comparison was performed.

### Release integration
The tested cumulative revision was preserved before merging the current upstream
master. Four overlapping conflict sites were resolved without replacing the
upstream asset-format or animation changes: use the upstream simulation-clock
timer test (including its pause/resume assertions); retain both editor
presentation and plugin includes; retain both external playback and stabilized
bone state types; gate desktop mouse movement before adding the independently
routed touch camera delta. Re-run the full Linux build and test gates on the
integrated tree before submission. A green local result alone is not remote CI.

### Canonical VFX asset picker
The merged asset registry and stock VFX editor create Particle System assets
with the canonical .afx extension. The Particle Emitter inspector previously
filtered those files out before checking their envelope kind. Add the
registry's canonical extension to the existing project's listing and
Load/Import filters, retain the old filter entries and the ParticleSystem
envelope validation. Test canonical and generic .asset envelopes, wrong-kind
and mismatched-suffix rejection. Do not change registry/cooker support for
retired extensions. Verify creation and selection through the actual editor.

Verification: the focused native picker regression passed. Full Linux Debug
suite passed 7,247 tests, 320 skipped, zero failures; AEditor and all five
project checks passed. In the actual Level Editor, created StockPickerFire
from the stock Fire template as .afx, selected it through the Inspector project
list and Load dialog (both also listed generic Particle System .asset files),
saved the level, closed/reopened the Editor and confirmed the selected asset
persisted. Forward+ Play showed continuing fire and the concurrent scene
effects in captures five seconds apart. Linux software OpenGL only; Windows,
native GPU timing and retired format migration were not visually verified.

### Android release gate: native window chrome isolation
The fork's Android arm64 Editor link caught desktop-only GLFW monitor/work
area and input-mode queries in the new native window resize implementation.
Android uses a single activity surface and logical editor pages; it must
never enter native OS window creation, resizing, or caption dragging. Compile
those three paths only for desktop; preserve Android floating-page resize
and touch dispatch, and keep the desktop geometry policy intact. The existing
Android arm64/x86_64 link and ELF-symbol gates remain mandatory; validate
desktop resize tests and the full Linux build/checks before submission.

Verification: compiled the real editor host translation unit with the Android
preprocessor selection using the local host compiler and GLES headers, then
compared undefined symbols before/after. All four offending desktop GLFW
references disappeared; the Android branch compiled without warnings.
This is a host-ABI symbol regression, not an Android NDK build. The five
focused resize/picker tests and all 7,247 Linux Debug tests passed (320
skipped, zero failures); AEditor and all five project checks passed.
In the actual Linux editor, dragged the main window corner from 1280x720
to 1112x649, opened the stock VFX asset in its secondary native window,
resized it from 1280x720 to 1080x625 and played the preview successfully.
Full arm64/x86_64 Android linking and device behavior remain to be verified.
