# 2027-01-01: Building batch falls back instead of rebuilding churn

## Done

- `CBuildingBatch::Flush()` is now a boolean and delays a rebuild until the
  same changed run composition has been seen on two consecutive passes. On the
  first pass with a changed composition it returns `true` and leaves the queued
  entities for the renderer.
- The renderer draws those queued entities, in order, through
  `RenderOneNonRoad`, then calls `FinishFallback()`. This includes the partial
  entity of `QUEUE_PARTIAL`. The fallback clears the skip mask (`EndEntity`), so
  no mesh is dropped or drawn twice.
- A failed `RebuildRun` now takes the same fallback path instead of losing the
  queued geometry. Buffer lock/acquisition failures release the run's handles
  through `DropRunBuffers`; a failed composition is not recorded as built.
- Added a D3D9 device release callback in `rwcore.h` and `d3d9device.c`. It is
  called at the start of `D3D9DeviceReleaseVideoMemory`, before the driver
  releases its own default-pool resources, so the batch VB/IB handles are gone
  before `Reset`. The existing restore callback is left untouched.
- Added the `batch_fallback` performance counter (queued entities redrawn per
  frame through the original path) and documented it in `docs/perf-monitor.md`;
  `tools/perf-deep-report.js` prints it.

## Learned

- In the earlier gameplay log (`659e36df8`, 1912 samples), rebuilding and
  upload volume correlated with the worst frames, but batching was not always
  the whole cost: some 5–10 FPS frames had zero rebuilds and were dominated by
  present or game-processing stalls. The fallback is meant to remove the
  self-inflicted part, not to claim that batching caused every slow frame.
- The worst rebuild window included about 90 rebuilt runs and 7.6 MB uploaded
  in one frame; dense frames batched 2435 meshes into 2023 draws (only about
  412 draw calls saved) while spending 11–18 ms in `batch_draw`. That is the
  case where per-frame rebuilding can be net-negative.

## Decided

- Do not rebuild a changed run on its first observation; pay one pass of the
  original path to confirm the composition is stable, and cap the churn.
- Keep the fallback order identical to the renderer's original order, and treat
  `QUEUE_PARTIAL` as all-or-nothing for that entity.

## Next

- CI build and format check for this change.
- Real fullscreen A/B at 1366×768 with traffic and city movement, batch on
  versus `GTASA_BUILDING_BATCH=0`, using non-deep runs for FPS and deep runs
  only for attribution. Reevaluate `kPruneCycles = 4` with the same A/B.
- Test device reset (alt-tab) and interiors after the release callback change.

No visible change: the fallback draws the same entities through the original
render path in the same order; only the redundant buffer rebuild/upload is
avoided.
