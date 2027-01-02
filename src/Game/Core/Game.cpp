#include "Game.h"
#include "../Animation/CutsceneMgr.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/audiozones.h"
#include "../Collision/ColAccel.h"
#include "../Collision/ColModel.h"
#include "../Collision/Collision.h"
#include "../Collision/TempColModels.h"
#include "../Control/bridge.h"
#include "../Control/carctrl.h"
#include "../Control/cheat.h"
#include "../Control/conversations.h"
#include "../Control/darkel.h"
#include "../Control/entryexits.h"
#include "../Control/gamelogic.h"
#include "../Control/gangwars.h"
#include "../Control/garages.h"
#include "../Control/pickups.h"
#include "../Control/record.h"
#include "../Control/replay.h"
#include "../Control/restart.h"
#include "../Control/roadblocks.h"
#include "../Control/script.h"
#include "../Control/setpieces.h"
#include "../Control/shopping.h"
#include "../Control/stuntjump.h"
#include "../Control/tag.h"
#include "../Effects/fx.h"
#include "../Event/Events.h"
#include "../FrontEnd/Frontend.h"
#include "../FrontEnd/Radar.h"
#include "../FrontEnd/hud.h"
#include "../FrontEnd/loadingscreen.h"
#include "../FrontEnd/menusystem.h"
#include "../IOP/cdstream/CdStream.h"
#include "../Interiors/InteriorManager.h"
#include "../ModelInfo/AtomicModelInfo.h"
#include "../ModelInfo/ModelInfo.h"
#include "../ModelInfo/VehicleModelInfo.h"
#include "../Objects/BreakObject.h"
#include "../Objects/ProcObjects.h"
#include "../Peds/Gangs.h"
#include "../Peds/PedAttractor.h"
#include "../Peds/PedGroup.h"
#include "../Peds/PedIntelligence.h"
#include "../Peds/PlayerPed.h"
#include "../Peds/PopCycle.h"
#include "../Peds/population.h"
#include "../Pipes/CarFXRenderer.h"
#include "../Pipes/CustomBuildingRenderer.h"
#include "../Pipes/PC_GrassRenderer.h"
#include "../Pipes/PC_PlantsMgr.h"
#include "../Ragdoll/BoneNode.h"
#include "../Ragdoll/IKChain.h"
#include "../Renderer/Coronas.h"
#include "../Renderer/CustomCarPlateMgr.h"
#include "../Renderer/CustomRoadsignMgr.h"
#include "../Renderer/PlayerSkin.h"
#include "../Renderer/PostEffects.h"
#include "../Renderer/RealTimeShadow.h"
#include "../Renderer/ShadowMap.h"
#include "../Renderer/Shadows.h"
#include "../Renderer/Streaming.h"
#include "../Renderer/VectorArt.h"
#include "../Renderer/birds.h"
#include "../Renderer/clouds.h"
#include "../Renderer/color.h"
#include "../Renderer/fluff.h"
#include "../Renderer/font.h"
#include "../Renderer/glass.h"
#include "../Renderer/mblur.h"
#include "../Renderer/skidmarks.h"
#include "../Renderer/specialfx.h"
#include "../Renderer/sprite2d.h"
#include "../Renderer/watercannon.h"
#include "../Renderer/weather.h"
#include "../Renderer/windmodifiers.h"
#include "../Renderer/zonecull.h"
#include "../RwStuff/MemoryMgr.h"
#include "../RwStuff/TexturePool.h"
#include "../RwStuff/TxdStore.h"
#include "../RwStuff/VisibilityPlugins.h"
#include "../RwStuff/handy.h"
#include "../RwStuff/lights.h"
#include "../RwStuff/setup.h"
#include "../SaveLoad/GenericGameStorage.h"
#include "../SaveLoad/SaveModContent.h"
#include "../Task/TaskAttack.h"
#include "../Task/TaskBasic.h"
#include "../Task/TaskJumpFall.h"
#include "../Task/cover.h"
#include "../Text/messages.h"
#include "../Text/text.h"
#include "../Vehicles/Heli.h"
#include "../Vehicles/Planes.h"
#include "../Vehicles/Vehicle.h"
#include "../Vehicles/WaterCreatures.h"
#include "../Vehicles/WaterLevel.h"
#include "../Vehicles/cargen.h"
#include "../Vehicles/cranes.h"
#include "../Vehicles/train.h"
#include "../Weapons/WeaponEffects.h"
#include "Camera.h"
#include "Clock.h"
#include "FileLoader.h"
#include "FileMgr.h"
#include "Fire.h"
#include "LoadMonitor.h"
#include "Pad.h"
#include "Pools.h"
#include "PtrList.h"
#include "Renderer.h"
#include "TimeCycle.h"
#include "Timer.h"
#include "World.h"
#include "localisation.h"
#include "player.h"
#include "ropes.h"
#include "user.h"
#include "zones.h"
#include "PerfOverlay.h" // the scene hook's: the bench's render stages
#include <stdio.h>        // the scene hook's
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

#include "../Renderer/StencilShadows.h"
#include "../RwStuff/RwCam.h"
#include "Main.h"
// MessageLoop
#include "../win/osw.h"
#include "MovieTool.h"
#include "gtasamf/embed.h"

class CAutomobile;
class CBoat;

// The file's .bss (b728e4-b72928), Android's definitions in Android's order.
// The original has the plain ones reversed (gNumMemMoved to bMissionPackGame),
// then currArea to m_pWorkingMatrix2 in this order, the way cl lays out globals
// with an initialiser after the others (docs/decompiling.md, "The order of a
// file's .bss"); without one, Entity.h's IsInCurrentArea, which reads currArea,
// would put it last. Android has none on them; the `= 0`s stand for what the PC
// binary shows and neither binary can spell out. Nothing on PC reads gpCar and
// gpBoat (b72918, b7291c).
uint8 CGame::bMissionPackGame;
eLevelName CGame::currLevel;
int32 CGame::currArea = 0;
char
    CGame::aDatFile[32]; // #4452: the level's .dat file name, as Android has it
extern "C" CAutomobile *gpCar;
CAutomobile *gpCar = nullptr;
extern "C" CBoat *gpBoat;
CBoat *gpBoat = nullptr;
int32 gameTxdSlot;
RwMatrix *CGame::m_pWorkingMatrix1 = nullptr;
RwMatrix *CGame::m_pWorkingMatrix2 = nullptr;

static int32 gNumMemMoved;

bool CGame::InitialiseOnceBeforeRW() {
  CMemoryMgr::Init();
  CLocalisation::Initialise();
  CFileMgr::Initialise();
  CdStreamInit(GAME_NUM_CD_STREAM_CHANNELS);
  CPad::Initialise();
  return true;
}

void CGame::ShutdownRenderWare() {
  int32 i;

  RwMatrixDestroy(m_pWorkingMatrix1);
  RwMatrixDestroy(m_pWorkingMatrix2);

  CLoadingScreen::Shutdown(false);
  CHud::Shutdown();
  CFont::Shutdown();
  CVectorArt::Shutdown(); // #5977: its worker joined, its rasters freed

  for (i = 0; i < WORLD_MAX_PLAYERS; i++)
    CWorld::Players[i].DeletePlayerSkin();

  CPlayerSkin::Shutdown();
  DestroyDebugFont();
  LightsDestroy(Scene.world);

  CVisibilityPlugins::Shutdown();

  RpWorldRemoveCamera(Scene.world, Scene.camera);

  RpWorldDestroy(Scene.world);
  CameraDestroy(Scene.camera);
  Scene.world = nullptr;
  Scene.camera = nullptr;

  D3DPoolsShutdown();

  CPostEffects::Close();
}

void CGame::FinalShutdown() {
  ThePaths.Shutdown();
  CTempColModels::Shutdown();
  CTxdStore::Shutdown();
  CPedStats::Shutdown();
  TheText.Unload(false);
  CdStreamShutdown();
}

// A fix of the subtitles lost after a focus change in a cutscene (focB). The
// window's return asks for the pause menu (m_bWantsToOpenMenu), but
// CGame::Process doesn't run the menu while a cutscene is processing, so the
// request waited until the script was done with its cutscenes (the intro's two:
// 80 s). All that time CHud::Draw, which draws nothing while the menu is asked
// for, drew no subtitles (DrawSubtitles is in Draw while
// CTheScripts::bDrawSubtitlesBeforeFade, its default). PC never showed it, as
// it skipped the cutscene on the window's return. Now the cutscene plays on
// (#5541, #5542), so the return doesn't ask for the menu during one: the player
// is back watching it
void CGame::InitAfterLostFocus() {
  if (!FrontEndMenuManager.m_MainMenu && !FrontEndMenuManager.m_bMenuActive &&
      !CCutsceneMgr::IsCutsceneProcessing())
    FrontEndMenuManager.m_bWantsToOpenMenu = true;
}

bool CGame::Initialise(const char *pDatFile) {
  Init1(pDatFile);

  CColAccel::startCache();

  CFileLoader::LoadLevel("DATA\\DEFAULT.DAT");
  CFileLoader::LoadLevel(pDatFile);

  CColAccel::endCache();

  Init2(pDatFile);

  InitStencilShadows();

  LoadingScreen("Loading the Game", "Start script", nullptr);

  CTheScripts::StartTestScript();
  CTheScripts::Process();

  TheCamera.Process();

  Init3(pDatFile);

  return true;
}

