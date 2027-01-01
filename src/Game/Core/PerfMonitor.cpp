#include "PerfMonitor.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

/* <windows.h> ahead of the other Windows headers */
#include <intrin.h>
#include <psapi.h>
#endif

#include "../Animation/CutsceneMgr.h"
#include "../FrontEnd/Frontend.h"
#include "../Peds/Ped.h"
#include "../Peds/PlayerPed.h"
#include "../Renderer/sprite2d.h"
#include "../Renderer/weather.h"
#include "../skeleton/skeleton.h"
#include "Camera.h"
#include "Clock.h"
#include "Game.h"
#include "player.h"

#include <rwcore.h>

#include <algorithm>
#include <chrono>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

#if defined(__linux__)
#include <unistd.h>
#endif

extern "C" float PortRenderScale(void);
extern uint32 gGameState;

extern "C" int PerfMonitorEnabled = 0;
extern "C" int PerfMonitorDeepEnabled = 0;

namespace {

const int kRolling = 120;
const unsigned int kAtlasWidth = 128;
const unsigned int kAtlasHeight = 64;
const int kAtlasColumns = 16;
const int kAtlasCell = 8;

struct PerfCounters {
  uint64_t drawCalls;
  uint64_t primitives;
  uint64_t vertices;
  uint64_t indices;
  uint64_t upDraws;
  uint64_t drawKinds[PERF_DRAW_COUNT];
  uint64_t state[PERF_STATE_COUNT];
  uint64_t materialSets;
  uint64_t culledMeshes;
  uint64_t culledEntities;
  uint64_t occludedEntities;
  uint64_t visOccluders;
  uint64_t visOccluderTriangles;
  uint64_t visTested;
  uint64_t visCulled;
  uint64_t batchMeshes;
  uint64_t batchDraws;
  uint64_t batchRebuilt;
  uint64_t batchBytes;
  uint64_t batchPrimitives;
  uint64_t batchVertices;
  uint64_t batchAtomics;
  uint64_t batchRuns;
  uint64_t batchFallback;
  uint64_t batchReject[16];
  uint64_t scenePartUs[PERF_SCENE_PART_COUNT];
  uint64_t scenePartDraws[PERF_SCENE_PART_COUNT];
  uint64_t scenePartD3DUs[PERF_SCENE_PART_COUNT];
  uint64_t d3dUs[PERF_D3D_COUNT];
  uint64_t deepStateIds[256];
  uint64_t deepBuildingAtomics;
  uint64_t deepBuildingAtomicsCulled;
  uint64_t deepBuildingMeshes;
  uint64_t deepBuildingTranslucentMeshes;
  uint64_t deepBuildingUniqueTextures;
  uint64_t deepBuildingUniqueBuckets;
  uint64_t deepBuildingRepeatedAtomics;
  uint64_t deepBuildingRepeatedDraws;
};

struct PerfFrame {
  uint64_t dtUs;
  uint64_t workUs;
  uint64_t phasesUs[PERF_PHASE_COUNT];
  PerfCounters counters;
  int menu;
};

struct PerfAgg {
  int frames;
  uint64_t dtSumUs;
  uint64_t dtMinUs;
  uint64_t dtMaxUs;
  uint64_t workSumUs;
  uint64_t phaseSumUs[PERF_PHASE_COUNT];
  PerfCounters counters;
  std::vector<double> dtSamples;
};

struct PerfSavedState {
  void *textureRaster;
  RwUInt32 textureFilter;
  RwUInt32 textureAddress;
  RwUInt32 zTest;
  RwUInt32 zWrite;
  RwUInt32 vertexAlpha;
  RwUInt32 srcBlend;
  RwUInt32 dstBlend;
  RwUInt32 cullMode;
  RwUInt32 fog;
};

struct PerfGlyph {
  char ch;
  unsigned char rows[7];
};

const PerfGlyph kGlyphs[] = {
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}},
    {':', {0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00}},
    {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
    {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
    {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}},
    {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
    {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
    {'#', {0x0A, 0x1F, 0x0A, 0x0A, 0x0A, 0x1F, 0x0A}},
    {'*', {0x00, 0x15, 0x0E, 0x1F, 0x0E, 0x15, 0x00}},
    {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
};

int gGlyphIndex[128];
bool gGlyphMapReady = false;

void EnsureGlyphMap() {
  if (gGlyphMapReady) {
    return;
  }
  for (int i = 0; i < 128; i++) {
    gGlyphIndex[i] = -1;
  }
  for (int i = 0; i < (int)(sizeof(kGlyphs) / sizeof(kGlyphs[0])); i++) {
    gGlyphIndex[(unsigned char)kGlyphs[i].ch] = i;
  }
  gGlyphMapReady = true;
}

uint64_t NowUs() {
  return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

double UsToMs(uint64_t us) { return (double)us / 1000.0; }

uint64_t DeepNowCycles() {
#ifdef _WIN32
  return (uint64_t)__rdtsc();
#else
  return NowUs();
#endif
}

const char *LowerEq(const char *value, const char *literal) {
  if (value == nullptr || literal == nullptr) {
    return nullptr;
  }
  while (*value && *literal) {
    char a = *value++;
    char b = *literal++;
    if (a >= 'A' && a <= 'Z') {
      a = (char)(a - 'A' + 'a');
    }
    if (a != b) {
      return nullptr;
    }
  }
  return (*value == '\0' && *literal == '\0') ? value : nullptr;
}

bool EnvBool(const char *name) {
  const char *v = getenv(name);
  if (v == nullptr || *v == '\0' || strcmp(v, "0") == 0) {
    return false;
  }
  return LowerEq(v, "false") == nullptr && LowerEq(v, "off") == nullptr &&
         LowerEq(v, "no") == nullptr;
}

FILE *gLogFile = nullptr;
FILE *gFramesFile = nullptr;
bool gOverlay = false;
bool gDeep = false;
bool gInitialised = false;
bool gShutdown = false;
uint64_t gIntervalUs = 1000000;
uint64_t gStartUs = 0;
uint64_t gLastSampleUs = 0;
uint64_t gFrameStartUs = 0;
uint64_t gFrameEndUs = 0;
uint64_t gPhaseStartUs[PERF_PHASE_COUNT];
bool gHaveFrame = false;
PerfFrame gCurrentFrame;
PerfAgg gInterval;
PerfAgg gOverall;
uint64_t gTotalFrames = 0;
uint64_t gRenderStateIdCounts[256];
uint64_t gScenePartStartUs[PERF_SCENE_PART_COUNT];
int gScenePartStack[16];
int gScenePartDepth = 0;
uint64_t gD3DCallStart[PERF_D3D_COUNT];
double gDeepCyclesPerUs = 1.0;

uint32_t DeepHash64(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return (uint32_t)x;
}

struct DeepHashSet {
  static const int kCapacity = 16384;
  uint64_t keys[kCapacity];
  uint32_t stamps[kCapacity];
  uint32_t stamp;
  void Init() { Reset(); }
  void Reset() {
    memset(stamps, 0, sizeof(stamps));
    stamp = 1;
  }
  void NextFrame() {
    stamp++;
    if (stamp == 0) {
      memset(stamps, 0, sizeof(stamps));
      stamp = 1;
    }
  }
  /* true when key was not in the set this frame */
  bool Insert(uint64_t key) {
    uint32_t h = DeepHash64(key) & (kCapacity - 1);
    while (stamps[h] == stamp) {
      if (keys[h] == key) {
        return false;
      }
      h = (h + 1) & (kCapacity - 1);
    }
    stamps[h] = stamp;
    keys[h] = key;
    return true;
  }
};

DeepHashSet gDeepTextures;
DeepHashSet gDeepBuckets;
DeepHashSet gDeepGeometries;

uint64_t gRollingDtUs[kRolling];
int gRollingPos = 0;
int gRollingCount = 0;

int gLastMenu = -1;
int gLastCutscene = -1;
int gLastGameState = -1;
int gLastArea = -1;

char gRendererName[32] = "unknown";
uint64_t gMemWorkingSetKB = 0;
uint64_t gMemPrivateKB = 0;

RwRaster *gOverlayFont = nullptr;
RwTexture *gOverlayFontTexture = nullptr;
bool gOverlayInitTried = false;

static const int kOverlayMaxVerts = 4096;
RwIm2DVertex gOverlayVerts[kOverlayMaxVerts];
RwImVertexIndex gOverlayIndices[kOverlayMaxVerts / 4 * 6];
int gOverlayNumVerts = 0;
int gOverlayNumIndices = 0;

void ResetCounters(PerfCounters *counters) {
  memset(counters, 0, sizeof(*counters));
}

void ResetAgg(PerfAgg *agg) {
  agg->frames = 0;
  agg->dtSumUs = 0;
  agg->dtMinUs = 0;
  agg->dtMaxUs = 0;
  agg->workSumUs = 0;
  for (int i = 0; i < PERF_PHASE_COUNT; i++) {
    agg->phaseSumUs[i] = 0;
  }
  ResetCounters(&agg->counters);
  agg->dtSamples.clear();
}

void AddCounters(PerfCounters *to, const PerfCounters *from) {
  to->drawCalls += from->drawCalls;
  to->primitives += from->primitives;
  to->vertices += from->vertices;
  to->indices += from->indices;
  to->upDraws += from->upDraws;
  for (int i = 0; i < PERF_DRAW_COUNT; i++) {
    to->drawKinds[i] += from->drawKinds[i];
  }
  for (int i = 0; i < PERF_STATE_COUNT; i++) {
    to->state[i] += from->state[i];
  }
  to->materialSets += from->materialSets;
  to->culledMeshes += from->culledMeshes;
  to->culledEntities += from->culledEntities;
  to->occludedEntities += from->occludedEntities;
  to->visOccluders += from->visOccluders;
  to->visOccluderTriangles += from->visOccluderTriangles;
  to->visTested += from->visTested;
  to->visCulled += from->visCulled;
  to->batchMeshes += from->batchMeshes;
  to->batchDraws += from->batchDraws;
  to->batchRebuilt += from->batchRebuilt;
  to->batchBytes += from->batchBytes;
  to->batchPrimitives += from->batchPrimitives;
  to->batchVertices += from->batchVertices;
  to->batchAtomics += from->batchAtomics;
  to->batchRuns += from->batchRuns;
  to->batchFallback += from->batchFallback;
  for (int i = 0; i < 16; i++) {
    to->batchReject[i] += from->batchReject[i];
  }
  for (int i = 0; i < PERF_SCENE_PART_COUNT; i++) {
    to->scenePartUs[i] += from->scenePartUs[i];
    to->scenePartDraws[i] += from->scenePartDraws[i];
    to->scenePartD3DUs[i] += from->scenePartD3DUs[i];
  }
  for (int i = 0; i < PERF_D3D_COUNT; i++) {
    to->d3dUs[i] += from->d3dUs[i];
  }
  for (int i = 0; i < 256; i++) {
    to->deepStateIds[i] += from->deepStateIds[i];
  }
  to->deepBuildingAtomics += from->deepBuildingAtomics;
  to->deepBuildingAtomicsCulled += from->deepBuildingAtomicsCulled;
  to->deepBuildingMeshes += from->deepBuildingMeshes;
  to->deepBuildingTranslucentMeshes += from->deepBuildingTranslucentMeshes;
  to->deepBuildingUniqueTextures += from->deepBuildingUniqueTextures;
  to->deepBuildingUniqueBuckets += from->deepBuildingUniqueBuckets;
  to->deepBuildingRepeatedAtomics += from->deepBuildingRepeatedAtomics;
  to->deepBuildingRepeatedDraws += from->deepBuildingRepeatedDraws;
}

void AddFrame(PerfAgg *agg, const PerfFrame *frame) {
  if (agg->frames == 0) {
    agg->dtMinUs = frame->dtUs;
    agg->dtMaxUs = frame->dtUs;
  } else {
    if (frame->dtUs < agg->dtMinUs) {
      agg->dtMinUs = frame->dtUs;
    }
    if (frame->dtUs > agg->dtMaxUs) {
      agg->dtMaxUs = frame->dtUs;
    }
  }
  agg->frames++;
  agg->dtSumUs += frame->dtUs;
  agg->workSumUs += frame->workUs;
  for (int i = 0; i < PERF_PHASE_COUNT; i++) {
    agg->phaseSumUs[i] += frame->phasesUs[i];
  }
  AddCounters(&agg->counters, &frame->counters);
  agg->dtSamples.push_back((double)frame->dtUs);
}

void UpdateMemory() {
#ifdef _WIN32
  static BOOL(WINAPI * getProcessMemoryInfo)(HANDLE, PROCESS_MEMORY_COUNTERS *,
                                             DWORD) = nullptr;
  static bool tried = false;
  if (!tried) {
    tried = true;
    HMODULE psapi = LoadLibraryA("psapi.dll");
    if (psapi) {
      getProcessMemoryInfo =
          (BOOL(WINAPI *)(HANDLE, PROCESS_MEMORY_COUNTERS *,
                          DWORD))GetProcAddress(psapi, "GetProcessMemoryInfo");
    }
  }
  if (getProcessMemoryInfo) {
    PROCESS_MEMORY_COUNTERS counters;
    memset(&counters, 0, sizeof(counters));
    counters.cb = sizeof(counters);
    if (getProcessMemoryInfo(GetCurrentProcess(), &counters,
                             sizeof(counters))) {
      gMemWorkingSetKB = (uint64_t)counters.WorkingSetSize / 1024;
      gMemPrivateKB = (uint64_t)counters.PagefileUsage / 1024;
      return;
    }
  }
#elif defined(__linux__)
  FILE *f = fopen("/proc/self/statm", "r");
  if (f) {
    unsigned long size = 0, resident = 0;
    if (fscanf(f, "%lu %lu", &size, &resident) == 2) {
      long page = sysconf(_SC_PAGESIZE);
      gMemWorkingSetKB =
          (uint64_t)resident * (uint64_t)(page > 0 ? page : 4096) / 1024;
      gMemPrivateKB = gMemWorkingSetKB;
    }
    fclose(f);
    return;
  }
#endif
  gMemWorkingSetKB = 0;
  gMemPrivateKB = 0;
}

void WriteJsonString(FILE *file, const char *text) {
  fputc('"', file);
  if (text) {
    for (const char *p = text; *p; p++) {
      if (*p == '"' || *p == '\\') {
        fputc('\\', file);
        fputc(*p, file);
      } else if ((unsigned char)*p < 0x20) {
        fprintf(file, "\\u%04x", (unsigned char)*p);
      } else {
        fputc(*p, file);
      }
    }
  }
  fputc('"', file);
}

double PercentileSorted(const std::vector<double> &sorted, double p) {
  if (sorted.empty()) {
    return 0.0;
  }
  int index = (int)ceil(p * (double)sorted.size()) - 1;
  if (index < 0) {
    index = 0;
  }
  if (index >= (int)sorted.size()) {
    index = (int)sorted.size() - 1;
  }
  return sorted[(size_t)index] / 1000.0;
}

double PhaseAvgMs(const PerfAgg *agg, int phase) {
  if (agg->frames == 0) {
    return 0.0;
  }
  return UsToMs(agg->phaseSumUs[phase] / (uint64_t)agg->frames);
}

double AvgCount(uint64_t total, int frames) {
  return frames > 0 ? (double)total / (double)frames : 0.0;
}

double AvgUsMs(uint64_t totalUs, int frames) {
  return frames > 0 ? UsToMs(totalUs / (uint64_t)frames) : 0.0;
}

static const char *kScenePartNames[PERF_SCENE_PART_COUNT] = {
    "prep",
    "world",
    "entities",
    "fading",
    "effects",
    "postfx",
    "construct",
    "prerender",
    "fade_ents",
    "alpha_edges",
    "roads",
    "water",
    "shadows",
    "plants",
    "shadow_update",
    "shadow_static",
    "shadow_stored",
    "shadow_stencil",
    "construct_occ",
    "construct_scan",
    "construct_lods",
    "construct_stream",
    "prerender_lods",
    "prerender_vis",
    "building_cb",
    "get_on_screen",
    "is_occluded",
    "scan_setup",
    "proc_streaming",
    "proc_scripts",
    "proc_population",
    "proc_world",
    "proc_camera",
    "pre_peds",
    "pre_rt_shadow",
    "proc_shadow_vol",
    "proc_bld_update",
    "proc_fx",
    "proc_water_pre",
    "proc_pad",
    "proc_pickups",
    "proc_carctrl",
    "rt_shadow_cam",
    "rt_shadow_post",
    "proc_shadow_vol_bld",
    "proc_shadow_vol_veh",
    "vis_build",
    "vis_test",
    "batch_draw"};
static const char *kD3DCallNames[PERF_D3D_COUNT] = {
    "draw_indexed", "draw",        "draw_up",   "texture",
    "render_state", "tex_stage",   "sampler",   "stream",
    "indices",      "declaration", "transform", "shader",
    "constants",    "material",    "lights",    "other"};

void WriteScenePartsJson(FILE *file, const PerfCounters *c, int frames) {
  fputc('{', file);
  for (int i = 0; i < PERF_SCENE_PART_COUNT; i++) {
    if (i > 0) {
      fputc(',', file);
    }
    fprintf(file, "\"%s\":%.2f", kScenePartNames[i],
            AvgUsMs(c->scenePartUs[i], frames));
  }
  fputc('}', file);
}

void WriteScenePartDrawsJson(FILE *file, const PerfCounters *c, int frames) {
  fputc('{', file);
  for (int i = 0; i < PERF_SCENE_PART_COUNT; i++) {
    if (i > 0) {
      fputc(',', file);
    }
    fprintf(file, "\"%s\":%.2f", kScenePartNames[i],
            AvgCount(c->scenePartDraws[i], frames));
  }
  fputc('}', file);
}

void WriteScenePartD3DJson(FILE *file, const PerfCounters *c, int frames) {
  fputc('{', file);
  for (int i = 0; i < PERF_SCENE_PART_COUNT; i++) {
    if (i > 0) {
      fputc(',', file);
    }
    const double ms = frames > 0
                          ? ((double)c->scenePartD3DUs[i] / gDeepCyclesPerUs) /
                                (double)frames / 1000.0
                          : 0.0;
    fprintf(file, "\"%s\":%.3f", kScenePartNames[i], ms);
  }
  fputc('}', file);
}

void WriteD3DTimeJson(FILE *file, const PerfCounters *c, int frames) {
  fputc('{', file);
  for (int i = 0; i < PERF_D3D_COUNT; i++) {
    if (i > 0) {
      fputc(',', file);
    }
    const double ms = frames > 0 ? ((double)c->d3dUs[i] / gDeepCyclesPerUs) /
                                       (double)frames / 1000.0
                                 : 0.0;
    fprintf(file, "\"%s\":%.3f", kD3DCallNames[i], ms);
  }
  fputc('}', file);
}

void WriteTopRenderStatesJson(FILE *file, const uint64_t *counts, int frames) {
  bool used[256];
  memset(used, 0, sizeof(used));
  fputc('[', file);
  int written = 0;
  for (int n = 0; n < 12; n++) {
    int best = -1;
    for (int id = 0; id < 256; id++) {
      if (counts[id] == 0 || used[id]) {
        continue;
      }
      if (best < 0 || counts[id] > counts[best]) {
        best = id;
      }
    }
    if (best < 0) {
      break;
    }
    used[best] = true;
    if (written > 0) {
      fputc(',', file);
    }
    fprintf(file, "[%d,%.2f]", best, AvgCount(counts[best], frames));
    written++;
  }
  fputc(']', file);
}

void EmitEvent(const char *name, int gameState, int menu, int cutscene,
               int area, float renderScale) {
  if (!gLogFile) {
    return;
  }
  double t = UsToMs(NowUs() - gStartUs) / 1000.0;
  fprintf(gLogFile, "{\"type\":\"event\",\"t\":%.3f,\"name\":", t);
  WriteJsonString(gLogFile, name);
  fprintf(gLogFile,
          ",\"game_state\":%d,\"menu\":%d,\"cutscene\":%d,\"area\":%d,"
          "\"render_scale\":%.3f}\n",
          gameState, menu, cutscene, area, renderScale);
  fflush(gLogFile);
}

void EmitOverlayEvent(const char *name) {
  EmitEvent(name, (int)gGameState, FrontEndMenuManager.m_bMenuActive ? 1 : 0,
            CCutsceneMgr::IsCutsceneRunning() ? 1 : 0, CGame::currArea,
            PortRenderScale());
}

void WriteCountersJson(FILE *file, const PerfCounters *c, int frames) {
  fprintf(
      file,
      "{\"draw_calls\":%.2f,\"primitives\":%.2f,\"vertices\":%.2f,"
      "\"indices\":%.2f,\"up_draws\":%.2f,\"culled_meshes\":%.2f,"
      "\"culled_entities\":%.2f,\"occluded_entities\":%.2f,"
      "\"vis_occluders\":%.2f,\"vis_triangles\":%.2f,"
      "\"vis_tested\":%.2f,\"vis_culled\":%.2f,"
      "\"batch_meshes\":%.2f,\"batch_draws\":%.2f,"
      "\"batch_rebuilt\":%.2f,\"batch_kb\":%.2f,"
      "\"batch_prims\":%.2f,\"batch_verts\":%.2f,"
      "\"batch_atomics\":%.2f,\"batch_runs\":%.2f,\"batch_fallback\":%.2f,"
      "\"batch_reject\":[",
      AvgCount(c->drawCalls, frames), AvgCount(c->primitives, frames),
      AvgCount(c->vertices, frames), AvgCount(c->indices, frames),
      AvgCount(c->upDraws, frames), AvgCount(c->culledMeshes, frames),
      AvgCount(c->culledEntities, frames),
      AvgCount(c->occludedEntities, frames), AvgCount(c->visOccluders, frames),
      AvgCount(c->visOccluderTriangles, frames), AvgCount(c->visTested, frames),
      AvgCount(c->visCulled, frames), AvgCount(c->batchMeshes, frames),
      AvgCount(c->batchDraws, frames), AvgCount(c->batchRebuilt, frames),
      ((double)c->batchBytes / 1024.0) / (frames > 0 ? (double)frames : 1.0),
      AvgCount(c->batchPrimitives, frames), AvgCount(c->batchVertices, frames),
      AvgCount(c->batchAtomics, frames), AvgCount(c->batchRuns, frames),
      AvgCount(c->batchFallback, frames));
  for (int i = 0; i < 16; i++) {
    fprintf(file, "%s%.2f", i ? "," : "", AvgCount(c->batchReject[i], frames));
  }
  fputs("]}", file);
}

void WriteStateJson(FILE *file, const PerfCounters *c, int frames) {
  fprintf(
      file,
      "{\"total\":%.2f,\"render\":%.2f,\"texture_stage\":%.2f,"
      "\"sampler\":%.2f,\"texture\":%.2f,\"vertex_shader\":%.2f,"
      "\"pixel_shader\":%.2f,\"vs_const\":%.2f,\"ps_const\":%.2f,"
      "\"transform\":%.2f,\"stream\":%.2f,\"indices\":%.2f,"
      "\"declaration\":%.2f,\"fvf\":%.2f,\"render_target\":%.2f,"
      "\"depth_stencil\":%.2f,\"clear\":%.2f}",
      AvgCount(
          c->state[PERF_STATE_RENDER] + c->state[PERF_STATE_TEXTURE_STAGE] +
              c->state[PERF_STATE_SAMPLER] + c->state[PERF_STATE_TEXTURE] +
              c->state[PERF_STATE_VERTEX_SHADER] +
              c->state[PERF_STATE_PIXEL_SHADER] +
              c->state[PERF_STATE_VS_CONST] + c->state[PERF_STATE_PS_CONST] +
              c->state[PERF_STATE_TRANSFORM] + c->state[PERF_STATE_STREAM] +
              c->state[PERF_STATE_INDICES] + c->state[PERF_STATE_DECLARATION] +
              c->state[PERF_STATE_FVF] + c->state[PERF_STATE_RENDER_TARGET] +
              c->state[PERF_STATE_DEPTH_STENCIL] + c->state[PERF_STATE_CLEAR],
          frames),
      AvgCount(c->state[PERF_STATE_RENDER], frames),
      AvgCount(c->state[PERF_STATE_TEXTURE_STAGE], frames),
      AvgCount(c->state[PERF_STATE_SAMPLER], frames),
      AvgCount(c->state[PERF_STATE_TEXTURE], frames),
      AvgCount(c->state[PERF_STATE_VERTEX_SHADER], frames),
      AvgCount(c->state[PERF_STATE_PIXEL_SHADER], frames),
      AvgCount(c->state[PERF_STATE_VS_CONST], frames),
      AvgCount(c->state[PERF_STATE_PS_CONST], frames),
      AvgCount(c->state[PERF_STATE_TRANSFORM], frames),
      AvgCount(c->state[PERF_STATE_STREAM], frames),
      AvgCount(c->state[PERF_STATE_INDICES], frames),
      AvgCount(c->state[PERF_STATE_DECLARATION], frames),
      AvgCount(c->state[PERF_STATE_FVF], frames),
      AvgCount(c->state[PERF_STATE_RENDER_TARGET], frames),
      AvgCount(c->state[PERF_STATE_DEPTH_STENCIL], frames),
      AvgCount(c->state[PERF_STATE_CLEAR], frames));
}

void WriteDrawCategoriesJson(FILE *file, const PerfCounters *c, int frames) {
  static const char *kNames[PERF_DRAW_COUNT] = {
      "world", "atomic", "building", "car",
      "im2d",  "im3d",   "vs",       "alpha_edges"};
  fputc('{', file);
  for (int i = 0; i < PERF_DRAW_COUNT; i++) {
    if (i > 0) {
      fputc(',', file);
    }
    fprintf(file, "\"%s\":%.2f", kNames[i], AvgCount(c->drawKinds[i], frames));
  }
  fputc('}', file);
}

void EmitSample() {
  if (!gLogFile || gInterval.frames == 0) {
    return;
  }
  UpdateMemory();
  std::vector<double> samples = gInterval.dtSamples;
  std::sort(samples.begin(), samples.end());
  double frameAvgMs = UsToMs(gInterval.dtSumUs / (uint64_t)gInterval.frames);
  double frameP50 = PercentileSorted(samples, 0.50);
  double frameP95 = PercentileSorted(samples, 0.95);
  double frameP99 = PercentileSorted(samples, 0.99);
  double workAvgMs = UsToMs(gInterval.workSumUs / (uint64_t)gInterval.frames);
  double waitAvgMs = frameAvgMs - workAvgMs;
  if (waitAvgMs < 0.0) {
    waitAvgMs = 0.0;
  }
  double phaseAvg[PERF_PHASE_COUNT];
  double phaseSum = 0.0;
  for (int i = 0; i < PERF_PHASE_COUNT; i++) {
    phaseAvg[i] = PhaseAvgMs(&gInterval, i);
    phaseSum += phaseAvg[i];
  }
  double otherAvg = workAvgMs - phaseSum;
  if (otherAvg < 0.0) {
    otherAvg = 0.0;
  }
  double fpsAvg = frameAvgMs > 0.0 ? 1000.0 / frameAvgMs : 0.0;
  double fpsMin = UsToMs(gInterval.dtMaxUs) > 0.0
                      ? 1000.0 / UsToMs(gInterval.dtMaxUs)
                      : 0.0;
  double fpsMax = UsToMs(gInterval.dtMinUs) > 0.0
                      ? 1000.0 / UsToMs(gInterval.dtMinUs)
                      : 0.0;
  double nowS = UsToMs(NowUs() - gStartUs) / 1000.0;

  fprintf(gLogFile,
          "{\"type\":\"sample\",\"t\":%.3f,\"interval_ms\":%.1f,"
          "\"frames\":%d,\"fps\":{\"avg\":%.2f,\"min\":%.2f,"
          "\"max\":%.2f},\"frame_ms\":{\"avg\":%.2f,\"min\":%.2f,"
          "\"max\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f},"
          "\"work_ms\":%.2f,\"wait_ms\":%.2f,\"phases\":{"
          "\"process\":%.2f,\"scene\":%.2f,\"menu\":%.2f,"
          "\"hud\":%.2f,\"present\":%.2f,\"other\":%.2f},",
          nowS, UsToMs(NowUs() - gLastSampleUs), gInterval.frames, fpsAvg,
          fpsMin, fpsMax, frameAvgMs, UsToMs(gInterval.dtMinUs),
          UsToMs(gInterval.dtMaxUs), frameP50, frameP95, frameP99, workAvgMs,
          waitAvgMs, phaseAvg[PERF_PHASE_PROCESS], phaseAvg[PERF_PHASE_SCENE],
          phaseAvg[PERF_PHASE_MENU], phaseAvg[PERF_PHASE_HUD],
          phaseAvg[PERF_PHASE_PRESENT], otherAvg);
  fprintf(gLogFile, "\"scene_parts\":");
  WriteScenePartsJson(gLogFile, &gInterval.counters, gInterval.frames);
  fprintf(gLogFile, ",\"scene_part_draws\":");
  WriteScenePartDrawsJson(gLogFile, &gInterval.counters, gInterval.frames);
  fprintf(gLogFile, ",\"draw\":");
  WriteCountersJson(gLogFile, &gInterval.counters, gInterval.frames);
  fprintf(gLogFile, ",\"state\":");
  WriteStateJson(gLogFile, &gInterval.counters, gInterval.frames);
  fprintf(gLogFile, ",\"draw_categories\":");
  WriteDrawCategoriesJson(gLogFile, &gInterval.counters, gInterval.frames);
  fprintf(gLogFile, ",\"material_sets\":%.2f",
          AvgCount(gInterval.counters.materialSets, gInterval.frames));
  fprintf(gLogFile,
          ",\"render\":{\"screen_w\":%d,\"screen_h\":%d,"
          "\"render_scale\":%.3f,\"renderer\":",
          (int)RsGlobal.screenWidth, (int)RsGlobal.screenHeight,
          PortRenderScale());
  WriteJsonString(gLogFile, gRendererName);
  CVector playerPos(0.0f, 0.0f, 0.0f);
  const CPlayerPed *player = FindPlayerPed();
  if (player != nullptr) {
    playerPos = player->GetPosition();
  }
  const CVector cameraPos = TheCamera.GetPosition();
  fprintf(gLogFile,
          "},\"game\":{\"state\":%d,\"menu\":%d,\"cutscene\":%d,\"area\":%d},"
          "\"player\":{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f},"
          "\"cam\":{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f},"
          "\"clock\":{\"h\":%d,\"m\":%d},"
          "\"weather\":{\"type\":%d,\"rain\":%.2f,\"fog\":%.2f},"
          "\"mem\":{\"working_set_mb\":%.1f,\"private_mb\":%.1f}",
          (int)gGameState, FrontEndMenuManager.m_bMenuActive ? 1 : 0,
          CCutsceneMgr::IsCutsceneRunning() ? 1 : 0, CGame::currArea,
          playerPos.x, playerPos.y, playerPos.z, cameraPos.x, cameraPos.y,
          cameraPos.z, (int)CClock::GetGameClockHours(),
          (int)CClock::GetGameClockMinutes(), (int)CWeather::NewWeatherType,
          CWeather::Rain, CWeather::Foggyness,
          (double)gMemWorkingSetKB / 1024.0, (double)gMemPrivateKB / 1024.0);
  if (gDeep && PerfMonitorDeepEnabled) {
    const PerfCounters *c = &gInterval.counters;
    fprintf(gLogFile,
            ",\"deep\":{\"building\":{\"atomics\":%.2f,\"atomics_culled\":%.2f,"
            "\"meshes\":%.2f,\"translucent_meshes\":%.2f,"
            "\"unique_textures\":%.2f,\"unique_buckets\":%.2f,"
            "\"repeated_atomics\":%.2f,\"repeated_draws\":%.2f},\"d3d_ms\":",
            AvgCount(c->deepBuildingAtomics, gInterval.frames),
            AvgCount(c->deepBuildingAtomicsCulled, gInterval.frames),
            AvgCount(c->deepBuildingMeshes, gInterval.frames),
            AvgCount(c->deepBuildingTranslucentMeshes, gInterval.frames),
            AvgCount(c->deepBuildingUniqueTextures, gInterval.frames),
            AvgCount(c->deepBuildingUniqueBuckets, gInterval.frames),
            AvgCount(c->deepBuildingRepeatedAtomics, gInterval.frames),
            AvgCount(c->deepBuildingRepeatedDraws, gInterval.frames));
    WriteD3DTimeJson(gLogFile, c, gInterval.frames);
    fprintf(gLogFile, ",\"scene_part_d3d_ms\":");
    WriteScenePartD3DJson(gLogFile, c, gInterval.frames);
    fprintf(gLogFile, ",\"top_render_states\":");
    WriteTopRenderStatesJson(gLogFile, c->deepStateIds, gInterval.frames);
    fputc('}', gLogFile);
  }
  fprintf(gLogFile, "}\n");
  fflush(gLogFile);
  gLastSampleUs = NowUs();
  ResetAgg(&gInterval);
}

void WriteFramesHeader(FILE *file) {
  fprintf(file,
          "frame,t_ms,dt_ms,work_ms,wait_ms,process_ms,scene_ms,menu_ms,"
          "hud_ms,present_ms,other_ms,draw_calls,primitives,vertices,indices,"
          "up_draws,culled_meshes,culled_entities,state_total,state_render,"
          "state_texture_stage,state_sampler,state_texture,state_vertex_shader,"
          "state_pixel_shader,state_vs_const,state_ps_const,state_transform,"
          "state_stream,state_indices,state_declaration,state_fvf,"
          "state_render_target,state_depth_stencil,state_clear,render_scale,"
          "screen_w,screen_h,mem_mb,game_state,menu,cutscene,area\n");
}

void WriteFrameCsv(uint64_t frameIndex, const PerfFrame *frame, uint64_t tUs) {
  if (!gFramesFile) {
    return;
  }
  double dtMs = UsToMs(frame->dtUs);
  double workMs = UsToMs(frame->workUs);
  double waitMs = dtMs - workMs;
  if (waitMs < 0.0) {
    waitMs = 0.0;
  }
  double phaseMs[PERF_PHASE_COUNT];
  double phaseSum = 0.0;
  for (int i = 0; i < PERF_PHASE_COUNT; i++) {
    phaseMs[i] = UsToMs(frame->phasesUs[i]);
    phaseSum += phaseMs[i];
  }
  double otherMs = workMs - phaseSum;
  if (otherMs < 0.0) {
    otherMs = 0.0;
  }
  const PerfCounters *c = &frame->counters;
  uint64_t stateTotal = 0;
  for (int i = 0; i < PERF_STATE_COUNT; i++) {
    stateTotal += c->state[i];
  }
  fprintf(gFramesFile,
          "%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%llu,%llu,"
          "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
          "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.3f,%d,%d,%.1f,%d,"
          "%d,%d,%d\n",
          (unsigned long long)frameIndex, UsToMs(tUs) / 1000.0, dtMs, workMs,
          waitMs, phaseMs[PERF_PHASE_PROCESS], phaseMs[PERF_PHASE_SCENE],
          phaseMs[PERF_PHASE_MENU], phaseMs[PERF_PHASE_HUD],
          phaseMs[PERF_PHASE_PRESENT], otherMs,
          (unsigned long long)c->drawCalls, (unsigned long long)c->primitives,
          (unsigned long long)c->vertices, (unsigned long long)c->indices,
          (unsigned long long)c->upDraws, (unsigned long long)c->culledMeshes,
          (unsigned long long)c->culledEntities, (unsigned long long)stateTotal,
          (unsigned long long)c->state[PERF_STATE_RENDER],
          (unsigned long long)c->state[PERF_STATE_TEXTURE_STAGE],
          (unsigned long long)c->state[PERF_STATE_SAMPLER],
          (unsigned long long)c->state[PERF_STATE_TEXTURE],
          (unsigned long long)c->state[PERF_STATE_VERTEX_SHADER],
          (unsigned long long)c->state[PERF_STATE_PIXEL_SHADER],
          (unsigned long long)c->state[PERF_STATE_VS_CONST],
          (unsigned long long)c->state[PERF_STATE_PS_CONST],
          (unsigned long long)c->state[PERF_STATE_TRANSFORM],
          (unsigned long long)c->state[PERF_STATE_STREAM],
          (unsigned long long)c->state[PERF_STATE_INDICES],
          (unsigned long long)c->state[PERF_STATE_DECLARATION],
          (unsigned long long)c->state[PERF_STATE_FVF],
          (unsigned long long)c->state[PERF_STATE_RENDER_TARGET],
          (unsigned long long)c->state[PERF_STATE_DEPTH_STENCIL],
          (unsigned long long)c->state[PERF_STATE_CLEAR], PortRenderScale(),
          (int)RsGlobal.screenWidth, (int)RsGlobal.screenHeight,
          (double)gMemWorkingSetKB / 1024.0, (int)gGameState,
          FrontEndMenuManager.m_bMenuActive ? 1 : 0,
          CCutsceneMgr::IsCutsceneRunning() ? 1 : 0, CGame::currArea);
}

void FinalizeFrame(const PerfFrame *frame) {
  uint64_t now = NowUs();
  gTotalFrames++;
  AddFrame(&gInterval, frame);
  AddFrame(&gOverall, frame);
  gRollingDtUs[gRollingPos] = frame->dtUs;
  gRollingPos = (gRollingPos + 1) % kRolling;
  if (gRollingCount < kRolling) {
    gRollingCount++;
  }
  WriteFrameCsv(gTotalFrames, frame, now - gStartUs);

  int menu = frame->menu ? 1 : 0;
  int cutscene = CCutsceneMgr::IsCutsceneRunning() ? 1 : 0;
  int gameState = (int)gGameState;
  int area = CGame::currArea;
  if (menu != gLastMenu || cutscene != gLastCutscene ||
      gameState != gLastGameState || area != gLastArea) {
    gLastMenu = menu;
    gLastCutscene = cutscene;
    gLastGameState = gameState;
    gLastArea = area;
    EmitEvent("state", gameState, menu, cutscene, area, PortRenderScale());
  }

  if (now - gLastSampleUs >= gIntervalUs) {
    EmitSample();
    if (gFramesFile) {
      fflush(gFramesFile);
    }
  }
}

void EmitSummary() {
  if (!gLogFile || gOverall.frames == 0) {
    return;
  }
  std::vector<double> samples = gOverall.dtSamples;
  std::sort(samples.begin(), samples.end());
  double frameAvgMs = UsToMs(gOverall.dtSumUs / (uint64_t)gOverall.frames);
  double workAvgMs = UsToMs(gOverall.workSumUs / (uint64_t)gOverall.frames);
  double p50 = PercentileSorted(samples, 0.50);
  double p95 = PercentileSorted(samples, 0.95);
  double p99 = PercentileSorted(samples, 0.99);
  double fpsAvg = frameAvgMs > 0.0 ? 1000.0 / frameAvgMs : 0.0;
  double fpsMin =
      UsToMs(gOverall.dtMaxUs) > 0.0 ? 1000.0 / UsToMs(gOverall.dtMaxUs) : 0.0;
  double fpsMax =
      UsToMs(gOverall.dtMinUs) > 0.0 ? 1000.0 / UsToMs(gOverall.dtMinUs) : 0.0;
  double nowS = UsToMs(NowUs() - gStartUs) / 1000.0;
  fprintf(
      gLogFile,
      "{\"type\":\"summary\",\"t\":%.3f,\"duration_s\":%.3f,\"frames\":%llu,"
      "\"fps\":{\"avg\":%.2f,\"min\":%.2f,\"max\":%.2f},"
      "\"frame_ms\":{\"avg\":%.2f,\"min\":%.2f,\"max\":%.2f,"
      "\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f},\"work_ms\":%.2f,"
      "\"phases\":{\"process\":%.2f,\"scene\":%.2f,\"menu\":%.2f,"
      "\"hud\":%.2f,\"present\":%.2f}",
      nowS, nowS, (unsigned long long)gOverall.frames, fpsAvg, fpsMin, fpsMax,
      frameAvgMs, UsToMs(gOverall.dtMinUs), UsToMs(gOverall.dtMaxUs), p50, p95,
      p99, workAvgMs, PhaseAvgMs(&gOverall, PERF_PHASE_PROCESS),
      PhaseAvgMs(&gOverall, PERF_PHASE_SCENE),
      PhaseAvgMs(&gOverall, PERF_PHASE_MENU),
      PhaseAvgMs(&gOverall, PERF_PHASE_HUD),
      PhaseAvgMs(&gOverall, PERF_PHASE_PRESENT));
  fprintf(gLogFile, ",\"scene_parts\":");
  WriteScenePartsJson(gLogFile, &gOverall.counters, gOverall.frames);
  fprintf(gLogFile, ",\"draw\":");
  WriteCountersJson(gLogFile, &gOverall.counters, gOverall.frames);
  fprintf(gLogFile, ",\"state\":");
  WriteStateJson(gLogFile, &gOverall.counters, gOverall.frames);
  fprintf(gLogFile, ",\"draw_categories\":");
  WriteDrawCategoriesJson(gLogFile, &gOverall.counters, gOverall.frames);
  fprintf(gLogFile, ",\"material_sets\":%.2f",
          AvgCount(gOverall.counters.materialSets, gOverall.frames));
  fprintf(gLogFile, ",\"top_render_states\":");
  WriteTopRenderStatesJson(gLogFile, gRenderStateIdCounts, gOverall.frames);
  if (gDeep && PerfMonitorDeepEnabled) {
    const PerfCounters *c = &gOverall.counters;
    fprintf(gLogFile,
            ",\"deep\":{\"building\":{\"atomics\":%.2f,\"atomics_culled\":%.2f,"
            "\"meshes\":%.2f,\"translucent_meshes\":%.2f,"
            "\"unique_textures\":%.2f,\"unique_buckets\":%.2f,"
            "\"repeated_atomics\":%.2f,\"repeated_draws\":%.2f},\"d3d_ms\":",
            AvgCount(c->deepBuildingAtomics, gOverall.frames),
            AvgCount(c->deepBuildingAtomicsCulled, gOverall.frames),
            AvgCount(c->deepBuildingMeshes, gOverall.frames),
            AvgCount(c->deepBuildingTranslucentMeshes, gOverall.frames),
            AvgCount(c->deepBuildingUniqueTextures, gOverall.frames),
            AvgCount(c->deepBuildingUniqueBuckets, gOverall.frames),
            AvgCount(c->deepBuildingRepeatedAtomics, gOverall.frames),
            AvgCount(c->deepBuildingRepeatedDraws, gOverall.frames));
    WriteD3DTimeJson(gLogFile, c, gOverall.frames);
    fputc('}', gLogFile);
  }
  fprintf(gLogFile, ",\"renderer\":");
  WriteJsonString(gLogFile, gRendererName);
  fprintf(gLogFile, "}\n");
  fflush(gLogFile);
}

void EnsureInit() {
  if (gInitialised) {
    return;
  }
  gInitialised = true;
  gStartUs = NowUs();
  gLastSampleUs = gStartUs;
  memset(gRenderStateIdCounts, 0, sizeof(gRenderStateIdCounts));
  ResetAgg(&gInterval);
  ResetAgg(&gOverall);

  const char *logPath = getenv("GTASA_PERF_LOG");
  const char *intervalEnv = getenv("GTASA_PERF_INTERVAL_MS");
  if (intervalEnv && *intervalEnv) {
    long ms = strtol(intervalEnv, nullptr, 10);
    if (ms < 100) {
      ms = 100;
    }
    if (ms > 60000) {
      ms = 60000;
    }
    gIntervalUs = (uint64_t)ms * 1000;
  }
  gOverlay = EnvBool("GTASA_PERF_OVERLAY");
  gDeep = EnvBool("GTASA_PERF_DEEP");
  bool logFrames = EnvBool("GTASA_PERF_LOG_FRAMES");

  char generated[128];
  if (logPath && *logPath) {
    if (LowerEq(logPath, "1") || LowerEq(logPath, "true") ||
        LowerEq(logPath, "on")) {
      time_t now = time(nullptr);
      struct tm *tm = localtime(&now);
      if (tm) {
        strftime(generated, sizeof(generated), "perf_%Y%m%d_%H%M%S.jsonl", tm);
      } else {
        strcpy(generated, "perf.jsonl");
      }
      logPath = generated;
    }
    gLogFile = fopen(logPath, "w");
    if (!gLogFile) {
      fprintf(stderr, "perf: cannot open log file '%s'\n", logPath);
    } else if (logFrames) {
      char framesPath[512];
      snprintf(framesPath, sizeof(framesPath), "%s.frames.csv", logPath);
      gFramesFile = fopen(framesPath, "w");
      if (gFramesFile) {
        WriteFramesHeader(gFramesFile);
      } else {
        fprintf(stderr, "perf: cannot open frame csv '%s'\n", framesPath);
      }
    }
  }

  if (!gLogFile && !gOverlay) {
    PerfMonitorEnabled = 0;
    PerfMonitorDeepEnabled = 0;
    return;
  }
  PerfMonitorEnabled = 1;
  PerfMonitorDeepEnabled = gDeep ? 1 : 0;
  if (PerfMonitorDeepEnabled) {
    gDeepTextures.Init();
    gDeepBuckets.Init();
    gDeepGeometries.Init();
    memset(gScenePartStartUs, 0, sizeof(gScenePartStartUs));
    memset(gD3DCallStart, 0, sizeof(gD3DCallStart));
#ifdef _WIN32
    {
      uint64_t c0 = (uint64_t)__rdtsc();
      uint64_t t0 = NowUs();
      while (NowUs() - t0 < 20000) {
      }
      uint64_t c1 = (uint64_t)__rdtsc();
      uint64_t t1 = NowUs();
      if (t1 > t0 && c1 > c0) {
        gDeepCyclesPerUs = (double)(c1 - c0) / (double)(t1 - t0);
      }
      if (gDeepCyclesPerUs <= 0.0) {
        gDeepCyclesPerUs = 1.0;
      }
    }
#endif
  }
  if (gLogFile) {
    fprintf(gLogFile,
            "{\"type\":\"start\",\"version\":1,\"interval_ms\":%.1f,"
            "\"log_frames\":%s,\"overlay\":%s}\n",
            (double)gIntervalUs / 1000.0, logFrames ? "true" : "false",
            gOverlay ? "true" : "false");
    fflush(gLogFile);
  }
}

void OverlayInit() {
  if (gOverlayInitTried) {
    return;
  }
  gOverlayInitTried = true;
  EnsureGlyphMap();
  gOverlayFont = RwRasterCreate(kAtlasWidth, kAtlasHeight, 32,
                                rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
  if (!gOverlayFont) {
    gOverlay = false;
    return;
  }
  RwUInt8 *pixels = RwRasterLock(gOverlayFont, 0, rwRASTERLOCKWRITE);
  if (!pixels) {
    RwRasterDestroy(gOverlayFont);
    gOverlayFont = nullptr;
    gOverlay = false;
    return;
  }
  int stride = RwRasterGetStride(gOverlayFont);
  memset(pixels, 0, (size_t)stride * kAtlasHeight);
  int count = (int)(sizeof(kGlyphs) / sizeof(kGlyphs[0]));
  for (int g = 0; g < count; g++) {
    int cellX = (g % kAtlasColumns) * kAtlasCell;
    int cellY = (g / kAtlasColumns) * kAtlasCell;
    for (int row = 0; row < 7; row++) {
      unsigned char bits = kGlyphs[g].rows[row];
      for (int col = 0; col < 5; col++) {
        if (bits & (1 << (4 - col))) {
          RwUInt8 *p = pixels + (cellY + row) * stride + (cellX + col) * 4;
          p[0] = 255;
          p[1] = 255;
          p[2] = 255;
          p[3] = 255;
        }
      }
    }
  }
  RwRasterUnlock(gOverlayFont);
  gOverlayFontTexture = RwTextureCreate(gOverlayFont);
  if (gOverlayFontTexture) {
    RwTextureSetFilterMode(gOverlayFontTexture, rwFILTERNEAREST);
    RwTextureSetAddressing(gOverlayFontTexture, rwTEXTUREADDRESSCLAMP);
  }
}

void OverlaySaveState(PerfSavedState *state) {
  RwRenderStateGet(rwRENDERSTATETEXTURERASTER, &state->textureRaster);
  RwRenderStateGet(rwRENDERSTATETEXTUREFILTER, &state->textureFilter);
  RwRenderStateGet(rwRENDERSTATETEXTUREADDRESS, &state->textureAddress);
  RwRenderStateGet(rwRENDERSTATEZTESTENABLE, &state->zTest);
  RwRenderStateGet(rwRENDERSTATEZWRITEENABLE, &state->zWrite);
  RwRenderStateGet(rwRENDERSTATEVERTEXALPHAENABLE, &state->vertexAlpha);
  RwRenderStateGet(rwRENDERSTATESRCBLEND, &state->srcBlend);
  RwRenderStateGet(rwRENDERSTATEDESTBLEND, &state->dstBlend);
  RwRenderStateGet(rwRENDERSTATECULLMODE, &state->cullMode);
  RwRenderStateGet(rwRENDERSTATEFOGENABLE, &state->fog);
}

void OverlayRestoreState(const PerfSavedState *state) {
  RwRenderStateSet(rwRENDERSTATETEXTURERASTER, state->textureRaster);
  RwRenderStateSet(rwRENDERSTATETEXTUREFILTER,
                   (void *)(uintptr_t)state->textureFilter);
  RwRenderStateSet(rwRENDERSTATETEXTUREADDRESS,
                   (void *)(uintptr_t)state->textureAddress);
  RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)(uintptr_t)state->zTest);
  RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)(uintptr_t)state->zWrite);
  RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE,
                   (void *)(uintptr_t)state->vertexAlpha);
  RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)(uintptr_t)state->srcBlend);
  RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)(uintptr_t)state->dstBlend);
  RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)(uintptr_t)state->cullMode);
  RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)(uintptr_t)state->fog);
}

