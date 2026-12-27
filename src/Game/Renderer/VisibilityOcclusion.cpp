#include "VisibilityOcclusion.h"

#include "../Collision/ColModel.h"
#include "../Core/Camera.h"
#include "../Core/Entity.h"
#include "../Core/PerfMonitor.h"
#include "../Core/Placeable.h"
#include "../ModelInfo/AtomicModelInfo.h"
#include "../ModelInfo/ModelInfo.h"

#include <rpworld.h>
#include <rwcore.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

// 64x64 cells cover the normalized 0..1 screen projection. A cell is only
// marked covered when a single opaque triangle completely contains all four
// of its corners, and stores the farthest depth of that triangle over the
// cell (using linear view-z interpolation, which overestimates perspective
// depth). That keeps every test conservative: a missing/partial cell is
// simply not occluded.
const int kCellW = 64;
const int kCellH = 64;
const int kMaxOccluderEntities = 32;
const int kMaxOccluderTriangles = 4000;
const int kMaxOccluderCells = 40000;
const int kMaxViewVerts = 4096;
const float kNearClip = 0.5f;
const float kDepthBiasBase = 0.75f;
const float kDepthBiasScale = 0.004f;

const float kInfinityDepth = 3.0e38f;

struct ViewPoint {
  float x, y, z;
};

struct OccluderCandidate {
  CEntity *pEntity;
  RpAtomic *pAtomic;
  RpGeometry *pGeometry;
  float score;
};

CVector g_viewMatrixRow0;
CVector g_viewMatrixRow1;
CVector g_viewMatrixRow2;
CVector g_viewMatrixPos;
float g_depth[kCellH * kCellW];
ViewPoint g_viewVerts[kMaxViewVerts];
CEntity *g_occluders[kMaxOccluderEntities];
int g_numOccluders;
bool g_built;
int g_cellBudget;
int g_toggle = -1;

inline ViewPoint ToView(const CVector &world) {
  ViewPoint v;
  v.x = g_viewMatrixRow0.x * world.x + g_viewMatrixRow0.y * world.y +
        g_viewMatrixRow0.z * world.z + g_viewMatrixPos.x;
  v.y = g_viewMatrixRow1.x * world.x + g_viewMatrixRow1.y * world.y +
        g_viewMatrixRow1.z * world.z + g_viewMatrixPos.y;
  v.z = g_viewMatrixRow2.x * world.x + g_viewMatrixRow2.y * world.y +
        g_viewMatrixRow2.z * world.z + g_viewMatrixPos.z;
  return v;
}

inline void StoreViewMatrix(const CMatrix &m) {
  g_viewMatrixRow0 = CVector(m.xx, m.xy, m.xz);
  g_viewMatrixRow1 = CVector(m.yx, m.yy, m.yz);
  g_viewMatrixRow2 = CVector(m.zx, m.zy, m.zz);
  g_viewMatrixPos = CVector(m.tx, m.ty, m.tz);
}

inline bool MaterialIsOpaque(const RpMaterial *pMaterial) {
  if (pMaterial == nullptr)
    return false;
  if (pMaterial->color.alpha != 255)
    return false;
  if (pMaterial->texture && pMaterial->texture->raster) {
    const RwInt32 format = RwRasterGetFormat(pMaterial->texture->raster) &
                           rwRASTERFORMATPIXELFORMATMASK;
    if (format == rwRASTERFORMAT1555 || format == rwRASTERFORMAT4444 ||
        format == rwRASTERFORMAT8888)
      return false;
  }
  return true;
}