void CGame::ReInitGameObjectVariables() {
  // #6065: a new game or a load hides nothing of a mod's yet
  CSaveModContent::Clear();
  // Fix from SilentPatch (MIT, by Silent): a New Game (or a load) started from
  // a game in progress keeps these from that game, as nothing below sets them
  // again: they're only set at the start (static initialisers, CCarCtrl::Init,
  // CGarages::Init) or by the scripts. So the girlfriends' "keep weapons after
  // wasted/busted", free resprays and bombs, the ambulance and fire truck
  // timers (in milliseconds of the old game's clock, which starts at 0 again,
  // so none came for as long as the old game had run), the mad driver timer,
  // the "To stop Carl..." help text shown once, and the stats' running counters
  // (skills levelled up sooner) carried over. A load sets the saved ones again
  // after this
  CGameLogic::bPenaltyForDeathApplies = true;
  CGameLogic::bPenaltyForArrestApplies = true;
  CGarages::RespraysAreFree = false;
  CGarages::BombsAreFree = false;
  CCarCtrl::LastTimeAmbulanceCreated = 0;
  CCarCtrl::LastTimeFireTruckCreated = 0;
  CCarCtrl::TimeNextMadDriverChaseCreated = CGeneral::GetRandomNumberInRange(
      MAD_DRIVER_CHASE_MIN_TIME, MAD_DRIVER_CHASE_MAX_TIME);
  CPlayerPed::bHasDisplayedPlayerQuitEnterCarHelpText = false;
  CStats::m_CycleSkillCounter = 0;
  CStats::m_SwimUnderWaterCounter = 0;
  CStats::m_WeaponCounter = 0;
  CStats::m_LastWeaponTypeFired = 0;
  CStats::m_DeathCounter = 0;
  CStats::m_MaxHealthCounter = 0;
  CStats::m_AddToHealthCounter = 0;
  // A fix of PC's own bug (#4427, GTA_FIXES: the wiki's Fixes page). A
  // mission's script switches these, and only CMissionCleanup::Process, at the
  // mission's end, puts them back. A load or a New Game chosen from the pause
  // menu while a mission runs ends its script without that cleanup
  // (CTheScripts::Init only empties the list), and nothing here, in
  // ShutDownForRestart or in the save sets them, so the next game kept them
  // until a mission of its own ended: CRASH4's gang war training and gang wars
  // on missions, MAF4's military zones with no wanted level, no ambient crime
  // after MUSIC3, MUSIC5, SWEET1B or TWAR7, no remote detonation after ZERO2 or
  // ZERO4, and the SAM sites and the pause menu in widescreen as a mission left
  // them. Android saves the two gang war flags in its gang war block, where
  // PC's has no room, so each game starts with the values a new process has
  // (the cleanup's)
  CGangWars::bTrainingMission = false;
  CGangWars::bCanTriggerGangWarWhenOnAMission = false;
  CCullZones::bMilitaryZonesDisabled = false;
  g_LoadMonitor.EnableAmbientCrime();
  CVehicle::bDisableRemoteDetonation = false;
  CVehicle::bDisableRemoteDetonationOnContact = false;
  CObject::bArea51SamSiteDisabled = false;
  CObject::bAircraftCarrierSamSiteDisabled = true;
  FrontEndMenuManager.bPauseWhenInWidescreen = false;

  TheCamera.Init();

  CGameLogic::InitAtStartOfGame();
  CGangWars::InitAtStartOfGame();

  CWanted::InitialiseStaticVariables();

  TheCamera.Init();
  TheCamera.SetRwCamera(Scene.camera);

  CSkidmarks::Clear();
  CWeather::Init();
  CCover::Init();
  CUserDisplay::Init();
  CMessages::Init();

  CRestart::Initialise();
  CPostEffects::ScriptResetForEffects();

  CWorld::bDoingCarCollisions = false;

  CHud::ReInitialise();

  CRadar::Initialise();

  CCarCtrl::ReInit();
  ThePaths.ReInit();

  CTimeCycle::Initialise(false);

  CPopCycle::Initialise();

  CDraw::SetFOV(INITIAL_FOV);

  CDraw::SetLODDistance(INITIAL_LOD_DISTANCE);
  currArea = AREA_MAIN_MAP;

  CPed::Initialise();

  CWeapon::InitialiseWeapons();

  CPopulation::Initialise();

  for (Int16 C = 0; C < WORLD_MAX_PLAYERS; C++)
    CWorld::Players[C].Clear();

  CWorld::PlayerInFocus = 0;

  CGlass::Init();
  gbLARiots = gbLARiots_NoPoliceCars = false;

  CTheScripts::Init();

  CMenuSystem::Initialise();

  CGangs::Initialise();

  CTimer::Initialise();

  CClock::Initialise(CLOCK_DEFAULT_MS_PER_GAME_MINUTE);
  CTheCarGenerators::Init();

  CHeli::InitHelis();
  CMovingThings::Init();
  CDarkel::Init();

  CStats::Init();

  CGarages::Init_AfterRestart();
  CRoadBlocks::Init();
  CStreaming::DisableCopBikes(false);

  CSpecialFX::Init();
  CRopes::Init();
  CWaterCannons::Init();

  CDecisionMakerTypesFileLoader::ReStart();
  CVehicleRecording::Init();
  gFireManager.Init();
  g_interiorMan.Init();
  g_procObjMan.Init();
  g_waterCreatureMan.Init();
  g_realTimeShadowMan.Init();
  CStreaming::RemoveInappropriatePedModels();

  AudioEngine.ResetStatistics();

  if (!FrontEndMenuManager.WantsToLoad) {
    // Fix from SilentPatch (MIT, by Silent): a New Game gets the text IPLs'
    // pickups, car generators and stunt jumps back (a load has them in the
    // save, and its stunt jumps would be added twice)
    CFileLoader::ReloadSceneEntriesForNewGame();
    CCranes::InitCranes();

    CTheScripts::StartTestScript();
    CTheScripts::Process();

    TheCamera.Process();
    CTrain::InitTrains();
  }

  CPad::GetPad(0)->Clear(true, true);
  CPad::GetPad(1)->Clear(true, true);
}

void CGame::ShutDownForRestart() {
  // not PC's: gtasamf's mods' on_game_end (on retail PC a hook here)
  gtasamf_embed_game_end();
  D3DPoolsSetEnabled(0);

  CVehicleRecording::ShutDown();

  CReplay::FinishPlayback();
  CReplay::EmptyReplayBuffer();

  CMovingThings::Shutdown();

  for (Int16 C = 0; C < WORLD_MAX_PLAYERS; C++)
    CWorld::Players[C].Clear();

  memset(CTheZones::ZonesVisited, 0, sizeof(CTheZones::ZonesVisited));

  CTheScripts::UndoBuildingSwaps();
  CTheScripts::UndoEntityInvisibilitySettings();

  g_interiorMan.Exit();

  g_procObjMan.Exit();

  g_waterCreatureMan.Exit();

  CRopes::Shutdown();
  CWorld::ClearForRestart();

  CGameLogic::ClearSkip(false);
  CTimer::Shutdown();

  CStreaming::ReInit();

  CRadar::RemoveRadarSections();

  FrontEndMenuManager.UnloadTextures();

  CSetPieces::Init();

  CConversations::Clear();
  CPedToPlayerConversations::Clear();

  CPedType::Shutdown();
  CSpecialFX::Shutdown();

  gFireManager.Shutdown();

  g_fx.Reset();
  g_breakMan.ResetAll();

  g_boneNodeMan.Reset();
  g_ikChainMan.Reset();

  g_realTimeShadowMan.Exit();

  CTheZones::ResetZonesRevealed();
  CEntryExitManager::ShutdownForRestart();
  CShopping::ShutdownForRestart();
  CTagManager::ShutdownForRestart();
  CStuntJumpManager::ShutdownForRestart();

  TidyUpMemory(false, false);

  CVehicle::ms_forceVehicleLightsOff = false;
}

void CGame::InitialiseWhenRestarting() {
  CRGBA ScreenColor(255, 255, 255, 255); // #4452: white, as an RGBA literal
  bool bWrongVersion;

  CTimer::Initialise();

  CEventScanner::m_sDeadPedWalkingTimer = 0;

  if (FrontEndMenuManager.WantsToLoad) {
    FrontEndMenuManager.MessageScreen("FELD_WR", true, false);

    if (FrontEndMenuManager.WantsToLoad) {
      CGenericGameStorage::RestoreForStartLoad();

      CStreaming::RemoveBigBuildings();
    }
  }

  ReInitGameObjectVariables();

  CTimeCycle::InitForRestart();

  CWeaponEffects::Init();

  CPlane::InitPlaneGenerationAndRemoval();

  if (FrontEndMenuManager.WantsToLoad) {
    FrontEndMenuManager.WantsToLoad = false;
    CGenericGameStorage::InitRadioStationPositionList();

    if (CGenericGameStorage::GenericLoad(bWrongVersion)) {
      CTrain::InitTrains();
      // side-by-side scene hook: $GTASA_SAVE_AFTER_LOAD, the save loaded and
      // written again at once, as GenericSave writes it, into slot 8
      // (GTASAsf8.b), before a frame has run (tools/save-roundtrip.py full,
      // #5854)
      if (getenv("GTASA_SAVE_AFTER_LOAD")) {
        CGenericGameStorage::MakeValidSaveName(7);
        bool saved = CGenericGameStorage::GenericSave(7);
        const char *ready = getenv("GTASA_SCENE_READY");
        FILE *file = ready ? fopen(ready, "w") : NULL;
        if (file) {
          fprintf(file, "saved after load %d\n", (int)saved);
          fclose(file);
        }
        fprintf(stderr, "scene: saved after load: %d\n", (int)saved);
        exit(saved ? 0 : 1);
      }
    } else {
      int i;
      const int WaitLoopNumIterations = 50;
      for (i = 0; i < WaitLoopNumIterations; i++) {
        MessageLoop();
        if (bWrongVersion)
          FrontEndMenuManager.MessageScreen("FES_LOC", true, false);
        else
          FrontEndMenuManager.MessageScreen("FED_LFL", true, false);
      }

      TheCamera.SetFadeColour(0, 0, 0);

      ShutDownForRestart();
      CTimer::Stop();
      CTimer::Initialise();
      FrontEndMenuManager.WantsToLoad = false;

      ReInitGameObjectVariables();
      currLevel = LEVEL_GENERIC;
      bMissionPackGame = 0;
      CCollision::SortOutCollisionAfterLoad();
    }
  }

  CTimer::Update();

  AudioEngine.ResetSoundEffects();
  AudioEngine.Restart();

  AudioEngine.SetMusicMasterVolume(FrontEndMenuManager.m_PrefsMusicVolume);
  AudioEngine.SetEffectsMasterVolume(FrontEndMenuManager.m_PrefsSfxVolume);
  AudioEngine.SetBassEnhanceOnOff(FrontEndMenuManager.m_PrefsUseBass);
  AudioEngine.SetRadioAutoRetuneOnOff(FrontEndMenuManager.m_PrefsAutoRetune);
  AudioEngine.InitialiseRadioStationID(FrontEndMenuManager.m_PrefsRadioStation);

  D3DPoolsSetEnabled(1);
}