void OverlaySetState(void *textureRaster) {
  RwRenderStateSet(rwRENDERSTATETEXTURERASTER, textureRaster);
  RwRenderStateSet(rwRENDERSTATETEXTUREFILTER,
                   (void *)(uintptr_t)rwFILTERNEAREST);
  RwRenderStateSet(rwRENDERSTATETEXTUREADDRESS,
                   (void *)(uintptr_t)rwTEXTUREADDRESSCLAMP);
  RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)(uintptr_t)FALSE);
  RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)(uintptr_t)FALSE);
  RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)(uintptr_t)TRUE);
  RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)(uintptr_t)rwBLENDSRCALPHA);
  RwRenderStateSet(rwRENDERSTATEDESTBLEND,
                   (void *)(uintptr_t)rwBLENDINVSRCALPHA);
  RwRenderStateSet(rwRENDERSTATECULLMODE,
                   (void *)(uintptr_t)rwCULLMODECULLNONE);
  RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)(uintptr_t)FALSE);
}

void OverlayFlush() {
  if (gOverlayNumIndices <= 0) {
    gOverlayNumVerts = 0;
    gOverlayNumIndices = 0;
    return;
  }
  RwIm2DRenderIndexedPrimitive(rwPRIMTYPETRILIST, gOverlayVerts,
                               gOverlayNumVerts, gOverlayIndices,
                               gOverlayNumIndices);
  gOverlayNumVerts = 0;
  gOverlayNumIndices = 0;
}

