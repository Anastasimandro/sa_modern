#pragma once

#include <stdint.h>

/* Performance monitor and logger (experimental/more-performance).
   Enabled by GTASA_PERF_LOG=<file.jsonl> and/or GTASA_PERF_OVERLAY=1.
   When neither is set, PerfMonitorEnabled stays 0 and all hooks are cheap. */

enum PerfMonitorPhase {
  PERF_PHASE_PROCESS = 0,
  PERF_PHASE_SCENE,
  PERF_PHASE_MENU,
  PERF_PHASE_HUD,
  PERF_PHASE_PRESENT,
  PERF_PHASE_COUNT
};

enum PerfMonitorStateCounter {
  PERF_STATE_RENDER = 0,
  PERF_STATE_TEXTURE_STAGE,
  PERF_STATE_SAMPLER,
  PERF_STATE_TEXTURE,
  PERF_STATE_VERTEX_SHADER,
  PERF_STATE_PIXEL_SHADER,
  PERF_STATE_VS_CONST,
  PERF_STATE_PS_CONST,
  PERF_STATE_TRANSFORM,
  PERF_STATE_STREAM,
  PERF_STATE_INDICES,
  PERF_STATE_DECLARATION,
  PERF_STATE_FVF,
  PERF_STATE_RENDER_TARGET,
  PERF_STATE_DEPTH_STENCIL,
  PERF_STATE_CLEAR,
  PERF_STATE_COUNT
};

enum PerfMonitorDrawCategory {
  PERF_DRAW_WORLD = 0,
  PERF_DRAW_ATOMIC,
  PERF_DRAW_BUILDING,
  PERF_DRAW_CAR,
  PERF_DRAW_IM2D,
  PERF_DRAW_IM3D,
  PERF_DRAW_VS,
  PERF_DRAW_ALPHA_EDGES,
  PERF_DRAW_COUNT
};

enum PerfMonitorScenePart {
  PERF_SCENE_PART_PREP = 0,
  PERF_SCENE_PART_WORLD,
  PERF_SCENE_PART_ENTITIES,
  PERF_SCENE_PART_FADING,
  PERF_SCENE_PART_EFFECTS,
  PERF_SCENE_PART_POSTFX,
  PERF_SCENE_PART_CONSTRUCT_LIST,
  PERF_SCENE_PART_PRERENDER,
  PERF_SCENE_PART_FADING_ENTITIES,
  PERF_SCENE_PART_ALPHA_EDGES,
  PERF_SCENE_PART_ROADS,
  PERF_SCENE_PART_WATER,
  PERF_SCENE_PART_SHADOWS,
  PERF_SCENE_PART_PLANTS,
  PERF_SCENE_PART_SHADOW_UPDATE,
  PERF_SCENE_PART_SHADOW_STATIC,
  PERF_SCENE_PART_SHADOW_STORED,
  PERF_SCENE_PART_SHADOW_STENCIL,
  PERF_SCENE_PART_CONSTRUCT_OCCLUSION,
  PERF_SCENE_PART_CONSTRUCT_SCAN,
  PERF_SCENE_PART_CONSTRUCT_LODS,
  PERF_SCENE_PART_CONSTRUCT_STREAM,
  PERF_SCENE_PART_PRERENDER_LODS,
  PERF_SCENE_PART_PRERENDER_VISIBLE,
  PERF_SCENE_PART_BUILDING_CB,
  PERF_SCENE_PART_GET_ON_SCREEN,
  PERF_SCENE_PART_IS_OCCLUDED,
  PERF_SCENE_PART_SCAN_SETUP,
  PERF_SCENE_PART_PROCESS_STREAMING,
  PERF_SCENE_PART_PROCESS_SCRIPTS,
  PERF_SCENE_PART_PROCESS_POPULATION,
  PERF_SCENE_PART_PROCESS_WORLD,
  PERF_SCENE_PART_PROCESS_CAMERA,
  PERF_SCENE_PART_PRERENDER_PEDS,
  PERF_SCENE_PART_PRERENDER_RT_SHADOW,
  PERF_SCENE_PART_PROC_SHADOW_VOLUMES,
  PERF_SCENE_PART_PROC_BUILDING_UPDATE,
  PERF_SCENE_PART_PROC_FX,
  PERF_SCENE_PART_PROC_WATER_PRE,
  PERF_SCENE_PART_PROC_PAD,
  PERF_SCENE_PART_PROC_PICKUPS,
  PERF_SCENE_PART_PROC_CARCTRL,
  PERF_SCENE_PART_RT_SHADOW_CAM,
  PERF_SCENE_PART_RT_SHADOW_POST,
  PERF_SCENE_PART_PROC_SHADOW_VOL_BUILDING,
  PERF_SCENE_PART_PROC_SHADOW_VOL_VEHICLE,
  PERF_SCENE_PART_VIS_BUILD,
  PERF_SCENE_PART_VIS_TEST,
  PERF_SCENE_PART_BATCH_DRAW,
  PERF_SCENE_PART_CAR_SETUP,
  PERF_SCENE_PART_CAR_DRAW,
  PERF_SCENE_PART_CAR_AFTER,
  PERF_SCENE_PART_CAR_PIPE,
  PERF_SCENE_PART_FADE_CALL,
  PERF_SCENE_PART_FADE_ENTITY,
  PERF_SCENE_PART_FADE_FADE,
  PERF_SCENE_PART_FADE_LAST,
  PERF_SCENE_PART_FADE_ALPHA,
  PERF_SCENE_PART_FADE_OPAQUE_FIRST,
  PERF_SCENE_PART_NONROAD,
  PERF_SCENE_PART_COUNT
};

