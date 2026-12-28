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

#include <algorithm>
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
// Max-depth quadtree over g_depth, levels 1 (2x2 cells) .. 6 (64x64 cells).
float g_quad[7][kCellW * kCellH];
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

// Cheap test used for both occluders and occludees. Opacity of the occludee's
// own materials is irrelevant: if every fragment fails depth against a nearer
// opaque occluder, the entity contributes no pixels.
bool IsBuildingAtomicForCull(CEntity *pEntity, bool bAsOccluder,
                             RpAtomic **ppAtomic, RpGeometry **ppGeometry,
                             int32 *pModelIndex = nullptr) {
  if (pEntity == nullptr || !pEntity->GetIsTypeBuilding())
    return false;
  if (pEntity->m_nFlags.bHasRoadsignText)
    return false;
  if (bAsOccluder && pEntity->m_nFlags.bDistanceFade)
    return false;
  const int32 modelIndex = pEntity->GetModelIndex();
  if (modelIndex < 0)
    return false;
  if (pModelIndex)
    *pModelIndex = modelIndex;
  CBaseModelInfo *pModelInfo = CModelInfo::GetModelInfo(modelIndex);
  if (pModelInfo == nullptr || pModelInfo->GetDontWriteZBuffer())
    return false;
  if (bAsOccluder && pModelInfo->GetAlpha() != MI_ALPHA_OPAQUE)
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

  if (ppAtomic)
    *ppAtomic = pAtomic;
  if (ppGeometry)
    *ppGeometry = pGeometry;
  return true;
}

int CountOpaqueTriangles(const RpGeometry *pGeometry) {
  const RpMeshHeader *pHeader = pGeometry->mesh;
  if (pHeader->flags & rpMESHHEADERUNINDEXED)
    return 0;
  const RwPrimitiveType primType = RpMeshHeaderGetPrimType(pHeader);
  if (primType != rwPRIMTYPETRILIST && primType != rwPRIMTYPETRISTRIP &&
      primType != rwPRIMTYPETRIFAN)
    return 0;
  const RpMesh *pMesh = (const RpMesh *)(pHeader + 1);
  int triangles = 0;
  for (int i = 0; i < pHeader->numMeshes; i++, pMesh++) {
    if (!MaterialIsOpaque(pMesh->material) || pMesh->indices == nullptr ||
        pMesh->numIndices < 3)
      continue;
    if (primType == rwPRIMTYPETRILIST) {
      triangles += (int)(pMesh->numIndices / 3);
    } else {
      triangles += (int)(pMesh->numIndices - 2);
    }
  }
  return triangles;
}