void OverlayQuad(float x0, float y0, float x1, float y1, float u0, float v0,
                 float u1, float v1, unsigned int argb) {
  if (gOverlayNumVerts + 4 > kOverlayMaxVerts ||
      gOverlayNumIndices + 6 > (kOverlayMaxVerts / 4 * 6)) {
    OverlayFlush();
  }
  int r = (int)((argb >> 16) & 0xff);
  int g = (int)((argb >> 8) & 0xff);
  int b = (int)(argb & 0xff);
  int a = (int)((argb >> 24) & 0xff);
  float z = RwIm2DGetNearScreenZ();
  float recip = CSprite2d::RecipNearClip;
  if (recip == 0.0f) {
    recip = 1.0f;
  }
  int base = gOverlayNumVerts;
  RwIm2DVertex *v = &gOverlayVerts[base];
  RwIm2DVertexSetScreenX(&v[0], x0);
  RwIm2DVertexSetScreenY(&v[0], y0);
  RwIm2DVertexSetScreenZ(&v[0], z);
  RwIm2DVertexSetRecipCameraZ(&v[0], recip);
  RwIm2DVertexSetU(&v[0], u0, recip);
  RwIm2DVertexSetV(&v[0], v0, recip);
  RwIm2DVertexSetIntRGBA(&v[0], r, g, b, a);

  RwIm2DVertexSetScreenX(&v[1], x1);
  RwIm2DVertexSetScreenY(&v[1], y0);
  RwIm2DVertexSetScreenZ(&v[1], z);
  RwIm2DVertexSetRecipCameraZ(&v[1], recip);
  RwIm2DVertexSetU(&v[1], u1, recip);
  RwIm2DVertexSetV(&v[1], v0, recip);
  RwIm2DVertexSetIntRGBA(&v[1], r, g, b, a);

  RwIm2DVertexSetScreenX(&v[2], x1);
  RwIm2DVertexSetScreenY(&v[2], y1);
  RwIm2DVertexSetScreenZ(&v[2], z);
  RwIm2DVertexSetRecipCameraZ(&v[2], recip);
  RwIm2DVertexSetU(&v[2], u1, recip);
  RwIm2DVertexSetV(&v[2], v1, recip);
  RwIm2DVertexSetIntRGBA(&v[2], r, g, b, a);

  RwIm2DVertexSetScreenX(&v[3], x0);
  RwIm2DVertexSetScreenY(&v[3], y1);
  RwIm2DVertexSetScreenZ(&v[3], z);
  RwIm2DVertexSetRecipCameraZ(&v[3], recip);
  RwIm2DVertexSetU(&v[3], u0, recip);
  RwIm2DVertexSetV(&v[3], v1, recip);
  RwIm2DVertexSetIntRGBA(&v[3], r, g, b, a);

  RwImVertexIndex *idx = &gOverlayIndices[gOverlayNumIndices];
  idx[0] = (RwImVertexIndex)(base + 0);
  idx[1] = (RwImVertexIndex)(base + 1);
  idx[2] = (RwImVertexIndex)(base + 2);
  idx[3] = (RwImVertexIndex)(base + 0);
  idx[4] = (RwImVertexIndex)(base + 2);
  idx[5] = (RwImVertexIndex)(base + 3);
  gOverlayNumVerts += 4;
  gOverlayNumIndices += 6;
}

