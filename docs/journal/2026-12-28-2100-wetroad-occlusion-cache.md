# 2026-12-28: Batch cache pruning epoch, occlusion box transforms, wet-road list

**Done:**

- `src/Game/Renderer/BuildingBatch.cpp`: split the cache-pruning epoch from
  the per-flush bucket stamp (`g_pruneStamp` vs `g_cycleStamp`). Before, the
  stamp advanced once per flushed run: with 60-80 runs a frame, 240 stamps
  were only about three frames, so old runs, buckets and atomic caches could be
  pruned while still in normal use. Pruning is now counted in `BeginPass`
  passes (about 120 frames with the mirror pass) and run/bucket/atomic
  `lastUsedCycle` fields use that epoch. Buckets still get a fresh stamp per
  flush so each run gathers only its own meshes.
- `src/Game/Renderer/VisibilityOcclusion.cpp`: `CullEntity` now transforms the
  bounding box directly with the entity matrix, or once-cached heading sin/cos
  for simple transforms, then applies the stored view matrix inline. The
  arithmetic order is the same as `CMatrix::operator*` / `TransformPoint` /
  `ToView` (so the conservative cell decision stays equivalent). It also takes
  the model index out of `IsBuildingAtomicForCull` instead of looking it up a
  second time.
- `src/Game/Core/Renderer.{h,cpp}`: `RenderRoads` draws from a small list of
  wet-road-reflection buildings filled by `AddEntityToRenderList` in visible
  list order instead of walking every visible entity twice a frame. Draw order
  and the skip of wet-road entities in `RenderEverythingBarRoads` are
  unchanged.
- Tried, measured and removed: batching opaque meshes of the sorted draw-last
  list (the entities in `RenderFadingEntities`) and allowing double-sided
  entities in the batch.
  - Most sorted draw-last entities with opaque meshes are wind-animated trees
    (`bHasPreRenderEffects` / `GetIsAnyTree`): `ModifyMatrixForTreeInWind`
    changes their matrices every frame, so the world-space atomic cache and
    every run containing one changes every frame. Measured `batch_rebuilt`
    ~120 runs/frame, ~1.1 MB uploaded/frame, `batch_draw` ~13-16 ms/frame and
    ~27-32 FPS (vs ~65 FPS without).
  - Excluding `bHasPreRenderEffects` avoided the rebuilds (`batch_rebuilt` 0 in
    steady samples) but left too few static sorted opaque candidates to offset
    the extra flush boundaries and state changes; cleaned up and reverted
    rather than keeping dead complexity.
  - The cull-mode support for double-sided batches (`cullNone` in the batch
    state key and per-bucket `CULLMODE`) and its diagnostic scene parts were
    removed with that experiment.

**Measured:**

- Deep perf runs, old laptop, 800x600 windowed, D3D9, uncapped, new game at
  Grove Street (`sa_perf_fade1_deep.jsonl` before these changes vs
  `sa_perf_opt1_deep.jsonl`):
  - `CullEntity`: 432 tests at 0.678 ms -> 452 tests at 0.643 ms; per tested
    building ~1.57 us -> ~1.42 us (~10% less for the occlusion-test part).
  - `scan_setup` 0.840 -> 0.827 ms; `prep` 2.127 -> 2.109 ms (small/noisy).
  - `roads` 0.624 -> 0.628 ms (unchanged; the road entities' rendering and
    nested callbacks dominate that part, so the visible-list removal is too
    small to isolate there).
  - Whole-frame `work` 15.73 -> 15.10 ms, `world` 9.386 -> 9.108 ms. These are
    not a controlled A/B: separate launches had different traffic (car draws
    84 -> 53) and clock/time progression, and the first build also had
    temporary car/fade instrumentation scopes that were removed, so most of
    this delta is not attributable to these changes. Treat it as "no
    regression, same picture, slightly less per-test occlusion work".
  - `batch_rebuilt` stayed at 0-2.5 runs/frame in the new run; the cache-prune
    fix removes the risk of evicting still-used runs when many runs are
    flushed per frame, but does not give a large gain at the quiet Grove view.
- Visual check screenshot at Grove Street matched the previous build
  (`opt1_world.png`), game ran normally and the test installation and `sa.ini`
  were restored (MD5 `14F1962B7CED371AD187E7196AB14524` and
  `85E331357D1F9CEDFF1E670717C80EB7`). No PR.

**Caveats:**

- The visible gains here are small; the large remaining CPU costs are drawing
  the ~1900 building draws/frame (batch + non-batched sorted/translucent
  entities), vehicle rendering, the visibility/construct scan and `present`.
- The wet-road list assumes `AddEntityToRenderList` is the only writer of
  `ms_aVisibleEntityPtrs` (it is in this tree); it keeps the same order and
  reset point as the original loop.
- Sorted draw-last trees cannot be merged with the current world-space batch
  cache while their wind matrices change every frame; batching them would need
  a different representation (e.g., per-entity local-space geometry with a
  GPU/world transform per entity or batched per-frame vertex updates for small
  trees), which was not implemented here.
