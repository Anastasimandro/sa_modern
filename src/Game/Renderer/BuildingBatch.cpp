#include "BuildingBatch.h"

#if defined(_WIN32)

#include "../../RenderWare/driver/d3d9/D3D9pipe.h"
#include "../../RenderWare/driver/d3d9/d3d9rendst.h"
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

extern "C" void _rwD3D9AtomicDefaultLightingCallback(void *object);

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
const uint32 kVertexStride = 36; // pos 12 + normal 12 + color 4 + uv 8
const uint16 kOffNormal = 12;
const uint16 kOffPrelit = 24;
const uint16 kOffTex = 28;
const uint32 kPruneCycles = 4;

struct MeshId {
  uint32 cacheId;
  uint32 version;
  uint16 meshIndex;
  uint16 pad;

  bool operator==(const MeshId &o) const {
    return cacheId == o.cacheId && version == o.version &&
           meshIndex == o.meshIndex;
  }
};

struct StateKey {
  const void *texture;
  uint32 color;
  uint32 ambientBits;
  uint32 diffuseBits;
  uint32 specularBits;
  uint32 flags;
  uint32 layoutMask;

  bool operator==(const StateKey &o) const {
    return texture == o.texture && color == o.color &&
           ambientBits == o.ambientBits && diffuseBits == o.diffuseBits &&
           specularBits == o.specularBits && flags == o.flags &&
           layoutMask == o.layoutMask;
  }
};

