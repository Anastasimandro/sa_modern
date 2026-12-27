# 2026-12-27: Entity-box transform inlining, shadow-volume breakdown and edge hash set

**Done:**

- `Entity.cpp`: `IsEntityBoxVisibleInCamera` now does the world and camera
  transforms inline, hoists the frustum normals and computes a simple
  transform's heading sin/cos once instead of per corner (the original called
  `TransformPoint`, which computes both on every call, eight times per
  entity). The arithmetic of every coordinate keeps the original expression
  order.
- `Renderer.cpp`: `NoteFarthestDrawn` no longer transforms all 8 box corners
  through `TransformIntoWorldSpace`; for a simple transform the highest corner
  is `boxMax.z + translate.z` and for a full matrix the same row expression is
  inlined.
- `StencilShadows.cpp`: added an exact cache of a stencil shadow volume keyed
  by the entity matrix, collision data, light direction and extrude, plus
  static scratch buffers instead of three `CMemoryMgr::Malloc(0x6000)`/`Free`
  pairs per frame, and new sub-timers `proc_shadow_vol_bld` /
  `proc_shadow_vol_veh`.
- `StencilShadows.cpp`: `AddStencilShadowEdge` now uses an open-addressed
  hash set (tombstoned deletes, swap-with-last removal) instead of scanning
  the whole edge array for every triangle edge; it preserves the exact edge
  array order the linear scan produced.

**Measured (laptop, 800x600 windowed, D3D9, deep diagnostics, new game):**

- `deep6` (after the Entity box inline): `get_on_screen` 0.45 -> 0.31 ms and
  `construct_scan` 1.92 -> 1.77 ms (vs `deep5`). `proc_shadow_vol` was 0.87 ms
  of the 2.43 ms process phase, split in `deep7` as 0.45 ms buildings + 0.43 ms
  vehicles.
- `deep7` (with the volume cache): the game clock advances every frame, so
  the light direction differs each frame and the exact cache mostly misses;
  total `proc_shadow_vol` stayed ~0.89 ms (though `deep7` had ~8% more draws
  than `deep6`). The cache remains only as an exact fast path for repeated
  identical light/transform states.
- `deep7` laptop state restored afterwards: `sa.ini` MD5
  `14F1962B7CED371AD187E7196AB14524`, game exe MD5
  `85E331357D1F9CEDFF1E670717C80EB7`.

**Next:**

- Test the edge hash set on the next build; if the volume builders still cost
  most of `proc_shadow_vol`, profile their remaining inner loops (ray casts,
  matrix invert, point transforms). Then revisit LTCG and the remaining
  building draw/state work.