// ---- side-by-side scene hook (port/linux/tools/scene-hook.patch, never
// committed to src/) ----
#include "../Control/commands.h"
#include "../SaveLoad/pcsave.h"
#include "Stats.h"
#include "Wanted.h"
#include <stdio.h>
#include <stdlib.h>
#if defined(_WIN32)
#include <windows.h> // GetTickCount, for the frame rate
#define SceneTicks GetTickCount
#define SceneYield() Sleep(0)
#else
#include "../skeleton/platform.h"
// the ports' (osw_linux.cpp's psTimer, ps_threads.cpp's psSleep): the
// monotonic clock's milliseconds, as their windows.h's GetTickCount was
#define SceneTicks psTimer
#define SceneYield() psSleep(0)
#endif
// windows.h's MoveMemory (a macro, in Windows' and the port's) would replace
// CMemoryMgr::MoveMemory in the code below
#undef MoveMemory
#if defined(_WIN32)
#include <intrin.h> // __rdtsc, the bench's CPU time
// d3d9device.c's: D3D9's device calls, counted with $GTASA_SCENE_D3D9_COUNT
extern "C" unsigned long long gBenchD3D9[64];
extern "C" void BenchD3D9Check(void);
extern "C" void BenchD3D9Rehook(void);
#endif
RwBool RwGrabScreen(RwCamera *camera,
                    RwChar *filename); // Main.cpp: the front buffer to a BMP
                                       // ($GTASA_SCENE_SHOT)
// $GTASA_SCENE: "camX camY camZ lookX lookY lookZ hour minute weather pedX pedY
// pedZ pedHeading carModel carX carY carZ carHeading colour1 colour2 [area
// [hud]]" (area: an interior's, 0 when left out; hud 1: the HUD stays). Once
// the intro's cutscenes are skipped and none has run for 30 frames: the scene
// is loaded around the camera, the player put at ped*, the car (carModel 0:
// none) made there with its colours, and from then on every frame the clock,
// the weather, the camera, no peds or cars, no HUD. $GTASA_SCENE_READY names a
// file written with "applied <frame>" then, and "ready <frame> <fps>" once
// $GTASA_SCENE_FRAMES (default 200) frames and $GTASA_SCENE_SETTLE_MS (default
// 15000) ms of game time have gone since: fps is the real frame rate
// (GetTickCount) over the second half of those frames, the frame limiter off
// from applied. The game time lets CPostEffects::Render's extraMultiplierLocal
// settle (#4792): it follows the player's lighting at 0.0005 a time step, so
// its whole range (0-0.35, the colour filter's extra brightness 2x-1x) takes 14
// s of game time, and 200 frames at a GPU's 110 fps are 2 s. The player's money
// is 4464 from then on. $GTASA_SAVE_SLOT (0-7): after ready, the mission
// scripts are ended, and 20 frames later the game is saved there (as the save
// menu's C_PcSave::SaveSlot); the file says "saved <error code>".
// $GTASA_LOAD_SLOT (CMenuManager::Process): the main menu loads that slot at
// once, as its load screen does; 4 s of game time into the game the file says
// "loaded" with the player's position, area, the clock and the money.
// $GTASA_START_MISSION (a mission's index in main.scm or its SCRIPT_NAME, with
// $GTASA_LOAD_SLOT): once the save is in play and no mission runs, the mission
// is started as its trigger in main.scm starts it ($ONMISSION set, then
// LOAD_AND_LAUNCH_MISSION_INTERNAL through the command's handler);
// $GTASA_START_MISSION_AT "x y z heading [car model]" puts the player on the
// trigger's marker in the main map first (in a new car of that model). The file
// says "mission ... started" and "mission ... ended". $GTASA_SKIP_CUTSCENES
// skips every cutscene as the skip button does.

