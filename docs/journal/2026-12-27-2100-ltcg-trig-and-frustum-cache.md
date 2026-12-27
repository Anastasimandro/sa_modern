# 2026-12-27: Heading trig cache, x64 LTCG and per-atomic mesh frustum cache

**Done:**

- `Placeable.cpp/.h`: `GetHeadingSinCos` caches `sinf`/`cosf` of simple
  transforms' headings by exact 32-bit heading value (256-entry direct-mapped
  table); `TransformPoint(s)`, `TransformVector(s)` and the entity box helper
  use it, returning the same bits for the same heading.
- `tools/windows.py`: x64 builds use MSVC `/GL` and link with `/LTCG` (with
  `/wd4702` for the unreachable-code warning LTCG's code generation reported
  on `streaming.cpp(505)`, which `/O2` did not); x86 is unchanged.
- `D3D9pipe.c/.h` + the three custom D3D9 pipelines: the six frustum planes'
  dot products with the atomic's axes (the expensive part of the per-mesh OBB
  test) are computed once per atomic in `_rwD3D9BuildMeshFrustumCache` and
  reused per mesh with the same expression order as `_rwD3D9MeshVisible`.
- `Renderer.cpp`: `SetupMapEntityVisibility` reuses the fade-in alpha already
  returned by `UpdateEntityFadeIn` instead of looking the fade-in state up a
  second time through `IsMapEntityOpaque`/`GetEntityFadeInAlpha`.

**Measured (laptop, 800x600 windowed, D3D9, new game):**

- `deep9` (edge hash + trig cache + x64 LTCG, 143 world samples, 2872 draws):
  weighted FPS 53.82, work 18.13 ms, process 1.96 ms (`proc_shadow_vol`
  0.37 ms, `proc_world` 0.79 ms), scene 12.06 ms (`construct_scan` 1.77 ms,
  `building_cb` 5.63 ms, `shadow_stencil` 0.31 ms). The earlier `deep8` had
  3053 draws and weighted FPS 51.03 / work 19.16 ms; the edge hash cut
  `proc_shadow_vol` from 0.42 to 0.37 ms (buildings 0.17 ms, vehicles 0.17 ms)
  and the combined CPU work dropped despite a different route.
- Non-deep `final3` (2999 draws, 125 samples): weighted FPS 52.57, work
  18.55 ms, process 1.87 ms, scene 11.77 ms; the earlier non-deep `final2`
  had only 2651 draws and weighted FPS 51.40 / work 18.92 ms, so the work
  went down while the scene carried about 13% more draws.
- Laptop restored after each run: `sa.ini` MD5
  `14F1962B7CED371AD187E7196AB14524`, game exe MD5
  `85E331357D1F9CEDFF1E670717C80EB7`.

**Next:**

- Test the per-atomic frustum cache and fade-in lookup change, then run a
  final 1366x768 sanity check and record the final A/B comparison.