struct StateKeyHash {
  size_t operator()(const StateKey &k) const {
    uint64_t h = 1469598103934665603ULL;
    const uint64_t words[7] = {(uint64_t)(uintptr_t)k.texture,
                               k.color,
                               k.ambientBits,
                               k.diffuseBits,
                               k.specularBits,
                               k.flags,
                               k.layoutMask};
    for (int i = 0; i < 7; i++) {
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
  uint8 useDec3N;
  uint8 anyOpaque;
  uint8 allOpaque;
  uint8 validMesh;
  uint8 unsupported;
  uint8 cacheReject;
  uint8 layoutMask;
  uint8 prefixOpaque;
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

// Gather bucket: persistent per material state, holds this run's meshes.
struct Bucket {
  StateKey key;
  RpMaterial *material;
  uint32 flags;
  uint32 layoutMask;
  uint32 lastUsedCycle;
  uint32 touchedCycle;
  std::vector<MeshRef> refs;
  std::vector<MeshId> ids;
};

struct RunBucket {
  uint32 meshCount;
  uint32 layoutMask;
  uint32 chunkStart;
  uint32 chunkCount;
};

// Cached merged geometry for one contiguous run of queued entities.
struct RunCache {
  uint64_t runKey;
  uint32 lastUsedCycle;
  uint32 meshCount;
  uint64_t builtStateHash;
  std::vector<MeshId> builtIds;
  uint64_t pendingStateHash;
  std::vector<MeshId> pendingIds;
  uint32 pendingStamp;
  std::vector<RunBucket> buckets;
  std::vector<DrawChunk> chunks;
  void *vb;
  uint32 vbOffset;
  uint32 vbCapBytes;
  uint32 vbCapVerts;
  void *ib;
  uint32 ibCapIndices;
};

std::unordered_map<RpAtomic *, AtomicCache *> g_atomicCaches;
std::unordered_map<RpGeometry *, uint32> g_geomPrelitEpoch;
std::unordered_map<StateKey, Bucket *, StateKeyHash> g_buckets;
std::unordered_map<uint64_t, RunCache *> g_runs;
std::vector<Bucket *> g_frameBuckets;
std::vector<CEntity *> g_frameEntities;
std::vector<MeshId> g_compareIds;
std::vector<uint32> g_scratchRefChunkBase;
std::vector<uint32> g_scratchRefVbStart;
void *g_layoutDecls[4] = {nullptr, nullptr, nullptr, nullptr};
void *g_lastDevice = nullptr;
RpAtomic *g_skipAtomic = nullptr;
uint64 g_skipMask = 0;
bool g_skipActive = false;
uint64 g_runKey = 0;
uint32 g_cycleStamp = 1;
uint32 g_pruneStamp = 1;
uint32 g_nextCacheId = 1;
rwD3D9DeviceReleaseCallBack g_savedDeviceReleaseCallback = nullptr;
bool g_deviceReleaseCallbackInstalled = false;
struct FreeVBEntry {
  void *vb;
  uint32 capVerts;
};
struct FreeIBEntry {
  void *ib;
  uint32 capIndices;
};
std::vector<FreeVBEntry> g_freeVBs;
std::vector<FreeIBEntry> g_freeIBs;
uint64 g_freeVBBytes = 0;
uint64 g_freeIBBytes = 0;
const uint64 kMaxPooledVBBytes = 24ull * 1024ull * 1024ull;
const uint64 kMaxPooledIBBytes = 8ull * 1024ull * 1024ull;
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

void BuildWorldVerts(AtomicCache *ac, RpGeometry *geometry,
                     const RwMatrix *ltm) {
  const int numVerts = geometry->numVertices;
  ac->verts.resize((size_t)numVerts * kVertexStride);
  const RwV3d *pos = geometry->morphTarget[0].verts;
  const RwV3d *nrm = (geometry->flags & rpGEOMETRYNORMALS)
                         ? geometry->morphTarget[0].normals
                         : nullptr;
  const RwRGBA *prelit = geometry->preLitLum;
  const RwTexCoords *tex =
      geometry->numTexCoordSets > 0 ? geometry->texCoords[0] : nullptr;
  const int quantize = ac->useDec3N;
  for (int i = 0; i < numVerts; i++) {
    uint8 *dst = ac->verts.data() + (size_t)i * kVertexStride;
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
      memcpy(dst + kOffNormal, &worldNormal, sizeof(worldNormal));
    }
    uint32 color = D3DCOLOR_ARGB(prelit[i].alpha, prelit[i].red,
                                 prelit[i].green, prelit[i].blue);
    memcpy(dst + kOffPrelit, &color, sizeof(color));
    if (tex != nullptr) {
      memcpy(dst + kOffTex, &tex[i], sizeof(RwTexCoords));
    }
  }
}

void RefreshPrelit(AtomicCache *ac, RpGeometry *geometry) {
  const RwRGBA *prelit = geometry->preLitLum;
  for (int i = 0; i < geometry->numVertices; i++) {
    uint8 *dst = ac->verts.data() + (size_t)i * kVertexStride + kOffPrelit;
    uint32 color = D3DCOLOR_ARGB(prelit[i].alpha, prelit[i].red,
                                 prelit[i].green, prelit[i].blue);
    memcpy(dst, &color, sizeof(color));
  }
}

bool FillCacheFromResEntry(AtomicCache *ac, RpGeometry *geometry,
                           uint32 geomFlags, uint32 useDec3N) {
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
  uint32 firstNonOpaque = (uint32)hdr->numMeshes;
  bool opaqueAfterNon = false;
  for (uint32 i = 0; i < hdr->numMeshes; i++) {
    if (!ac->opaque[i] && firstNonOpaque == (uint32)hdr->numMeshes)
      firstNonOpaque = i;
    else if (ac->opaque[i] && firstNonOpaque != (uint32)hdr->numMeshes)
      opaqueAfterNon = true;
  }
  ac->prefixOpaque = opaqueAfterNon ? 0 : (uint8)firstNonOpaque;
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
    if (primType == D3DPT_TRIANGLELIST && rpPrim == rwPRIMTYPETRILIST) {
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
    } else if (rpPrim == rwPRIMTYPETRIFAN && primType == D3DPT_TRIANGLEFAN) {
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
  ac->useDec3N = (uint8)useDec3N;
  ac->layoutMask = (uint8)(((geomFlags & rpGEOMETRYNORMALS) ? 1u : 0u) |
                           ((geometry->numTexCoordSets > 0) ? 2u : 0u));
  ac->meshSerial = meshHeader->serialNum;
  ac->anyOpaque = any ? 1 : 0;
  ac->allOpaque = all ? 1 : 0;
  ac->validMesh = 1;
  ac->unsupported = 0;
  ac->cacheReject = 0;
  return true;
}

void *AcquireVBBuffer(void *dev, uint32 needVerts, uint32 *pCapVerts) {
  for (size_t i = 0; i < g_freeVBs.size(); i++) {
    if (g_freeVBs[i].capVerts >= needVerts) {
      void *vb = g_freeVBs[i].vb;
      uint32 capVerts = g_freeVBs[i].capVerts;
      g_freeVBBytes -= (uint64)capVerts * kVertexStride;
      g_freeVBs[i] = g_freeVBs.back();
      g_freeVBs.pop_back();
      *pCapVerts = capVerts;
      return vb;
    }
  }
  uint32 capVerts = needVerts + needVerts / 4 + 64;
  IDirect3DVertexBuffer9 *vb = nullptr;
  if (FAILED(IDirect3DDevice9_CreateVertexBuffer(
          (IDirect3DDevice9 *)dev, capVerts * kVertexStride,
          D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT, &vb,
          nullptr)))
    return nullptr;
  *pCapVerts = capVerts;
  return vb;
}

void FreeVBBuffer(void *vb, uint32 capVerts) {
  if (vb == nullptr)
    return;
  uint64 bytes = (uint64)capVerts * kVertexStride;
  if (g_freeVBBytes + bytes <= kMaxPooledVBBytes) {
    FreeVBEntry e;
    e.vb = vb;
    e.capVerts = capVerts;
    g_freeVBs.push_back(e);
    g_freeVBBytes += bytes;
  } else {
    IDirect3DVertexBuffer9_Release((IDirect3DVertexBuffer9 *)vb);
  }
}

void *AcquireIBBuffer(void *dev, uint32 needIndices, uint32 *pCapIndices) {
  for (size_t i = 0; i < g_freeIBs.size(); i++) {
    if (g_freeIBs[i].capIndices >= needIndices) {
      void *ib = g_freeIBs[i].ib;
      uint32 capIndices = g_freeIBs[i].capIndices;
      g_freeIBBytes -= (uint64)capIndices * sizeof(uint16);
      g_freeIBs[i] = g_freeIBs.back();
      g_freeIBs.pop_back();
      *pCapIndices = capIndices;
      return ib;
    }
  }
  uint32 capIndices = needIndices + needIndices / 4 + 128;
  IDirect3DIndexBuffer9 *ib = nullptr;
  if (FAILED(IDirect3DDevice9_CreateIndexBuffer(
          (IDirect3DDevice9 *)dev, capIndices * sizeof(uint16),
          D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFMT_INDEX16,
          D3DPOOL_DEFAULT, &ib, nullptr)))
    return nullptr;
  *pCapIndices = capIndices;
  return ib;
}

void FreeIBBuffer(void *ib, uint32 capIndices) {
  if (ib == nullptr)
    return;
  uint64 bytes = (uint64)capIndices * sizeof(uint16);
  if (g_freeIBBytes + bytes <= kMaxPooledIBBytes) {
    FreeIBEntry e;
    e.ib = ib;
    e.capIndices = capIndices;
    g_freeIBs.push_back(e);
    g_freeIBBytes += bytes;
  } else {
    IDirect3DIndexBuffer9_Release((IDirect3DIndexBuffer9 *)ib);
  }
}

void ReleaseRunBuffers(RunCache *run) {
  if (run->vb != nullptr) {
    FreeVBBuffer(run->vb, run->vbCapVerts);
    run->vb = nullptr;
    run->vbOffset = 0;
    run->vbCapBytes = 0;
    run->vbCapVerts = 0;
  }
  if (run->ib != nullptr) {
    FreeIBBuffer(run->ib, run->ibCapIndices);
    run->ib = nullptr;
    run->ibCapIndices = 0;
  }
  run->chunks.clear();
  run->buckets.clear();
  run->builtIds.clear();
}

void DropRunBuffers(RunCache *run) {
  if (run->vb != nullptr) {
    IDirect3DVertexBuffer9_Release((IDirect3DVertexBuffer9 *)run->vb);
    run->vb = nullptr;
  }
  if (run->ib != nullptr) {
    IDirect3DIndexBuffer9_Release((IDirect3DIndexBuffer9 *)run->ib);
    run->ib = nullptr;
  }
  run->vbOffset = 0;
  run->vbCapBytes = 0;
  run->vbCapVerts = 0;
  run->ibCapIndices = 0;
  run->chunks.clear();
  run->buckets.clear();
  run->builtIds.clear();
}

void ClearDeviceStateOnChange() {
  for (int i = 0; i < 4; i++)
    g_layoutDecls[i] = nullptr;
  for (auto &it : g_runs) {
    DropRunBuffers(it.second);
  }
  for (size_t i = 0; i < g_freeVBs.size(); i++) {
    IDirect3DVertexBuffer9_Release((IDirect3DVertexBuffer9 *)g_freeVBs[i].vb);
  }
  for (size_t i = 0; i < g_freeIBs.size(); i++) {
    IDirect3DIndexBuffer9_Release((IDirect3DIndexBuffer9 *)g_freeIBs[i].ib);
  }
  g_freeVBs.clear();
  g_freeIBs.clear();
  g_freeVBBytes = 0;
  g_freeIBBytes = 0;
}

void BuildingBatchDeviceReleaseCallback() {
  if (g_savedDeviceReleaseCallback != nullptr)
    g_savedDeviceReleaseCallback();
  ClearDeviceStateOnChange();
  g_lastDevice = nullptr;
}

void EnsureDeviceReleaseCallback() {
  if (g_deviceReleaseCallbackInstalled)
    return;
  g_savedDeviceReleaseCallback = _rwD3D9DeviceGetReleaseCallback();
  _rwD3D9DeviceSetReleaseCallback(BuildingBatchDeviceReleaseCallback);
  g_deviceReleaseCallbackInstalled = true;
}

AtomicCache *GetAtomicCache(RpAtomic *atomic, RpGeometry *geometry,
                            const RwMatrix *ltm, uint32 geomFlags,
                            uint32 useDec3N, int *pReject) {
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
    ac->useDec3N = 0;
    ac->anyOpaque = 0;
    ac->allOpaque = 0;
    ac->validMesh = 0;
    ac->unsupported = 0;
    ac->cacheReject = 0;
    ac->layoutMask = 0;
    ac->prefixOpaque = 0;
    ac->id = g_nextCacheId++;
    ac->version = 1;
    ac->lastUsedCycle = g_pruneStamp;
    ac->prelitEpoch = 0;
    g_atomicCaches[atomic] = ac;
  }
  ac->lastUsedCycle = g_pruneStamp;
  ac->atomic = atomic;

  const uint32 meshSerial =
      geometry->mesh != nullptr ? geometry->mesh->serialNum : 0;
  const bool sameGeom =
      ac->geometry == geometry && ac->geomFlags == geomFlags &&
      ac->geomNumVerts == (uint32)geometry->numVertices &&
      ac->geomNumTris == (uint32)geometry->numTriangles &&
      ac->meshSerial == meshSerial && ac->useDec3N == (uint8)useDec3N;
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
    if (!FillCacheFromResEntry(ac, geometry, geomFlags, useDec3N)) {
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

void *GetLayoutDeclaration(uint32 layoutMask) {
  layoutMask &= 3;
  if (g_layoutDecls[layoutMask] != nullptr)
    return g_layoutDecls[layoutMask];
  D3DVERTEXELEMENT9 elements[6];
  memset(elements, 0, sizeof(elements));
  uint32 n = 0;
  elements[n].Stream = 0;
  elements[n].Offset = 0;
  elements[n].Type = D3DDECLTYPE_FLOAT3;
  elements[n].Method = D3DDECLMETHOD_DEFAULT;
  elements[n].Usage = D3DDECLUSAGE_POSITION;
  elements[n].UsageIndex = 0;
  n++;
  if (layoutMask & 1) {
    elements[n].Stream = 0;
    elements[n].Offset = kOffNormal;
    elements[n].Type = D3DDECLTYPE_FLOAT3;
    elements[n].Method = D3DDECLMETHOD_DEFAULT;
    elements[n].Usage = D3DDECLUSAGE_NORMAL;
    elements[n].UsageIndex = 0;
    n++;
  }
  elements[n].Stream = 0;
  elements[n].Offset = kOffPrelit;
  elements[n].Type = D3DDECLTYPE_D3DCOLOR;
  elements[n].Method = D3DDECLMETHOD_DEFAULT;
  elements[n].Usage = D3DDECLUSAGE_COLOR;
  elements[n].UsageIndex = 0;
  n++;
  if (layoutMask & 2) {
    elements[n].Stream = 0;
    elements[n].Offset = kOffTex;
    elements[n].Type = D3DDECLTYPE_FLOAT2;
    elements[n].Method = D3DDECLMETHOD_DEFAULT;
    elements[n].Usage = D3DDECLUSAGE_TEXCOORD;
    elements[n].UsageIndex = 0;
    n++;
  }
  elements[n].Stream = 0xFF;
  elements[n].Offset = 0;
  elements[n].Type = D3DDECLTYPE_UNUSED;
  elements[n].Method = 0;
  elements[n].Usage = 0;
  elements[n].UsageIndex = 0;
  void *decl = nullptr;
  if (!RwD3D9CreateVertexDeclaration(elements, &decl)) {
    decl = nullptr;
  }
  g_layoutDecls[layoutMask] = decl;
  return decl;
}

bool RebuildRun(RunCache *run, uint64 *uploadedBytes) {
  run->buckets.clear();
  run->chunks.clear();
  g_scratchRefChunkBase.clear();
  g_scratchRefVbStart.clear();
  uint32 totalVerts = 0;
  uint32 totalIndices = 0;
  uint32 totalMeshes = 0;
  for (size_t bi = 0; bi < g_frameBuckets.size(); bi++) {
    Bucket *gb = g_frameBuckets[bi];
    RunBucket rb;
    rb.meshCount = (uint32)gb->refs.size();
    rb.layoutMask = gb->layoutMask;
    rb.chunkStart = (uint32)run->chunks.size();
    rb.chunkCount = 0;
    totalMeshes += rb.meshCount;
    uint32 chunkBase = totalVerts;
    uint32 chunkVerts = 0;
    uint32 chunkStart = totalIndices;
    uint32 chunkIndices = 0;
    for (size_t ri = 0; ri < gb->refs.size(); ri++) {
      AtomicCache *ac = gb->refs[ri].cache;
      const uint16 mi = gb->refs[ri].meshIndex;
      const RxD3D9InstanceData &mesh = ac->meshes[mi];
      const uint32 nv = mesh.numVertices;
      const uint32 ni = ac->listCount[mi];
      if (chunkVerts > 0 && chunkVerts + nv > kMaxChunkVertices) {
        DrawChunk chunk;
        chunk.baseVertex = chunkBase;
        chunk.numVertices = chunkVerts;
        chunk.startIndex = chunkStart;
        chunk.indexCount = chunkIndices;
        run->chunks.push_back(chunk);
        chunkBase = totalVerts;
        chunkVerts = 0;
        chunkStart = totalIndices;
        chunkIndices = 0;
      }
      g_scratchRefChunkBase.push_back(chunkBase);
      g_scratchRefVbStart.push_back(totalVerts);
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
      run->chunks.push_back(chunk);
    }
    rb.chunkCount = (uint32)run->chunks.size() - rb.chunkStart;
    run->buckets.push_back(rb);
  }
  run->meshCount = totalMeshes;
  if (totalVerts == 0 || totalIndices == 0) {
    return true;
  }
  void *dev = RwD3D9GetCurrentD3DDevice();
  if (run->vb == nullptr || run->vbCapVerts < totalVerts) {
    if (run->vb != nullptr) {
      FreeVBBuffer(run->vb, run->vbCapVerts);
      run->vb = nullptr;
      run->vbCapBytes = 0;
      run->vbCapVerts = 0;
    }
    uint32 capVerts = 0;
    void *vb = AcquireVBBuffer(dev, totalVerts, &capVerts);
    if (vb == nullptr) {
      DropRunBuffers(run);
      return false;
    }
    run->vb = vb;
    run->vbOffset = 0;
    run->vbCapBytes = capVerts * kVertexStride;
    run->vbCapVerts = capVerts;
  }
  if (run->ib == nullptr || run->ibCapIndices < totalIndices) {
    if (run->ib != nullptr) {
      FreeIBBuffer(run->ib, run->ibCapIndices);
      run->ib = nullptr;
      run->ibCapIndices = 0;
    }
    uint32 capIndices = 0;
    void *ib = AcquireIBBuffer(dev, totalIndices, &capIndices);
    if (ib == nullptr) {
      DropRunBuffers(run);
      return false;
    }
    run->ib = ib;
    run->ibCapIndices = capIndices;
  }
  void *vbLocked = nullptr;
  if (FAILED(IDirect3DVertexBuffer9_Lock(
          (IDirect3DVertexBuffer9 *)run->vb, 0, 0, &vbLocked,
          D3DLOCK_DISCARD | D3DLOCK_NOSYSLOCK)) ||
      vbLocked == nullptr) {
    DropRunBuffers(run);
    return false;
  }
  void *ibLocked = nullptr;
  if (FAILED(IDirect3DIndexBuffer9_Lock(
          (IDirect3DIndexBuffer9 *)run->ib, 0, 0, &ibLocked,
          D3DLOCK_DISCARD | D3DLOCK_NOSYSLOCK)) ||
      ibLocked == nullptr) {
    IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)run->vb);
    DropRunBuffers(run);
    return false;
  }
  uint8 *dstVerts = (uint8 *)vbLocked;
  uint16 *dstIndices = (uint16 *)ibLocked;
  uint32 runningVerts = 0;
  uint32 runningIndices = 0;
  uint32 refIndex = 0;
  for (size_t bi = 0; bi < g_frameBuckets.size(); bi++) {
    Bucket *gb = g_frameBuckets[bi];
    for (size_t ri = 0; ri < gb->refs.size(); ri++, refIndex++) {
      AtomicCache *ac = gb->refs[ri].cache;
      const uint16 mi = gb->refs[ri].meshIndex;
      const RxD3D9InstanceData &mesh = ac->meshes[mi];
      const uint32 nv = mesh.numVertices;
      const uint32 ni = ac->listCount[mi];
      const uint32 vertexOffsetInChunk =
          g_scratchRefVbStart[refIndex] - g_scratchRefChunkBase[refIndex];
      memcpy(dstVerts + (size_t)runningVerts * kVertexStride,
             ac->verts.data() + (size_t)mesh.minVert * kVertexStride,
             (size_t)nv * kVertexStride);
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
  }
  IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)run->ib);
  IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)run->vb);
  if (uploadedBytes != nullptr)
    *uploadedBytes += (uint64)totalVerts * kVertexStride +
                      (uint64)totalIndices * sizeof(uint16);
  return true;
}

