#include "BuildingBatch.h"

#if defined(_WIN32)

#include "../../RenderWare/driver/d3d9/D3D9pipe.h"
#include "../../RenderWare/driver/d3d9/d3d9rendst.h"

extern "C" void _rwD3D9AtomicDefaultLightingCallback(void *object);
#include "../Control/tag.h"
#include "../Core/Entity.h"
#include "../Core/ModelIds.h"
#include "../Core/PerfMonitor.h"
#include "../ModelInfo/AtomicModelInfo.h"
#include "../ModelInfo/BaseModelInfo.h"
#include "../ModelInfo/ModelInfo.h"
#include "../Objects/Object.h"
#include "../Pipes/BuildingLightingPS2.h"
#include "../Pipes/MBR/CustomBuildingDNPipeline.h"
#include "../Pipes/MBR/CustomBuildingPipeline.h"
#include "../Pipes/MBR/CustomPipelinesCommon.h"
#include "../RwStuff/PipelinePlugin.h"

#include "../RwStuff/TexturePool.h"
#include <d3d9.h>

#include <math.h>
#include <rpworld.h>
#include <rwcore.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>

namespace {

const int kMaxSkipMeshes = 64;
const uint32 kMaxChunkVertices = 65535;
const uint32 kMaxCacheBytes = 64u * 1024u * 1024u;

struct MeshId {
  uint32 cacheId;
  uint32 version;
  uint16 meshIndex;
  uint16 pad;
};

struct StateKey {
  const void *texture;
  uint32 color;
  uint32 ambientBits;
  uint32 diffuseBits;
  uint32 specularBits;
  uint32 flags;
  uint32 numTexCoords;
  uint64_t slot;

