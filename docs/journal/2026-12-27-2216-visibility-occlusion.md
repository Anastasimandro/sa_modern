# 2026-12-27: Conservative software visibility occlusion for buildings

**Done:**

- New `src/Game/Renderer/VisibilityOcclusion.{h,cpp}`: a 64x64 CPU depth grid
  covering the normalized screen. Only fully opaque static building atomics
  are rasterized as occluders (opaque material alpha 255, texture format not
  1555/4444/8888, prelit alpha 255, no `bDistanceFade`, no
  `GetDontWriteZBuffer`, not wet-road reflection, triangle list/strip/fan).
  A cell is marked covered only when all four cell corners lie strictly
  inside one front-facing triangle; the stored depth is the farthest corner
  depth using linear view-z interpolation (a conservative overestimate of
  perspective depth). Tests use the entity AABB's screen rectangle and cull
  only when every covered cell in it is strictly nearer than
  `minZ - (0.75 + 0.004 * minZ)`. A max-depth quadtree answers the rectangle
  test, and occluders are picked by screen-size score up to 32 entities /
  4000 triangles / 40000 cell budget. Mirror/reflection passes and
  `RenderFadingEntities` alpha objects are skipped/cull-aware as appropriate;
  culled buildings still call `CEntity::UpdateStreamingUsage()` so streaming
  bookkeeping is unchanged. `GTASA_VIS_OCCLUSION=0` disables the pass.
- Wired into `CRenderer::RenderEverythingBarRoads` (main visible loop) and
  `CVisibilityPlugins::RenderFadingEntities` for sorted building atomics;
  new PerfMonitor scene parts `vis_build` / `vis_test` and counters
  `vis_occluders`, `vis_triangles`, `vis_tested`, `vis_culled` (plus
  `perf-deep-report.js` output). Windows project files list the new source.

**Measured (laptop, 800x600 windowed, D3D9, deep diagnostics, new game):**

- Controlled same-view idle at the start position, same build, only
  `GTASA_VIS_OCCLUSION` changed (47.7 s on vs 21.3 s off):
  - On: 56.8 FPS, `work` 17.32 ms, `scene` 10.80 ms, 2410 draws/frame,
    `building_cb` 4.56 ms (D3D `draw_indexed` 2.89 ms), 124.4 buildings
    culled of 442.5 tested per frame, 3.8 occluders / ~2789 triangles
    rasterized, `vis_build` 0.48 ms, `vis_test` 0.62 ms, `fade_ents` 3.07 ms.
  - Off: 54.13 FPS, `work` 18.37 ms, `scene` 11.04 ms, 2931 draws/frame,
    `building_cb` 5.83 ms (D3D `draw_indexed` 3.58 ms), `fade_ents` 3.24 ms,
    no visibility work.
  - Net at this view: +2.67 FPS (+4.9 %), -1.05 ms work, -521 draws/frame
    (-17.8 %), -1.27 ms `building_cb`; the pass costs ~1.1 ms itself.
- Whole-run world samples (`perf-deep-report.js`): `vis2` (on) 56.02 FPS
  weighted, 17.61 ms work, 2314 draws, `building_cb` 4.47 ms (D3D 2.81 ms),
  74.9 culled/frame; `vis2off` (same build, `GTASA_VIS_OCCLUSION=0`) 54.36 FPS,
  17.94 ms work, 2878 draws, `building_cb` 5.57 ms (D3D 3.66 ms). The two
  routes diverged after the start (mouse-driven camera/position), so the
  idle-start A/B above is the fair comparison.
- `vis1` (first, unoptimized implementation) showed 1.1-1.3 ms `vis_build` and
  0.3-0.4 ms `vis_test`; the raster/query rework cut it to ~0.4-0.5 ms and
  ~0.6 ms with more entities tested (the sorted-fade loop shares `vis_test`).
- Laptop `sa.ini` and game install restored after testing: MD5
  `14F1962B7CED371AD187E7196AB14524` and
  `85E331357D1F9CEDFF1E670717C80EB7`; no PR opened, branch remains
  `experimental/more-performance` on the fork.

**Learned:**

- Occluders are conservative by construction (fully covered cells only,
  linear view-z overestimate, AABB screen rect, bias), so partial cover or
  thin geometry does not cull. The system only removes opaque building
  draws; vehicles, peds, foliage, roads and transparent effects are untouched.
- Buildings are culled only if every covered cell in their screen rect is
  strictly behind an occluder; streaming usage is preserved. A/B FPS is from
  one laptop run each and is sensitive to the exact view.
- The first implementation spent ~1.1-1.3 ms building the grid because it
  recomputed triangle setup per cell; the reworked edge-function rasterizer
  and max-depth quadtree cut it to ~0.4-0.5 ms.

**Decided:**

- Keep the pass opt-out (`GTASA_VIS_OCCLUSION=0`) for A/B runs and default on;
  skip the reflection pass and keep the alpha-entity list conservative.
- Do not open a pull request: all work remains on
  `experimental/more-performance` in the fork.

**Next:**

- The remaining CPU is still dominated by building draw calls (~3 ms D3D plus
  ~1.5-2 ms callback engine), `construct_scan` (~1.5-1.9 ms), `present`
  (~3.5-4 ms) and `proc_world` (~0.8 ms). Static opaque building
  superbatching/instancing is the next structural win.