bool IsOpaqueBuildingAtomic(CEntity *pEntity, RpAtomic **ppAtomic,
                            RpGeometry **ppGeometry) {
  if (pEntity == nullptr || !pEntity->GetIsTypeBuilding())
    return false;
  if (pEntity->m_nFlags.bDistanceFade)
    return false;
  const int32 modelIndex = pEntity->GetModelIndex();
  if (modelIndex < 0)
    return false;
  CBaseModelInfo *pModelInfo = CModelInfo::GetModelInfo(modelIndex);
  if (pModelInfo == nullptr || pModelInfo->GetAlpha() != MI_ALPHA_OPAQUE ||
      pModelInfo->GetDontWriteZBuffer())
    return false;
  CAtomicModelInfo *pAtomicInfo = pModelInfo->AsAtomicModelInfoPtr();
  if (pAtomicInfo == nullptr || pAtomicInfo->GetWetRoadReflection())
    return false;

  RwObject *pRwObject = pEntity->GetRwObject();
  if (pRwObject == nullptr || RwObjectGetType(pRwObject) != rpATOMIC)
    return false;
  RpAtomic *pAtomic = (RpAtomic *)pRwObject;
  RpGeometry *pGeometry = RpAtomicGetGeometry(pAtomic);
  if (pGeometry == nullptr || pGeometry->numVertices <= 0 ||
      pGeometry->mesh == nullptr || pGeometry->mesh->numMeshes == 0 ||
      pGeometry->morphTarget == nullptr ||
      pGeometry->morphTarget[0].verts == nullptr)
    return false;

  if (pGeometry->flags & rpGEOMETRYPRELIT) {
    const RwRGBA *pPreLit = pGeometry->preLitLum;
    if (pPreLit == nullptr)
      return false;
    for (RwInt32 i = 0; i < pGeometry->numVertices; i++) {
      if (pPreLit[i].alpha != 255)
        return false;
    }
  }

  const RpMeshHeader *pHeader = pGeometry->mesh;
  const RpMesh *pMesh = (const RpMesh *)(pHeader + 1);
  for (RwInt32 i = 0; i < pHeader->numMeshes; i++, pMesh++) {
    if (!MaterialIsOpaque(pMesh->material))
      return false;
  }

  if (ppAtomic)
    *ppAtomic = pAtomic;
  if (ppGeometry)
    *ppGeometry = pGeometry;
  return true;
}

