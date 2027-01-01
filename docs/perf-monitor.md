# Performance monitor and logs (`experimental/more-performance`)

Optional, off by default. When neither `GTASA_PERF_LOG` nor
`GTASA_PERF_OVERLAY` is set, `PerfMonitorEnabled` stays 0 and the hooks only
branch on it.

## Starting a run

From PowerShell, before starting the game:

```powershell
$env:GTASA_PERF_LOG = "$env:TEMP\sa_perf.jsonl"
$env:GTASA_PERF_LOG_FRAMES = "1"   # also writes sa_perf.jsonl.frames.csv
$env:GTASA_PERF_OVERLAY = "1"      # in-game panel (optional)
$env:GTASA_PERF_DEEP = "1"         # deep diagnostics (optional, slower)
& "C:\path\to\gta_sa.exe"
```

- `GTASA_PERF_LOG=<path>` writes one JSONL line per summary interval (default
  1000 ms, `GTASA_PERF_INTERVAL_MS` changes it) plus `start`, `event` and
  `summary` lines. `GTASA_PERF_LOG=1` picks `perf_YYYYMMDD_HHMMSS.jsonl` in
  the current folder.
- `GTASA_PERF_LOG_FRAMES=1` also writes `<log>.frames.csv`, one row per frame.
- `GTASA_PERF_OVERLAY=1` draws a panel in-game with FPS/frame times, phases,
  draw/state counters, render scale, memory and a rolling frame-time graph. It
  can be used with or without a log file.
- `GTASA_PERF_DEEP=1` enables the deep diagnostics: per-call D3D9 time
  (`deep.d3d_ms`), building draw/state/texture/geometry reuse stats
  (`deep.building`), and per-interval `deep.top_render_states`. It measures
  every wrapped D3D9 call with `rdtsc` and hashes the building meshes, so it
  adds CPU overhead; use it for diagnosis, not for headline FPS numbers.
- `PerfMonitorShutdown` runs at `rsTERMINATE` and writes the final partial
  interval and the overall `summary` line.

## What is measured

- Frame time: wall-clock time between consecutive frame starts (includes
  frame-limit wait, present and loading stalls), work time, wait time, average,
  min, max, p50, p95, p99, and per-second FPS.
- Phases: `process` (`CGame::Process`), `scene` (render-list construction
  through Render Scale end), `menu` (`drawMenu`), `hud` (`Render2dStuff` and
  after-fade 2D), `present` (`RwCameraEndUpdate` + `RsCameraShowRaster`) and
  `other`.
- D3D9 counters: draw calls, primitives, vertices, indices, Draw*UP calls;
  render/texture-stage/sampler sets, texture binds, vertex/pixel shader binds,
  shader constant uploads, transforms, stream sources, index buffers, vertex
  declarations, FVF sets, render-target/depth-stencil switches and clears.
  `culled_meshes` counts per-mesh frustum culls in the D3D9 world-sector/atomic
  renderers and `culled_entities` counts large entity boxes culled in
  `CEntity::GetIsOnScreen`; both are per-frame averages in each sample.
- Every sample line breaks draws down by category (`draw_categories`: `world`,
  `atomic`, `building`, `car`, `im2d`, `im3d`, `vs`, `alpha_edges`) and counts
  material uploads (`material_sets`, per frame). The `summary` line repeats the
  overall category averages and lists the twelve `D3DRENDERSTATETYPE` ids
  changed most often per frame (`top_render_states`, as `[id, per_frame]`
  pairs).