  bool operator==(const StateKey &o) const {
    return texture == o.texture && color == o.color &&
           ambientBits == o.ambientBits && diffuseBits == o.diffuseBits &&
           specularBits == o.specularBits && flags == o.flags &&
           numTexCoords == o.numTexCoords && slot == o.slot;
  }
};

struct StateKeyHash {
  size_t operator()(const StateKey &k) const {
    uint64_t h = 1469598103934665603ULL;
    const uint64_t words[8] = {(uint64_t)(uintptr_t)k.texture,
                               k.color,
                               k.ambientBits,
                               k.diffuseBits,
                               k.specularBits,
                               k.flags,
                               k.numTexCoords,
                               k.slot};
    for (int i = 0; i < 8; i++) {
      h ^= words[i];
      h *= 1099511628211ULL;
    }
    return (size_t)h;
  }
};

struct AtomicCache {
  RpAtomic *atomic;
  RpGeometry *geometry;
  uint32 meshSerial;
  uint32 geomFlags;
  uint32 geomNumVerts;
  uint32 geomNumTris;
  uint32 meshHeaderSerial;
  uint8 numTexCoords;
  uint8 useDec3N;
  uint8 hasNormals;
  uint8 hasPrelit;
  uint8 anyOpaque;
  uint8 allOpaque;
  uint8 validMesh;
  uint8 unsupported;
  uint8 cacheReject;
  uint32 stride;
  uint16 offNormal;
  uint16 offPrelit;
  uint16 offTex;
  uint32 id;
  uint32 version;
  uint32 lastUsedCycle;
  uint32 prelitEpoch;
  RwMatrix matrix;
  std::vector<uint8> verts;
  std::vector<uint16> indices;
  std::vector<uint32> listStart;
  std::vector<uint32> listCount;
  std::vector<RxD3D9InstanceData> meshes;
  std::vector<uint8> opaque;
};

struct MeshRef {
  AtomicCache *cache;
  uint16 meshIndex;
};

struct DrawChunk {
  uint32 baseVertex;
  uint32 numVertices;
  uint32 startIndex;
  uint32 indexCount;
};

struct Bucket {
  StateKey key;
  RpMaterial *material;
  uint32 flags;
  uint32 stride;
  uint32 lastUsedCycle;
  uint32 touchedCycle;
  std::vector<MeshRef> refs;
  std::vector<MeshId> ids;
  std::vector<MeshId> builtIds;
  std::vector<DrawChunk> chunks;
  void *vb;
  uint32 vbOffset;
  uint32 vbCapBytes;
  uint32 vbCapVerts;
  void *ib;
  uint32 ibCapIndices;
};

struct DeclEntry {
  uint32 flags;
  uint32 numTexCoords;
  void *decl;
};

std::unordered_map<RpAtomic *, AtomicCache *> g_atomicCaches;
std::unordered_map<RpGeometry *, uint32> g_geomPrelitEpoch;
std::unordered_map<StateKey, Bucket *, StateKeyHash> g_buckets;
std::vector<Bucket *> g_frameBuckets;
std::vector<AtomicCache *> g_frameCaches;
std::vector<CEntity *> g_frameEntities;
std::vector<uint32> g_scratchChunkBase;
std::vector<uint32> g_scratchChunkStart;
DeclEntry g_decls[32];
int g_numDecls = 0;

RpAtomic *g_skipAtomic = nullptr;
uint64 g_skipMask = 0;
bool g_skipActive = false;
void *g_lastDevice = nullptr;
uint32 g_cycleStamp = 1;
uint64_t g_runKey = 0;
uint32 g_nextCacheId = 1;
uint64 g_cacheBytes = 0;
int g_toggle = -1;

inline bool FloatBitsEqual(float a, float b) {
  uint32 ua, ub;
  memcpy(&ua, &a, sizeof(ua));
  memcpy(&ub, &b, sizeof(ub));
  return ua == ub;
}

bool MatrixSame(const RwMatrix &a, const RwMatrix &b) {
  return FloatBitsEqual(a.right.x, b.right.x) &&
         FloatBitsEqual(a.right.y, b.right.y) &&
         FloatBitsEqual(a.right.z, b.right.z) &&
         FloatBitsEqual(a.up.x, b.up.x) && FloatBitsEqual(a.up.y, b.up.y) &&
         FloatBitsEqual(a.up.z, b.up.z) && FloatBitsEqual(a.at.x, b.at.x) &&
         FloatBitsEqual(a.at.y, b.at.y) && FloatBitsEqual(a.at.z, b.at.z) &&
         FloatBitsEqual(a.pos.x, b.pos.x) && FloatBitsEqual(a.pos.y, b.pos.y) &&
         FloatBitsEqual(a.pos.z, b.pos.z);
}

bool MatrixNeedsNormalize(const RwMatrix *m) {
  if (rwMatrixTestFlags(m, rwMATRIXTYPENORMAL | rwMATRIXINTERNALIDENTITY))
    return false;
  // Same test nodeD3D9AtomicAllInOne.c makes before setting
  // D3DRS_NORMALIZENORMALS, including its float-bit comparisons.
  const RwReal minScale = 0.9f;
  const RwReal maxScale = 1.1f;
  RwInt32 minBits, maxBits;
  memcpy(&minBits, &minScale, sizeof(minBits));
  memcpy(&maxBits, &maxScale, sizeof(maxBits));
  RwReal length = RwV3dDotProduct(&m->right, &m->right);
  RwInt32 bits;
  memcpy(&bits, &length, sizeof(bits));
  if (bits > maxBits || bits < minBits)
    return true;
  length = RwV3dDotProduct(&m->up, &m->up);
  memcpy(&bits, &length, sizeof(bits));
  if (bits > maxBits || bits < minBits)
    return true;
  length = RwV3dDotProduct(&m->at, &m->at);
  memcpy(&bits, &length, sizeof(bits));
  if (bits > maxBits || bits < minBits)
    return true;
  return false;
}

inline float QuantizeDec3N(float v) {
  int q = (int)RwFastRealToUInt32(v * 511.0f);
  q &= 0x3FF;
  if (q & 0x200)
    q -= 0x400;
  return (float)q * (1.0f / 511.0f);
}

bool AtomicHasLocalLight(RpAtomic *atomic) {
  const RwSphere *sphere = RpAtomicGetWorldBoundingSphere(atomic);
  if (sphere == nullptr)
    return true;
  RwLLLink *curSector =
      rwLinkListGetFirstLLLink(&atomic->llWorldSectorsInAtomic);
  RwLLLink *endSector =
      rwLinkListGetTerminator(&atomic->llWorldSectorsInAtomic);
  while (curSector != endSector) {
    RpTie *tie = rwLLLinkGetData(curSector, RpTie, lWorldSectorInAtomic);
    RpWorldSector *sector = tie->worldSector;
    if (sector != nullptr) {
      RwLLLink *curLight =
          rwLinkListGetFirstLLLink(&sector->lightsInWorldSector);
      RwLLLink *endLight =
          rwLinkListGetTerminator(&sector->lightsInWorldSector);
      while (curLight != endLight) {
        RpLightTie *lightTie =
            rwLLLinkGetData(curLight, RpLightTie, lightInWorldSector);
        RpLight *light = lightTie->light;
        if (light != nullptr && rwObjectTestFlags(light, rpLIGHTLIGHTATOMICS)) {
          const RwV3d *pos =
              RwMatrixGetPos(RwFrameGetLTM(RpLightGetFrame(light)));
          RwV3d d;
          RwV3dSub(&d, &sphere->center, pos);
          RwReal distSq = RwV3dDotProduct(&d, &d);
          RwReal radius = light->radius + sphere->radius;
          if (distSq < radius * radius)
            return true;
        }
        curLight = rwLLLinkGetNext(curLight);
      }
    }
    curSector = rwLLLinkGetNext(curSector);
  }
  return false;
}

void ComputeLayout(AtomicCache *ac, uint32 geomFlags, int numTexCoords) {
  uint32 stride = sizeof(RwV3d);
  ac->hasNormals = 0;
  ac->hasPrelit = 0;
  ac->offNormal = 0;
  ac->offPrelit = 0;
  if (geomFlags & rpGEOMETRYNORMALS) {
    ac->hasNormals = 1;
    ac->offNormal = (uint16)stride;
    stride += sizeof(RwV3d);
  }
  if (geomFlags & rpGEOMETRYPRELIT) {
    ac->hasPrelit = 1;
    ac->offPrelit = (uint16)stride;
    stride += sizeof(uint32);
  }
  ac->offTex = (uint16)stride;
  stride += (uint32)numTexCoords * sizeof(RwTexCoords);
  ac->stride = stride;
}

void BuildWorldVerts(AtomicCache *ac, RpGeometry *geometry,
                     const RwMatrix *ltm) {
  const int numVerts = geometry->numVertices;
  const uint32 flags = geometry->flags;
  const int numTexCoords = geometry->numTexCoordSets;
  ac->verts.resize((size_t)numVerts * ac->stride);
  const RwV3d *pos = geometry->morphTarget[0].verts;
  const RwV3d *nrm =
      (flags & rpGEOMETRYNORMALS) ? geometry->morphTarget[0].normals : nullptr;
  const RwRGBA *prelit =
      (flags & rpGEOMETRYPRELIT) ? geometry->preLitLum : nullptr;
  const int quantize = ac->useDec3N;
  for (int i = 0; i < numVerts; i++) {
    uint8 *dst = ac->verts.data() + (size_t)i * ac->stride;
    RwV3d worldPos;
    RwV3dTransformPoint(&worldPos, &pos[i], ltm);
    memcpy(dst, &worldPos, sizeof(worldPos));
    if (nrm != nullptr) {
      RwV3d n = nrm[i];
      if (quantize) {
        n.x = QuantizeDec3N(n.x);
        n.y = QuantizeDec3N(n.y);
        n.z = QuantizeDec3N(n.z);
      }
      RwV3d worldNormal;
      RwV3dTransformVector(&worldNormal, &n, ltm);
      memcpy(dst + ac->offNormal, &worldNormal, sizeof(worldNormal));
    }
    if (prelit != nullptr) {
      uint32 color = D3DCOLOR_ARGB(prelit[i].alpha, prelit[i].red,
                                   prelit[i].green, prelit[i].blue);
      memcpy(dst + ac->offPrelit, &color, sizeof(color));
    }
    for (int s = 0; s < numTexCoords; s++) {
      memcpy(dst + ac->offTex + (uint32)s * sizeof(RwTexCoords),
             &geometry->texCoords[s][i], sizeof(RwTexCoords));
    }
  }
}

void RefreshPrelit(AtomicCache *ac, RpGeometry *geometry) {
  if (!ac->hasPrelit || geometry->preLitLum == nullptr)
    return;
  const RwRGBA *prelit = geometry->preLitLum;
  for (int i = 0; i < geometry->numVertices; i++) {
    uint8 *dst = ac->verts.data() + (size_t)i * ac->stride + ac->offPrelit;
    uint32 color = D3DCOLOR_ARGB(prelit[i].alpha, prelit[i].red,
                                 prelit[i].green, prelit[i].blue);
    memcpy(dst, &color, sizeof(color));
  }
}

bool FillCacheFromResEntry(AtomicCache *ac, RpGeometry *geometry,
                           uint32 geomFlags, int numTexCoords,
                           uint32 useDec3N) {
  ac->cacheReject = 0;
  RpMeshHeader *meshHeader = geometry->mesh;
  if (meshHeader == nullptr || meshHeader->numMeshes == 0 ||
      meshHeader->numMeshes > kMaxSkipMeshes) {
    ac->cacheReject = 12;
    ac->unsupported = 1;
    return false;
  }
  RwResEntry *resEntry = geometry->repEntry;
  if (resEntry == nullptr) {
    ac->cacheReject = 14;
    return false;
  }
  RxD3D9ResEntryHeader *hdr = (RxD3D9ResEntryHeader *)(resEntry + 1);
  if (hdr->serialNumber != meshHeader->serialNum) {
    ac->cacheReject = 14;
    return false;
  }
  const RwUInt32 primType = hdr->primType;
  if (hdr->indexBuffer == nullptr ||
      (primType != D3DPT_TRIANGLELIST && primType != D3DPT_TRIANGLESTRIP &&
       primType != D3DPT_TRIANGLEFAN)) {
    ac->cacheReject = 12;
    ac->unsupported = 1;
    return false;
  }
  if (hdr->numMeshes != meshHeader->numMeshes ||
      hdr->numMeshes > kMaxSkipMeshes || hdr->totalNumIndex == 0 ||
      hdr->totalNumIndex > 1000000u) {
    ac->cacheReject = 12;
    ac->unsupported = 1;
    return false;
  }
  ac->meshes.resize(hdr->numMeshes);
  memcpy(ac->meshes.data(), (RxD3D9InstanceData *)(hdr + 1),
         sizeof(RxD3D9InstanceData) * hdr->numMeshes);
  ac->opaque.assign(hdr->numMeshes, 0);
  bool any = false;
  bool all = true;
  for (uint32 i = 0; i < hdr->numMeshes; i++) {
    RxD3D9InstanceData &mesh = ac->meshes[i];
    bool primOk;
    if (primType == D3DPT_TRIANGLELIST) {
      primOk = mesh.numIndex >= 3 && mesh.numIndex % 3 == 0 &&
               mesh.numPrimitives == mesh.numIndex / 3;
    } else {
      primOk = mesh.numIndex >= 3 && mesh.numPrimitives == mesh.numIndex - 2;
    }
    if (!primOk || mesh.numVertices == 0 ||
        mesh.numVertices > kMaxChunkVertices ||
        (uint64)mesh.minVert + mesh.numVertices >
            (uint32)geometry->numVertices ||
        (uint64)mesh.startIndex + mesh.numIndex > hdr->totalNumIndex) {
      ac->cacheReject = 13;
      ac->unsupported = 1;
      return false;
    }
    bool opaque = mesh.vertexShader == nullptr &&
                  !D3D9MeshMayHaveTranslucentTexels(&mesh);
    if (opaque) {
      RpMaterial *mat = mesh.material;
      if (mat == nullptr ||
          (CBMATFX_GET_PASS_CFG(mat) & CBMATFX_ENVMAP_PASS_BIT))
        opaque = false;
    }
    ac->opaque[i] = opaque ? 1 : 0;
    any |= opaque;
    all &= opaque;
  }
  const RpMesh *rpMeshes = (const RpMesh *)(meshHeader + 1);
  const RwPrimitiveType rpPrim = RpMeshHeaderGetPrimType(meshHeader);
  ac->indices.clear();
  if (primType == D3DPT_TRIANGLELIST) {
    ac->indices.reserve(hdr->totalNumIndex);
  } else {
    ac->indices.reserve((size_t)hdr->totalNumIndex * 2);
  }
  ac->listStart.resize(hdr->numMeshes);
  ac->listCount.resize(hdr->numMeshes);
  for (uint32 i = 0; i < hdr->numMeshes; i++) {
    const RxD3D9InstanceData &mesh = ac->meshes[i];
    const RpMesh &rpMesh = rpMeshes[i];
    if (rpMesh.indices == nullptr || rpMesh.numIndices < 3) {
      ac->cacheReject = 13;
      ac->unsupported = 1;
      return false;
    }
    const uint32 start = (uint32)ac->indices.size();
    const RxVertexIndex *src = rpMesh.indices;
    const uint32 n = rpMesh.numIndices;
    const uint32 minVert = mesh.minVert;
    bool sortRange = false;
    if (primType == D3DPT_TRIANGLELIST && rpPrim == rwPRIMTYPETRIANGLELIST) {
      for (uint32 k = 0; k < n; k++)
        ac->indices.push_back((uint16)(src[k] - minVert));
      sortRange = true;
    } else if (rpPrim == rwPRIMTYPETRISTRIP &&
               (primType == D3DPT_TRIANGLELIST ||
                primType == D3DPT_TRIANGLESTRIP)) {
      for (uint32 k = 0; k + 2 < n; k++) {
        const uint16 a = src[k], b = src[k + 1], c = src[k + 2];
        if (a == b || a == c || b == c)
          continue;
        if (k & 1) {
          ac->indices.push_back((uint16)(c - minVert));
          ac->indices.push_back((uint16)(b - minVert));
          ac->indices.push_back((uint16)(a - minVert));
        } else {
          ac->indices.push_back((uint16)(a - minVert));
          ac->indices.push_back((uint16)(b - minVert));
          ac->indices.push_back((uint16)(c - minVert));
        }
      }
      sortRange = primType == D3DPT_TRIANGLELIST;
    } else if (rpPrim == rwPRIMTYPETRIANGLEFAN &&
               primType == D3DPT_TRIANGLEFAN) {
      const uint16 a = src[0];
      for (uint32 k = 1; k + 1 < n; k++) {
        const uint16 b = src[k], c = src[k + 1];
        if (a == b || a == c || b == c)
          continue;
        ac->indices.push_back((uint16)(a - minVert));
        ac->indices.push_back((uint16)(b - minVert));
        ac->indices.push_back((uint16)(c - minVert));
      }
    } else {
      ac->cacheReject = 12;
      ac->unsupported = 1;
      return false;
    }
    const uint32 count = (uint32)ac->indices.size() - start;
    if (sortRange && count >= 3) {
      _rwD3D9SortTriListIndices(ac->indices.data() + start, count);
    }
    ac->listStart[i] = start;
    ac->listCount[i] = count;
  }
  ac->geomFlags = geomFlags;
  ac->geomNumVerts = (uint32)geometry->numVertices;
  ac->geomNumTris = (uint32)geometry->numTriangles;
  ac->numTexCoords = (uint8)numTexCoords;
  ac->useDec3N = (uint8)useDec3N;
  ac->meshSerial = meshHeader->serialNum;
  ac->meshHeaderSerial = hdr->serialNumber;
  ac->anyOpaque = any ? 1 : 0;
  ac->allOpaque = all ? 1 : 0;
  ComputeLayout(ac, geomFlags, numTexCoords);
  ac->validMesh = 1;
  ac->unsupported = 0;
  ac->cacheReject = 0;
  return true;
}

void ReleaseBucketBuffers(Bucket *b) {
  if (b->vb != nullptr) {
    RwD3D9DestroyVertexBuffer(b->stride, b->vbCapBytes, b->vb, b->vbOffset);
    b->vb = nullptr;
    b->vbOffset = 0;
    b->vbCapBytes = 0;
    b->vbCapVerts = 0;
  }
  if (b->ib != nullptr) {
    gtaD3D9IndexBufferDestroy((IDirect3DIndexBuffer9 *)b->ib);
    b->ib = nullptr;
    b->ibCapIndices = 0;
  }
  b->chunks.clear();
}

void ForgetBucketBuffers(Bucket *b) {
  // Device changed: RenderWare already released the old resources.
  b->vb = nullptr;
  b->vbOffset = 0;
  b->vbCapBytes = 0;
  b->vbCapVerts = 0;
  b->ib = nullptr;
  b->ibCapIndices = 0;
  b->chunks.clear();
  b->builtIds.clear();
}

void ClearDeviceStateOnChange() {
  for (int i = 0; i < g_numDecls; i++)
    g_decls[i].decl = nullptr;
  g_numDecls = 0;
  for (auto &it : g_buckets) {
    ForgetBucketBuffers(it.second);
  }
}

AtomicCache *GetAtomicCache(RpAtomic *atomic, RpGeometry *geometry,
                            const RwMatrix *ltm, uint32 geomFlags,
                            int numTexCoords, uint32 useDec3N, int *pReject) {
  AtomicCache *ac = nullptr;
  auto it = g_atomicCaches.find(atomic);
  if (it != g_atomicCaches.end())
    ac = it->second;
  if (ac == nullptr) {
    ac = new AtomicCache();
    memset(&ac->matrix, 0, sizeof(ac->matrix));
    ac->atomic = atomic;
    ac->geometry = nullptr;
    ac->meshSerial = 0;
    ac->geomFlags = 0;
    ac->geomNumVerts = 0;
    ac->geomNumTris = 0;
    ac->meshHeaderSerial = 0;
    ac->numTexCoords = 0;
    ac->useDec3N = 0;
    ac->hasNormals = 0;
    ac->hasPrelit = 0;
    ac->anyOpaque = 0;
    ac->allOpaque = 0;
    ac->validMesh = 0;
    ac->unsupported = 0;
    ac->cacheReject = 0;
    ac->stride = 0;
    ac->offNormal = 0;
    ac->offPrelit = 0;
    ac->offTex = 0;
    ac->id = g_nextCacheId++;
    ac->version = 1;
    ac->lastUsedCycle = g_cycleStamp;
    ac->prelitEpoch = 0;
    g_atomicCaches[atomic] = ac;
  }
  ac->lastUsedCycle = g_cycleStamp;
  ac->atomic = atomic;

  const uint32 meshSerial =
      geometry->mesh != nullptr ? geometry->mesh->serialNum : 0;
  const bool sameGeom =
      ac->geometry == geometry && ac->geomFlags == geomFlags &&
      ac->geomNumVerts == (uint32)geometry->numVertices &&
      ac->geomNumTris == (uint32)geometry->numTriangles &&
      ac->meshSerial == meshSerial && ac->numTexCoords == (uint8)numTexCoords &&
      ac->useDec3N == (uint8)useDec3N;
  if (!sameGeom) {
    ac->geometry = geometry;
    ac->validMesh = 0;
    ac->unsupported = 0;
    ac->cacheReject = 0;
    ac->anyOpaque = 0;
    ac->allOpaque = 0;
    ac->geomFlags = geomFlags;
    ac->geomNumVerts = (uint32)geometry->numVertices;
    ac->geomNumTris = (uint32)geometry->numTriangles;
    ac->meshSerial = meshSerial;
    ac->numTexCoords = (uint8)numTexCoords;
    ac->useDec3N = (uint8)useDec3N;
  } else if (ac->unsupported) {
    if (pReject != nullptr)
      *pReject = ac->cacheReject != 0 ? ac->cacheReject : 12;
    return nullptr;
  }

  const bool prelitLocked =
      (geometry->lockedSinceLastInst & rpGEOMETRYLOCKPRELIGHT) != 0;
  const bool matrixChanged = !MatrixSame(ac->matrix, *ltm);
  uint32 curEpoch = 0;
  {
    auto eit = g_geomPrelitEpoch.find(geometry);
    if (eit != g_geomPrelitEpoch.end())
      curEpoch = eit->second;
  }
  if (prelitLocked) {
    curEpoch++;
    g_geomPrelitEpoch[geometry] = curEpoch;
  }

  if (!ac->validMesh) {
    if (!FillCacheFromResEntry(ac, geometry, geomFlags, numTexCoords,
                               useDec3N)) {
      if (pReject != nullptr)
        *pReject = ac->cacheReject != 0 ? ac->cacheReject : 14;
      return nullptr;
    }
    BuildWorldVerts(ac, geometry, ltm);
    ac->matrix = *ltm;
    ac->prelitEpoch = curEpoch;
    ac->version++;
  } else if (matrixChanged) {
    BuildWorldVerts(ac, geometry, ltm);
    ac->matrix = *ltm;
    ac->prelitEpoch = curEpoch;
    ac->version++;
  } else if (ac->prelitEpoch != curEpoch) {
    RefreshPrelit(ac, geometry);
    ac->prelitEpoch = curEpoch;
    ac->version++;
  }

  if (prelitLocked && ac->allOpaque) {
    geometry->lockedSinceLastInst = 0;
  }
  return ac;
}

void *GetVertexDeclaration(uint32 flags, uint32 numTexCoords) {
  flags &= rpGEOMETRYNORMALS | rpGEOMETRYPRELIT;
  for (int i = 0; i < g_numDecls; i++) {
    if (g_decls[i].flags == flags && g_decls[i].numTexCoords == numTexCoords)
      return g_decls[i].decl;
  }
  D3DVERTEXELEMENT9 elements[16];
  uint32 num = 0;
  uint32 offset = 0;
  elements[num].Stream = 0;
  elements[num].Offset = 0;
  elements[num].Type = D3DDECLTYPE_FLOAT3;
  elements[num].Method = D3DDECLMETHOD_DEFAULT;
  elements[num].Usage = D3DDECLUSAGE_POSITION;
  elements[num].UsageIndex = 0;
  num++;
  offset += sizeof(RwV3d);
  if (flags & rpGEOMETRYNORMALS) {
    elements[num].Stream = 0;
    elements[num].Offset = (WORD)offset;
    elements[num].Type = D3DDECLTYPE_FLOAT3;
    elements[num].Method = D3DDECLMETHOD_DEFAULT;
    elements[num].Usage = D3DDECLUSAGE_NORMAL;
    elements[num].UsageIndex = 0;
    num++;
    offset += sizeof(RwV3d);
  }
  if (flags & rpGEOMETRYPRELIT) {
    elements[num].Stream = 0;
    elements[num].Offset = (WORD)offset;
    elements[num].Type = D3DDECLTYPE_D3DCOLOR;
    elements[num].Method = D3DDECLMETHOD_DEFAULT;
    elements[num].Usage = D3DDECLUSAGE_COLOR;
    elements[num].UsageIndex = 0;
    num++;
    offset += sizeof(uint32);
  }
  for (uint32 i = 0; i < numTexCoords; i++) {
    elements[num].Stream = 0;
    elements[num].Offset = (WORD)offset;
    elements[num].Type = D3DDECLTYPE_FLOAT2;
    elements[num].Method = D3DDECLMETHOD_DEFAULT;
    elements[num].Usage = D3DDECLUSAGE_TEXCOORD;
    elements[num].UsageIndex = (BYTE)i;
    num++;
    offset += sizeof(RwTexCoords);
  }
  elements[num].Stream = 0xFF;
  elements[num].Offset = 0;
  elements[num].Type = D3DDECLTYPE_UNUSED;
  elements[num].Method = 0;
  elements[num].Usage = 0;
  elements[num].UsageIndex = 0;
  num++;
  void *decl = nullptr;
  if (!RwD3D9CreateVertexDeclaration(elements, &decl)) {
    decl = nullptr;
  }
  if (g_numDecls < 32) {
    g_decls[g_numDecls].flags = flags;
    g_decls[g_numDecls].numTexCoords = numTexCoords;
    g_decls[g_numDecls].decl = decl;
    g_numDecls++;
  }
  return decl;
}

bool RebuildBucket(Bucket *b, uint64 *uploadedBytes) {
  const uint32 stride = b->stride;
  g_scratchChunkBase.clear();
  g_scratchChunkStart.clear();
  g_scratchChunkBase.reserve(b->refs.size());
  g_scratchChunkStart.reserve(b->refs.size());
  b->chunks.clear();
  uint32 totalVerts = 0;
  uint32 totalIndices = 0;
  uint32 chunkBase = 0;
  uint32 chunkVerts = 0;
  uint32 chunkStart = 0;
  uint32 chunkIndices = 0;
  for (size_t i = 0; i < b->refs.size(); i++) {
    AtomicCache *ac = b->refs[i].cache;
    const uint16 mi = b->refs[i].meshIndex;
    const RxD3D9InstanceData &mesh = ac->meshes[mi];
    const uint32 nv = mesh.numVertices;
    const uint32 ni = ac->listCount[mi];
    if (chunkVerts > 0 && chunkVerts + nv > kMaxChunkVertices) {
      DrawChunk chunk;
      chunk.baseVertex = chunkBase;
      chunk.numVertices = chunkVerts;
      chunk.startIndex = chunkStart;
      chunk.indexCount = chunkIndices;
      b->chunks.push_back(chunk);
      chunkBase = totalVerts;
      chunkVerts = 0;
      chunkStart = totalIndices;
      chunkIndices = 0;
    }
    g_scratchChunkBase.push_back(chunkBase);
    g_scratchChunkStart.push_back(totalVerts);
    chunkVerts += nv;
    chunkIndices += ni;
    totalVerts += nv;
    totalIndices += ni;
  }
  if (chunkVerts > 0) {
    DrawChunk chunk;
    chunk.baseVertex = chunkBase;
    chunk.numVertices = chunkVerts;
    chunk.startIndex = chunkStart;
    chunk.indexCount = chunkIndices;
    b->chunks.push_back(chunk);
  }
  if (totalVerts == 0 || totalIndices == 0) {
    b->builtIds = b->ids;
    return true;
  }

  if (b->vb == nullptr || b->vbCapVerts < totalVerts) {
    if (b->vb != nullptr) {
      RwD3D9DestroyVertexBuffer(b->stride, b->vbCapBytes, b->vb, b->vbOffset);
      b->vb = nullptr;
      b->vbCapBytes = 0;
      b->vbCapVerts = 0;
    }
    uint32 capVerts = totalVerts + totalVerts / 4 + 64;
    uint32 capBytes = capVerts * stride;
    void *vb = nullptr;
    uint32 offset = 0;
    if (!RwD3D9CreateVertexBuffer(stride, capBytes, &vb, &offset)) {
      b->chunks.clear();
      return false;
    }
    b->vb = vb;
    b->vbOffset = offset;
    b->vbCapBytes = capBytes;
    b->vbCapVerts = capVerts;
  }
  if (b->ib == nullptr || b->ibCapIndices < totalIndices) {
    if (b->ib != nullptr) {
      gtaD3D9IndexBufferDestroy((IDirect3DIndexBuffer9 *)b->ib);
      b->ib = nullptr;
      b->ibCapIndices = 0;
    }
    uint32 capIndices = totalIndices + totalIndices / 4 + 128;
    IDirect3DIndexBuffer9 *ib = nullptr;
    if (FAILED(gtaD3D9IndexBufferCreate(capIndices, D3DFMT_INDEX16, &ib)) ||
        ib == nullptr) {
      b->chunks.clear();
      return false;
    }
    b->ib = ib;
    b->ibCapIndices = capIndices;
  }

  void *vbLocked = nullptr;
  if (FAILED(IDirect3DVertexBuffer9_Lock((IDirect3DVertexBuffer9 *)b->vb,
                                         b->vbOffset, totalVerts * stride,
                                         &vbLocked, D3DLOCK_NOSYSLOCK)) ||
      vbLocked == nullptr) {
    b->chunks.clear();
    return false;
  }
  void *ibLocked = nullptr;
  if (FAILED(IDirect3DIndexBuffer9_Lock((IDirect3DIndexBuffer9 *)b->ib, 0, 0,
                                        &ibLocked, D3DLOCK_NOSYSLOCK)) ||
      ibLocked == nullptr) {
    IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)b->vb);
    b->chunks.clear();
    return false;
  }
  uint8 *dstVerts = (uint8 *)vbLocked;
  uint16 *dstIndices = (uint16 *)ibLocked;
  uint32 runningVerts = 0;
  uint32 runningIndices = 0;
  for (size_t i = 0; i < b->refs.size(); i++) {
    AtomicCache *ac = b->refs[i].cache;
    const uint16 mi = b->refs[i].meshIndex;
    const RxD3D9InstanceData &mesh = ac->meshes[mi];
    const uint32 nv = mesh.numVertices;
    const uint32 ni = ac->listCount[mi];
    const uint32 vertexOffsetInChunk =
        g_scratchChunkStart[i] - g_scratchChunkBase[i];
    memcpy(dstVerts + (size_t)runningVerts * stride,
           ac->verts.data() + (size_t)mesh.minVert * stride,
           (size_t)nv * stride);
    if (ni > 0) {
      const uint16 *src = ac->indices.data() + ac->listStart[mi];
      uint16 *dst = dstIndices + runningIndices;
      for (uint32 k = 0; k < ni; k++) {
        dst[k] = (uint16)(src[k] + vertexOffsetInChunk);
      }
    }
    runningVerts += nv;
    runningIndices += ni;
  }
  IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)b->ib);
  IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)b->vb);
  if (uploadedBytes != nullptr)
    *uploadedBytes +=
        (uint64)totalVerts * stride + (uint64)totalIndices * sizeof(uint16);
  b->builtIds = b->ids;
  return true;
}