enum PerfMonitorD3DCall {
  PERF_D3D_DRAW_INDEXED = 0,
  PERF_D3D_DRAW,
  PERF_D3D_DRAW_UP,
  PERF_D3D_TEXTURE,
  PERF_D3D_RENDER_STATE,
  PERF_D3D_TEX_STAGE_STATE,
  PERF_D3D_SAMPLER_STATE,
  PERF_D3D_STREAM,
  PERF_D3D_INDICES,
  PERF_D3D_DECLARATION,
  PERF_D3D_TRANSFORM,
  PERF_D3D_SHADER,
  PERF_D3D_CONSTANTS,
  PERF_D3D_MATERIAL,
  PERF_D3D_LIGHTS,
  PERF_D3D_OTHER,
  PERF_D3D_COUNT
};

#ifdef __cplusplus
extern "C" {
#endif

extern int PerfMonitorEnabled;
extern int PerfMonitorDeepEnabled;

void PerfMonitorBeginFrame(int menu);
void PerfMonitorEndFrame(void);
void PerfMonitorBeginPhase(int phase);
void PerfMonitorEndPhase(int phase);
void PerfMonitorBeginScenePart(int part);
void PerfMonitorEndScenePart(int part);
void PerfMonitorRenderOverlay(void);
void PerfMonitorShutdown(void);

void PerfMonitorCountDraw(uint32_t primitives, uint32_t vertices,
                          uint32_t indices, int indexed, int up);
void PerfMonitorCountDrawKind(int category);
void PerfMonitorCountState(int kind);
void PerfMonitorCountRenderStateId(uint32_t state);
void PerfMonitorCountMaterialSet(void);
void PerfMonitorCountCulledMesh(void);
void PerfMonitorCountCulledEntity(void);
void PerfMonitorCountOccludedEntity(void);
void PerfMonitorAddVisibilityOccluders(int entities, int triangles);
void PerfMonitorCountVisibilityTestedEntity(void);
void PerfMonitorCountVisibilityCulledEntity(void);
void PerfMonitorAddBuildingBatch(int meshes, int draws, int rebuilt,
                                 uint64_t bytes, uint64_t primitives,
                                 uint64_t vertices);
void PerfMonitorCountBatchReject(int reason);
void PerfMonitorCountBatchAtomic(void);
void PerfMonitorSetRenderer(const char *name);
void PerfMonitorEvent(const char *name);

/* Deep diagnostics (GTASA_PERF_DEEP=1): per-call D3D9 time and building
   texture/material/geometry reuse. The macros branch on the disabled flag so
   normal runs pay almost nothing. */
void PerfMonitorDeepD3DBegin(int kind);
void PerfMonitorDeepD3DEnd(int kind);
void PerfMonitorDeepRecordBuildingAtomic(const void *geometry, int drawnMeshes);
void PerfMonitorDeepRecordBuildingMesh(const void *texture, uint64_t stateHash,
                                       int translucent);

#define PERF_D3D_BEGIN(kind)                                                   \
  do {                                                                         \
    if (PerfMonitorDeepEnabled) {                                              \
      PerfMonitorDeepD3DBegin(kind);                                           \
    }                                                                          \
  } while (0)
#define PERF_D3D_END(kind)                                                     \
  do {                                                                         \
    if (PerfMonitorDeepEnabled) {                                              \
      PerfMonitorDeepD3DEnd(kind);                                             \
    }                                                                          \
  } while (0)

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
class PerfScenePartScope {
  int part_;
  bool active_;

public:
  explicit PerfScenePartScope(int part)
      : part_(part), active_(PerfMonitorEnabled != 0) {
    if (active_)
      PerfMonitorBeginScenePart(part_);
  }
  ~PerfScenePartScope() {
    if (active_)
      PerfMonitorEndScenePart(part_);
  }
};
#endif