bool GeometryHasOpaquePreLit(const RpGeometry *pGeometry) {
  if (!(pGeometry->flags & rpGEOMETRYPRELIT))
    return true;
  const RwRGBA *pPreLit = pGeometry->preLitLum;
  if (pPreLit == nullptr)
    return false;
  for (RwInt32 i = 0; i < pGeometry->numVertices; i++) {
    if (pPreLit[i].alpha != 255)
      return false;
  }
  return true;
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

  // Linear edge functions e0 = edge(A,B,P), e1 = edge(B,C,P),
  // e2 = edge(C,A,P); inside has all three < 0. The affine depth numerator is
  // za*e1 + zb*e2 + zc*e0 over area.
  const float a0 = -(vby - vay), b0 = ub - ua,
              c0 = (vby - vay) * ua - (ub - ua) * vay;
  const float a1 = -(vcy - vby), b1 = uc - ub,
              c1 = (vcy - vby) * ub - (uc - ub) * vby;
  const float a2 = -(vay - vcy), b2 = ua - uc,
              c2 = (vay - vcy) * uc - (ua - uc) * vcy;
  const float pa0 = a0 > 0.0f ? a0 : 0.0f;
  const float pb0 = b0 > 0.0f ? b0 : 0.0f;
  const float pa1 = a1 > 0.0f ? a1 : 0.0f;
  const float pb1 = b1 > 0.0f ? b1 : 0.0f;
  const float pa2 = a2 > 0.0f ? a2 : 0.0f;
  const float pb2 = b2 > 0.0f ? b2 : 0.0f;

  float e0 = a0 * x0 + b0 * y0 + c0;
  float e1 = a1 * x0 + b1 * y0 + c1;
  float e2 = a2 * x0 + b2 * y0 + c2;
  const float invArea = 1.0f / area;
  float z = (va.z * e1 + vb.z * e2 + vc.z * e0) * invArea;
  const float dzdx = (va.z * a1 + vb.z * a2 + vc.z * a0) * invArea;
  const float dzdy = (va.z * b1 + vb.z * b2 + vc.z * b0) * invArea;
  const float dzdxPos = dzdx > 0.0f ? dzdx : 0.0f;
  const float dzdyPos = dzdy > 0.0f ? dzdy : 0.0f;

  for (int y = y0; y <= y1; y++) {
    float row0 = e0, row1 = e1, row2 = e2;
    float rowZ = z;
    for (int x = x0; x <= x1; x++) {
      if (row0 + pa0 + pb0 < 0.0f && row1 + pa1 + pb1 < 0.0f &&
          row2 + pa2 + pb2 < 0.0f) {
        const float cellDepth = rowZ + dzdxPos + dzdyPos;
        float &cell = g_depth[y * kCellW + x];
        if (cellDepth < cell)
          cell = cellDepth;
      }
      row0 += a0;
      row1 += a1;
      row2 += a2;
      rowZ += dzdx;
    }
    e0 += b0;
    e1 += b1;
    e2 += b2;
    z += dzdy;
  }
}

bool RasterizeOccluder(RpAtomic *pAtomic, RpGeometry *pGeometry,
                       int *pRasterizedTriangles) {
  if (pGeometry->numVertices > kMaxViewVerts ||
      !GeometryHasOpaquePreLit(pGeometry))
    return false;
  const RwMatrix *ltm = RwFrameGetLTM(RpAtomicGetFrame(pAtomic));
  if (ltm == nullptr)
    return false;

  const RpMeshHeader *pHeader = pGeometry->mesh;
  if (pHeader->flags & rpMESHHEADERUNINDEXED)
    return false;
  const RwPrimitiveType primType = RpMeshHeaderGetPrimType(pHeader);
  if (primType != rwPRIMTYPETRILIST && primType != rwPRIMTYPETRISTRIP &&
      primType != rwPRIMTYPETRIFAN)
    return false;

  const RwV3d *pVerts = pGeometry->morphTarget[0].verts;
  const int numVerts = pGeometry->numVertices;
  for (int i = 0; i < numVerts; i++) {
    RwV3d world;
    RwV3dTransformPoint(&world, &pVerts[i], ltm);
    g_viewVerts[i] = ToView(CVector(world.x, world.y, world.z));
  }

  const RpMesh *pMesh = (const RpMesh *)(pHeader + 1);
  int triangles = 0;
  for (int m = 0; m < pHeader->numMeshes && g_cellBudget > 0; m++, pMesh++) {
    if (!MaterialIsOpaque(pMesh->material))
      continue;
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
        triangles++;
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
        triangles++;
      }
    } else {
      for (RwUInt32 i = 1; i + 1 < numIndices && g_cellBudget > 0; i++) {
        const RwUInt32 a = pIndices[0], b = pIndices[i], c = pIndices[i + 1];
        if (a >= (RwUInt32)numVerts || b >= (RwUInt32)numVerts ||
            c >= (RwUInt32)numVerts)
          continue;
        RasterizeTriangle(g_viewVerts[a], g_viewVerts[b], g_viewVerts[c]);
        triangles++;
      }
    }
  }
  if (pRasterizedTriangles)
    *pRasterizedTriangles = triangles;
  return true;
}