void OverlayRect(float x, float y, float w, float h, unsigned int argb) {
  OverlayQuad(x, y, x + w, y + h, 0.0f, 0.0f, 1.0f, 1.0f, argb);
}

void OverlayText(float x, float y, const char *text, unsigned int argb,
                 int scale) {
  if (!gOverlayFont || !gOverlayFontTexture) {
    return;
  }
  float startX = x;
  for (const char *p = text; *p; p++) {
    char c = *p;
    if (c >= 'a' && c <= 'z') {
      c = (char)(c - 'a' + 'A');
    }
    int glyph = -1;
    unsigned char uc = (unsigned char)c;
    if (uc < 128) {
      glyph = gGlyphIndex[uc];
    }
    if (glyph < 0) {
      if (c == ' ') {
        x += 6.0f * (float)scale;
        continue;
      }
      glyph = gGlyphIndex[(unsigned char)'?'];
      if (glyph < 0) {
        x += 6.0f * (float)scale;
        continue;
      }
    }
    int cellX = (glyph % kAtlasColumns) * kAtlasCell;
    int cellY = (glyph / kAtlasColumns) * kAtlasCell;
    float u0 = (float)cellX / (float)kAtlasWidth;
    float v0 = (float)cellY / (float)kAtlasHeight;
    float u1 = (float)(cellX + 5) / (float)kAtlasWidth;
    float v1 = (float)(cellY + 7) / (float)kAtlasHeight;
    OverlayQuad(x, y, x + 5.0f * (float)scale, y + 7.0f * (float)scale, u0, v0,
                u1, v1, argb);
    x += 6.0f * (float)scale;
  }
  (void)startX;
}