void PruneCaches() {
  uint32 keepAfter =
      g_pruneStamp > kPruneCycles ? g_pruneStamp - kPruneCycles : 0;
  for (auto it = g_atomicCaches.begin(); it != g_atomicCaches.end();) {
    AtomicCache *ac = it->second;
    if (ac->lastUsedCycle < keepAfter) {
      it = g_atomicCaches.erase(it);
      delete ac;
    } else {
      ++it;
    }
  }
  for (auto it = g_runs.begin(); it != g_runs.end();) {
    RunCache *run = it->second;
    if (run->lastUsedCycle < keepAfter) {
      ReleaseRunBuffers(run);
      delete run;
      it = g_runs.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = g_buckets.begin(); it != g_buckets.end();) {
    Bucket *b = it->second;
    if (b->lastUsedCycle < keepAfter) {
      delete b;
      it = g_buckets.erase(it);
    } else {
      ++it;
    }
  }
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
  if (g_toggle != 0)
    EnsureDeviceReleaseCallback();
  return g_toggle != 0;
}

void CBuildingBatch::BeginPass() {
  g_runKey = 0;
  g_pruneStamp++;
  if (g_pruneStamp == 0)
    g_pruneStamp = 1;
  if ((g_pruneStamp % kPruneCycles) == 0)
    PruneCaches();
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
      geometry->numTexCoordSets < 0 || geometry->numTexCoordSets > 1 ||
      (geometry->numTexCoordSets == 1 && geometry->texCoords[0] == nullptr) ||
      geometry->morphTarget == nullptr ||
      geometry->morphTarget[0].verts == nullptr ||
      ((geometry->flags & rpGEOMETRYNORMALS) &&
       geometry->morphTarget[0].normals == nullptr)) {
    PerfMonitorCountBatchReject(6);
    return QUEUE_NONE;
  }
  RwFrame *frame = RpAtomicGetFrame(atomic);
  const RwMatrix *ltm = frame != nullptr ? RwFrameGetLTM(frame) : nullptr;
  if (ltm == nullptr || MatrixNeedsNormalize(ltm)) {
    PerfMonitorCountBatchReject(7);
    return QUEUE_NONE;
  }
  if (AtomicHasLocalLight(atomic)) {
    PerfMonitorCountBatchReject(8);
    return QUEUE_NONE;
  }
  const uint32 useDec3N =
      (_RwD3D9DeviceCaps.DeclTypes & D3DDTCAPS_DEC3N) ? 1u : 0u;
  int cacheReject = 0;
  AtomicCache *ac = GetAtomicCache(atomic, geometry, ltm, geometry->flags,
                                   useDec3N, &cacheReject);
  if (ac == nullptr) {
    PerfMonitorCountBatchReject(cacheReject != 0 ? cacheReject : 9);
    return QUEUE_NONE;
  }
  if (!ac->anyOpaque) {
    PerfMonitorCountBatchReject(10);
    return QUEUE_NONE;
  }
  const uint32 prefixOpaque = ac->prefixOpaque;
  if (!ac->allOpaque && prefixOpaque == 0) {
    PerfMonitorCountBatchReject(11);
    return QUEUE_NONE;
  }
  _rwD3D9MeshFrustumCache frustumCache;
  _rwD3D9BuildMeshFrustumCache(ltm, &frustumCache);
  static std::vector<uint32> visibleOpaque;
  visibleOpaque.clear();
  const uint32 candidateCount =
      ac->allOpaque ? (uint32)ac->meshes.size() : prefixOpaque;
  for (uint32 i = 0; i < candidateCount; i++) {
    if (!ac->opaque[i])
      continue;
    if (!_rwD3D9MeshVisibleCached(&ac->meshes[i], ltm, &frustumCache))
      continue;
    visibleOpaque.push_back(i);
  }
  if (!ac->allOpaque && visibleOpaque.empty()) {
    return QUEUE_NONE;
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
    key.layoutMask = ac->layoutMask;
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
      b->layoutMask = ac->layoutMask;
      b->lastUsedCycle = g_pruneStamp;
      b->touchedCycle = 0;
      g_buckets[key] = b;
    }
    if (b->touchedCycle != g_cycleStamp) {
      b->refs.clear();
      b->ids.clear();
      b->touchedCycle = g_cycleStamp;
      b->material = mat;
      b->lastUsedCycle = g_pruneStamp;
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
  if (ac->allOpaque) {
    g_skipAtomic = nullptr;
    g_skipMask = 0;
    g_skipActive = false;
    return QUEUE_FULL;
  }
  uint64 mask = 0;
  for (uint32 i = 0; i < prefixOpaque && i < 64; i++)
    mask |= (1ull << i);
  g_skipAtomic = atomic;
  g_skipMask = mask;
  g_skipActive = true;
  return QUEUE_PARTIAL;
}

bool CBuildingBatch::Flush() {
  if (!IsEnabled() || g_frameBuckets.empty()) {
    g_frameEntities.clear();
    return false;
  }
  PerfMonitorBeginScenePart(PERF_SCENE_PART_BATCH_DRAW);
  void *dev = RwD3D9GetCurrentD3DDevice();
  if (dev != g_lastDevice) {
    ClearDeviceStateOnChange();
    g_lastDevice = dev;
  }

  RunCache *run = nullptr;
  auto rit = g_runs.find(g_runKey);
  if (rit != g_runs.end()) {
    run = rit->second;
  } else {
    run = new RunCache();
    run->runKey = g_runKey;
    run->lastUsedCycle = g_pruneStamp;
    run->meshCount = 0;
    run->builtStateHash = 0;
    run->pendingStateHash = 0;
    run->pendingStamp = 0;
    run->vb = nullptr;
    run->vbOffset = 0;
    run->vbCapBytes = 0;
    run->vbCapVerts = 0;
    run->ib = nullptr;
    run->ibCapIndices = 0;
    g_runs[g_runKey] = run;
  }
  run->lastUsedCycle = g_pruneStamp;

  g_compareIds.clear();
  uint64_t stateHash = 1469598103934665603ULL;
  for (size_t bi = 0; bi < g_frameBuckets.size(); bi++) {
    Bucket *b = g_frameBuckets[bi];
    const uint64_t keyWords[7] = {(uint64_t)(uintptr_t)b->key.texture,
                                  b->key.color,
                                  b->key.ambientBits,
                                  b->key.diffuseBits,
                                  b->key.specularBits,
                                  b->key.flags,
                                  b->key.layoutMask};
    for (int w = 0; w < 7; w++) {
      stateHash ^= keyWords[w];
      stateHash *= 1099511628211ULL;
    }
    g_compareIds.insert(g_compareIds.end(), b->ids.begin(), b->ids.end());
  }
  bool same = run->builtStateHash == stateHash &&
              g_compareIds.size() == run->builtIds.size();
  if (same) {
    for (size_t i = 0; i < g_compareIds.size(); i++) {
      const MeshId &a = g_compareIds[i];
      const MeshId &c = run->builtIds[i];
      if (a.cacheId != c.cacheId || a.version != c.version ||
          a.meshIndex != c.meshIndex) {
        same = false;
        break;
      }
    }
  }
  int totalMeshes = 0;
  int totalDraws = 0;
  int rebuilt = 0;
  uint64_t uploadedBytes = 0;
  uint64_t totalPrimitives = 0;
  uint64_t totalVertices = 0;

  const bool haveBuffers = run->vb != nullptr && run->ib != nullptr;
  bool fallback = false;
  if (same) {
    run->pendingStamp = 0;
    run->pendingIds.clear();
  } else if (haveBuffers) {
    // The run changes constantly while the camera or traffic moves. Rebuild
    // only after the same new composition has been seen twice in a row;
    // otherwise draw the queued entities through the original path. The
    // previous pass pins the upper bound on the rebuild rate to one pass.
    const bool repeated = run->pendingStamp != 0 &&
                          run->pendingStamp + 1 == g_pruneStamp &&
                          run->pendingStateHash == stateHash &&
                          run->pendingIds == g_compareIds;
    if (!repeated) {
      run->pendingStateHash = stateHash;
      run->pendingIds = g_compareIds;
      run->pendingStamp = g_pruneStamp;
      fallback = true;
    }
  }
  if (!fallback && (!same || !haveBuffers)) {
    if (!RebuildRun(run, &uploadedBytes)) {
      fallback = true;
    } else {
      run->builtIds = g_compareIds;
      run->builtStateHash = stateHash;
      run->pendingStamp = 0;
      run->pendingIds.clear();
      rebuilt = 1;
    }
  }
  if (fallback) {
    EndEntity();
    PerfMonitorEndScenePart(PERF_SCENE_PART_BATCH_DRAW);
    return true;
  }

  for (size_t i = 0; i < g_frameEntities.size(); i++) {
    g_frameEntities[i]->m_nFlags.bImBeingRendered = true;
  }
  totalMeshes = (int)run->meshCount;
  if (!run->buckets.empty() && !run->chunks.empty()) {
    RwD3D9SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    RwD3D9SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
    RwD3D9SetRenderState(D3DRS_CLIPPING, TRUE);
    RwD3D9SetRenderState(D3DRS_NORMALIZENORMALS, FALSE);
    RwD3D9SetTransformWorld(nullptr);
    _rwD3D9SetPixelShader(nullptr);
    _rwD3D9SetVertexShader(nullptr);

    RwD3D9SetIndices(run->ib);
    RxD3D9VertexStream streams[RWD3D9_MAX_VERTEX_STREAMS];
    memset(streams, 0, sizeof(streams));
    streams[0].vertexBuffer = run->vb;
    streams[0].stride = kVertexStride;
    streams[0].managed = TRUE;
    _rwD3D9SetStreams(streams, FALSE);

    const uint32 vbBase = 0;
    uint32 lastLayoutMask = 0xFFFFFFFFu;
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
    for (size_t bi = 0; bi < run->buckets.size(); bi++) {
      const RunBucket &rb = run->buckets[bi];
      Bucket *gb = g_frameBuckets[bi];
      if (rb.layoutMask != lastLayoutMask) {
        void *decl = GetLayoutDeclaration(rb.layoutMask);
        if (decl == nullptr)
          continue;
        RwD3D9SetVertexDeclaration(decl);
        lastLayoutMask = rb.layoutMask;
      }
      const uint32 lightFlags =
          gb->flags & (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS);
      if (lightFlags != lastLightFlags) {
        RpAtomic *rep = gb->refs.empty() ? nullptr : gb->refs[0].cache->atomic;
        if (rep != nullptr &&
            (rep->geometry->flags & (rpGEOMETRYLIGHT | rpGEOMETRYNORMALS)) ==
                lightFlags) {
          _rwD3D9AtomicDefaultLightingCallback(rep);
          RwUInt32 lit = 0;
          RwD3D9GetRenderState(D3DRS_LIGHTING, &lit);
          lighting = lit != 0;
          lastLightFlags = lightFlags;
        } else {
          lastLightFlags = 0xFFFFFFFFu;
        }
      }
      const bool textured =
          (gb->flags & (rxGEOMETRY_TEXTURED | rxGEOMETRY_TEXTURED2)) != 0;
      RwD3D9SetTexture(textured ? (RwTexture *)gb->key.texture : NULL, 0);
      if (!havePrev || textured != prevTextured) {
        ApplyStage0Ops(textured);
        prevTextured = textured;
      }
      if (lighting) {
        const bool sameSurface =
            havePrev && prevLighting && prevFlags == gb->flags &&
            prevColor == gb->key.color && prevAmbient == gb->key.ambientBits &&
            prevDiffuse == gb->key.diffuseBits &&
            prevSpecular == gb->key.specularBits;
        if (!sameSurface) {
          RwD3D9SetSurfaceProperties(&gb->material->surfaceProps,
                                     &gb->material->color, gb->flags);
        }
      }
      havePrev = true;
      prevLighting = lighting;
      prevFlags = gb->flags;
      prevColor = gb->key.color;
      prevAmbient = gb->key.ambientBits;
      prevDiffuse = gb->key.diffuseBits;
      prevSpecular = gb->key.specularBits;

      for (uint32 ci = 0; ci < rb.chunkCount; ci++) {
        const DrawChunk &chunk = run->chunks[rb.chunkStart + ci];
        PerfMonitorCountDrawKind(PERF_DRAW_BUILDING);
        _rwD3D9DrawIndexedPrimitive(
            D3DPT_TRIANGLELIST, (RwInt32)(vbBase + chunk.baseVertex), 0,
            chunk.numVertices, chunk.startIndex, chunk.indexCount / 3);
        totalPrimitives += chunk.indexCount / 3;
        totalVertices += chunk.numVertices;
        totalDraws++;
      }
    }
    RwD3D9SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    RwD3D9SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    RwD3D9SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
    RwD3D9SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS,
                               D3DTTFF_DISABLE);
  }

  for (size_t i = 0; i < g_frameEntities.size(); i++) {
    g_frameEntities[i]->m_nFlags.bImBeingRendered = false;
  }
  for (size_t i = 0; i < g_frameBuckets.size(); i++) {
    g_frameBuckets[i]->refs.clear();
  }
  PerfMonitorAddBuildingBatch(totalMeshes, totalDraws, rebuilt, uploadedBytes,
                              totalPrimitives, totalVertices);
  g_frameBuckets.clear();
  g_frameEntities.clear();
  g_cycleStamp++;
  if (g_cycleStamp == 0)
    g_cycleStamp = 1;
  g_runKey = 0;
  PerfMonitorEndScenePart(PERF_SCENE_PART_BATCH_DRAW);
}