void PruneCaches() {
  uint32 keepAfter = g_cycleStamp > 300 ? g_cycleStamp - 300 : 0;
  for (auto it = g_atomicCaches.begin(); it != g_atomicCaches.end();) {
    AtomicCache *ac = it->second;
    if (ac->lastUsedCycle < keepAfter) {
      it = g_atomicCaches.erase(it);
      delete ac;
    } else {
      ++it;
    }
  }
  for (auto it = g_buckets.begin(); it != g_buckets.end();) {
    Bucket *b = it->second;
    if (b->lastUsedCycle < keepAfter) {
      ReleaseBucketBuffers(b);
      delete b;
      it = g_buckets.erase(it);
    } else {
      ++it;
    }
  }
  (void)g_cacheBytes;
  (void)kMaxCacheBytes;
}

void ApplyStage0Ops(bool textured) {
  if (textured) {
    RwD3D9SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    RwD3D9SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    RwD3D9SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    RwD3D9SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    RwD3D9SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    RwD3D9SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
  } else {
    RwD3D9SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    RwD3D9SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    RwD3D9SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    RwD3D9SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
  }
}

} // namespace

bool CBuildingBatch::IsEnabled() {
  if (g_toggle < 0) {
    const char *value = getenv("GTASA_BUILDING_BATCH");
    g_toggle =
        (value == nullptr || value[0] == '\0' || value[0] != '0') ? 1 : 0;
  }
  return g_toggle != 0;
}

