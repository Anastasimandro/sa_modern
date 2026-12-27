# 2026-12-27: Stencil shadows from one cached vertex buffer; finer CPU diagnostics

**Done:**

- `StencilShadows.cpp`: on the D3D9 Windows path, `RenderStencilShadows` now
  builds all stencil-shadow volume triangles into one dynamic vertex buffer
  (position + diffuse colour, the same 0xFF000000 as `CRGBA(0, 0, 0, 255)`)
  once per frame and draws that same buffer in both stencil passes (front
  faces increment, back faces decrement), instead of expanding the volumes
  into Im3D vertices and uploading them twice. It reproduces the D3D9 Im3D
  submit node's state (identity world, lighting/normalise off, clipping on,
  stage 0 selecting diffuse, FVF XYZ|DIFFUSE, no shaders). Sets above 60000
  vertices and non-Windows ports fall back to the original chunked path.
- `occlusion.cpp`: `CEntity::IsEntityOccluded` returns before
  `GetBoundCentre` when there are no active occluders, and the occlusion
  corner path hoists the `CColModel` reference once.
- `Renderer.cpp`: `SetupEntityVisibility` and `SetupBigBuildingVisibility`
  reuse the camera distance already computed at entry when the entity has no
  LOD, instead of taking a second square root for the same position.
- Finer diagnostics (`PerfMonitor.h/.cpp`, `tools/perf-deep-report.js`):
  sub-parts for `get_on_screen`, `is_occluded`, `scan_setup`,
  `proc_streaming`, `proc_scripts`, `proc_population`, `proc_world`,
  `proc_camera`, `pre_peds` and `pre_rt_shadow` (RAII `PerfScenePartScope`).

**Measured (laptop GeForce 310M, 800x600 windowed, D3D9, new game, deep
diagnostics on, ~140 s world):**

- Shadow scene part: total `shadows` 1.42 ms -> 0.39 ms (previous deep log) and
  `shadow_stencil` 1.25 ms -> 0.29 ms, with stencil draws 33.4 -> 4.7 per frame
  and D3D call time inside it 0.036 -> 0.018 ms. About 0.96 ms/frame of CPU
  saved for the same triangles and pixels.
- The deep runs are different routes (deep4 saw ~6% more building meshes and
  ~11% more draw calls), so weighted FPS is not directly comparable; use the
  scene-part shares and the later non-deep A/B for headline FPS.
- Laptop `sa.ini` and game install were restored after the run (MD5
  `14F1962B7CED371AD187E7196AB14524` and
  `85E331357D1F9CEDFF1E670717C80EB7`).

**Next:**

- Read the new process/scan prerender sub-parts on the next deep run, then
  target the largest remaining CPU shares (construct scan, Process, sorted /
  fading entity engine overhead, and building draw/state batching).