void CGame::Process() {
  uint32 millisecondTimer;

  // not PC's: gtasamf's mods get each frame of a game (thirdparty/gtasamf); the
  // first of a game is their on_game_start. On retail PC a hook on
  // CGame::Process
  gtasamf_embed_frame();

  CPad::UpdatePads();

  g_LoadMonitor.BeginFrame();

  millisecondTimer = CTimer::GetCurrentTimeInMilleseconds();
  CStreaming::Update();
  millisecondTimer = CTimer::GetCurrentTimeInMilleseconds() - millisecondTimer;
  // side-by-side scene hook: $GTASA_SCENE_REPEATABLE takes the streamer's and
  // the population's wall-clock time as 0, so PC's budgets below (peds added
  // only after a streaming update under 4 ms, cars only after a population
  // update under 4 ms) never follow the machine's speed or load
  static int repeatable = getenv("GTASA_SCENE_REPEATABLE") ? 1 : 0;
  if (repeatable)
    millisecondTimer = 0;

  CCutsceneMgr::Update();

  if (!CCutsceneMgr::IsCutsceneProcessing() && !CTimer::m_CodePause)
    FrontEndMenuManager.Process();

  CTheZones::Update();
  CCover::Update();
  CAudioZones::Update(false, TheCamera.GetPosition());

  CWindModifiers::Update();

  if (TIMER_NOT_PAUSED) {
    CSprite2d::SetRecipNearClip();
    CSprite2d::InitPerFrame();
    CFont::InitPerFrame();

    CCheat::DoCheats();

    CClock::Update();

    CWeather::Update();

    CTheScripts::Process();

    CCollision::Update();

    ThePaths.UpdateStreaming(false);

    CTrain::UpdateTrains();

    CHeli::UpdateHelis();
    CDarkel::Update();

    CSkidmarks::Update();

    CGlass::Update();
    CWanted::UpdateEachFrame();
    CCreepingFire::Update();

    CSetPieces::Update();

    gFireManager.Update();

    if (millisecondTimer < GAME_STREAMING_BUSY_TIME) {
      millisecondTimer = CTimer::GetCurrentTimeInMilleseconds();
      CPopulation::Update(true);
      millisecondTimer =
          CTimer::GetCurrentTimeInMilleseconds() - millisecondTimer;
      if (repeatable)
        millisecondTimer = 0;
    } else {
      CPopulation::Update(false);
    }

    CWeapon::UpdateWeapons();

    if (!CCutsceneMgr::IsCutsceneRunning())
      CTheCarGenerators::Process();

    if (CReplay::Mode != REPLAY_MODE_PLAYBACK)
      CCranes::UpdateCranes();

    CClouds::Update();

    CMovingThings::Update();
    CWaterCannons::Update();

    CUserDisplay::Process();

    CReplay::Update();

    CWorld::Process();

    // ME (#3296): libGTASA's eOldMode, eMode, TotalCarsOnMap, bCpraceActive and
    // bHeist4Active are mobile's traffic setting (MobileSettings MS_Traffic)
    // and cprace/heist4 car density here (Android's text), which PC doesn't
    // have (rvn2, 2026-11-21)
    g_LoadMonitor.EndFrame();

    if (!CTimer::bSkipProcessThisFrame) {
      CPickups::Update();
      CCarCtrl::PruneVehiclesOfInterest();

      CGarages::Update();
      CEntryExitManager::Update();
      CStuntJumpManager::Update();
      CBirds::Update();

      CSpecialFX::Update();
      CRopes::Update();
    }

    CPostEffects::Update();

    CTimeCycle::Update();
    CPopCycle::Update();

    if (g_InterestingEvents.IsActive())
      g_InterestingEvents.ScanForNearbyEntities();

    if (replayNotInProgress())
      TheCamera.Process();
    else
      TheCamera.ProcessFade();

    CCullZones::Update();

    if (CReplay::Mode != REPLAY_MODE_PLAYBACK) {
      CGameLogic::Update();
      CGangWars::Update();
    }

    CConversations::Update();
    CPedToPlayerConversations::Update();

    CBridge::Update();

    CCoronas::DoSunAndMoon();
    CCoronas::Update();

    CShadows::UpdatePermanentShadows();

    CPlantMgr::Update(TheCamera.GetPosition());

    CCustomBuildingRenderer::Update();

    CVector vecShadowDir(
        CTimeCycle::m_fShadowFrontX[CTimeCycle::m_CurrentStoredValue] *
            GAME_STENCIL_SHADOW_DIR_SCALE,
        CTimeCycle::m_fShadowFrontY[CTimeCycle::m_CurrentStoredValue] *
            GAME_STENCIL_SHADOW_DIR_SCALE,
        GAME_STENCIL_SHADOW_DIR_Z);
    SetStencilShadowLightDirection(vecShadowDir);

    CStencilShadows__Process(TheCamera.GetPosition());

    if (CReplay::Mode != REPLAY_MODE_PLAYBACK) {
      if (millisecondTimer < GAME_STREAMING_BUSY_TIME)
        CCarCtrl::GenerateRandomCars();

      CRoadBlocks::GenerateRoadBlocks();
      CCarCtrl::RemoveDistantCars();
      CCarCtrl::RemoveCarsIfThePoolGetsFull();
    }

    g_fx.Update(TheCamera.m_pRwCamera, CTimer::GetTimeStepInSeconds());

    g_breakMan.Update(CTimer::ms_fTimeStep);

    g_interiorMan.Update();

    g_procObjMan.Update();

    g_waterCreatureMan.Update(CTimer::GetTimeStepInSeconds());
  }

  CWaterLevel::PreRenderWater();

  static int loadedAt = -1; // the scene hook's load report: the game time it
                            // waits from, -2 once made
  do                        // the load report of the scene hook
  {
    if (!getenv("GTASA_LOAD_SLOT") || FindPlayerPed() == NULL || loadedAt == -2)
      break;
    if (loadedAt < 0)
      loadedAt = (int)CTimer::m_snTimeInMilliseconds;
    if ((int)CTimer::m_snTimeInMilliseconds - loadedAt < 4000)
      break;
    loadedAt = -2;
    char line[256];
    sprintf(
        line,
        "loaded player %.2f %.2f %.2f area %d clock %d:%02d day %d money %d",
        FindPlayerCoors().x, FindPlayerCoors().y, FindPlayerCoors().z,
        (int)FindPlayerPed()->GetAreaCode(), (int)CClock::ms_nGameClockHours,
        (int)CClock::ms_nGameClockMinutes, (int)CClock::ms_nGameClockDays,
        (int)CWorld::Players[0].Score);
    fprintf(stderr, "scene: %s\n", line);
    const char *ready = getenv("GTASA_SCENE_READY");
    FILE *file = ready ? fopen(ready, "w") : NULL;
    if (file) {
      fprintf(file, "%s\n", line);
      fclose(file);
    }
  } while (0);
  do // the mission start of the scene hook ($GTASA_START_MISSION), as a
     // mission's trigger in main.scm starts it
  {
    static int step = 0, index = -1, claimedAt, startedAt, placed;
    static char name[SCRIPT_TEXT_LABEL_LENGTH + 1];
    static const char *waitingFor = "";
    const char *want = getenv("GTASA_START_MISSION");
    if (!want || step < 0 || FindPlayerPed() == NULL)
      break;
    if (step == 0 && !getenv("GTASA_LOAD_SLOT")) {
      // a new game's start-up launches its own missions (INITIAL, INITIL2,
      // INTRO) whatever runs, and one in the mission script space then has its
      // code read over (#4956: fpsDiff's crash in ProcessCommands0To99)
      fprintf(stderr,
              "scene: mission %s not started: a new game launches its own; "
              "load a save "
              "($GTASA_LOAD_SLOT)\n",
              want);
      step = -1;
      break;
    }
    if (step == 0) {
      // a number is the mission's index in main.scm's table
      // (LOAD_AND_LAUNCH_MISSION_INTERNAL's); a name is looked for in each
      // mission's SCRIPT_NAME, within its first 1 KB (any case)
      if (want[0] >= '0' && want[0] <= '9')
        index = atoi(want);
      CFileMgr::ChangeDir("\\");
      CFileMgr::SetDir("");
      s_native id = CFileMgr::OpenFile("data\\script\\main.scm", "rb");
      for (int i = 0; id > 0 && i < CTheScripts::NumberOfMissionScripts &&
                      (index < 0 || name[0] == '\0');
           i++) {
        if (index >= 0 && i != index)
          continue;
        static UInt8 head[1024];
        CFileMgr::Seek(id, CTheScripts::MultiScriptArray[i].StartOfScriptIndex,
                       0);
        int got = CFileMgr::Read(id, (char *)head, sizeof(head));
        for (int k = 0; k + 3 + SCRIPT_TEXT_LABEL_LENGTH <= got; k++) {
          if (head[k] != (COMMAND_SCRIPT_NAME & 0xff) ||
              head[k + 1] != (COMMAND_SCRIPT_NAME >> 8) ||
              head[k + 2] != ARGLIST_TEXT_LABEL)
            continue;
          char found[SCRIPT_TEXT_LABEL_LENGTH + 1];
          memcpy(found, &head[k + 3], SCRIPT_TEXT_LABEL_LENGTH);
          found[SCRIPT_TEXT_LABEL_LENGTH] = '\0';
          if (index < 0 && _stricmp(found, want) != 0)
            break;
          index = i;
          strcpy(name, found);
          break;
        }
      }
      if (id > 0)
        CFileMgr::CloseFile(id);
      if (index < 0 || index >= CTheScripts::NumberOfMissionScripts) {
        fprintf(stderr, "scene: no mission %s in main.scm's %d\n", want,
                (int)CTheScripts::NumberOfMissionScripts);
        step = -1;
        break;
      }
      step = 1;
    }
    // the trigger's commands are run through their own handlers, as a script's
    // lines, by a script of the hook's
    static CRunningScript trigger;
    static UInt8 code[16];
    if (step == 1) {
      // when a trigger would: the game in play (the save loaded and its report
      // made, with $GTASA_LOAD_SLOT), no mission running ($ONMISSION 0, as
      // every trigger tests it, and none in the mission script space), the
      // player playing and able to start one (IS_PLAYER_PLAYING,
      // CAN_PLAYER_START_MISSION), no cutscene
      const char *why = NULL;
      if (getenv("GTASA_SCENE"))
        why = "no $GTASA_SCENE (its fixed camera and empty streets every "
              "frame): start a mission from a save";
      else if (getenv("GTASA_LOAD_SLOT") && loadedAt != -2)
        why = "the save's load";
      else if (CTheScripts::IsPlayerOnAMission() ||
               CTheScripts::bAlreadyRunningAMissionScript)
        why = "the mission running to end";
      else if (CWorld::Players[0].PlayerState !=
                   CPlayerInfo::PLAYERSTATE_PLAYING ||
               !FindPlayerPed()->CanPlayerStartMission())
        why = "the player to be able to start a mission";
      else if (CCutsceneMgr::IsCutsceneRunning() ||
               CCutsceneMgr::IsCutsceneProcessing())
        why = "the cutscene";
      if (why) {
        if (strcmp(why, waitingFor) != 0)
          fprintf(stderr, "scene: mission %d (%s) waits for %s\n", index, name,
                  why);
        waitingFor = why;
        break;
      }
      // $GTASA_START_MISSION_AT "x y z heading [car]": the trigger's marker in
      // the main map. A save is made in a safehouse, an interior, and a mission
      // started from one keeps its area (SWEET1: the player in area 3 on Grove
      // Street), so without it the player has to be in the main map
      float at[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      const char *atText = getenv("GTASA_START_MISSION_AT");
      int atCount = atText ? sscanf(atText, "%f %f %f %f %f", &at[0], &at[1],
                                    &at[2], &at[3], &at[4])
                           : 0;
      if (atCount < 3 &&
          (CGame::currArea != 0 || FindPlayerPed()->GetAreaCode() != 0)) {
        fprintf(
            stderr,
            "scene: mission %d (%s) not started: the player is in an interior "
            "(area %d); give "
            "$GTASA_START_MISSION_AT, the trigger's place in the main map\n",
            index, name, (int)FindPlayerPed()->GetAreaCode());
        step = -1;
        break;
      }
      // the trigger's SET_VAR_INT $ONMISSION 1 first: from here no trigger of
      // main.scm's starts its own mission (the player put on SWEET's marker
      // would start the save's next Sweet mission)
      if (CTheScripts::OnAMissionFlag)
        *(Int32 *)&CTheScripts::ScriptSpace[CTheScripts::OnAMissionFlag] = 1;
      trigger.Init();
      strcpy(trigger.ScriptName, "scenehk");
      if (atCount >= 3) {
        // the player put there in the main map, as the scene puts him (the
        // area's buildings, the scene loaded around him), and 3 s of game time
        // given before the start (he lands, the streets fill in). [car]: a car
        // of that model made there (as the scene's) and the player warped into
        // it (WARP_CHAR_INTO_CAR), for a trigger that wants him in one
        // (CESAR1's IS_CHAR_IN_ANY_CAR and IS_CAR_LOW_RIDER)
        CVector pos(at[0], at[1], at[2]);
        CGame::currArea = 0;
        CStreaming::RemoveBuildingsNotInArea(0);
        FindPlayerPed()->SetAreaCode(0);
        CTimeCycle::StopExtraColour(false);
        CStreaming::LoadScene(pos);
        FindPlayerPed()->Teleport(pos, false);
        FindPlayerPed()->m_fCurrentHeading =
            FindPlayerPed()->m_fDesiredHeading = at[3] * 3.14159265f / 180.0f;
        FindPlayerPed()->SetHeading(at[3] * 3.14159265f / 180.0f);
        CVehicle *car = atCount >= 5 && (int)at[4] != 0
                            ? CCheat::VehicleCheat((int)at[4])
                            : NULL;
        if (car) {
          car->Teleport(pos, true);
          car->SetHeading(at[3] * 3.14159265f / 180.0f);
          UInt16 op = COMMAND_WARP_CHAR_INTO_CAR;
          Int32 args[2] = {CPools::GetPedRef(FindPlayerPed()),
                           CPools::GetVehicleRef(car)};
          memcpy(&code[0], &op, 2);
          code[2] = ARGLIST_VALUE;
          memcpy(&code[3], &args[0], 4);
          code[7] = ARGLIST_VALUE;
          memcpy(&code[8], &args[1], 4);
          trigger.BaseAddressOfThisScript = trigger.PCPointer = code;
          trigger.ProcessOneCommand();
        }
        CStreaming::LoadScene(pos);
        placed = 1;
        fprintf(stderr,
                "scene: mission %d (%s): the player put at %.2f %.2f %.2f%s\n",
                index, name, at[0], at[1], at[2], car ? " in a car" : "");
      }
      claimedAt = (int)CTimer::m_snTimeInMilliseconds;
      step = 2;
      break;
    }
    if (step == 2) {
      if (placed && (int)CTimer::m_snTimeInMilliseconds - claimedAt < 3000)
        break;
      // the trigger's LOAD_AND_LAUNCH_MISSION_INTERNAL through the command's
      // own handler (script6.cpp: the mission read from main.scm, or a mission
      // pack's SCR.SCM, after the main script, its locals wiped, the script
      // started as the one mission)
      UInt16 op = COMMAND_LOAD_AND_LAUNCH_MISSION_INTERNAL;
      Int32 arg = index;
      memcpy(&code[0], &op, 2);
      code[2] = ARGLIST_VALUE;
      memcpy(&code[3], &arg, 4);
      trigger.BaseAddressOfThisScript = trigger.PCPointer = code;
      trigger.ProcessOneCommand();
      startedAt = (int)CTimer::m_FrameCounter;
      step = 3;
      char line[128];
      sprintf(line, "mission %d %s started at frame %d, game time %u", index,
              name, startedAt, CTimer::m_snTimeInMilliseconds);
      fprintf(stderr, "scene: %s\n", line);
      const char *ready = getenv("GTASA_SCENE_READY");
      FILE *file = ready ? fopen(ready, "w") : NULL;
      if (file) {
        fprintf(file, "%s\n", line);
        fclose(file);
      }
      break;
    }
    if (step == 3 && !CTheScripts::bAlreadyRunningAMissionScript) {
      // its MISSION_HAS_FINISHED: passed, failed (the player wasted or busted
      // too) or ended as the mission does
      step = -1;
      char line[128];
      sprintf(line,
              "mission %d %s ended at frame %d, game time %u, %d frames after "
              "its start",
              index, name, (int)CTimer::m_FrameCounter,
              CTimer::m_snTimeInMilliseconds,
              (int)CTimer::m_FrameCounter - startedAt);
      fprintf(stderr, "scene: %s\n", line);
      const char *ready = getenv("GTASA_SCENE_READY");
      FILE *file = ready ? fopen(ready, "w") : NULL;
      if (file) {
        fprintf(file, "%s\n", line);
        fclose(file);
      }
    }
  } while (0);
  do // the scene hook (in place: the non-matching link places no new function)
  {
    static int parsed = 0;
    static float v[22]; // v[20]: the area (0, the main map, when not given);
                        // v[21]: 1 keeps the HUD
    static int quiet = 0, applied = -1, readyAt = -1;
    static uint32 appliedTime;
    static CVehicle *car = NULL;
    if (parsed == 0) {
      const char *spec = getenv("GTASA_SCENE");
      parsed = spec && sscanf(spec,
                              "%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f "
                              "%f %f %f %f %f %f",
                              &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                              &v[7], &v[8], &v[9], &v[10], &v[11], &v[12],
                              &v[13], &v[14], &v[15], &v[16], &v[17], &v[18],
                              &v[19], &v[20], &v[21]) >= 20
                   ? 1
                   : -1;
    }
    if (parsed < 0 || FindPlayerPed() == NULL)
      break;
    if (applied < 0) {
      // the new game's intro cutscene starts 3.1 s of game time in: the scene
      // waits for it to be skipped and cleaned up (a cutscene started under the
      // hook's fixed camera can't be skipped: SkipCutscene wants the flyby
      // camera, so it ran on behind every scene, CPostEffects' m_bInCutscene
      // set: no night or infrared vision, #4735), or for 1000 quiet frames and
      // 10 s of game time if none comes. The frames alone came before the
      // cutscene from about 325 fps: it then started under the scene, held the
      // player's controls (DISABLE_CONTROLS_CUTSCENES: a plane braked and held
      // to 14 m/s) and took CJ out of a vehicle (#4956)
      static int cutsceneSeen = 0;
      static uint32 quietSince;
      if (CCutsceneMgr::IsCutsceneRunning() ||
          CCutsceneMgr::IsCutsceneProcessing())
        cutsceneSeen = 1, quiet = 0;
      else if (quiet++ == 0)
        quietSince = CTimer::m_snTimeInMilliseconds;
      if (quiet < (cutsceneSeen ? 100 : 1000) ||
          (!cutsceneSeen &&
           CTimer::m_snTimeInMilliseconds - quietSince < 10000))
        break;
      CVector cam(v[0], v[1], v[2]);
      CStreaming::LoadScene(cam);
      FindPlayerPed()->Teleport(CVector(v[9], v[10], v[11]), false);
      FindPlayerPed()->m_fCurrentHeading = FindPlayerPed()->m_fDesiredHeading =
          v[12] * 3.14159265f / 180.0f;
      FindPlayerPed()->SetHeading(v[12] * 3.14159265f / 180.0f);
      if ((int)v[13] != 0) {
        car = CCheat::VehicleCheat((int)v[13]);
        if (car) {
          car->Teleport(CVector(v[14], v[15], v[16]), true);
          car->SetHeading(v[17] * 3.14159265f / 180.0f);
          car->m_colour1 = (uint8)v[18];
          car->m_colour2 = (uint8)v[19];
          // $GTASA_SCENE_WARP: the player warped into the scene's car as its
          // driver (WARP_CHAR_INTO_CAR), for a scene of him riding or driving
          if (getenv("GTASA_SCENE_WARP")) {
            static CRunningScript warp;
            static UInt8 warpCode[16];
            UInt16 op = COMMAND_WARP_CHAR_INTO_CAR;
            Int32 args[2] = {CPools::GetPedRef(FindPlayerPed()),
                             CPools::GetVehicleRef(car)};
            warp.Init();
            strcpy(warp.ScriptName, "scenewp");
            memcpy(&warpCode[0], &op, 2);
            warpCode[2] = ARGLIST_VALUE;
            memcpy(&warpCode[3], &args[0], 4);
            warpCode[7] = ARGLIST_VALUE;
            memcpy(&warpCode[8], &args[1], 4);
            warp.BaseAddressOfThisScript = warp.PCPointer = warpCode;
            warp.ProcessOneCommand();
          }
        }
      }
      CStreaming::LoadScene(cam);
      applied = (int)CTimer::m_FrameCounter;
      appliedTime = CTimer::m_snTimeInMilliseconds;
      fprintf(stderr, "scene: applied at frame %d\n", applied);
      const char *ready = getenv("GTASA_SCENE_READY");
      FILE *file = ready ? fopen(ready, "w") : NULL;
      if (file) {
        fprintf(file, "applied %d\n", applied);
        fclose(file);
      }
    }
    CClock::SetGameClock((uint8)v[6], (uint8)v[7], 0);
    CWeather::ForceWeatherNow((Int16)v[8]);
    // $GTASA_SCENE_TRAFFIC (tools/bench): the streets' peds and cars kept, at
    // the game's own densities, for the benchmark's busy scenes
    static int traffic = getenv("GTASA_SCENE_TRAFFIC") ? 1 : 0;
    if (!traffic) {
      CPopulation::PedDensityMultiplier = 0.0f;
      CCarCtrl::CarDensityMultiplier = 0.0f;
    }
    CWorld::Players[0].Score = CWorld::Players[0].DisplayScore = 4464;
    // no wanted level (tools/bench): a new game's player in San Fierro or Las
    // Venturas, still locked, gets four stars, and the police killed him in
    // the measured part (the hospital far away, the scene's models unloaded)
    CWanted::SetMaximumWantedLevel(0);
    FindPlayerWanted()->CheatWantedLevel(0);
    FrontEndMenuManager.m_PrefsFrameLimiter = false; // for the frame rate
    // $GTASA_SCENE_FPS: the real frame rate held at most this from applied, by
    // waiting here (another machine's rate on a fast one: the rain's haze and
    // splashes are added once a frame, so grove-rain goes with it, #4799)
    if (const char *capText = getenv("GTASA_SCENE_FPS")) {
      static double
          next; // GetTickCount's milliseconds, with the period's fraction kept
      const double period = 1000.0 / atof(capText);
      if (applied >= 0 && period > 0.0) {
        double now = (double)SceneTicks();
        if (next < now - period)
          next = now;
        while ((double)SceneTicks() < next)
          SceneYield();
        next += period;
      }
    }
    if (v[21] == 0.0f) {
      CHud::m_Wants_To_Draw_Hud = false;
      CHud::bScriptDontDisplayRadar = true;
      CTheScripts::bDisplayHud = false;
    }
    // the scene's area (the intro is in an interior's area): the main map's, 0,
    // or an interior's
    if (CGame::currArea != (int)v[20] ||
        FindPlayerPed()->GetAreaCode() != (int)v[20]) {
      CGame::currArea = (int)v[20];
      CStreaming::RemoveBuildingsNotInArea((int)v[20]);
      FindPlayerPed()->SetAreaCode((int)v[20]);
      CTimeCycle::StopExtraColour(false);
      CStreaming::LoadScene(CVector(v[0], v[1], v[2]));
    }
    // $GTASA_SCENE_FX: here for the world's pass (night and infrared vision's
    // lights and colours); every effect is forced again at the start of
    // CPostEffects::Render
    if (const char *fx = getenv("GTASA_SCENE_FX")) {
      CPostEffects::m_bNightVision = strcmp(fx, "night") == 0;
      CPostEffects::m_bInfraredVision = strcmp(fx, "infrared") == 0;
      CPostEffects::m_bHeatHazeFX = strcmp(fx, "heathaze") == 0;
      CPostEffects::m_bSpeedFXTestMode = strcmp(fx, "speed") == 0;
      CPostEffects::m_bDarknessFilter = strcmp(fx, "darkness") == 0;
    }
    TheCamera.SetWideScreenOff();
    TheCamera.Fade(0.0f, CCamera::FADE_IN);
    CMessages::ClearMessages(false);
    CHud::GetRidOfAllHudMessages(false); // the intro mission's help text and
                                         // the zone's name, now it plays on
    CHud::bScriptDontDisplayAreaName = true;
    // the intro mission flashes the radar (FLASH_HUD_OBJECT 8): CHud::DrawRadar
    // draws it on 8 frames of 16 only, so whether a grabbed frame had it was
    // down to the frame it was grabbed at (#4791: grove-hud's radar was missing
    // in the slower builds and drawn in the faster ones)
    CHud::m_ItemToFlash = -1;
    // $GTASA_SCENE_WARP: the player's controls taken (the bike braked and
    // held, as a script's SET_PLAYER_CONTROL off does) and the car kept still
    if ((getenv("GTASA_SCENE_WARP") || getenv("GTASA_SCENE_MOUNT")) && car &&
        FindPlayerPed()->m_pMyVehicle == car &&
        FindPlayerPed()->m_nPedFlags.bInVehicle) {
      if (!getenv("GTASA_SCENE_RIDE"))
        CPad::GetPad(0)->DisablePlayerControls |= DISABLE_CONTROLS_SCRIPT;
      // $GTASA_SCENE_RIDE: the car driven straight ahead at that many m/s
      // instead, the camera following it
      const char *ride = getenv("GTASA_SCENE_RIDE");
      float rideSpeed = ride ? (float)atof(ride) / 50.0f : 0.0f;
      CVector fwd = car->GetMatrix().GetForward();
      car->SetMoveSpeed(
          CVector(fwd.x * rideSpeed, fwd.y * rideSpeed, car->m_vecMoveSpeed.z));
      car->SetTurnSpeed(CVector(0.0f, 0.0f, 0.0f));
    }
    // $GTASA_SCENE_MOVE "vx vy vz" (tools/bench): the camera and where it
    // looks moved at that many m/s of game time from applied (a fly-over),
    // the player with it so the world streams around it; the same path at
    // every frame rate
    CVector move(0.0f, 0.0f, 0.0f);
    if (getenv("GTASA_SCENE_RIDE") && car &&
        FindPlayerPed()->m_pMyVehicle == car)
      move = CVector(car->GetPosition().x - v[14], car->GetPosition().y - v[15],
                     0.0f);
    if (const char *moveText = getenv("GTASA_SCENE_MOVE")) {
      float mv[3] = {0, 0, 0};
      if (sscanf(moveText, "%f %f %f", &mv[0], &mv[1], &mv[2]) == 3) {
        float secs = (CTimer::m_snTimeInMilliseconds - appliedTime) / 1000.0f;
        move = CVector(mv[0], mv[1], mv[2]) * secs;
        FindPlayerPed()->Teleport(
            CVector(v[9], v[10], v[11]) + CVector(move.x, move.y, 0.0f), false);
      }
    }
    TheCamera.SetCamPositionForFixedMode(CVector(v[0], v[1], v[2]) + move,
                                         CVector(0.0f, 0.0f, 0.0f));
    TheCamera.TakeControlNoEntity(CVector(v[3], v[4], v[5]) + move,
                                  CCamera::TRANS_JUMP_CUT, 1);
    static int frames = -1;
    if (frames < 0) {
      const char *f = getenv("GTASA_SCENE_FRAMES");
      frames = f ? atoi(f) : 200;
    }
    static int settle = -1;
    if (settle < 0) {
      const char *f = getenv("GTASA_SCENE_SETTLE_MS");
      settle = f ? atoi(f) : 15000;
    }
    static int saveWait = 0;
    if (readyAt >= 0 && (int)CTimer::m_FrameCounter > readyAt &&
        saveWait >= 0 && getenv("GTASA_SAVE_SLOT")) {
      // a save can only be made off a mission (the savehouses' rule: one made
      // in one crashes the game that loads it): the new game's mission scripts
      // are ended as their TERMINATE_THIS_SCRIPT does, their mission cleaned up
      // and the on-a-mission flag cleared, and the game saved 20 frames later
      bool ended = false;
      for (CRunningScript *script = CTheScripts::pActiveScripts, *next; script;
           script = next) {
        next = script->pNext;
        if (script->ThisMustBeTheOnlyMissionRunning) {
          script->RemoveScriptFromList(&CTheScripts::pActiveScripts);
          script->AddScriptToList(&CTheScripts::pIdleScripts);
          script->ShutdownThisScript();
          ended = true;
        }
      }
      if (ended || CTheScripts::IsPlayerOnAMission()) {
        CTheScripts::MissionCleanUp.Process();
        CTheScripts::bAlreadyRunningAMissionScript = FALSE;
        if (CTheScripts::OnAMissionFlag)
          *(Int32 *)&CTheScripts::ScriptSpace[CTheScripts::OnAMissionFlag] = 0;
        fprintf(stderr, "scene: the mission ended for the save\n");
        saveWait = 0;
      } else
        saveWait++;
    }
    if (saveWait == 20) {
      saveWait = -1;
      // $GTASA_SAVE_STATE (#5854): more in the save than a new game has, for
      // tools/save-roundtrip.py's reference saves: "garage" the scene's car
      // stored in the first safehouse's garage, "gangs" gang strengths in every
      // zone info, "tags" Grove Street's tags sprayed, "stats" some stats, the
      // score and a weapon
      if (const char *state = getenv("GTASA_SAVE_STATE")) {
        if (strstr(state, "garage"))
          for (int i = 0; i < CPools::GetVehiclePool().GetSize(); i++)
            if (CVehicle *car = CPools::GetVehiclePool().GetSlot(i)) {
              CGarages::aCarsInSafeHouse[0][0].StoreCar(car);
              break;
            }
        if (strstr(state, "gangs"))
          for (int i = 0; i < CTheZones::TotalNumberOfZoneInfos; i++)
            CTheZones::ZoneInfoArray[i].aGangStrengths[i % 10] =
                (UInt8)(10 + i % 50);
        if (strstr(state, "tags")) {
          CRect grove(2300.0f, -1800.0f, 2600.0f, -1600.0f);
          CTagManager::SetAlphaInArea(grove, 255);
        }
        if (strstr(state, "stats")) {
          CStats::SetStatValue(PEOPLE_KILLED_BY_PLAYER, 42.0f);
          CStats::IncrementStat(TOTAL_PROGRESS, 3.0f);
          CStats::RegisterMissionAttempted(3);
          CWorld::Players[0].Score = 123456;
          FindPlayerPed()->GiveWeapon(WEAPONTYPE_AK47, 300, false);
        }
        fprintf(stderr, "scene: save state %s\n", state);
      }
      int code = PcSaveHelper.SaveSlot((int8)atoi(getenv("GTASA_SAVE_SLOT")));
      const char *ready = getenv("GTASA_SCENE_READY");
      FILE *file = ready ? fopen(ready, "w") : NULL;
      if (file) {
        fprintf(file, "saved %d\n", code);
        fclose(file);
      }
      fprintf(stderr, "scene: saved in slot %s: %d\n",
              getenv("GTASA_SAVE_SLOT"), code);
    }
    static uint32 rateStart;
    static float fps;
    if (applied >= 0 &&
        (int)CTimer::m_FrameCounter - applied == frames - frames / 2)
      rateStart = SceneTicks();
    if (applied >= 0 && (int)CTimer::m_FrameCounter - applied == frames) {
      float ms = (float)(SceneTicks() - rateStart);
      fps = ms > 0.0f ? (float)(frames / 2) * 1000.0f / ms : 0.0f;
    }
    if (applied >= 0 && readyAt < 0 &&
        (int)CTimer::m_FrameCounter - applied >= frames &&
        CTimer::m_snTimeInMilliseconds - appliedTime >= (uint32)settle) {
      readyAt = (int)CTimer::m_FrameCounter;
      const char *ready = getenv("GTASA_SCENE_READY");
      FILE *file = ready ? fopen(ready, "w") : NULL;
      if (file) {
        fprintf(file, "ready %d %.2f\n", (int)CTimer::m_FrameCounter, fps);
        fclose(file);
      }
      fprintf(stderr, "scene: %.2f fps over frames %d-%d after applied\n", fps,
              frames - frames / 2, frames);
      if (getenv("GTASA_SCENE_SHOT")) // Windows runs: the frame as D3D9
                                      // presented it (GetFrontBufferData)
        fprintf(stderr, "scene: shot %d\n",
                (int)RwGrabScreen(Scene.camera,
                                  (RwChar *)getenv("GTASA_SCENE_SHOT")));
      fprintf(stderr,
              "scene: ready at frame %d, area %d, player %.1f %.1f %.1f, "
              "camera %.1f %.1f %.1f\n",
              (int)CTimer::m_FrameCounter, (int)CGame::currArea,
              FindPlayerCoors().x, FindPlayerCoors().y, FindPlayerCoors().z,
              TheCamera.GetPosition().x, TheCamera.GetPosition().y,
              TheCamera.GetPosition().z);
    }
    // $GTASA_SCENE_SHOT_AT (tools/bench.py shots): that many frames after
    // ready, the last frame drawn (RwGrabScreen: the back buffer, read through
    // the camera raster in the frame's order, so the same frame in every
    // build) into $GTASA_SCENE_SHOT_PATH, and "shot done" in the ready file 30
    // frames later
    // $GTASA_SCENE_MOUNT "enter leave": that many frames after ready, the
    // player told to get on the scene's car (TASK_ENTER_CAR_AS_DRIVER) and
    // then off it (TASK_LEAVE_ANY_CAR)
    if (const char *mount = getenv("GTASA_SCENE_MOUNT")) {
      int enterAt = -1, leaveAt = -1;
      sscanf(mount, "%d %d", &enterAt, &leaveAt);
      int at = readyAt >= 0 ? (int)CTimer::m_FrameCounter - readyAt : -1;
      if (car && at >= 0 && (at == enterAt || at == leaveAt)) {
        static CRunningScript task;
        static UInt8 taskCode[24];
        UInt16 op = at == enterAt ? COMMAND_TASK_ENTER_CAR_AS_DRIVER
                                  : COMMAND_TASK_LEAVE_ANY_CAR;
        Int32 args[3] = {CPools::GetPedRef(FindPlayerPed()),
                         CPools::GetVehicleRef(car), -2};
        int nargs = at == enterAt ? 3 : 1;
        task.Init();
        strcpy(task.ScriptName, "scenemt");
        memcpy(&taskCode[0], &op, 2);
        for (int a = 0; a < nargs; a++) {
          taskCode[2 + a * 5] = ARGLIST_VALUE;
          memcpy(&taskCode[3 + a * 5], &args[a], 4);
        }
        task.BaseAddressOfThisScript = task.PCPointer = taskCode;
        task.ProcessOneCommand();
        fprintf(stderr, "scene: %s at %d\n", at == enterAt ? "enter" : "leave",
                at);
      }
    }
    // $GTASA_SCENE_SHOT_EVERY / $GTASA_SCENE_SHOT_COUNT: COUNT frames from
    // SHOT_AT, EVERY frames apart, into SHOT_PATH as a printf pattern (%03d)
    if (const char *shotAt = getenv("GTASA_SCENE_SHOT_AT")) {
      int at = readyAt >= 0 ? (int)CTimer::m_FrameCounter - readyAt : -1;
      int every = getenv("GTASA_SCENE_SHOT_EVERY")
                      ? atoi(getenv("GTASA_SCENE_SHOT_EVERY"))
                      : 1;
      int count = getenv("GTASA_SCENE_SHOT_COUNT")
                      ? atoi(getenv("GTASA_SCENE_SHOT_COUNT"))
                      : 1;
      int first = atoi(shotAt), last = first + every * (count - 1);
      if (getenv("GTASA_SCENE_SHOT_COUNT") && at >= first && at <= last &&
          (at - first) % every == 0) {
        char path[512];
        snprintf(path, sizeof(path), getenv("GTASA_SCENE_SHOT_PATH"),
                 (at - first) / every);
        RwGrabScreen(Scene.camera, (RwChar *)path);
      }
      if (!getenv("GTASA_SCENE_SHOT_COUNT") && at == first &&
          getenv("GTASA_SCENE_SHOT_PATH"))
        RwGrabScreen(Scene.camera, (RwChar *)getenv("GTASA_SCENE_SHOT_PATH"));
      if (at == last + 30) {
        const char *ready = getenv("GTASA_SCENE_READY");
        FILE *file = ready ? fopen(ready, "w") : NULL;
        if (file) {
          fprintf(file, "shot done %d\n", (int)CTimer::m_FrameCounter);
          fclose(file);
        }
      }
    }
    // $GTASA_SCENE_BENCH (tools/bench): from ready, a line a frame for
    // $GTASA_SCENE_BENCH_FRAMES frames (default 2000), or $GTASA_SCENE_BENCH_MS
    // ms of game time, into that file: the frame's wall time and its phases
    // (Main.cpp's Idle stamps of the last frame), the main thread's CPU time,
    // its waits on the render queue and the CD stream, and the commands queued;
    // then "bench done" in $GTASA_SCENE_READY
#if defined(PLATFORM_LINUX) || defined(_WIN32)
    // $GTASA_SCENE_BENCH_STAGES (bench.py run --stages): the render stages
    // timed from the start (CPerfOverlay's, the overlay off), each line's
    // after an "S": each stage's main thread ms in the frame, the render
    // queue's thread's ms and the GPU's since the last line (the GPU's of the
    // frames it timed since, and their count), and the frame's draws
    static const bool benchStages = getenv("GTASA_SCENE_BENCH_STAGES") != NULL;
    if (benchStages)
      CPerfOverlay::SetStagesWanted(true);
    if (const char *benchPath = getenv("GTASA_SCENE_BENCH")) {
#if defined(PLATFORM_LINUX)
      extern unsigned long long portRateQueueWait, portRateCdWait,
          portRateCdBytes;
      extern unsigned portRateCdReads;
#else
      // the Windows exes: PC's CdStream has no wait counters (0), and the
      // render queue's (RWMBR's renderers) are window_win32.cpp's. D3D9's
      // device calls a frame follow the render queue's 64 commands
      // (d3d9device.c's gBenchD3D9, $GTASA_SCENE_D3D9_COUNT)
      extern unsigned long long portRateQueueWait;
      static unsigned long long portRateCdWait, portRateCdBytes;
      static unsigned portRateCdReads;
      static unsigned long long lastD3D9[64];
#endif
      extern unsigned long long gBenchStamp[8];
      extern unsigned long long gBenchCommands[64];
      static FILE *bench = NULL;
      static int benchLeft = -1, benchMs;
      static uint32 benchStartMs;
      static unsigned long long lastStart, lastStamp1, lastCpu, lastQueue,
          lastCd, lastCdBytes, lastCommands[64];
      static PortRendererStats lastStages;
      static unsigned lastCdReads;
      if (readyAt >= 0 && benchLeft == -1) {
        const char *f = getenv("GTASA_SCENE_BENCH_FRAMES");
        const char *m = getenv("GTASA_SCENE_BENCH_MS");
        benchLeft = f ? atoi(f) : m ? 1000000000 : 2000;
        benchMs = m ? atoi(m) : 0;
        benchStartMs = CTimer::m_snTimeInMilliseconds;
        bench = fopen(benchPath, "w");
#if defined(_WIN32)
        if (getenv("GTASA_SCENE_D3D9_COUNT"))
          BenchD3D9Check();
#endif
        if (bench)
          fprintf(bench, "# frame wall_ms timer_ms process_ms audio_ms "
                         "prerender_ms scene_ms other_ms present_ms loop_ms "
                         "cpu_ms queuewait_ms cdwait_ms cdreads cdkb "
                         "vehicles peds commands[64]%s\n",
                  benchStages ? " S cpu_ms[14] rt_ms[14] gpu_ms[14] "
                                "gpu_frames draws[14]"
                              : "");
      }
#if defined(_WIN32)
      BenchD3D9Rehook();
#endif
#if defined(PLATFORM_LINUX)
      struct timespec cpuNow;
      clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpuNow);
      unsigned long long cpu = cpuNow.tv_sec * 1000000000ull + cpuNow.tv_nsec;
#else
      // the main thread's CPU time: its TSC cycles (QueryThreadCycleTime),
      // in ns by the TSC's rate against QueryPerformanceCounter's since the
      // first frame here (GetThreadTimes only moves at the clock's tick)
      extern unsigned long long RQ_Nanoseconds();
      static unsigned long long tscStart, nsStart;
      ULONG64 cycles = 0;
      QueryThreadCycleTime(GetCurrentThread(), &cycles);
      unsigned long long tscNow = __rdtsc(), nsNow = RQ_Nanoseconds();
      if (!tscStart)
        tscStart = tscNow, nsStart = nsNow;
      double tscPerNs = nsNow > nsStart + 1000000
                            ? (double)(tscNow - tscStart) / (nsNow - nsStart)
                            : 2.8;
      unsigned long long cpu = (unsigned long long)(cycles / tscPerNs);
#endif
      unsigned long long *t = gBenchStamp;
      PortRendererStats nowStages;
      if (benchStages)
        PortRendererGetStats(&nowStages);
      if (bench && benchLeft > 0 && lastStart) {
        // the last frame: stamps 0 and 1 kept from its hook (this frame's
        // have replaced them), 2 to 7 still its own; its length to this
        // frame's stamp 0 (the main loop's limit and messages after 7)
        unsigned long long s0 = lastStart, s1 = lastStamp1;
        fprintf(bench,
                "%d %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f "
                "%.3f %u %.0f %d %d",
                (int)CTimer::m_FrameCounter - 1, (t[0] - s0) / 1e6,
                (s1 - s0) / 1e6, (t[2] - s1) / 1e6, (t[3] - t[2]) / 1e6,
                (t[4] - t[3]) / 1e6, (t[5] - t[4]) / 1e6, (t[6] - t[5]) / 1e6,
                (t[7] - t[6]) / 1e6, (t[0] - t[7]) / 1e6, (cpu - lastCpu) / 1e6,
                (portRateQueueWait - lastQueue) / 1e6,
                (portRateCdWait - lastCd) / 1e6, portRateCdReads - lastCdReads,
                (portRateCdBytes - lastCdBytes) / 1024.0,
                (int)(CCarCtrl::NumRandomCars + CCarCtrl::NumParkedCars),
                (int)CPopulation::ms_nTotalPeds);
        for (int i = 0; i < 64; i++)
          fprintf(bench, " %llu", gBenchCommands[i] - lastCommands[i]);
#if defined(_WIN32)
        for (int i = 0; i < 64; i++)
          fprintf(bench, " %llu", gBenchD3D9[i] - lastD3D9[i]);
#endif
        if (benchStages) {
          float cpuMs[PORT_NUM_STAGES];
          uint32 draws[PORT_NUM_STAGES];
          CPerfOverlay::GetLastFrameStages(cpuMs, draws);
          fprintf(bench, " S");
          for (int i = 0; i < PORT_NUM_STAGES; i++)
            fprintf(bench, " %.3f", cpuMs[i]);
          for (int i = 0; i < PORT_NUM_STAGES; i++)
            fprintf(bench, " %.3f",
                    (nowStages.renderStageNs[i] - lastStages.renderStageNs[i]) /
                        1e6);
          for (int i = 0; i < PORT_NUM_STAGES; i++)
            fprintf(bench, " %.3f",
                    (nowStages.gpuStageNs[i] - lastStages.gpuStageNs[i]) / 1e6);
          fprintf(bench, " %u",
                  nowStages.gpuStageFrames - lastStages.gpuStageFrames);
          for (int i = 0; i < PORT_NUM_STAGES; i++)
            fprintf(bench, " %u", (unsigned)draws[i]);
        }
        fprintf(bench, "\n");
        if (--benchLeft == 0 ||
            (benchMs > 0 && CTimer::m_snTimeInMilliseconds - benchStartMs >=
                                (uint32)benchMs)) {
          benchLeft = 0;
          fclose(bench);
          bench = NULL;
          const char *ready = getenv("GTASA_SCENE_READY");
          FILE *file = ready ? fopen(ready, "w") : NULL;
          if (file) {
            fprintf(file, "bench done %d\n", (int)CTimer::m_FrameCounter);
            fclose(file);
          }
        }
      }
      if (benchStages)
        lastStages = nowStages;
      lastStart = t[0];
      lastStamp1 = t[1];
      lastCpu = cpu;
      lastQueue = portRateQueueWait;
      lastCd = portRateCdWait;
      lastCdReads = portRateCdReads;
      lastCdBytes = portRateCdBytes;
      memcpy(lastCommands, gBenchCommands, sizeof(lastCommands));
#if defined(_WIN32)
      memcpy(lastD3D9, gBenchD3D9, sizeof(lastD3D9));
#endif
    }
#endif
    // $GTASA_SCENE_MODES "WxH,WxH,...": resolution changes in play after ready,
    // each as the menu's resolution entry makes it (Frontend_PC.cpp:
    // m_PrefsResolution, CSettings__SetCurrentVideoMode,
    // CPostEffects::DoScreenModeDependentInitializations; the first full-screen
    // 32-bit mode of that size), $GTASA_SCENE_MODE_FRAMES (default 300) frames
    // apart. 120 frames after each, "mode <n> WxH camera WxH" in
    // $GTASA_SCENE_READY and the frame (RwGrabScreen) in $GTASA_SCENE_SHOT with
    // "-WxH" before its extension
    static int modeStep = 0, modeAt = -1;
    const char *modes = getenv("GTASA_SCENE_MODES");
    if (modes && readyAt >= 0) {
      int gap = getenv("GTASA_SCENE_MODE_FRAMES")
                    ? atoi(getenv("GTASA_SCENE_MODE_FRAMES"))
                    : 300;
      if (modeAt < 0)
        modeAt = readyAt;
      const char *entry = modes;
      for (int i = 0; i < modeStep && entry; i++)
        entry = strchr(entry, ',') ? strchr(entry, ',') + 1 : NULL;
      int w = 0, h = 0;
      if (entry && sscanf(entry, "%dx%d", &w, &h) == 2) {
        int since = (int)CTimer::m_FrameCounter - modeAt;
        if (since == gap) {
          RwVideoMode vm;
          int found = -1;
          for (int i = 0; i < RwEngineGetNumVideoModes() && found < 0; i++) {
            RwEngineGetVideoModeInfo(&vm, i);
            if (vm.width == w && vm.height == h && vm.depth == 32 &&
                (vm.flags & rwVIDEOMODEEXCLUSIVE))
              found = i;
          }
          fprintf(stderr, "scene: mode %dx%d is %d\n", w, h, found);
          if (found >= 0) {
            FrontEndMenuManager.m_PrefsResolution =
                FrontEndMenuManager.m_PrefsResolutionDisp = found;
            CSettings__SetCurrentVideoMode(found);
            CPostEffects::DoScreenModeDependentInitializations();
          }
        } else if (since == gap + 120) {
          RwRaster *raster = RwCameraGetRaster(Scene.camera);
          char line[128];
          sprintf(line, "mode %d %dx%d camera %dx%d", modeStep, w, h,
                  (int)RwRasterGetWidth(raster),
                  (int)RwRasterGetHeight(raster));
          fprintf(stderr, "scene: %s\n", line);
          const char *ready = getenv("GTASA_SCENE_READY");
          FILE *file = ready ? fopen(ready, "w") : NULL;
          if (file) {
            fprintf(file, "%s\n", line);
            fclose(file);
          }
          if (const char *shot = getenv("GTASA_SCENE_SHOT")) {
            char path[260];
            strncpy(path, shot, sizeof(path) - 16);
            path[sizeof(path) - 16] = '\0';
            char *dot = strrchr(path, '.');
            char ext[16];
            strcpy(ext, dot ? dot : "");
            sprintf(dot ? dot : path + strlen(path), "-%dx%d%s", w, h, ext);
            RwGrabScreen(Scene.camera, path);
          }
          modeStep++;
          modeAt = (int)CTimer::m_FrameCounter;
        }
      }
    }
  } while (0);
}