bool CBuildingBatch::WantsEntity(const CEntity *pEntity) {
  if (pEntity == nullptr) {
    return false;
  }
  if (!(pEntity->GetIsTypeBuilding() || pEntity->GetIsTypeDummy() ||
        pEntity->GetIsTypeObject())) {
    PerfMonitorCountBatchReject(0);
    return false;
  }
  if (pEntity->m_nFlags.bHasRoadsignText || pEntity->m_nFlags.bLightObject ||
      !pEntity->m_nFlags.bBackfaceCulled || pEntity->m_nFlags.bDistanceFade) {
    PerfMonitorCountBatchReject(1);
    return false;
  }
  if (pEntity->GetIsTypeObject()) {
    const CObject *pObject = (const CObject *)pEntity;
    if (pObject->m_nObjectFlags.bDoPreRenderButDontRender ||
        pObject->m_nObjectFlags.bParentIsACar ||
        pObject->m_nObjectFlags.bIsPickUp || pObject->m_nObjectFlags.bFadeOut ||
        pObject->m_nParentModelIndex != -1 ||
        pObject->m_nPhysicalFlags.bRenderScorched) {
      PerfMonitorCountBatchReject(2);
      return false;
    }
  }
  if (CTagManager::IsTag(pEntity)) {
    PerfMonitorCountBatchReject(3);
    return false;
  }
  const int32 modelIndex = pEntity->GetModelIndex();
  if (modelIndex == MODEL_JELLYFISH || modelIndex == MODEL_JELLYFISH01) {
    PerfMonitorCountBatchReject(3);
    return false;
  }
  return true;
}