int CBuildingBatch::PendingEntityCount() {
  return (int)g_frameEntities.size();
}

CEntity *CBuildingBatch::PendingEntity(int index) {
  if (index < 0 || index >= (int)g_frameEntities.size())
    return nullptr;
  return g_frameEntities[index];
}

void CBuildingBatch::FinishFallback() {
  EndEntity();
  for (size_t i = 0; i < g_frameEntities.size(); i++) {
    g_frameEntities[i]->m_nFlags.bImBeingRendered = false;
  }
  for (size_t i = 0; i < g_frameBuckets.size(); i++) {
    g_frameBuckets[i]->refs.clear();
  }
  PerfMonitorCountBatchFallback((int)g_frameEntities.size());
  g_frameBuckets.clear();
  g_frameEntities.clear();
  g_cycleStamp++;
  if (g_cycleStamp == 0)
    g_cycleStamp = 1;
  g_runKey = 0;
}

#else

bool CBuildingBatch::IsEnabled() { return false; }

void CBuildingBatch::BeginPass() {}

bool CBuildingBatch::WantsEntity(const CEntity *) { return false; }

void CBuildingBatch::EndEntity() {}

bool CBuildingBatch::ShouldSkipMesh(const void *, int) { return false; }

bool CBuildingBatch::IsSkipActive() { return false; }

int CBuildingBatch::QueueEntity(CEntity *) { return QUEUE_NONE; }

bool CBuildingBatch::Flush() { return false; }

int CBuildingBatch::PendingEntityCount() { return 0; }

CEntity *CBuildingBatch::PendingEntity(int) { return nullptr; }

void CBuildingBatch::FinishFallback() {}

#endif