void CGame::GenerateTempPedAtStartOfNetworkGame() {}

bool MoveMem(void **ppMem) {
  void *pNewMem;

  if (*ppMem) {
    gNumMemMoved++;
    pNewMem = CMemoryMgr::MoveMemory(*ppMem);
    if (pNewMem != *ppMem) {
      *ppMem = pNewMem;
      return true;
    }
  }
  return false;
}

bool MoveColModelMemory(CColModel &colModel, bool bQuit) {
  CCollisionData *pColData = colModel.GetCollisionData();

  if (pColData == nullptr)
    return false;

  if (colModel.m_useSingleAlloc) {
    CCollisionData *pNewColData =
        static_cast<CCollisionData *>(CMemoryMgr::MoveMemory(pColData));
    if (pNewColData != pColData) {
      s_native offset = reinterpret_cast<uint8 *>(pNewColData) -
                        reinterpret_cast<uint8 *>(pColData);
      colModel.m_pColData = pNewColData;

      if (pNewColData->m_pSphereArray)
        pNewColData->m_pSphereArray = reinterpret_cast<CColSphere *>(
            reinterpret_cast<uint8 *>(pNewColData->m_pSphereArray) + offset);
      if (pNewColData->m_pBoxArray)
        pNewColData->m_pBoxArray = reinterpret_cast<CColBox *>(
            reinterpret_cast<uint8 *>(pNewColData->m_pBoxArray) + offset);
      if (pNewColData->m_pLineArray)
        pNewColData->m_pLineArray = reinterpret_cast<CColLine *>(
            reinterpret_cast<uint8 *>(pNewColData->m_pLineArray) + offset);
      if (pNewColData->m_pTriCompressedVectorArray)
        pNewColData->m_pTriCompressedVectorArray =
            reinterpret_cast<CollisionVector *>(
                reinterpret_cast<uint8 *>(
                    pNewColData->m_pTriCompressedVectorArray) +
                offset);
      if (pNewColData->m_pTriangleArray)
        pNewColData->m_pTriangleArray = reinterpret_cast<CColTriangle *>(
            reinterpret_cast<uint8 *>(pNewColData->m_pTriangleArray) + offset);

      if (pNewColData->m_pTrianglePlaneArray) {
        CLink<CCollisionData *> *pLink = pNewColData->GetLinkPtr();
        pLink->item = pNewColData;
      }
      pColData = pNewColData;
      if (bQuit)
        return true;
    }
  } else {
    if (MoveMem(reinterpret_cast<void **>(&pColData->m_pSphereArray)) && bQuit)
      return true;
    if (MoveMem(reinterpret_cast<void **>(&pColData->m_pLineArray)) && bQuit)
      return true;
    if (MoveMem(reinterpret_cast<void **>(&pColData->m_pBoxArray)) && bQuit)
      return true;
    if (MoveMem(reinterpret_cast<void **>(
            &pColData->m_pTriCompressedVectorArray)) &&
        bQuit)
      return true;
    if (MoveMem(reinterpret_cast<void **>(&pColData->m_pTriangleArray)) &&
        bQuit)
      return true;
  }

  if (MoveMem(reinterpret_cast<void **>(&pColData->m_pTrianglePlaneArray)) &&
      bQuit)
    return true;

  return false;
}