void CBuildingBatch::BeginPass() { g_runKey = 0; }

void CBuildingBatch::EndEntity() {
  g_skipAtomic = nullptr;
  g_skipMask = 0;
  g_skipActive = false;
}

bool CBuildingBatch::ShouldSkipMesh(const void *atomic, int meshIndex) {
  if (!g_skipActive || atomic != g_skipAtomic || meshIndex < 0 ||
      meshIndex >= kMaxSkipMeshes)
    return false;
  return ((g_skipMask >> meshIndex) & 1u) != 0;
}

bool CBuildingBatch::IsSkipActive() { return g_skipActive; }

int CBuildingBatch::QueueEntity(CEntity *pEntity) {
  EndEntity();
  if (!IsEnabled())
    return QUEUE_NONE;
  if (CBuildingLightingPS2::IsOn()) {
    PerfMonitorCountBatchReject(5);
    return QUEUE_NONE;
  }

  const int32 modelIndex = pEntity->GetModelIndex();
  if (modelIndex < 0) {
    PerfMonitorCountBatchReject(4);
    return QUEUE_NONE;
  }
  CBaseModelInfo *pModelInfo = CModelInfo::GetModelInfo(modelIndex);
  CAtomicModelInfo *pAtomicInfo =
      pModelInfo != nullptr ? pModelInfo->AsAtomicModelInfoPtr() : nullptr;
  if (pModelInfo == nullptr || pAtomicInfo == nullptr ||
      pModelInfo->GetAlpha() != MI_ALPHA_OPAQUE ||
      pModelInfo->GetDontWriteZBuffer() ||
      pAtomicInfo->GetWetRoadReflection()) {
    PerfMonitorCountBatchReject(4);
    return QUEUE_NONE;
  }

  RwObject *pRwObject = pEntity->GetRwObject();
  if (pRwObject == nullptr || RwObjectGetType(pRwObject) != rpATOMIC) {
    PerfMonitorCountBatchReject(5);
    return QUEUE_NONE;
  }
  RpAtomic *atomic = (RpAtomic *)pRwObject;
  const uint32 pipeId = GetPipelineID(atomic);
  if (pipeId != CUSTOM_BUILDING_PIPE_ID &&
      pipeId != CUSTOM_BUILDING_DN_PIPE_ID) {
    PerfMonitorCountBatchReject(5);
    return QUEUE_NONE;
  }

  RpGeometry *geometry = RpAtomicGetGeometry(atomic);
  if (geometry == nullptr || geometry->numVertices <= 0 ||
      geometry->numMorphTargets != 1 || geometry->mesh == nullptr ||
      (geometry->flags & (rpGEOMETRYNATIVE | rpGEOMETRYNATIVEINSTANCE)) ||
      (RpD3D9GeometryGetUsageFlags(geometry) &
       ~(uint32)rpD3D9GEOMETRYUSAGE_DYNAMICPRELIT) ||
      !(geometry->flags & rpGEOMETRYPRELIT) || geometry->preLitLum == nullptr ||
      geometry->morphTarget == nullptr ||
      geometry->morphTarget[0].verts == nullptr ||
      ((geometry->flags & rpGEOMETRYNORMALS) &&
       geometry->morphTarget[0].normals == nullptr)) {
    PerfMonitorCountBatchReject(6);
    return QUEUE_NONE;
  }
  const int numTexCoords = geometry->numTexCoordSets;
  if (numTexCoords < 0 || numTexCoords > rwMAXTEXTURECOORDS) {
    PerfMonitorCountBatchReject(6);
    return QUEUE_NONE;
  }
  for (int s = 0; s < numTexCoords; s++) {
    if (geometry->texCoords[s] == nullptr) {
      PerfMonitorCountBatchReject(6);
      return QUEUE_NONE;
    }
  }

  RwFrame *frame = RpAtomicGetFrame(atomic);
  const RwMatrix *ltm = frame != nullptr ? RwFrameGetLTM(frame) : nullptr;
  if (ltm == nullptr || MatrixNeedsNormalize(ltm)) {
    PerfMonitorCountBatchReject(7);
    return QUEUE_NONE;
  }
  if ((geometry->flags & (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS)) ==
          (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS) &&
      AtomicHasLocalLight(atomic)) {
    PerfMonitorCountBatchReject(8);
    return QUEUE_NONE;
  }

  const uint32 useDec3N =
      (_RwD3D9DeviceCaps.DeclTypes & D3DDTCAPS_DEC3N) ? 1u : 0u;
  int cacheReject = 0;
  AtomicCache *ac = GetAtomicCache(atomic, geometry, ltm, geometry->flags,
                                   numTexCoords, useDec3N, &cacheReject);
  if (ac == nullptr) {
    PerfMonitorCountBatchReject(cacheReject != 0 ? cacheReject : 9);
    return QUEUE_NONE;
  }
  if (!ac->anyOpaque) {
    PerfMonitorCountBatchReject(10);
    return QUEUE_NONE;
  }
  if (!ac->allOpaque) {
    PerfMonitorCountBatchReject(11);
    return QUEUE_NONE;
  }

  _rwD3D9MeshFrustumCache frustumCache;
  _rwD3D9BuildMeshFrustumCache(ltm, &frustumCache);
  static std::vector<uint32> visibleOpaque;
  visibleOpaque.clear();
  for (uint32 i = 0; i < (uint32)ac->meshes.size(); i++) {
    if (!ac->opaque[i])
      continue;
    if (!_rwD3D9MeshVisibleCached(&ac->meshes[i], ltm, &frustumCache))
      continue;
    visibleOpaque.push_back(i);
  }

  if (PerfMonitorDeepEnabled) {
    const bool isDN = pipeId == CUSTOM_BUILDING_DN_PIPE_ID;
    PerfMonitorDeepRecordBuildingAtomic(geometry, (int)visibleOpaque.size());
    for (size_t v = 0; v < visibleOpaque.size(); v++) {
      const uint32 mi = visibleOpaque[v];
      RxD3D9InstanceData &mesh = ac->meshes[mi];
      PerfMonitorDeepRecordBuildingMesh(
          mesh.material != nullptr ? mesh.material->texture : nullptr,
          D3D9BuildingMeshStateHash(mesh.material, &mesh, ac->geomFlags, isDN,
                                    0, nullptr),
          0);
    }
  }
  if (visibleOpaque.empty()) {
    return QUEUE_FULL;
  }
  if (g_frameBuckets.empty()) {
    g_runKey = (uint64_t)(uintptr_t)pEntity;
  }
  PerfMonitorCountBatchAtomic();

  for (size_t v = 0; v < visibleOpaque.size(); v++) {
    const uint32 mi = visibleOpaque[v];
    RxD3D9InstanceData &mesh = ac->meshes[mi];
    RpMaterial *mat = mesh.material;
    StateKey key;
    memset(&key, 0, sizeof(key));
    key.texture = mat->texture;
    memcpy(&key.color, &mat->color, sizeof(key.color));
    memcpy(&key.ambientBits, &mat->surfaceProps.ambient,
           sizeof(key.ambientBits));
    memcpy(&key.diffuseBits, &mat->surfaceProps.diffuse,
           sizeof(key.diffuseBits));
    memcpy(&key.specularBits, &mat->surfaceProps.specular,
           sizeof(key.specularBits));
    key.flags = ac->geomFlags;
    key.numTexCoords = (uint32)ac->numTexCoords;
    key.slot = g_runKey;

    Bucket *b = nullptr;
    auto bit = g_buckets.find(key);
    if (bit != g_buckets.end()) {
      b = bit->second;
    } else {
      b = new Bucket();
      memset(&b->key, 0, sizeof(b->key));
      b->key = key;
      b->material = mat;
      b->flags = ac->geomFlags;
      b->stride = ac->stride;
      b->lastUsedCycle = g_cycleStamp;
      b->touchedCycle = 0;
      b->vb = nullptr;
      b->vbOffset = 0;
      b->vbCapBytes = 0;
      b->vbCapVerts = 0;
      b->ib = nullptr;
      b->ibCapIndices = 0;
      g_buckets[key] = b;
    }
    if (b->touchedCycle != g_cycleStamp) {
      b->refs.clear();
      b->ids.clear();
      b->touchedCycle = g_cycleStamp;
      b->material = mat;
      b->lastUsedCycle = g_cycleStamp;
      g_frameBuckets.push_back(b);
    }
    MeshRef ref;
    ref.cache = ac;
    ref.meshIndex = (uint16)mi;
    b->refs.push_back(ref);
    MeshId id;
    id.cacheId = ac->id;
    id.version = ac->version;
    id.meshIndex = (uint16)mi;
    id.pad = 0;
    b->ids.push_back(id);
  }

  g_frameEntities.push_back(pEntity);
  g_skipAtomic = nullptr;
  g_skipMask = 0;
  g_skipActive = false;
  return QUEUE_FULL;
}