void BuildQuadTree() {
  for (int level = 1; level <= 6; level++) {
    const int stride = kCellW >> level;
    const int childStride = stride * 2;
    const float *prev = level == 1 ? g_depth : g_quad[level - 1];
    for (int y = 0; y < stride; y++) {
      for (int x = 0; x < stride; x++) {
        const int x0 = x * 2, y0 = y * 2;
        const float a = prev[y0 * childStride + x0];
        const float b = prev[y0 * childStride + x0 + 1];
        const float c = prev[(y0 + 1) * childStride + x0];
        const float d = prev[(y0 + 1) * childStride + x0 + 1];
        g_quad[level][y * stride + x] =
            (a > b ? (a > c ? (a > d ? a : d) : (c > d ? c : d))
                   : (b > c ? (b > d ? b : d) : (c > d ? c : d)));
      }
    }
  }
}

bool QuadRectLess(int level, int qx, int qy, int x0, int y0, int x1, int y1,
                  float limit) {
  const int size = 1 << level;
  const int bx0 = qx * size, by0 = qy * size;
  const int bx1 = bx0 + size - 1, by1 = by0 + size - 1;
  if (bx1 < x0 || by1 < y0 || bx0 > x1 || by0 > y1)
    return true;
  if (x0 <= bx0 && bx1 <= x1 && y0 <= by0 && by1 <= y1) {
    if (level == 0)
      return g_depth[by0 * kCellW + bx0] < limit;
    const int stride = kCellW >> level;
    return g_quad[level][qy * stride + qx] < limit;
  }
  if (level == 0)
    return g_depth[by0 * kCellW + bx0] < limit;
  return QuadRectLess(level - 1, qx * 2, qy * 2, x0, y0, x1, y1, limit) &&
         QuadRectLess(level - 1, qx * 2 + 1, qy * 2, x0, y0, x1, y1, limit) &&
         QuadRectLess(level - 1, qx * 2, qy * 2 + 1, x0, y0, x1, y1, limit) &&
         QuadRectLess(level - 1, qx * 2 + 1, qy * 2 + 1, x0, y0, x1, y1, limit);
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
    int32 modelIndex = -1;
    if (!IsBuildingAtomicForCull(pEntity, true, &pAtomic, &pGeometry,
                                 &modelIndex))
      continue;
    const CBoundingBox &box = CModelInfo::GetBoundingBox(modelIndex);
    const float radius = box.GetBoundRadius();
    const float dx = pEntity->GetPosition().x - camPos.x;
    const float dy = pEntity->GetPosition().y - camPos.y;
    const float dz = pEntity->GetPosition().z - camPos.z;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq > 110.0f * 110.0f && radius < 30.0f)
      continue;
    if (numCandidates < 1024) {
      candidates[numCandidates].pEntity = pEntity;
      candidates[numCandidates].pAtomic = pAtomic;
      candidates[numCandidates].pGeometry = pGeometry;
      candidates[numCandidates].score = radius / sqrtf(distSq + 1.0f);
      numCandidates++;
    }
  }

  std::sort(candidates, candidates + numCandidates,
            [](const OccluderCandidate &a, const OccluderCandidate &b) {
              return a.score > b.score;
            });

  g_cellBudget = kMaxOccluderCells;
  int trianglesBudgeted = 0;
  int trianglesRasterized = 0;
  for (int i = 0; i < numCandidates && g_numOccluders < kMaxOccluderEntities;
       i++) {
    OccluderCandidate &c = candidates[i];
    if (g_cellBudget <= 0)
      break;
    const int numTris = CountOpaqueTriangles(c.pGeometry);
    if (numTris <= 0 || trianglesBudgeted + numTris > kMaxOccluderTriangles)
      continue;
    int rasterized = 0;
    if (!RasterizeOccluder(c.pAtomic, c.pGeometry, &rasterized))
      continue;
    g_occluders[g_numOccluders++] = c.pEntity;
    trianglesBudgeted += numTris;
    trianglesRasterized += rasterized;
  }

  if (g_cellBudget < kMaxOccluderCells)
    BuildQuadTree();
  else
    memset(g_quad, 0x7F, sizeof(g_quad));
  g_built = true;
  PerfMonitorAddVisibilityOccluders(g_numOccluders, trianglesRasterized);
}