RpGeometry *MoveGeometryMemory(RpGeometry *pGeom) {
  RpGeometry *pNewGeom =
      static_cast<RpGeometry *>(CMemoryMgr::MoveMemory(pGeom));
  s_native offset;

  if (pNewGeom != pGeom) {
    offset = (s_native)pNewGeom - (s_native)pGeom;

    if (pNewGeom->triangles)
      pNewGeom->triangles = reinterpret_cast<RpTriangle *>(
          ((s_native)pNewGeom->triangles + offset));
    if (pNewGeom->preLitLum)
      pNewGeom->preLitLum =
          reinterpret_cast<RwRGBA *>(((s_native)pNewGeom->preLitLum + offset));
    if (pNewGeom->texCoords[0])
      pNewGeom->texCoords[0] = reinterpret_cast<RwTexCoords *>(
          ((s_native)pNewGeom->texCoords[0] + offset));
    if (pNewGeom->texCoords[1])
      pNewGeom->texCoords[1] = reinterpret_cast<RwTexCoords *>(
          ((s_native)pNewGeom->texCoords[1] + offset));
    pNewGeom->morphTarget->parentGeom = pNewGeom;
    return pNewGeom;
  }
  return nullptr;
}

bool TidyUpModelInfo2(CEntity *pEntity, bool bQuit) {
  CAtomicModelInfo *pModelInfo =
      CModelInfo::GetModelInfo(pEntity->GetModelIndex())
          ->AsAtomicModelInfoPtr();
  if (pModelInfo == nullptr)
    return false;

  RpAtomic *pLodAtomic;
  RpAtomic *pAtomic = pEntity->GetRwAtomic();
  if (pModelInfo->GetNumRefs() > 1)
    return false;

  pLodAtomic = pModelInfo->GetAtomic();
  RpGeometry *pGeom = MoveGeometryMemory(pLodAtomic->geometry);
  if (pGeom) {
    if (pAtomic->geometry == pLodAtomic->geometry)
      pAtomic->geometry = pGeom;
    pLodAtomic->geometry = pGeom;
    if (bQuit)
      return true;
  }
  return false;
}