void RollingStats(double *avgMs, double *p95Ms, double *minFps,
                  double *maxFps) {
  if (gRollingCount == 0) {
    *avgMs = 0.0;
    *p95Ms = 0.0;
    *minFps = 0.0;
    *maxFps = 0.0;
    return;
  }
  uint64_t sum = 0;
  uint64_t maxDt = 0;
  uint64_t minDt = ~(uint64_t)0;
  double samples[kRolling];
  for (int i = 0; i < gRollingCount; i++) {
    uint64_t dt = gRollingDtUs[i];
    sum += dt;
    if (dt > maxDt) {
      maxDt = dt;
    }
    if (dt < minDt) {
      minDt = dt;
    }
    samples[i] = (double)dt;
  }
  std::sort(samples, samples + gRollingCount);
  *avgMs = UsToMs(sum / (uint64_t)gRollingCount);
  int idx = (int)ceil(0.95 * (double)gRollingCount) - 1;
  if (idx < 0) {
    idx = 0;
  }
  if (idx >= gRollingCount) {
    idx = gRollingCount - 1;
  }
  *p95Ms = samples[idx] / 1000.0;
  *minFps = maxDt > 0 ? 1000000.0 / (double)maxDt : 0.0;
  *maxFps = minDt > 0 ? 1000000.0 / (double)minDt : 0.0;
}

} // namespace