inline float Edge(float ax, float ay, float bx, float by, float px, float py) {
  return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

void RasterizeTriangle(const ViewPoint &va, const ViewPoint &vb,
                       const ViewPoint &vc) {
  if (va.z <= kNearClip || vb.z <= kNearClip || vc.z <= kNearClip)
    return;

  const float invA = 1.0f / va.z;
  const float invB = 1.0f / vb.z;
  const float invC = 1.0f / vc.z;
  const float ua = va.x * invA * kCellW;
  const float vay = va.y * invA * kCellH;
  const float ub = vb.x * invB * kCellW;
  const float vby = vb.y * invB * kCellH;
  const float uc = vc.x * invC * kCellW;
  const float vcy = vc.y * invC * kCellH;

  // D3D9 RenderWare CULLBACK is D3DCULL_CW; with the camera viewMatrix's
  // top-down screen y, front faces have negative signed area here.
  const float area = (ub - ua) * (vcy - vay) - (vby - vay) * (uc - ua);
  if (area >= 0.0f)
    return;

  float minU = ua, maxU = ua;
  float minV = vay, maxV = vay;
  if (ub < minU)
    minU = ub;
  if (ub > maxU)
    maxU = ub;
  if (uc < minU)
    minU = uc;
  if (uc > maxU)
    maxU = uc;
  if (vby < minV)
    minV = vby;
  if (vby > maxV)
    maxV = vby;
  if (vcy < minV)
    minV = vcy;
  if (vcy > maxV)
    maxV = vcy;

  if (maxU < 0.0f || maxV < 0.0f || minU >= (float)kCellW ||
      minV >= (float)kCellH)
    return;

  int x0 = (int)floorf(minU);
  int x1 = (int)floorf(maxU);
  int y0 = (int)floorf(minV);
  int y1 = (int)floorf(maxV);
  if (x0 < 0)
    x0 = 0;
  if (y0 < 0)
    y0 = 0;
  if (x1 >= kCellW)
    x1 = kCellW - 1;
  if (y1 >= kCellH)
    y1 = kCellH - 1;
  if (x1 < x0 || y1 < y0)
    return;

  const int cells = (x1 - x0 + 1) * (y1 - y0 + 1);
  if (cells > g_cellBudget) {
    g_cellBudget = 0;
    return;
  }
  g_cellBudget -= cells;

  const float invArea = 1.0f / area;
  for (int cy = y0; cy <= y1; cy++) {
    for (int cx = x0; cx <= x1; cx++) {
      const float px0 = (float)cx, px1 = (float)(cx + 1);
      const float py0 = (float)cy, py1 = (float)(cy + 1);
      const float e00 = Edge(ua, vay, ub, vby, px0, py0);
      const float e10 = Edge(ub, vby, uc, vcy, px0, py0);
      const float e20 = Edge(uc, vcy, ua, vay, px0, py0);
      if (e00 >= 0.0f || e10 >= 0.0f || e20 >= 0.0f)
        continue;
      const float e01 = Edge(ua, vay, ub, vby, px1, py0);
      const float e11 = Edge(ub, vby, uc, vcy, px1, py0);
      const float e21 = Edge(uc, vcy, ua, vay, px1, py0);
      if (e01 >= 0.0f || e11 >= 0.0f || e21 >= 0.0f)
        continue;
      const float e02 = Edge(ua, vay, ub, vby, px0, py1);
      const float e12 = Edge(ub, vby, uc, vcy, px0, py1);
      const float e22 = Edge(uc, vcy, ua, vay, px0, py1);
      if (e02 >= 0.0f || e12 >= 0.0f || e22 >= 0.0f)
        continue;
      const float e03 = Edge(ua, vay, ub, vby, px1, py1);
      const float e13 = Edge(ub, vby, uc, vcy, px1, py1);
      const float e23 = Edge(uc, vcy, ua, vay, px1, py1);
      if (e03 >= 0.0f || e13 >= 0.0f || e23 >= 0.0f)
        continue;

      const float a0 = e10 * invArea;
      const float b0 = e20 * invArea;
      const float c0 = e00 * invArea;
      const float z00 = a0 * va.z + b0 * vb.z + c0 * vc.z;
      const float z10 = (e11 * invArea) * va.z + (e21 * invArea) * vb.z +
                        (e01 * invArea) * vc.z;
      const float z01 = (e12 * invArea) * va.z + (e22 * invArea) * vb.z +
                        (e02 * invArea) * vc.z;
      const float z11 = (e13 * invArea) * va.z + (e23 * invArea) * vb.z +
                        (e03 * invArea) * vc.z;
      float depth = z00;
      if (z10 > depth)
        depth = z10;
      if (z01 > depth)
        depth = z01;
      if (z11 > depth)
        depth = z11;

      float &cell = g_depth[cy * kCellW + cx];
      if (depth < cell)
        cell = depth;
    }
  }
}

void RasterizeOccluder(RpAtomic *pAtomic, RpGeometry *pGeometry) {
  if (pGeometry->numVertices > kMaxViewVerts)
    return;
  const RwMatrix *ltm = RwFrameGetLTM(RpAtomicGetFrame(pAtomic));
  if (ltm == nullptr)
    return;

  const RwV3d *pVerts = pGeometry->morphTarget[0].verts;
  const int numVerts = pGeometry->numVertices;
  for (int i = 0; i < numVerts; i++) {
    RwV3d world;
    RwV3dTransformPoint(&world, &pVerts[i], ltm);
    g_viewVerts[i] = ToView(CVector(world.x, world.y, world.z));
  }

  const RpMeshHeader *pHeader = pGeometry->mesh;
  if (pHeader->flags & rpMESHHEADERUNINDEXED)
    return;
  const RwPrimitiveType primType = RpMeshHeaderGetPrimType(pHeader);
  if (primType != rwPRIMTYPETRILIST && primType != rwPRIMTYPETRISTRIP &&
      primType != rwPRIMTYPETRIFAN)
    return;

  const RpMesh *pMesh = (const RpMesh *)(pHeader + 1);
  for (int m = 0; m < pHeader->numMeshes && g_cellBudget > 0; m++, pMesh++) {
    const RxVertexIndex *pIndices = pMesh->indices;
    const RwUInt32 numIndices = pMesh->numIndices;
    if (pIndices == nullptr || numIndices < 3)
      continue;

    if (primType == rwPRIMTYPETRILIST) {
      for (RwUInt32 i = 0; i + 2 < numIndices && g_cellBudget > 0; i += 3) {
        const RwUInt32 a = pIndices[i], b = pIndices[i + 1],
                       c = pIndices[i + 2];
        if (a >= (RwUInt32)numVerts || b >= (RwUInt32)numVerts ||
            c >= (RwUInt32)numVerts)
          continue;
        RasterizeTriangle(g_viewVerts[a], g_viewVerts[b], g_viewVerts[c]);
      }
    } else if (primType == rwPRIMTYPETRISTRIP) {
      for (RwUInt32 i = 0; i + 2 < numIndices && g_cellBudget > 0; i++) {
        RwUInt32 a = pIndices[i], b = pIndices[i + 1], c = pIndices[i + 2];
        if (i & 1) {
          const RwUInt32 t = a;
          a = b;
          b = t;
        }
        if (a >= (RwUInt32)numVerts || b >= (RwUInt32)numVerts ||
            c >= (RwUInt32)numVerts)
          continue;
        RasterizeTriangle(g_viewVerts[a], g_viewVerts[b], g_viewVerts[c]);
      }
    } else {
      for (RwUInt32 i = 1; i + 1 < numIndices && g_cellBudget > 0; i++) {
        const RwUInt32 a = pIndices[0], b = pIndices[i], c = pIndices[i + 1];
        if (a >= (RwUInt32)numVerts || b >= (RwUInt32)numVerts ||
            c >= (RwUInt32)numVerts)
          continue;
        RasterizeTriangle(g_viewVerts[a], g_viewVerts[b], g_viewVerts[c]);
      }
    }
  }
}

bool IsSelectedOccluder(const CEntity *pEntity) {
  for (int i = 0; i < g_numOccluders; i++) {
    if (g_occluders[i] == pEntity)
      return true;
  }
  return false;
}

} // namespace

