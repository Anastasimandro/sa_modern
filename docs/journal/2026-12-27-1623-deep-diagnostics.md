# 2026-12-27: Deep CPU diagnostics (scene parts, D3D call time, building reuse)

**Done:**

- `PerfMonitor.cpp/.h`: `GTASA_PERF_DEEP=1` deep mode with:
  - `scene_parts`: `prep` (with `construct`, `prerender`), `world` (with
    `entities`, `fading` -> `fade_ents` / `alpha_edges`, `roads`, `water`,
    `shadows`, `plants`), `effects` (with `postfx`).
  - `scene_part_draws`: every draw attributed to the innermost active scene
    part.
  - `deep.d3d_ms`: `rdtsc`-timed actual D3D9 device calls split into
    `draw_indexed`, `draw`, `draw_up`, `texture`, `render_state`,
    `tex_stage`, `sampler`, `stream`, `indices`, `declaration`, `transform`,
    `shader`, `constants`, `material`, `lights`.
  - `deep.scene_part_d3d_ms`: D3D call time attributed to the innermost scene
    part.
  - `deep.building`: building atomics, atomics culled, meshes, translucent
    meshes, unique textures, unique effective state buckets (texture +
    material colour + surface props + geometry flags + vertex alpha + DN/env
    map), repeated atomics and repeated draws (same geometry already drawn
    this frame).
  - `draw.occluded_entities` (COcclusion) separate from `culled_entities`
    (entity box frustum test).
  - Player/camera position, game clock and weather in every sample.
- `tools/perf-deep-report.js`: summarizes a deep JSONL's world samples,
  including `ms/frame`, own draws, D3D call time and remainder per scene part,
  ratios `meshes/atomic`, `meshes/bucket`, `meshes/texture`,
  `repeated_draws/meshes`, top render-state ids and culling counts.
- `docs/perf-monitor.md`, `tools/README.md`: deep mode and report documented.

**Learned (laptop GeForce 310M, 800x600 windowed, D3D9, new game, ~107 s of
open-world walking/spinning, 106 world samples / 5458 frames):**

- Frame work 19.09 ms: `process` 2.89, `scene` 12.29, `present` 3.09 ms
  (deep mode itself adds measurement overhead, so use this for shares, not
  headline FPS: weighted world FPS 51.0 with deep on).
- Scene breakdown (ms/frame):

  | part | total | own draws | D3D inside | remainder (engine/RW) |
  | --- | --- | --- | --- | --- |
  | prep (total) | 2.68 | 0 | 0 | 2.68 |
  | — construct (`ConstructRenderList`) | 1.71 | 0 | 0 | 1.71 |
  | — prerender (`PreRender` + peds + shadow update) | 0.97 | 24.6 | 0.09 | 0.88 |
  | world (total) | 9.33 | 26.1 | 0.08 | 9.25 |
  | — entities (`RenderEverythingBarRoads`) | 3.29 | 1324.4 | 1.67 | 1.62 |
  | — fading (`RenderFadingInEntities`) | 3.71 | 0 | 0 | 3.71 |
  | — — fade_ents (`RenderFadingEntities`) | 3.64 | 970.4 | 1.81 | 1.83 |
  | — — alpha_edges (`RenderAlphaEdges`) | 0.07 | 29.6 | 0.04 | 0.03 |
  | — roads (`RenderRoads`) | 0.46 | 144.7 | 0.25 | 0.22 |
  | — water | 0.08 | 1.7 | 0.01 | 0.07 |
  | — shadows (static/stored/stencil) | 1.42 | 39.0 | 0.04 | **1.37** |
  | — plants | 0.06 | 26.6 | 0.02 | 0.04 |
  | effects (total) | 0.26 | 6.7 | 0.03 | 0.23 |
  | — postfx | 0.05 | 1.2 | 0.01 | 0.04 |

- Actual D3D9 device calls total 4.07 ms/frame: `draw_indexed` 3.119 ms
  (76 %), `render_state` 0.204, `texture` 0.168, `transform` 0.156, `stream`
  0.129, `indices` 0.117, everything else < 0.06 ms. The draw call itself is
  only ~1.2 µs; most of the scene time is engine/RenderWare work (about 8 ms,
  part of it the deep-mode timers themselves).
- Building workload per frame: 720.2 atomics (9.7 fully culled), 2335.1
  meshes, 743.0 translucent meshes, 695.7 unique textures, 905.3 unique state
  buckets, and **438.8 repeated atomics / 1193.6 repeated draws** (51 % of
  building meshes use geometry already drawn that frame).
  Ratios: 3.24 meshes/atomic, 2.58 meshes/bucket, 3.36 meshes/texture.
  This gives a concrete upper bound: state batching could cut building draws
  from ~2335 to ~905, and repeated geometry offers instancing/batching for
  another big chunk (including translucent meshes needs care with order).
- Culling counters: 18.8 entity box, **124.3 occlusion**, 190.0 mesh culls per
  frame — COcclusion is much more active than the box test and now visible.
- Top render-state ids/frame: `D3DRS_AMBIENT` (139) 178, `CLIPPING` (136) 161,
  `CULLMODE` (22) 150, `AMBIENTMATERIALSOURCE`/`EMISSIVEMATERIALSOURCE`
  (147/148) 115/120, `ALPHAREF` (24) 110, `ALPHATESTENABLE`/`ALPHABLENDENABLE`
  (15/27) 109/107, `SPECULARENABLE` (29) 32, `ZWRITEENABLE` (14) 21.

**Decided / Next:**

- The earlier assumption that draw submission was the whole CPU cost was
  incomplete: actual D3D calls are ~4 ms, while engine/RenderWare work and
  specific phases (shadows 1.4 ms with 39 draws, ConstructRenderList 1.7 ms,
  PreRender 1.0 ms, sorted/fading entities 3.6 ms, world/entities 3.3 ms) are
  at least as important.
- Next optimization candidates, in order: (1) static/stored shadow generation
  (1.4 ms engine for almost no GPU work), (2) batching/instancing of building
  meshes (2335 meshes -> 905 state buckets, 51 % repeated geometry), (3)
  `ConstructRenderList`/`PreRender` and sorted-list entity overhead, (4)
  reduce remaining material/blend/cull state toggles.
- Deep mode adds measurable overhead around every wrapped D3D call and hashes
  building meshes; use non-deep runs for final FPS A/B and deep runs for shares.
- Laptop `sa.ini` (1366x768 fullscreen) and game install were restored after
  the test; no PR was opened (work stays on the fork branch).