void PerfMonitorSetRenderer(const char *name) {
  if (name) {
    snprintf(gRendererName, sizeof(gRendererName), "%s", name);
  }
}

void PerfMonitorBeginFrame(int menu) {
  EnsureInit();
  if (!PerfMonitorEnabled) {
    return;
  }
  uint64_t now = NowUs();
  if (gHaveFrame) {
    PerfFrame frame = gCurrentFrame;
    frame.dtUs = now >= gFrameStartUs ? now - gFrameStartUs : 0;
    if (gFrameEndUs > gFrameStartUs) {
      frame.workUs = gFrameEndUs - gFrameStartUs;
    } else {
      frame.workUs = frame.dtUs;
    }
    FinalizeFrame(&frame);
  }
  memset(&gCurrentFrame, 0, sizeof(gCurrentFrame));
  memset(gPhaseStartUs, 0, sizeof(gPhaseStartUs));
  memset(gScenePartStartUs, 0, sizeof(gScenePartStartUs));
  gScenePartDepth = 0;
  if (PerfMonitorDeepEnabled) {
    gDeepTextures.NextFrame();
    gDeepBuckets.NextFrame();
    gDeepGeometries.NextFrame();
  }
  gCurrentFrame.menu = menu ? 1 : 0;
  gFrameStartUs = now;
  gFrameEndUs = 0;
  gHaveFrame = true;
}