bool CVisibilityOcclusion::IsEnabled() {
  if (g_toggle < 0) {
    const char *value = getenv("GTASA_VIS_OCCLUSION");
    g_toggle =
        (value == nullptr || value[0] == '\0' || value[0] != '0') ? 1 : 0;
  }
  return g_toggle != 0;
}

void CVisibilityOcclusion::Build(CEntity **visibleEntities, int numEntities,
                                 bool bMainPass) {
  g_built = false;
  g_numOccluders = 0;
  if (!bMainPass || !IsEnabled() || visibleEntities == nullptr ||
      numEntities <= 0)
    return;

  StoreViewMatrix(TheCamera.GetViewMatrix());
  memset(g_depth, 0x7F, sizeof(g_depth)); // ~3.39e38 positive floats

  OccluderCandidate candidates[1024];
  int numCandidates = 0;
  const CVector &camPos = TheCamera.GetPosition();
  for (int i = 0; i < numEntities; i++) {
    CEntity *pEntity = visibleEntities[i];
    RpAtomic *pAtomic = nullptr;
    RpGeometry *pGeometry = nullptr;
    if (!IsOpaqueBuildingAtomic(pEntity, &pAtomic, &pGeometry))
      continue;
    const CBoundingBox &box =
        CModelInfo::GetBoundingBox(pEntity->GetModelIndex());
    const float radius = box.GetBoundRadius();
    const float dx = pEntity->GetPosition().x - camPos.x;
    const float dy = pEntity->GetPosition().y - camPos.y;
    const float dz = pEntity->GetPosition().z - camPos.z;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq > 110.0f * 110.0f && radius < 30.0f)
      continue;
    const float score = radius / sqrtf(distSq + 1.0f);
    if (numCandidates < 1024) {
      candidates[numCandidates].pEntity = pEntity;
      candidates[numCandidates].pAtomic = pAtomic;
      candidates[numCandidates].pGeometry = pGeometry;
      candidates[numCandidates].score = score;
      numCandidates++;
    }
  }

  // Simple insertion sort of the candidates by potential screen coverage
  // (radius / distance); the list is small (usually 100-300 buildings).
  for (int i = 1; i < numCandidates; i++) {
    OccluderCandidate c = candidates[i];
    int j = i - 1;
    while (j >= 0 && candidates[j].score < c.score) {
      candidates[j + 1] = candidates[j];
      j--;
    }
    candidates[j + 1] = c;
  }

  g_cellBudget = kMaxOccluderCells;
  int triangles = 0;
  for (int i = 0; i < numCandidates && g_numOccluders < kMaxOccluderEntities;
       i++) {
    OccluderCandidate &c = candidates[i];
    if (g_cellBudget <= 0)
      break;
    const int numTris = c.pGeometry->numTriangles;
    if (numTris <= 0 || triangles + numTris > kMaxOccluderTriangles)
      continue;
    g_occluders[g_numOccluders++] = c.pEntity;
    triangles += numTris;
    RasterizeOccluder(c.pAtomic, c.pGeometry);
  }

  g_built = true;
  PerfMonitorAddVisibilityOccluders(g_numOccluders, triangles);
}