- Scene sub-phases (`scene_parts`, ms per frame): `prep` (render-list
  setup through mirror setup), with `construct` (`ConstructRenderList`) and
  `prerender` (`PreRender` + peds-after-pre-render + shadow update); `world`
  (Render Scale scene open through `RenderScene`), with `entities`
  (`CRenderer::RenderEverythingBarRoads`), `fading`
  (`CRenderer::RenderFadingInEntities`), `fade_ents`
  (`CVisibilityPlugins::RenderFadingEntities`), `alpha_edges`
  (`RenderAlphaEdges`), `roads` (`RenderRoads`), `water`
  (`CWaterLevel::RenderWater`), `shadows` (static/stored/stencil shadows) and
  `plants` (`CPlantMgr::Render`); `effects` (`RenderEffects`) with `postfx`
  (`CPostEffects::Render`). `scene_part_draws` attributes every draw to the
  innermost active part; `deep.scene_part_d3d_ms` attributes deep D3D call
  time the same way. Nested parts include their children's time, the attributes
  are exclusive. Newer runs also split shadow-volume building
  (`proc_shadow_vol` -> `proc_shadow_vol_bld` / `proc_shadow_vol_veh`),
  visibility (`get_on_screen`, `is_occluded`, `scan_setup`), process groups
  (`proc_streaming`, `proc_scripts`, `proc_population`, `proc_world`,
  `proc_camera`, `proc_shadow_vol`, `proc_fx`, `proc_water_pre`, `proc_pad`,
  `proc_pickups`, `proc_carctrl`), real-time shadows (`rt_shadow_cam`,
  `rt_shadow_post`), prerender steps (`pre_peds`, `pre_rt_shadow`),
  conservative visibility occlusion (`vis_build` for the 64x64 software depth
  grid, `vis_test` for per-entity occlusion tests) and opaque building
  superbatching (`batch_draw` for merged VB/IB rebuilds and batched draws).
- Context: resolution, render scale, renderer name on Windows, game state,
  menu/cutscene/area flags, player and camera positions, game clock
  (`clock` with `h`/`m`), weather type/rain/fog, working set and private memory
  (Windows/Linux). `draw.occluded_entities` counts entities rejected by
  `CEntity::IsEntityOccluded` (the manual occluder system), separately from
  `culled_entities` (the box frustum test in `GetIsOnScreen`). Newer runs also
  report the conservative software visibility pass: `vis_occluders` (building
  entities rasterized into the 64x64 depth grid), `vis_triangles` (their
  opaque triangles), `vis_tested` (building entities tested against it) and
  `vis_culled` (entities skipped because every covered cell was strictly
  behind a nearer occluder). `GTASA_VIS_OCCLUSION=0` disables the pass for
  A/B runs. Opaque building batching (D3D9, `GTASA_BUILDING_BATCH=0` disables
  it) reports `batch_meshes` (building/dummy/object meshes merged),
  `batch_draws` (merged chunks drawn), `batch_atomics` (whole atomics queued),
  `batch_runs` (contiguous opaque runs), `batch_rebuilt` (runs whose merged
  buffers changed this frame), `batch_fallback` (queued entities redrawn
  through the original path because the run could not be reused yet),
  `batch_kb` (vertex/index bytes uploaded),
  `batch_prims`/`batch_verts` (submitted by merged draws), and
  `batch_reject[16]` (per-frame reject counts: type, entity_flags,
  object_flags, tag, model_info, pipeline, geometry, matrix, local_light,
  cache, no_opaque, mixed, cache_prim, cache_mesh, cache_no_res, cache_lock).
- Deep diagnostics (`deep.building`, per-frame averages): building atomics
  entered, atomics with every mesh culled, meshes drawn, translucent meshes,
  unique textures, unique effective state buckets (texture + material colour +
  surface props + geometry flags + vertex alpha + DN/env-map pass; a hash, so
  collisions are negligible), and repeated atomics/draws whose geometry was
  already drawn this frame (instancing potential). `deep.d3d_ms` splits the
  measured time inside the actual D3D9 device calls by kind: `draw_indexed`,
  `draw`, `draw_up`, `texture`, `render_state`, `tex_stage`, `sampler`,
  `stream`, `indices`, `declaration`, `transform`, `shader`, `constants`,
  `material` and `lights`. Time outside those calls is engine/RenderWare work.
- `event` lines record game/menu/cutscene/area state changes and explicit
  markers from future optimizations.

## Deep report

`node tools/perf-deep-report.js <log.jsonl>` summarizes a deep run's world
samples: scene sub-phases, time inside each D3D9 call kind, building
atomics/meshes/textures/state buckets/repeated geometry, top render-state ids,
entity culling counts and context. Pass `--all` to include menu/loading samples.

## Dashboard

Open `tools/perf-dashboard.html` in a browser (works offline, no dependencies).
Drop a run's `.jsonl` and optionally its `.frames.csv` into Run A; drop a
second run into Run B to compare baseline and candidate. It shows summary cards
with deltas, a timeline for every sample metric, a frame-time histogram from
the optional CSV, the slowest frames, and events.

## Why the JSONL/CSV split

The JSONL is cheap to keep for long sessions (one line a second) and drives the
timeline and summary. The optional per-frame CSV is only needed when a run
needs exact frame percentiles, histograms or slow-frame inspection.