void PerfMonitorEndFrame(void) {
  if (!PerfMonitorEnabled || !gHaveFrame) {
    return;
  }
  gFrameEndUs = NowUs();
}

void PerfMonitorBeginPhase(int phase) {
  if (!PerfMonitorEnabled || !gHaveFrame || phase < 0 ||
      phase >= PERF_PHASE_COUNT) {
    return;
  }
  gPhaseStartUs[phase] = NowUs();
}

void PerfMonitorEndPhase(int phase) {
  if (!PerfMonitorEnabled || !gHaveFrame || phase < 0 ||
      phase >= PERF_PHASE_COUNT) {
    return;
  }
  if (gPhaseStartUs[phase] != 0) {
    uint64_t now = NowUs();
    if (now >= gPhaseStartUs[phase]) {
      gCurrentFrame.phasesUs[phase] += now - gPhaseStartUs[phase];
    }
    gPhaseStartUs[phase] = 0;
  }
}

void PerfMonitorBeginScenePart(int part) {
  if (!PerfMonitorEnabled || !gHaveFrame || part < 0 ||
      part >= PERF_SCENE_PART_COUNT) {
    return;
  }
  gScenePartStartUs[part] = NowUs();
  if (gScenePartDepth < 16) {
    gScenePartStack[gScenePartDepth++] = part;
  }
}

void PerfMonitorEndScenePart(int part) {
  if (!PerfMonitorEnabled || !gHaveFrame || part < 0 ||
      part >= PERF_SCENE_PART_COUNT) {
    return;
  }
  if (gScenePartStartUs[part] != 0) {
    uint64_t now = NowUs();
    if (now >= gScenePartStartUs[part]) {
      gCurrentFrame.counters.scenePartUs[part] += now - gScenePartStartUs[part];
    }
    gScenePartStartUs[part] = 0;
  }
  for (int i = gScenePartDepth - 1; i >= 0; i--) {
    if (gScenePartStack[i] == part) {
      for (int j = i; j + 1 < gScenePartDepth; j++) {
        gScenePartStack[j] = gScenePartStack[j + 1];
      }
      gScenePartDepth--;
      break;
    }
  }
}

void PerfMonitorCountDraw(uint32_t primitives, uint32_t vertices,
                          uint32_t indices, int indexed, int up) {
  if (!PerfMonitorEnabled) {
    return;
  }
  PerfCounters *c = &gCurrentFrame.counters;
  c->drawCalls++;
  c->primitives += primitives;
  c->vertices += vertices;
  c->indices += indices;
  if (up) {
    c->upDraws++;
  }
  if (gScenePartDepth > 0) {
    c->scenePartDraws[gScenePartStack[gScenePartDepth - 1]]++;
  }
  (void)indexed;
}

void PerfMonitorCountDrawKind(int category) {
  if (PerfMonitorEnabled && category >= 0 && category < PERF_DRAW_COUNT) {
    gCurrentFrame.counters.drawKinds[category]++;
  }
}

void PerfMonitorCountState(int kind) {
  if (!PerfMonitorEnabled || kind < 0 || kind >= PERF_STATE_COUNT) {
    return;
  }
  gCurrentFrame.counters.state[kind]++;
}

void PerfMonitorCountRenderStateId(uint32_t state) {
  if (PerfMonitorEnabled && state < 256) {
    gRenderStateIdCounts[state]++;
    if (PerfMonitorDeepEnabled) {
      gCurrentFrame.counters.deepStateIds[state]++;
    }
  }
}

void PerfMonitorCountMaterialSet(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.materialSets++;
  }
}

void PerfMonitorCountCulledMesh(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.culledMeshes++;
  }
}

void PerfMonitorCountCulledEntity(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.culledEntities++;
  }
}

void PerfMonitorCountOccludedEntity(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.occludedEntities++;
  }
}

void PerfMonitorAddVisibilityOccluders(int entities, int triangles) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.visOccluders += (uint64_t)entities;
    gCurrentFrame.counters.visOccluderTriangles += (uint64_t)triangles;
  }
}

void PerfMonitorCountVisibilityTestedEntity(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.visTested++;
  }
}

void PerfMonitorCountVisibilityCulledEntity(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.visCulled++;
  }
}

void PerfMonitorAddBuildingBatch(int meshes, int draws, int rebuilt,
                                 uint64_t bytes, uint64_t primitives,
                                 uint64_t vertices) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.batchMeshes += (uint64_t)meshes;
    gCurrentFrame.counters.batchDraws += (uint64_t)draws;
    gCurrentFrame.counters.batchRebuilt += (uint64_t)rebuilt;
    gCurrentFrame.counters.batchBytes += bytes;
    gCurrentFrame.counters.batchPrimitives += primitives;
    gCurrentFrame.counters.batchVertices += vertices;
    gCurrentFrame.counters.batchRuns++;
  }
}

void PerfMonitorCountBatchFallback(int entities) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.batchFallback += (uint64_t)entities;
  }
}

void PerfMonitorCountBatchAtomic(void) {
  if (PerfMonitorEnabled) {
    gCurrentFrame.counters.batchAtomics++;
  }
}

void PerfMonitorCountBatchReject(int reason) {
  if (PerfMonitorEnabled && reason >= 0 && reason < 16) {
    gCurrentFrame.counters.batchReject[reason]++;
  }
}

void PerfMonitorDeepD3DBegin(int kind) {
  if (!PerfMonitorEnabled || !PerfMonitorDeepEnabled || kind < 0 ||
      kind >= PERF_D3D_COUNT) {
    return;
  }
  gD3DCallStart[kind] = DeepNowCycles();
}

void PerfMonitorDeepD3DEnd(int kind) {
  if (!PerfMonitorEnabled || !PerfMonitorDeepEnabled || kind < 0 ||
      kind >= PERF_D3D_COUNT) {
    return;
  }
  uint64_t start = gD3DCallStart[kind];
  if (start != 0) {
    uint64_t now = DeepNowCycles();
    if (now >= start) {
      const uint64_t elapsed = now - start;
      gCurrentFrame.counters.d3dUs[kind] += elapsed;
      if (gScenePartDepth > 0) {
        gCurrentFrame.counters
            .scenePartD3DUs[gScenePartStack[gScenePartDepth - 1]] += elapsed;
      }
    }
    gD3DCallStart[kind] = 0;
  }
}

void PerfMonitorDeepRecordBuildingAtomic(const void *geometry,
                                         int drawnMeshes) {
  if (!PerfMonitorEnabled || !PerfMonitorDeepEnabled) {
    return;
  }
  PerfCounters *c = &gCurrentFrame.counters;
  c->deepBuildingAtomics++;
  if (drawnMeshes <= 0) {
    c->deepBuildingAtomicsCulled++;
    return;
  }
  if (!gDeepGeometries.Insert((uint64_t)(uintptr_t)geometry)) {
    c->deepBuildingRepeatedAtomics++;
    c->deepBuildingRepeatedDraws += (uint64_t)drawnMeshes;
  }
}