bool CVisibilityOcclusion::CullEntity(CEntity *pEntity) {
  if (!g_built || pEntity == nullptr || IsSelectedOccluder(pEntity))
    return false;
  RpAtomic *pAtomic = nullptr;
  RpGeometry *pGeometry = nullptr;
  if (!IsOpaqueBuildingAtomic(pEntity, &pAtomic, &pGeometry))
    return false;
  PerfMonitorCountVisibilityTestedEntity();

  const int modelIndex = pEntity->GetModelIndex();
  const CBoundingBox &box = CModelInfo::GetBoundingBox(modelIndex);
  const CVector &boxMin = box.GetBoundBoxMin();
  const CVector &boxMax = box.GetBoundBoxMax();
  if (boxMax.x < boxMin.x || boxMax.y < boxMin.y || boxMax.z < boxMin.z)
    return false;

  float minU = 1.0e30f, maxU = -1.0e30f;
  float minV = 1.0e30f, maxV = -1.0e30f;
  float minZ = 1.0e30f;
  const float nearZ = kNearClip;
  for (int i = 0; i < 8; i++) {
    CVector corner((i & 1) ? boxMax.x : boxMin.x, (i & 2) ? boxMax.y : boxMin.y,
                   (i & 4) ? boxMax.z : boxMin.z);
    CVector world = pEntity->TransformIntoWorldSpace(corner);
    const ViewPoint v = ToView(world);
    if (v.z <= nearZ)
      return false;
    const float u = v.x / v.z * kCellW;
    const float vv = v.y / v.z * kCellH;
    if (u < minU)
      minU = u;
    if (u > maxU)
      maxU = u;
    if (vv < minV)
      minV = vv;
    if (vv > maxV)
      maxV = vv;
    if (v.z < minZ)
      minZ = v.z;
  }

  if (maxU < 0.0f || maxV < 0.0f || minU >= (float)kCellW ||
      minV >= (float)kCellH)
    return false;

  int x0 = (int)floorf(minU);
  int x1 = (int)floorf(maxU);
  int y0 = (int)floorf(minV);
  int y1 = (int)floorf(maxV);
  if (x0 < 0)
    x0 = 0;
  if (y0 < 0)
    y0 = 0;
  if (x1 >= kCellW)
    x1 = kCellW - 1;
  if (y1 >= kCellH)
    y1 = kCellH - 1;
  if (x1 < x0 || y1 < y0)
    return false;

  const float limit = minZ - (kDepthBiasBase + minZ * kDepthBiasScale);
  if (limit <= 0.0f)
    return false;

  for (int y = y0; y <= y1; y++) {
    const float *row = &g_depth[y * kCellW];
    for (int x = x0; x <= x1; x++) {
      if (!(row[x] < limit))
        return false;
    }
  }
  PerfMonitorCountVisibilityCulledEntity();
  return true;
}
