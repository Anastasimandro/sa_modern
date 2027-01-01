#pragma once

// experimental/more-performance: super-batching of static opaque building
// meshes on Direct3D 9. Fully opaque meshes (material alpha 255, no vertex
// alpha, no alpha texture format, no environment map) write depth and output
// alpha 1, so they can be reordered and merged by D3D state without changing
// the picture. Translucent meshes and special cases stay on the original
// per-entity path. GTASA_BUILDING_BATCH=0 disables the pass for A/B runs.

class CEntity;

class CBuildingBatch {
public:
  enum QueueResult {
    QUEUE_NONE = 0,
    QUEUE_FULL = 1,    // whole atomic batched: skip RenderOneNonRoad
    QUEUE_PARTIAL = 2, // opaque meshes batched: normal path draws the rest
  };

  static bool IsEnabled();
  static void BeginPass();
  static bool WantsEntity(const CEntity *pEntity);
  static int QueueEntity(CEntity *pEntity);
  static void EndEntity();
  static bool ShouldSkipMesh(const void *atomic, int meshIndex);
  static bool IsSkipActive();

  // Returns true when the queued entities were left undrawn on purpose. The
  // renderer must draw them, in order, through the original path, and then
  // call FinishFallback(). QUEUE_PARTIAL is included in the queued list.
  static bool Flush();
  static int PendingEntityCount();
  static CEntity *PendingEntity(int index);
  static void FinishFallback();
};