void PerfMonitorDeepRecordBuildingMesh(const void *texture, uint64_t stateHash,
                                       int translucent) {
  if (!PerfMonitorEnabled || !PerfMonitorDeepEnabled) {
    return;
  }
  PerfCounters *c = &gCurrentFrame.counters;
  c->deepBuildingMeshes++;
  if (translucent) {
    c->deepBuildingTranslucentMeshes++;
  }
  if (gDeepTextures.Insert((uint64_t)(uintptr_t)texture)) {
    c->deepBuildingUniqueTextures++;
  }
  if (gDeepBuckets.Insert(stateHash)) {
    c->deepBuildingUniqueBuckets++;
  }
}

void PerfMonitorEvent(const char *name) {
  EnsureInit();
  if (!PerfMonitorEnabled || !gLogFile || !name) {
    return;
  }
  EmitOverlayEvent(name);
}

void PerfMonitorRenderOverlay(void) {
  EnsureInit();
  if (!PerfMonitorEnabled || !gOverlay) {
    return;
  }
  OverlayInit();
  if (!gOverlay) {
    return;
  }
  EnsureGlyphMap();

  int savedEnabled = PerfMonitorEnabled;
  PerfMonitorEnabled = 0;

  PerfSavedState saved;
  OverlaySaveState(&saved);

  int sw = (int)RsGlobal.screenWidth;
  int sh = (int)RsGlobal.screenHeight;
  int scale = (sh >= 900 && sw >= 1280) ? 3 : 2;
  int lineH = 8 * scale + 2;
  const int lineCount = 9;
  int graphH = 52;
  int panelX = 8;
  int panelY = 8;
  int maxChars = 58;
  int panelW = maxChars * 6 * scale + 2 * scale;
  if (panelW > sw - 2 * panelX) {
    panelW = sw - 2 * panelX;
  }
  int panelH = lineCount * lineH + graphH + 6 * scale;

  double avgMs = 0.0, p95Ms = 0.0, minFps = 0.0, maxFps = 0.0;
  RollingStats(&avgMs, &p95Ms, &minFps, &maxFps);
  double avgFps = avgMs > 0.0 ? 1000.0 / avgMs : 0.0;

  uint64_t workUs =
      gHaveFrame && NowUs() >= gFrameStartUs ? NowUs() - gFrameStartUs : 0;
  double workMs = UsToMs(workUs);
  double phaseMs[PERF_PHASE_COUNT];
  double phaseSum = 0.0;
  for (int i = 0; i < PERF_PHASE_COUNT; i++) {
    phaseMs[i] = UsToMs(gCurrentFrame.phasesUs[i]);
    phaseSum += phaseMs[i];
  }
  double otherMs = workMs - phaseSum;
  if (otherMs < 0.0) {
    otherMs = 0.0;
  }
  const PerfCounters *c = &gCurrentFrame.counters;
  uint64_t stateTotal = 0;
  for (int i = 0; i < PERF_STATE_COUNT; i++) {
    stateTotal += c->state[i];
  }
  double renderScale = PortRenderScale();
  double memMb = (double)gMemWorkingSetKB / 1024.0;

  OverlaySetState(nullptr);
  OverlayRect((float)panelX, (float)panelY, (float)panelW, (float)panelH,
              0xB4000000);
  OverlayRect((float)panelX, (float)panelY, (float)panelW, (float)scale,
              0xFF3C8DBC);
  OverlayRect((float)panelX, (float)(panelY + panelH - scale), (float)panelW,
              (float)scale, 0xFF3C8DBC);

  int graphX = panelX + 4 * scale;
  int graphY = panelY + lineCount * lineH + 2 * scale;
  int graphW = panelW - 8 * scale;
  if (graphW > 0) {
    OverlayRect((float)graphX, (float)graphY, (float)graphW, (float)graphH,
                0xFF101418);
    float step = (float)graphW / (float)kRolling;
    if (step < 1.0f) {
      step = 1.0f;
    }
    int n = gRollingCount;
    for (int i = 0; i < n; i++) {
      int idx = (gRollingPos - n + i + kRolling * 2) % kRolling;
      double dtMs = UsToMs(gRollingDtUs[idx]);
      float height = (float)(dtMs / 50.0) * (float)graphH;
      if (height > (float)graphH) {
        height = (float)graphH;
      }
      if (height < 1.0f) {
        height = 1.0f;
      }
      unsigned int color = dtMs <= 16.7   ? 0xFF33CC66
                           : dtMs <= 33.3 ? 0xFFCCAA22
                                          : 0xFFCC3333;
      float x = (float)graphX + (float)i * step;
      OverlayRect(x, (float)(graphY + graphH) - height, step - 1.0f, height,
                  color);
    }
    // target line at 16.7 ms
    float targetY = (float)(graphY + graphH) - (16.7f / 50.0f) * (float)graphH;
    OverlayRect((float)graphX, targetY, (float)graphW, 1.0f, 0x8066CCFF);
  }
  OverlayFlush();

  OverlaySetState((void *)gOverlayFont);
  float textX = (float)(panelX + 4 * scale);
  float textY = (float)(panelY + 3 * scale);
  char line[192];
  unsigned int titleColor = 0xFF66D9FF;
  unsigned int textColor = 0xFFF0F0F0;
  unsigned int fpsColor = avgFps >= 50.0   ? 0xFF66FF99
                          : avgFps >= 28.0 ? 0xFFFFDD55
                                           : 0xFFFF6666;

  OverlayText(textX, textY, "SA-MODERN PERF [EXPERIMENTAL]", titleColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "FPS %.1f  FRAME %.2fMS  P95 %.2fMS  MIN %.1f  MAX %.1f", avgFps,
           avgMs, p95Ms, minFps, maxFps);
  OverlayText(textX, textY, line, fpsColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "WORK %.2fMS  PROC %.2f  SCENE %.2f  MENU %.2f  HUD %.2f", workMs,
           phaseMs[PERF_PHASE_PROCESS], phaseMs[PERF_PHASE_SCENE],
           phaseMs[PERF_PHASE_MENU], phaseMs[PERF_PHASE_HUD]);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "PRESENT %.2f  OTHER %.2f  SCALE %.2f  MEM %.0fMB",
           phaseMs[PERF_PHASE_PRESENT], otherMs, renderScale, memMb);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line), "DRAW %llu  UP %llu  VERTS %llu  PRIMS %llu",
           (unsigned long long)c->drawCalls, (unsigned long long)c->upDraws,
           (unsigned long long)c->vertices, (unsigned long long)c->primitives);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "STATE %llu  RS %llu  TS %llu  SAMP %llu  TEX %llu",
           (unsigned long long)stateTotal,
           (unsigned long long)c->state[PERF_STATE_RENDER],
           (unsigned long long)c->state[PERF_STATE_TEXTURE_STAGE],
           (unsigned long long)c->state[PERF_STATE_SAMPLER],
           (unsigned long long)c->state[PERF_STATE_TEXTURE]);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "SHADER VS %llu  PS %llu  CONST %llu/%llu  RT %llu",
           (unsigned long long)c->state[PERF_STATE_VERTEX_SHADER],
           (unsigned long long)c->state[PERF_STATE_PIXEL_SHADER],
           (unsigned long long)c->state[PERF_STATE_VS_CONST],
           (unsigned long long)c->state[PERF_STATE_PS_CONST],
           (unsigned long long)c->state[PERF_STATE_RENDER_TARGET]);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line), "STREAM %llu  DECL %llu  XFORM %llu  CLEAR %llu",
           (unsigned long long)c->state[PERF_STATE_STREAM],
           (unsigned long long)c->state[PERF_STATE_DECLARATION],
           (unsigned long long)c->state[PERF_STATE_TRANSFORM],
           (unsigned long long)c->state[PERF_STATE_CLEAR]);
  OverlayText(textX, textY, line, textColor, scale);
  textY += (float)lineH;

  snprintf(line, sizeof(line),
           "CULL MESH %llu ENT %llu  GAME %d MENU %d CUT %d  %dx%d",
           (unsigned long long)c->culledMeshes,
           (unsigned long long)c->culledEntities, (int)gGameState,
           FrontEndMenuManager.m_bMenuActive ? 1 : 0,
           CCutsceneMgr::IsCutsceneRunning() ? 1 : 0, sw, sh);
  OverlayText(textX, textY, line, textColor, scale);
  OverlayFlush();

  OverlayRestoreState(&saved);
  PerfMonitorEnabled = savedEnabled;
}

void PerfMonitorShutdown(void) {
  if (!gInitialised || !PerfMonitorEnabled || gShutdown) {
    return;
  }
  gShutdown = true;
  if (gHaveFrame) {
    uint64_t now = NowUs();
    PerfFrame frame = gCurrentFrame;
    frame.dtUs = now >= gFrameStartUs ? now - gFrameStartUs : 0;
    if (gFrameEndUs > gFrameStartUs) {
      frame.workUs = gFrameEndUs - gFrameStartUs;
    } else {
      frame.workUs = frame.dtUs;
    }
    FinalizeFrame(&frame);
    gHaveFrame = false;
  }
  if (gLogFile) {
    EmitSample();
    EmitSummary();
    fclose(gLogFile);
    gLogFile = nullptr;
  }
  if (gFramesFile) {
    fflush(gFramesFile);
    fclose(gFramesFile);
    gFramesFile = nullptr;
  }
  PerfMonitorEnabled = 0;
}