void CBuildingBatch::Flush() {
  EndEntity();
  if (!IsEnabled() || g_frameBuckets.empty()) {
    g_frameEntities.clear();
    return;
  }

  PerfMonitorBeginScenePart(PERF_SCENE_PART_BATCH_DRAW);
  void *dev = RwD3D9GetCurrentD3DDevice();
  if (dev != g_lastDevice) {
    ClearDeviceStateOnChange();
    g_lastDevice = dev;
  }

  for (size_t i = 0; i < g_frameEntities.size(); i++) {
    g_frameEntities[i]->m_nFlags.bImBeingRendered = true;
  }

  int totalMeshes = 0;
  int totalDraws = 0;
  int rebuilt = 0;
  int64_t uploadedBytes = 0;
  uint64_t totalPrimitives = 0;
  uint64_t totalVertices = 0;

  RwD3D9SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
  RwD3D9SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
  RwD3D9SetRenderState(D3DRS_CLIPPING, TRUE);
  RwD3D9SetRenderState(D3DRS_NORMALIZENORMALS, FALSE);
  RwD3D9SetTransformWorld(nullptr);
  _rwD3D9SetPixelShader(nullptr);
  _rwD3D9SetVertexShader(nullptr);

  uint32 lastLightFlags = 0xFFFFFFFFu;
  bool lighting = false;
  bool havePrev = false;
  bool prevTextured = false;
  bool prevLighting = false;
  uint32 prevColor = 0;
  uint32 prevFlags = 0;
  uint32 prevAmbient = 0;
  uint32 prevDiffuse = 0;
  uint32 prevSpecular = 0;
  RxD3D9VertexStream streams[RWD3D9_MAX_VERTEX_STREAMS];
  for (size_t bi = 0; bi < g_frameBuckets.size(); bi++) {
    Bucket *b = g_frameBuckets[bi];
    bool same = b->ids.size() == b->builtIds.size();
    if (same) {
      for (size_t i = 0; i < b->ids.size(); i++) {
        const MeshId &a = b->ids[i];
        const MeshId &c = b->builtIds[i];
        if (a.cacheId != c.cacheId || a.version != c.version ||
            a.meshIndex != c.meshIndex) {
          same = false;
          break;
        }
      }
    }
    if (!same || b->vb == nullptr || b->ib == nullptr) {
      uint64 bytes = 0;
      if (!RebuildBucket(b, &bytes)) {
        totalMeshes += (int)b->refs.size();
        continue;
      }
      rebuilt++;
      uploadedBytes += (int64_t)bytes;
    }
    totalMeshes += (int)b->refs.size();
    if (b->chunks.empty())
      continue;

    const uint32 geomFlags = b->flags;
    const uint32 texCoords = b->key.numTexCoords;
    void *decl = GetVertexDeclaration(geomFlags, texCoords);
    if (decl == nullptr)
      continue;
    const uint32 lightFlags = geomFlags & (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS);
    if (lightFlags != lastLightFlags) {
      RpAtomic *rep = nullptr;
      for (size_t i = 0; i < b->refs.size(); i++) {
        RpAtomic *candidate = b->refs[i].cache->atomic;
        if (candidate != nullptr &&
            (candidate->geometry->flags &
             (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS)) == lightFlags) {
          rep = candidate;
          break;
        }
      }
      if (rep == nullptr) {
        lastLightFlags = 0xFFFFFFFFu;
        continue;
      }
      _rwD3D9AtomicDefaultLightingCallback(rep);
      RwUInt32 lit = 0;
      RwD3D9GetRenderState(D3DRS_LIGHTING, &lit);
      lighting = lit != 0;
      lastLightFlags = lightFlags;
    }

    RwD3D9SetIndices(b->ib);
    memset(streams, 0, sizeof(streams));
    streams[0].vertexBuffer = b->vb;
    streams[0].stride = b->stride;
    streams[0].managed = TRUE;
    _rwD3D9SetStreams(streams, FALSE);
    RwD3D9SetVertexDeclaration(decl);

    const bool textured =
        (b->flags & (rxGEOMETRY_TEXTURED | rxGEOMETRY_TEXTURED2)) != 0;
    RwD3D9SetTexture(textured ? (RwTexture *)b->key.texture : NULL, 0);
    if (!havePrev || textured != prevTextured) {
      ApplyStage0Ops(textured);
      prevTextured = textured;
    }
    if (lighting) {
      const bool sameSurface =
          havePrev && prevLighting && prevFlags == b->flags &&
          prevColor == b->key.color && prevAmbient == b->key.ambientBits &&
          prevDiffuse == b->key.diffuseBits &&
          prevSpecular == b->key.specularBits;
      if (!sameSurface) {
        RwD3D9SetSurfaceProperties(&b->material->surfaceProps,
                                   &b->material->color, b->flags);
      }
    }
    havePrev = true;
    prevLighting = lighting;
    prevFlags = b->flags;
    prevColor = b->key.color;
    prevAmbient = b->key.ambientBits;
    prevDiffuse = b->key.diffuseBits;
    prevSpecular = b->key.specularBits;

    const uint32 vbBase = b->vbOffset / b->stride;
    for (size_t ci = 0; ci < b->chunks.size(); ci++) {
      const DrawChunk &chunk = b->chunks[ci];
      PerfMonitorCountDrawKind(PERF_DRAW_BUILDING);
      _rwD3D9DrawIndexedPrimitive(
          D3DPT_TRIANGLELIST, (RwInt32)(chunk.baseVertex + vbBase), 0,
          chunk.numVertices, chunk.startIndex, chunk.indexCount / 3);
      totalPrimitives += chunk.indexCount / 3;
      totalVertices += chunk.numVertices;
      totalDraws++;
    }
  }

  RwD3D9SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
  RwD3D9SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
  RwD3D9SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
  RwD3D9SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);

  for (size_t i = 0; i < g_frameEntities.size(); i++) {
    g_frameEntities[i]->m_nFlags.bImBeingRendered = false;
  }
  for (size_t i = 0; i < g_frameBuckets.size(); i++) {
    Bucket *b = g_frameBuckets[i];
    b->lastUsedCycle = g_cycleStamp;
    b->refs.clear();
  }
  PerfMonitorAddBuildingBatch(totalMeshes, totalDraws, rebuilt,
                              (uint64_t)(uploadedBytes > 0 ? uploadedBytes : 0),
                              totalPrimitives, totalVertices);
  g_frameBuckets.clear();
  g_frameEntities.clear();
  g_cycleStamp++;
  g_runKey = 0;
  if ((g_cycleStamp % 120) == 0)
    PruneCaches();
  PerfMonitorEndScenePart(PERF_SCENE_PART_BATCH_DRAW);
}

#else

bool CBuildingBatch::IsEnabled() { return false; }

void CBuildingBatch::BeginPass() {}

bool CBuildingBatch::WantsEntity(const CEntity *) { return false; }

int CBuildingBatch::QueueEntity(CEntity *) { return QUEUE_NONE; }

void CBuildingBatch::EndEntity() {}

bool CBuildingBatch::ShouldSkipMesh(const void *, int) { return false; }

bool CBuildingBatch::IsSkipActive() { return false; }

void CBuildingBatch::Flush() {}

#endif
