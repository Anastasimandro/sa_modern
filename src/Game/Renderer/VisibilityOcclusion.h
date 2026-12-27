#pragma once

class CEntity;

// Experimental conservative software occlusion culling (experimental/
// more-performance). Builds a tiny CPU depth buffer from nearby, fully opaque
// static building geometry and rejects opaque building atomics whose whole
// projected box is behind it. It never changes simulation state; it only skips
// render calls for entities that cannot contribute pixels on the main view.
class CVisibilityOcclusion {
public:
  static bool IsEnabled();
  static void Build(CEntity **visibleEntities, int numEntities, bool bMainPass);
  static bool CullEntity(CEntity *pEntity);
};