bool CVisibilityOcclusion::CullEntity(CEntity *pEntity) {
  if (!g_built || pEntity == nullptr || IsSelectedOccluder(pEntity))
    return false;
  RpAtomic *pAtomic = nullptr;
  RpGeometry *pGeometry = nullptr;
  int32 modelIndex = -1;
  if (!IsBuildingAtomicForCull(pEntity, false, &pAtomic, &pGeometry,
                               &modelIndex))
    return false;
  PerfMonitorCountVisibilityTestedEntity();
  const CBoundingBox &box = CModelInfo::GetBoundingBox(modelIndex);
  const CVector &boxMin = box.GetBoundBoxMin();
  const CVector &boxMax = box.GetBoundBoxMax();
  if (boxMax.x < boxMin.x || boxMax.y < boxMin.y || boxMax.z < boxMin.z)
    return false;

  const bool fullTransform = pEntity->m_pMat != nullptr;
  const CMatrix *pEntityMat = pEntity->m_pMat;
  float headingSin = 0.0f, headingCos = 0.0f;
  float translateX = 0.0f, translateY = 0.0f, translateZ = 0.0f;
  if (!fullTransform) {
    GetHeadingSinCos(pEntity->m_transform.GetHeading(), &headingSin,
                     &headingCos);
    translateX = pEntity->m_transform.GetTranslate().x;
    translateY = pEntity->m_transform.GetTranslate().y;
    translateZ = pEntity->m_transform.GetTranslate().z;
  }
  const float viewX = g_viewMatrixRow0.x;
  const float viewY = g_viewMatrixRow0.y;
  const float viewZ = g_viewMatrixRow0.z;
  const float viewPosX = g_viewMatrixPos.x;
  const float viewRow1X = g_viewMatrixRow1.x;
  const float viewRow1Y = g_viewMatrixRow1.y;
  const float viewRow1Z = g_viewMatrixRow1.z;
  const float viewPosY = g_viewMatrixPos.y;
  const float viewRow2X = g_viewMatrixRow2.x;
  const float viewRow2Y = g_viewMatrixRow2.y;
  const float viewRow2Z = g_viewMatrixRow2.z;
  const float viewPosZ = g_viewMatrixPos.z;

  float minU = 1.0e30f, maxU = -1.0e30f;
  float minV = 1.0e30f, maxV = -1.0e30f;
  float minZ = 1.0e30f;
  const float nearZ = kNearClip;
  for (int i = 0; i < 8; i++) {
    const float localX = (i & 1) ? boxMax.x : boxMin.x;
    const float localY = (i & 2) ? boxMax.y : boxMin.y;
    const float localZ = (i & 4) ? boxMax.z : boxMin.z;
    float worldX, worldY, worldZ;
    if (fullTransform) {
      worldX = pEntityMat->xx * localX + pEntityMat->xy * localY +
               pEntityMat->xz * localZ + pEntityMat->tx;
      worldY = pEntityMat->yx * localX + pEntityMat->yy * localY +
               pEntityMat->yz * localZ + pEntityMat->ty;
      worldZ = pEntityMat->zx * localX + pEntityMat->zy * localY +
               pEntityMat->zz * localZ + pEntityMat->tz;
    } else {
      worldX = headingCos * localX - headingSin * localY + translateX;
      worldY = headingSin * localX + headingCos * localY + translateY;
      worldZ = localZ + translateZ;
    }
    const float vx = viewX * worldX + viewY * worldY + viewZ * worldZ +
                     viewPosX;
    const float vy = viewRow1X * worldX + viewRow1Y * worldY +
                     viewRow1Z * worldZ + viewPosY;
    const float vz = viewRow2X * worldX + viewRow2Y * worldY +
                     viewRow2Z * worldZ + viewPosZ;
    if (vz <= nearZ)
      return false;
    const float u = vx / vz * kCellW;
    const float vv = vy / vz * kCellH;
    if (u < minU)
      minU = u;
    if (u > maxU)
      maxU = u;
    if (vv < minV)
      minV = vv;
    if (vv > maxV)
      maxV = vv;
    if (vz < minZ)
      minZ = vz;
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

  if (!QuadRectLess(6, 0, 0, x0, y0, x1, y1, limit))
    return false;
  PerfMonitorCountVisibilityCulledEntity();
  return true;
}
