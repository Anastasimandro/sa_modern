# 2026-12-27: Per-atomic frustum cache and final micro-optimizations

**Done:**

- `D3D9pipe.c/.h` + the three D3D9 custom pipelines: per-atomic mesh
  frustum cache (`_rwD3D9BuildMeshFrustumCache` /
  `_rwD3D9MeshVisibleCached`) hoists the six frustum planes' dot products with
  the atomic's axes out of the per-mesh loop while keeping the same
  expression order and culling result.
- `Renderer.cpp`: `SetupMapEntityVisibility` reuses `UpdateEntityFadeIn`'s
  returned alpha instead of looking the fade-in state up again through
  `IsMapEntityOpaque`/`GetEntityFadeInAlpha`.
- `tools/windows.py` x64 LTCG build (after `/wd4702` for the link-time
  unreachable-code warning) and the exact heading sin/cos cache in
  `Placeable.cpp` (already described in the previous journal entry) are in
  the final build.

**Measured (laptop, 800x600 windowed, D3D9, deep diagnostics, new game):**

- `deep10` (final build, 3013 draws/frame, 124 world samples): weighted FPS
  52.12, work 18.73 ms, process 1.98 ms, scene 12.53 ms. Compared with
  `deep8` (3053 draws, weighted FPS 51.03, work 19.16 ms, process 2.07 ms,
  scene 13.22 ms): `building_cb` 6.01 vs 6.16 ms, `construct_scan` 1.90 vs
  1.99 ms, `scan_setup` 1.26 vs 1.35 ms, `proc_shadow_vol` 0.36 vs 0.42 ms,
  `shadow_stencil` 0.31 vs 0.33 ms.
- Across this phase the largest CPU wins were: stencil shadow rendering from
  one cached vertex buffer (1.25 -> 0.30 ms), stencil shadow silhouette edge
  hash set (0.89 -> 0.36 ms for `proc_shadow_vol`), entity culling/box
  transform inlining and trig cache, x64 LTCG, and the small state/lookup
  savings. `present` and the D3D9 `DrawIndexedPrimitive` calls themselves
  (3.68 ms for ~2700 building draws) dominate the remainder.
- Laptop `sa.ini` and game install restored after every test: MD5
  `14F1962B7CED371AD187E7196AB14524` and
  `85E331357D1F9CEDFF1E670717C80EB7`; no PR opened, branch remains
  `experimental/more-performance` on the fork.

**Next (if continuing):**

- Building draw-call batching/instancing remains the largest untapped CPU
  cost (~3.7 ms in `DrawIndexedPrimitive` plus ~2 ms engine in the building
  callback, with 55 % repeated geometry and ~3 meshes per state bucket).
  It needs careful ordering (opaque vs translucent / z-fighting) to keep the
  game visually identical.