void CGame::DrasticTidyUpMemory(bool bWait) {
  D3DPoolsReleaseTextures(GAME_TIDY_UP_NUM_TEXTURES);
  D3DPoolsReleaseIndexBuffers(GAME_TIDY_UP_NUM_INDEX_BUFFERS);
}

void CGame::TidyUpMemory(bool bMoveTextures, bool bWait) {
  if (FindPlayerPed(0) && bWait) {
    D3DPoolsReleaseTextures(GAME_TIDY_UP_NUM_TEXTURES);
    D3DPoolsReleaseIndexBuffers(GAME_TIDY_UP_NUM_INDEX_BUFFERS);
  }
}

bool CGame::CanSeeOutSideFromCurrArea() { return currArea == AREA_MAIN_MAP; }

bool CGame::CanSeeWaterFromCurrArea() {
  return currArea == AREA_MAIN_MAP || currArea == AREA_STRIP_CLUB;
}

bool CGame::Shutdown() {
  // not PC's: gtasamf's mods' on_game_end (on retail PC a hook here)
  gtasamf_embed_game_end();
  g_breakMan.Exit();
  g_interiorMan.Exit();
  g_procObjMan.Exit();
  g_waterCreatureMan.Exit();

  D3DPoolsSetEnabled(0);
  ShutdownStencilShadows();

  CPlantMgr::Shutdown();
  CGrassRenderer::Shutdown();

  CRopes::Shutdown();
  CVehicleRecording::ShutDown();

  CReplay::FinishPlayback();
  CReplay::EmptyReplayBuffer();

  CTrain::Shutdown();

  CBirds::Shutdown();

  CSpecialFX::Shutdown();
  CGarages::Shutdown();

  CStuntJumpManager::Shutdown();
  CMovingThings::Shutdown();

  CWeapon::ShutdownWeapons();
  CPedType::Shutdown();

  for (Int32 C = 0; C < WORLD_MAX_PLAYERS; C++) {
    if (CWorld::Players[C].pPed) {
      CWorld::Remove(CWorld::Players[C].pPed);
      delete CWorld::Players[C].pPed;
      CWorld::Players[C].pPed = nullptr;
    }
    CWorld::Players[C].Clear();
  }

  CRenderer::Shutdown();
  CWorld::ShutDown();

  CEntryExitManager::Shutdown();

  g_fx.Exit();

  g_boneNodeMan.Exit();
  g_ikChainMan.Exit();

  g_realTimeShadowMan.Exit();
  CShadowMap::Shutdown(); // #6025: Shadow Quality High's

  CModelInfo::ShutDown();
  CAnimManager::Shutdown();
  CCutsceneMgr::Shutdown();
  CVehicleModelInfo::DeleteVehicleColourTextures();
  CVehicleModelInfo::ShutdownEnvironmentMaps();
  CRadar::Shutdown();
  CStreaming::Shutdown();
  CTxdStore::GameShutdown();

  CCollision::Shutdown();

  CWaterLevel::Shutdown();

  CClouds::Shutdown();
  CShadows::Shutdown();
  CCoronas::Shutdown();
  CSkidmarks::Shutdown();
  CWeaponEffects::Shutdown();
  CTimeCycle::Shutdown();
  CCover::CleanUpForShutdown();

  CPedGroups::CleanUpForShutDown();
  CTaskSequences::CleanUpForShutdown();

  CInformGroupEventQueue::Flush();
  CInformFriendsEventQueue::Flush();

  CPools::ShutDown();

  CCarFXRenderer::Shutdown();

  CCustomBuildingRenderer::Shutdown();

  CVehicleModelInfo::ShutdownLightTexture();

  CVehicle::Shutdown();

  CCarFXRenderer::Shutdown();

  CCustomCarPlateMgr::Shutdown();
  CCustomRoadsignMgr::Shutdown();

  CHud::ReInitialise();

  CTxdStore::RemoveTxdSlot(gameTxdSlot);

  CTxdStore::RemoveTxdSlot(CTxdStore::FindTxdSlot("particle"));

  CTaskSimpleFight::Shutdown();
  CTaskSimpleClimb::Shutdown();
  CPedAttractor::Shutdown();
  CTheScripts::Shutdown();

  CMBlur::MotionBlurClose();
  CdStreamRemoveImages();
  D3DPoolsClear();

  return true;
}
