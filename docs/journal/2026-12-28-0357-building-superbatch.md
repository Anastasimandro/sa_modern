# 2026-12-28: Static opaque building superbatching (D3D9)

**Done:**

- New `src/Game/Renderer/BuildingBatch.{h,cpp}` (Windows/D3D9 only; a no-op
  stub compiles on the ports): merges static opaque building, dummy and object
  atomics into one vertex/index buffer per **run** of consecutive queued
  entities and draws them by material state. `GTASA_BUILDING_BATCH=0`
  disables it for A/B runs.
- Eligibility: custom building or day/night pipeline; opaque model alpha;
  atomic, single morph target, prelit, no D3D9 usage flags beyond
  `DYNAMICPRELIT`; no tag, jellyfish, roadsign, `bLightObject`, backface-off,
  distance fade, pickup, parented/scorched object, or wet-road reflection;
  local world-sector lights exclude the atomic (fallback to the original
  path); `MatrixNeedsNormalize` matches the D3D9 node test. Only fully opaque
  meshes (material alpha 255, no vertex alpha, no 1555/4444/8888 texture, no
  env-map pass) are batched. Mixed atomics are batched only when their opaque
  meshes form a leading prefix before every translucent mesh
  (`DrawTranslucentMeshesLast` usually makes this true); the prefix is queued
  and the remaining meshes draw through the original callback with an opaque
  skip mask, flushing the prefix first so the order is unchanged.
- Ordering: queued runs are flushed before every non-queued draw (and at the
  end of the main visible loop and LOD loop), so fully opaque alpha-1
  depth-writing draws only commute with each other; blended/translucent draws
  keep their exact place relative to them. Runs are flushed during the main
  loop and during the LOD loop, so LODs are batched too.
- Geometry: each atomic's world-space vertices are cached once (position,
  rotated normal, prelit colour, UV; matrix changes and DN prelit-colour locks
  invalidate/refresh it; normals are quantised to DEC3N first when the device
  uses DEC3N in the original declaration, matching the original GPU input).
  Indices are rebuilt from the geometry's CPU mesh data, matching
  `_rxD3D9Instance` rebasing and `_rwD3D9SortTriListIndices`; strips/fans are
  converted to triangle lists (degenerate triangles dropped, matching
  RenderWare's converter/cull winding). Vertices use a single 36-byte layout
  (position, normal, colour, UV); the vertex declaration omits normal or UV
  when the geometry lacks them, and all runs share one merged VB/IB with one
  `SetIndices`/stream/declaration bind per run. Run buffers are cached by the
  run's first queued entity pointer plus a state hash and mesh-ID list; only
  changed runs are re-uploaded (one VB/IB lock pair per run). Device changes
  drop cached GPU handles; unused caches are pruned.
- PerfMonitor: new `batch_draw` scene part and `batch_meshes`, `batch_draws`,
  `batch_prims`, `batch_verts`, `batch_atomics`, `batch_runs`,
  `batch_rebuilt`, `batch_kb`, `batch_reject[16]` counters; deep report
  prints them.

**Measured (old laptop, 800x600 windowed, D3D9, new game idle at Grove Street):**

- Uncapped (`VerticalSync=0`, `FrameLimit=0`, non-deep) A/B with the same
  branch and view; traffic/time differs slightly between runs:
  - `GTASA_BUILDING_BATCH=0` (earlier fresh run): 72-75 FPS, `work`
    13.0-13.5 ms, `scene` 9.4-10.2 ms, `building_cb` 4.0-4.4 ms, 2224-2395
    draws/frame.
  - Enabled (`a549613b5` build): 74-78 FPS at the stable samples, `work`
    12.55-13.2 ms, `scene` 9.53-9.9 ms, `building_cb` 2.35-2.45 ms,
    `batch_draw` 1.46-1.52 ms, 1904-1932 draws/frame, ~880 meshes merged into
    ~700 chunks, 60-70 runs, ~0.7 runs rebuilt/frame, ~100 KB uploaded/frame.
  - Net: roughly -20 % draw calls, -0.5 ms work (~4 %), +2-4 % uncapped FPS.
    With VSync on both configurations sit at the 60 FPS cap in this view; the
    gain is headroom/lower CPU work rather than >60 FPS.
- Deep run (`a549613b5` build, `GTASA_PERF_DEEP=1`): weighted 69.15 FPS,
  `batch_draw` 1.41 ms for 588 draws (D3D 0.927 ms, 1.58 us/draw) vs
  remaining `building_cb` 3.34 ms for 1303 draws (D3D 2.183 ms, 1.68 us/draw).
  Visibility occlusion averaged 106 buildings culled of 403 tested; meshes
  merged averaged 724-880 depending on view.
- Walking/driving test for 40 s: no crash or visible artifact; run rebuilds
  stayed low (~0-1 per frame), 67-89 uncapped FPS.
- Restored laptop `sa.ini` (MD5 `14F1962B7CED371AD187E7196AB14524`) and game
  install (`gta_sa.exe` MD5 `85E331357D1F9CEDFF1E670717C80EB7`). No PR.

**Learned:**

- Per-bucket VB/IB caches with per-run slot keys thrashed when traffic or
  occlusion changed run boundaries (10-60 bucket rebuilds/frame), and each
  bucket's own VB/IB forced a stream/index/declaration switch per bucket;
  device draw time was ~2x the original's per-draw time. Sharing one merged
  VB/IB per run and keying runs by their first queued entity pointer fixed
  both: `batch_draw` fell from ~2.6-3.7 ms to ~1.4-1.5 ms and D3D draw time
  per merged draw dropped to ~1.6 us.
- The first version copied `RwMatrix` as 48 flat bytes; RenderWare's matrix
  has flag/pad words between rows, so `pos` was never compared and every
  atomic re-transformed/re-uploaded every frame. Copying the whole struct
  fixed it.
- Triangle strips/fans were ~278 rejected atomics until the CPU index
  conversion was added; publishing them brought merged meshes from ~260 to
  ~880 and removed all geometry/cache rejects. The lower `primitives` counter
  is the discarded zero-area degenerate strip triangles (no pixels), not
  missing geometry; screenshots at the same view match the unbatched render.

**Caveats:**

- Windows D3D9 only; other platforms compile the no-op stub.
- Only fully opaque custom-building-pipeline atomics are batched. All-
  translucent atomics, translucent parts of mixed atomics, tags/roadsigns,
  sorted draw-last/fading entities and light-affected atomics stay on the
  original path.
- Exact equal-depth z-fighting between different state buckets could pick a
  different winner (buckets are ordered by first appearance; meshes inside a
  bucket keep their order). Opaque depth-writing geometry was observed
  identical in screenshots and during a short drive; a long visual regression
  pass in varied areas (interiors, mirrors, night/day transitions) is still
  worthwhile, as is testing device resets/alt-tab (cached run handles are
  dropped when the D3D device pointer changes).
- A/B runs are separate launches with traffic/time variation; uncapped FPS
  is noisy on the old laptop and VSync hides gains above 60 FPS.

**Next:**

- Further reduce remaining opaque batches' state changes (e.g. cache per-run
  material/surface state across buckets, reduce runs by considering safe
  opaque fallbacks), and consider batching opaque parts of the sorted/fade
  list with strict order flushing. Verify mirrors/device reset visually.
