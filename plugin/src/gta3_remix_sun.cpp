// gta3_remix_sun.asi - drives RTX Remix sun and sky light from the GTA III 1.1 timecycle.
//
// Sun: Remix converts the game's directional light into a distant light with
// radiance = game diffuse colour * rtx.lightConversionDistantLightFixedIntensity, so
// its colour and direction already follow the game. The plugin can scale it and,
// optionally, fade it out as the sun (CTimeCycle::m_VectorToSun.z) sets.
//
// Sky: GTA III draws its sky gradient in screen space, so the Remix sky probe stays
// nearly black and rtx.skyBrightness changes nothing (measured 12.12). The plugin adds
// a uniform dome light whose radiance is the timecycle ambient colour * DomeScale *
// sun intensity. A distant light of radiance R gives irradiance pi*R, a uniform dome
// of radiance L gives pi*L, so this keeps the raster ambient:directional ratio.
//
// Own sun (SunLight=1, with rtx.ignoreGameDirectionalLights = True in rtx.conf): GTA III
// gives every object extra directional lights for nearby point lights (traffic lights,
// brake lights, street lamps); Remix turns each one into a distant light over the whole
// world, so the scene flashes red/green/yellow (video v2-current, 12.12). The plugin then
// creates the only distant light itself, exactly as Remix converted the game one:
// direction = -VectorToSun (the RW light points away from the sun), 2 degree disc,
// radiance = timecycle directional colour * SunScale (* fade).
//
// Trails (CMBlur::BlurOn, 1.1 EN 0x5FDB84, default on): the game's motion-blur pass blends
// the previous frame with a tint over the screen; under Remix this gives the teal intro and
// ghosting. Trails=0 forces it off every frame, Trails=-1 leaves the menu setting alone.
//
// Colour filter (FilterScale): CCamera::RenderMotionBlur calls CMBlur::MotionBlurRender
// (1.1 EN 0x50AE50, single call site 0x46F958, cdecl, 7 args) with a tint (teal in the rainy
// intro, red in the newspaper scene) whose alpha is the `blur` argument. It is drawn even with
// Trails off. Under the dark path-traced night it covers the picture, so the plugin scales
// `blur` by FilterScale (1 = untouched, 0 = no filter).
//
// Effect passes ([Passes] section): RenderEffects (1.1 EN 0x48E150) is a run of 15 plain calls
// (re3 order: CGlass, CWaterCannons, CSpecialFX, CShadows::RenderStaticShadows,
// CShadows::RenderStoredShadows, CSkidmarks, CAntennas, CRubbish, CCoronas, CParticle,
// CPacManPickups, CWeaponEffects, CPointLights::RenderFogEffect, CMovingThings,
// CRenderer::RenderFirstPersonVehicle). Shadows draw blob shadows and fake light pools
// (headlights, lamps) as alpha quads, the fog effect draws sprites around lamps; under Remix they
// become big translucent planes. NoX=1 replaces that call with a NOP (only if it still reaches
// the expected function).
//
// All Remix calls happen on the game thread: the single call to CTimeCycle::Update in
// CGame::Process (0x48CAA2) is redirected to a hook (reads the timecycle, updates
// options and the dome), and the bridge Present callback draws the dome every frame.
// Needs exposeRemixApi = True in .trex\bridge.conf.

#define WIN32_LEAN_AND_MEAN
#include <remixapi/bridge_remix_api.h>

#include <intrin.h>

#include <algorithm>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <cstdlib>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

// --- GTA III 1.1 EN addresses (plugin-sdk plugin_III, second column) ---------
constexpr uintptr_t kVersionProbe = 0x5C2130;   // == 0x53E58955 on 1.1 EN
constexpr uintptr_t kCallSite     = 0x48CAA2;   // call CTimeCycle::Update in CGame::Process
constexpr uintptr_t kUpdate       = 0x4AC030;   // CTimeCycle::Update
constexpr uintptr_t kBlurCallSite = 0x46F958;   // call CMBlur::MotionBlurRender in CCamera::RenderMotionBlur
constexpr uintptr_t kBlurRender   = 0x50AE50;   // CMBlur::MotionBlurRender

template <class T> inline T& at(uintptr_t a) { return *reinterpret_cast<T*>(a); }

struct Vec3 { float x, y, z; };
inline Vec3*  VectorToSun()        { return reinterpret_cast<Vec3*>(0x665548); }  // [16]
inline int&   CurrentStoredValue() { return at<int>(0x940734); }
// Timecycle directional and ambient colours. rel010 (release test, new game, 04:34): the game's directional blue read
// 1.5e6 for a minute and the sun turned the whole frame blue, so the plugin reads them once per frame through
// readTimecycle(), which keeps the last good value for anything not finite or outside 0..4.
inline float& RawDirR() { return at<float>(0x8F2A8C); }
inline float& RawDirG() { return at<float>(0x94074C); }
inline float& RawDirB() { return at<float>(0x943164); }
inline float& RawAmbR() { return at<float>(0x8F2A68); }
inline float& RawAmbG() { return at<float>(0x941604); }
inline float& RawAmbB() { return at<float>(0x943178); }
float g_tc[6] = {0.5f, 0.5f, 0.5f, 0.2f, 0.2f, 0.2f};  // dir rgb, amb rgb: last good values
inline float DirR() { return g_tc[0]; }
inline float DirG() { return g_tc[1]; }
inline float DirB() { return g_tc[2]; }
inline float AmbR() { return g_tc[3]; }
inline float AmbG() { return g_tc[4]; }
inline float AmbB() { return g_tc[5]; }
inline int&   SkyTopR() { return at<int>(0x940578); }
inline int&   SkyTopG() { return at<int>(0x94322C); }
inline int&   SkyTopB() { return at<int>(0x8F2A6C); }
inline int&   SkyBotR() { return at<int>(0x941688); }
inline int&   SkyBotG() { return at<int>(0x8F2C84); }
inline int&   SkyBotB() { return at<int>(0x8F6414); }
inline uint8_t& Hours()   { return at<uint8_t>(0x95CF5F); }
inline uint8_t& Minutes() { return at<uint8_t>(0x95CF80); }
inline float& Rain()          { return at<float>(0x8E2CB0); }
inline short& OldWeather()    { return at<short>(0x95CEA4); }
inline short& NewWeather()    { return at<short>(0x95CE28); }
inline float& WeatherInterp() { return at<float>(0x8F25D4); }
inline uint8_t& BlurOn()      { return at<uint8_t>(0x5FDB84); }  // CMBlur::BlurOn (.data, init 1, 20 code refs)

// --- settings (gta3_remix_sun.ini next to the asi) ---------------------------
struct Settings {
  int   control     = 0;      // 0 = log only, 1 = drive Remix (FixedIntensity + dome)
  int   sunLight    = 0;      // 1 = own distant light (needs rtx.ignoreGameDirectionalLights = True)
  int   trails      = -1;     // -1 = leave the game setting, 0 = force Trails off, 1 = force on
  float filterScale = 1.0f;   // scales the alpha of the game's colour filter overlay
  int   introFilter = 1;      // 0 = drop the fixed cutscene tints (types 3 green, 5/6 teal, 8/9 red/pink)
  int   skyRaster   = 1;      // 0 = skip the screen-space sky rects (CClouds::RenderBackground/RenderHorizon)
  float lodScale    = 0.0f;   // >0: CRenderer::ms_lodDistScale (1.1 EN 0x5F7054, menu "draw distance" 0.8..1.8)
  float farClip     = 0.0f;   // >0: CTimeCycle::m_fCurrentFarClip (1.1 EN 0x8F608C) raised to at least this
  float lodMax      = 0.0f;   // >0: vehicle/ped LOD, fade and component-cull distances multiplied by this after SetRenderWareCamera
  int   streamMB    = 0;      // >0: CStreaming::ms_memoryAvailable (1.1 EN 0x880F3C, game minimum 50 MB) raised to this
  int   fog         = 0;      // 1: volumetric fog density from the game's own (timecycle) far clip, before FarClip raises it
  float fogK        = 0.835f; // transmittance measurement distance (units) = FogK * game far clip + FogB
  float fogB        = -38.0f;
  int   matColor    = 0;      // 1: lit material colour (car paint, glass alpha) to Remix via D3DRS_TEXTUREFACTOR
  int   im2dLog     = 0;      // 1: log every game function that draws RwIm2D during RenderScene/RenderEffects
  int   carUntex    = 0;      // fix57: untextured vehicle materials get our white texture (Remix material by hash)
  int   frameStats  = 1;      // fix59: [Perf] FrameStats - frame time / plugin time lines every 10 s
  float hitchMs     = 50.0f;  // fix59: [Perf] HitchMs - a frame longer than this gets a line of its own (0 = off)
  int   envMapOff   = 0;      // 1: MatFX env-map meshes (car paint, glass) drawn by the plain MatFX renderer
  int   sprite3d    = 0;      // 1: CSprite buffer (particles, coronas, fire, rain) drawn as world-space Im3D quads
  float spritePull  = 0.5f;   // sprite quads moved this far towards the camera (screen size kept), game units
  int   corona3d    = 0;      // 1: also the unbuffered CSprite::RenderOneXLUSprite* draws (coronas: lamps, headlights)
  int   rasterPhase = 0;      // 1 (fix19): coronas, weapon effects, rain drawn as raster after the RT injection
  int   coronaLos   = 1;      // RasterPhase: hide a corona whose line from the camera hits buildings or vehicles
  float coronaLosPull = 0.6f; // the line ends this far short of the corona (its own lamp, car body front)
  int   depthPass   = 0;      // RasterPhase (fix20): re-draw the scene depth-only after the RT frame, so z-tested
                              // coronas (car lights, sirens) are hidden by bodies and peds as in the original
  int   deferStreaks = 0;     // RasterPhase (fix20): CWeather::RenderRainStreaks (Im3D lines) after the RT frame
  int   deferRefl   = 0;
  float emissiveDay = 0.0f;
  float carDensity = 1.0f, pedDensity = 1.0f;
  float genScale = 1.0f;     // fix31: [Traffic] GenerationScale - ped spawn/despawn distances x this
  float carGenScale = 1.0f;  // fix32: [Traffic] CarGenerationScale - car spawn/despawn, vehicle LOD/fade x this  // fix28: [Traffic] multipliers on the game's own density and caps
  float exposureBase = -1.5f;  // fix26: rtx.tonemap.exposureBias by day (as in rtx.conf)
  float wetRough = 0.0f;   // fix42: in rain all opaque surfaces get rtx.opaqueMaterial.roughnessScale 1 - this (0 = off)
  float wetDark = 0.0f;    // fix42: and albedoScale 1 - this (wet surfaces are darker)
  float moonScale = 0.0f;
  float moonVolumetric = 1.0f;
  int lightReuse = 1;
  int hashDestroy = 1;  // fix45: [Perf] HashDestroy - destroy a light only when its hash is gone  // fix44: [Perf] LightReuse - unchanged lights are not re-sent each frame  // fix43: the moon's share in the volumetric fog (v52: moonlit haze turned glossy cars white)  // fix42: moonlight - the game's night directional colour from the moon (0 = off)
  float nightExposure = 0.0f;  // fix26: added to it at night (0 = not managed)   // fix25: rtx.emissiveIntensity by day (night 1; 0 = not managed)
  int   streakTex   = 0;      // RainStreaks (fix22): draw the streaks with our own A8R8G8B8 streak texture
  int   abCycle     = 0;      // >0 (fix21 diagnosis): for the first AbUntil s of play, every AbCycle s step through
  int   abUntil     = 160;    // rain streaks off/on x depth pass off/on (state logged: "ab state")      // RasterPhase (fix20): CCoronas::RenderReflections (wet-road glints) after the RT frame
  int   skyPass     = 0;      // 1 (fix19): the game's sky rects, clouds, sun and moon as Remix sky (viewport MinZ 1)
  float skyBand     = 12.0f;  // SkyPass: elevation (deg) over which the background sphere blends bottom -> top
  float skyDist     = 100.0f; // SkyPass: sky geometry distance from the camera, game units
  float skyBrightness = 1.0f; // SkyPass: rtx.skyBrightness
  float fogSky      = 0.0f;   // >0 (Fog=2): rtx.fogColorScale so the fog colour = horizon sky radiance x FogSky
  float fogEndScale = 1.0f;   // Fog=2: FOGEND = timecycle far clip x FogEndScale (<1: thicker with distance)
  float fogStartMin = 0.0f;   // Fog=2: FOGSTART at least this fraction of FOGEND (rain timecycles start at -30)
  int   fill        = 0;      // 1: invisible wide distant light from the zenith (the original's flat world light)
  float fillScale   = 0.27f;  // fill radiance = FillScale * (timecycle ambient + directional colour)
  float fillAngle   = 120.0f; // angular diameter, degrees
  float fillVolumetric = 0.0f;  // fix37: fill light share in volumetric fog (0 = fog lit by the sun and lamps only)
  // fix37: rain as Remix GPU particles from a hidden emitter quad above the camera (0 = off)
  int   rainParticles = 0;
  float rainRate      = 9000.0f;  // particles per second at Rain = 1
  int   rainMax       = 36000;
  float rainHalf      = 25.0f;    // emitter half size, m
  float rainHeight    = 16.0f;    // emitter above the camera, m
  float rainAhead     = 12.0f;    // emitter centre ahead of the camera, m
  float rainWidth     = 0.012f;   // drop billboard, m
  float rainLength    = 0.45f;
  float rainAlpha     = 0.45f;
  float sunScale    = 1.0f;   // rtx.lightConversionDistantLightFixedIntensity
  int   sunFade     = 0;      // 1 = fade the sun out between SunFadeLo and SunFadeHi of sun.z
  float sunFadeLo   = -0.02f;
  float sunFadeHi   = 0.10f;
  int   dome        = 1;      // 1 = ambient dome light (Control=1), 2 = sky gradient dome (timecycle sky colours)
  float domeScale   = 1.0f;   // dome radiance = ambient * DomeScale * SunScale (Dome=1) or sky * DomeScale (Dome=2)
  float skyCurve    = 0.5f;   // Dome=2: colour = lerp(bottom, top, sin(elevation)^SkyCurve)
  float skyGround   = 0.5f;   // Dome=2: below the horizon = bottom colour * SkyGround
  char  domeTexture[MAX_PATH] = "gta3_remix_sky.dds";  // white texture, next to the asi
  // Test mode: AbPeriod>0 splits time into phases p = GetTickCount()/1000/AbPeriod % 4.
  // Bit 0 of p switches AbKey1 to AbOff1 (or, with no AbKey1, the dome off); bit 1 switches AbKey2 to AbOff2.
  int   abPeriod    = 0;
  char  abKey[2][64]   = {{}, {}};
  char  abOn[2][256]   = {{}, {}};
  char  abOff[2][256]  = {{}, {}};
  float minChange   = 0.02f;  // relative change needed before an update is sent
  int   logEveryMin = 10;     // log the timecycle every N game minutes
} g_cfg;
extern unsigned g_untexDraws[2];  // fix57, counted in tfApply

FILE*                g_log = nullptr;
char                 g_dir[MAX_PATH] = {};
wchar_t              g_domePath[MAX_PATH] = {};
uintptr_t            g_origUpdate = 0;
remixapi_Interface   g_remix = {};
bool                 g_remixReady = false;
int                  g_initTries = 0;
unsigned             g_frame = 0;
float                g_lastSun = -1.0f;
float                g_lastDome[3] = {-1.0f, -1.0f, -1.0f};
remixapi_LightHandle g_domeLight = nullptr;
int                  g_lastLogMinute = -1;
constexpr uint64_t   kDomeHash = 0x67A3D3C0FFEE0001ull;
constexpr uint64_t   kSunHash  = 0x67A3D3C0FFEE0002ull;
constexpr float      kSunDiameterDeg = 0.0349f * 57.29578f;  // = rtx.lightConversionDistantLightFixedAngle
remixapi_LightHandle g_sunLight = nullptr;
remixapi_LightHandle g_fillLight = nullptr;
float                g_fillRad[3] = {-1.0f, -1.0f, -1.0f};
unsigned             g_fillUpdates = 0;
float                g_lastSunRad[3] = {-1.0f, -1.0f, -1.0f};
Vec3                 g_lastSunDir = {0.0f, 0.0f, 0.0f};
unsigned             g_sunUpdates = 0;

void logf(const char* fmt, ...) {
  if (!g_log) return;
  SYSTEMTIME t; GetLocalTime(&t);
  fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
  fputc('\n', g_log);
  fflush(g_log);
}

// fix59 (owner 13.12 free4: "better, but more stutter - optimise the code, audit"): frame statistics. Each Present
// closes a frame: its time since the previous Present is the whole frame (game, plugin, bridge, Remix). Every 10 s
// one line: fps, 1% low, max, frames over 33/50/100 ms, and the plugin's own time per frame in total and by part
// (onFrame, the light pass, the draw hooks); a frame over HitchMs gets a line with what the plugin did in it, so a
// spike can be put on the plugin, on an option change (SetConfigVariable), or outside (streaming, Remix, driver).
enum ProfPart { kPfFrame, kPfLights, kPfLampScan, kPfDraw, kPfCount };
struct Prof {
  double   ms = 0.0;                        // ms per QPC tick, 0 until the first Present
  int64_t  last = 0, win = 0;
  float    dt[8192];
  unsigned n = 0, hitchLogs = 0, opts = 0, optsWin = 0, untexMark = 0;
  double   part[kPfCount] = {}, partWin[kPfCount] = {}, plugMaxWin = 0.0;
  const char* optKey = "";
} g_prof;
inline int64_t qpcNow() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
struct ProfScope {  // adds the scope's time to one part of the current frame
  ProfPart p; int64_t t0;
  explicit ProfScope(ProfPart pp) : p(pp), t0(g_prof.ms > 0.0 ? qpcNow() : 0) {}
  ~ProfScope() { if (t0) g_prof.part[p] += (qpcNow() - t0) * g_prof.ms; }
};

float iniFloat(const char* path, const char* key, float def) {
  char buf[64], defs[64];
  snprintf(defs, sizeof defs, "%g", def);
  GetPrivateProfileStringA("Sun", key, defs, buf, sizeof buf, path);
  return static_cast<float>(atof(buf));
}

void loadCarLights(const char* path);

void loadFirstPerson(const char* path);
void loadSettings() {
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\gta3_remix_sun.ini", g_dir);
  g_cfg.control     = GetPrivateProfileIntA("Sun", "Control", g_cfg.control, path);
  g_cfg.sunLight    = GetPrivateProfileIntA("Sun", "SunLight", g_cfg.sunLight, path);
  g_cfg.trails      = GetPrivateProfileIntA("Sun", "Trails", g_cfg.trails, path);
  g_cfg.filterScale = iniFloat(path, "FilterScale", g_cfg.filterScale);
  if (g_cfg.filterScale < 0.0f) g_cfg.filterScale = 0.0f;
  g_cfg.introFilter = GetPrivateProfileIntA("Sun", "IntroFilter", g_cfg.introFilter, path);
  g_cfg.skyRaster   = GetPrivateProfileIntA("Sun", "SkyRaster", g_cfg.skyRaster, path);
  logf("settings: SkyRaster=%d", g_cfg.skyRaster);
  g_cfg.lodScale    = iniFloat(path, "LodScale", g_cfg.lodScale);
  g_cfg.farClip     = iniFloat(path, "FarClip", g_cfg.farClip);
  g_cfg.lodMax      = iniFloat(path, "LodMax", g_cfg.lodMax);
  g_cfg.streamMB    = GetPrivateProfileIntA("Sun", "StreamMB", g_cfg.streamMB, path);
  logf("settings: LodMax=%g StreamMB=%d", g_cfg.lodMax, g_cfg.streamMB);
  g_cfg.fog         = GetPrivateProfileIntA("Sun", "Fog", g_cfg.fog, path);
  g_cfg.fogK        = iniFloat(path, "FogK", g_cfg.fogK);
  g_cfg.fogB        = iniFloat(path, "FogB", g_cfg.fogB);
  g_cfg.matColor    = GetPrivateProfileIntA("Sun", "MatColor", g_cfg.matColor, path);
  g_cfg.im2dLog     = GetPrivateProfileIntA("Sun", "Im2DLog", g_cfg.im2dLog, path);
  logf("settings: Fog=%d (K %g B %g) MatColor=%d Im2DLog=%d", g_cfg.fog, g_cfg.fogK, g_cfg.fogB, g_cfg.matColor,
       g_cfg.im2dLog);
  logf("settings: SunLight=%d Trails=%d (game BlurOn now %d) FilterScale=%g IntroFilter=%d LodScale=%g FarClip=%g",
       g_cfg.sunLight, g_cfg.trails, BlurOn(), g_cfg.filterScale, g_cfg.introFilter, g_cfg.lodScale, g_cfg.farClip);
  loadCarLights(path);
  g_cfg.sunScale    = iniFloat(path, "SunScale", g_cfg.sunScale);
  g_cfg.sunFade     = GetPrivateProfileIntA("Sun", "SunFade", g_cfg.sunFade, path);
  g_cfg.sunFadeLo   = iniFloat(path, "SunFadeLo", g_cfg.sunFadeLo);
  g_cfg.sunFadeHi   = iniFloat(path, "SunFadeHi", g_cfg.sunFadeHi);
  g_cfg.dome        = GetPrivateProfileIntA("Sun", "Dome", g_cfg.dome, path);
  g_cfg.envMapOff   = GetPrivateProfileIntA("Sun", "EnvMapOff", g_cfg.envMapOff, path);
  g_cfg.carUntex    = GetPrivateProfileIntA("Sun", "CarUntextured", g_cfg.carUntex, path);
  g_cfg.sprite3d    = GetPrivateProfileIntA("Sun", "Sprite3D", g_cfg.sprite3d, path);
  g_cfg.spritePull  = iniFloat(path, "SpritePull", g_cfg.spritePull);
  g_cfg.corona3d    = GetPrivateProfileIntA("Sun", "Corona3D", g_cfg.corona3d, path);
  g_cfg.fogSky      = iniFloat(path, "FogSky", g_cfg.fogSky);
  g_cfg.fogEndScale = iniFloat(path, "FogEndScale", g_cfg.fogEndScale);
  g_cfg.fogStartMin = iniFloat(path, "FogStartMin", g_cfg.fogStartMin);
  logf("settings: FogSky=%g FogEndScale=%g", g_cfg.fogSky, g_cfg.fogEndScale);
  logf("settings: Sprite3D=%d SpritePull=%g Corona3D=%d", g_cfg.sprite3d, g_cfg.spritePull, g_cfg.corona3d);
  g_cfg.rasterPhase = GetPrivateProfileIntA("Sun", "RasterPhase", g_cfg.rasterPhase, path);
  g_cfg.coronaLos   = GetPrivateProfileIntA("Sun", "CoronaLOS", g_cfg.coronaLos, path);
  g_cfg.coronaLosPull = iniFloat(path, "CoronaLOSPull", g_cfg.coronaLosPull);
  g_cfg.depthPass   = GetPrivateProfileIntA("Sun", "DepthPass", g_cfg.depthPass, path);
  g_cfg.deferStreaks = GetPrivateProfileIntA("Sun", "RainStreaks", g_cfg.deferStreaks, path);
  g_cfg.deferRefl   = GetPrivateProfileIntA("Sun", "CoronaReflections", g_cfg.deferRefl, path);
  g_cfg.streakTex   = GetPrivateProfileIntA("Sun", "StreakTex", g_cfg.streakTex, path);
  {
    char buf[32];
    GetPrivateProfileStringA("Traffic", "CarDensity", "1", buf, sizeof buf, path);
    g_cfg.carDensity = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Traffic", "PedDensity", "1", buf, sizeof buf, path);
    g_cfg.pedDensity = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Traffic", "GenerationScale", "1", buf, sizeof buf, path);
    g_cfg.genScale = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Traffic", "CarGenerationScale", "1", buf, sizeof buf, path);
    g_cfg.carGenScale = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Sun", "EmissiveDay", "0", buf, sizeof buf, path);
    g_cfg.emissiveDay = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Sun", "ExposureBias", "-1.5", buf, sizeof buf, path);
    g_cfg.exposureBase = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Sun", "NightExposure", "0", buf, sizeof buf, path);
    g_cfg.nightExposure = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Sun", "WetRough", "0", buf, sizeof buf, path);
    g_cfg.wetRough = static_cast<float>(atof(buf));
    GetPrivateProfileStringA("Sun", "WetDark", "0", buf, sizeof buf, path);
    g_cfg.wetDark = static_cast<float>(atof(buf));
    logf("settings: WetRough=%g WetDark=%g MoonVolumetric=%g LightReuse=%d", g_cfg.wetRough, g_cfg.wetDark,
         g_cfg.moonVolumetric, g_cfg.lightReuse);
    GetPrivateProfileStringA("Sun", "MoonScale", "0", buf, sizeof buf, path);
    g_cfg.moonScale = static_cast<float>(atof(buf));
    g_cfg.lightReuse = static_cast<int>(GetPrivateProfileIntA("Perf", "LightReuse", 1, path));
    g_cfg.hashDestroy = static_cast<int>(GetPrivateProfileIntA("Perf", "HashDestroy", 1, path));
    g_cfg.frameStats = static_cast<int>(GetPrivateProfileIntA("Perf", "FrameStats", 1, path));
    { char b[32]; GetPrivateProfileStringA("Perf", "HitchMs", "50", b, sizeof b, path); g_cfg.hitchMs = static_cast<float>(atof(b)); }
    logf("perf: LightReuse=%d HashDestroy=%d FrameStats=%d HitchMs=%g", g_cfg.lightReuse, g_cfg.hashDestroy,
         g_cfg.frameStats, g_cfg.hitchMs);
    GetPrivateProfileStringA("Sun", "MoonVolumetric", "1", buf, sizeof buf, path);
    g_cfg.moonVolumetric = static_cast<float>(atof(buf));
    logf("settings: MoonScale=%g", g_cfg.moonScale);
  }
  g_cfg.abCycle     = GetPrivateProfileIntA("Sun", "AbCycle", g_cfg.abCycle, path);
  g_cfg.abUntil     = GetPrivateProfileIntA("Sun", "AbUntil", g_cfg.abUntil, path);
  if (g_cfg.abCycle > 0) logf("settings: AbCycle=%d s until %d s (streaks x depth pass)", g_cfg.abCycle, g_cfg.abUntil);
  logf("settings: DepthPass=%d RainStreaks=%d CoronaReflections=%d", g_cfg.depthPass, g_cfg.deferStreaks,
       g_cfg.deferRefl);
  g_cfg.skyPass     = GetPrivateProfileIntA("Sun", "SkyPass", g_cfg.skyPass, path);
  g_cfg.skyBand     = iniFloat(path, "SkyBand", g_cfg.skyBand);
  g_cfg.skyDist     = iniFloat(path, "SkyDist", g_cfg.skyDist);
  g_cfg.skyBrightness = iniFloat(path, "SkyBrightness", g_cfg.skyBrightness);
  if (g_cfg.skyBand < 1.0f) g_cfg.skyBand = 1.0f;
  if (g_cfg.skyDist < 5.0f) g_cfg.skyDist = 5.0f;
  logf("settings: RasterPhase=%d CoronaLOS=%d (pull %g) SkyPass=%d SkyBand=%g SkyDist=%g SkyBrightness=%g",
       g_cfg.rasterPhase, g_cfg.coronaLos, g_cfg.coronaLosPull, g_cfg.skyPass, g_cfg.skyBand, g_cfg.skyDist,
       g_cfg.skyBrightness);
  g_cfg.fill        = GetPrivateProfileIntA("Sun", "Fill", g_cfg.fill, path);
  g_cfg.fillScale   = iniFloat(path, "FillScale", g_cfg.fillScale);
  g_cfg.fillAngle   = iniFloat(path, "FillAngle", g_cfg.fillAngle);
  g_cfg.fillVolumetric = iniFloat(path, "FillVolumetric", g_cfg.fillVolumetric);
  g_cfg.rainParticles = GetPrivateProfileIntA("Sun", "RainParticles", g_cfg.rainParticles, path);
  g_cfg.rainRate    = iniFloat(path, "RainRate", g_cfg.rainRate);
  g_cfg.rainMax     = GetPrivateProfileIntA("Sun", "RainMax", g_cfg.rainMax, path);
  g_cfg.rainHalf    = iniFloat(path, "RainHalf", g_cfg.rainHalf);
  g_cfg.rainHeight  = iniFloat(path, "RainHeight", g_cfg.rainHeight);
  g_cfg.rainAhead   = iniFloat(path, "RainAhead", g_cfg.rainAhead);
  g_cfg.rainWidth   = iniFloat(path, "RainWidth", g_cfg.rainWidth);
  g_cfg.rainLength  = iniFloat(path, "RainLength", g_cfg.rainLength);
  g_cfg.rainAlpha   = iniFloat(path, "RainAlpha", g_cfg.rainAlpha);
  logf("settings: FillVolumetric=%g RainParticles=%d rate %g max %d emitter %g m at +%g m, drop %gx%g alpha %g",
       g_cfg.fillVolumetric, g_cfg.rainParticles, g_cfg.rainRate, g_cfg.rainMax, g_cfg.rainHalf, g_cfg.rainHeight,
       g_cfg.rainWidth, g_cfg.rainLength, g_cfg.rainAlpha);
  logf("settings: EnvMapOff=%d Fill=%d FillScale=%g FillAngle=%g", g_cfg.envMapOff, g_cfg.fill, g_cfg.fillScale,
       g_cfg.fillAngle);
  g_cfg.domeScale   = iniFloat(path, "DomeScale", g_cfg.domeScale);
  g_cfg.skyCurve    = iniFloat(path, "SkyCurve", g_cfg.skyCurve);
  g_cfg.skyGround   = iniFloat(path, "SkyGround", g_cfg.skyGround);
  GetPrivateProfileStringA("Sun", "DomeTexture", g_cfg.domeTexture, g_cfg.domeTexture, MAX_PATH, path);
  g_cfg.abPeriod    = GetPrivateProfileIntA("Sun", "AbPeriod", g_cfg.abPeriod, path);
  for (int i = 0; i < 2; ++i) {
    char k[16];
    snprintf(k, sizeof k, "AbKey%d", i + 1); GetPrivateProfileStringA("Sun", k, "", g_cfg.abKey[i], 64, path);
    snprintf(k, sizeof k, "AbOn%d", i + 1);  GetPrivateProfileStringA("Sun", k, "", g_cfg.abOn[i], 256, path);
    snprintf(k, sizeof k, "AbOff%d", i + 1); GetPrivateProfileStringA("Sun", k, "", g_cfg.abOff[i], 256, path);
    if (g_cfg.abKey[i][0]) logf("ab key %d: %s on='%s' off='%s'", i + 1, g_cfg.abKey[i], g_cfg.abOn[i], g_cfg.abOff[i]);
  }
  g_cfg.minChange   = iniFloat(path, "MinChange", g_cfg.minChange);
  g_cfg.logEveryMin = GetPrivateProfileIntA("Sun", "LogEveryMin", g_cfg.logEveryMin, path);
  if (g_cfg.sunFadeHi <= g_cfg.sunFadeLo) g_cfg.sunFadeHi = g_cfg.sunFadeLo + 0.01f;
  if (g_cfg.logEveryMin <= 0) g_cfg.logEveryMin = 10;
  char tex[MAX_PATH];
  snprintf(tex, sizeof tex, "%s\\%s", g_dir, g_cfg.domeTexture);
  MultiByteToWideChar(CP_ACP, 0, tex, -1, g_domePath, MAX_PATH);
  const bool texOk = GetFileAttributesA(tex) != INVALID_FILE_ATTRIBUTES;
  logf("settings: Control=%d SunScale=%g SunFade=%d (%g..%g) Dome=%d DomeScale=%g DomeTexture=%s%s "
       "AbPeriod=%d MinChange=%g LogEveryMin=%d",
       g_cfg.control, g_cfg.sunScale, g_cfg.sunFade, g_cfg.sunFadeLo, g_cfg.sunFadeHi, g_cfg.dome,
       g_cfg.domeScale, tex, texOk ? "" : " (MISSING - dome disabled)", g_cfg.abPeriod, g_cfg.minChange,
       g_cfg.logEveryMin);
  if (!texOk && g_cfg.dome == 1) g_cfg.dome = 0;
  loadFirstPerson(path);
  if (g_cfg.dome == 2) logf("sky dome: DomeScale=%g SkyCurve=%g SkyGround=%g", g_cfg.domeScale, g_cfg.skyCurve,
                            g_cfg.skyGround);
}

inline float lum(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline bool changed(float last, float now, float rel) {
  return last < 0.0f || std::fabs(now - last) > rel * (std::fabs(last) > 1e-3f ? std::fabs(last) : 1e-3f);
}

int  g_abPhase = -1;
bool g_abDomeOn = true;

void updateDynLights();

// fix37 (owner: rain via Remix particles): a hidden quad above and ahead of the camera is a Remix particle emitter
// (InstanceInfoParticleSystemEXT through the bridge); drops fall under gravity with drag (~9 m/s), stand upright
// along their velocity and die on the first hit with the scene. Spawn rate follows CWeather::Rain. The material is an
// alpha-blended near-white streak (gta3_remix_rain.dds next to the asi), lit by the path tracer like everything else.
// GTA units are metres; Remix takes them as its centimetres (sceneScale 1), so particle values below are in metres.
remixapi_MaterialHandle g_rainMat  = nullptr;
remixapi_MeshHandle     g_rainMesh = nullptr;
bool                    g_rainFailed = false;
unsigned                g_rainPartLogs = 0;
wchar_t                 g_rainTex[MAX_PATH] = {};

bool createRain() {
  char tex[MAX_PATH];
  snprintf(tex, sizeof tex, "%s\\gta3_remix_rain.dds", g_dir);
  if (GetFileAttributesA(tex) == INVALID_FILE_ATTRIBUTES) { logf("rain: %s missing - rain particles off", tex); return false; }
  MultiByteToWideChar(CP_ACP, 0, tex, -1, g_rainTex, MAX_PATH);
  remixapi_MaterialInfoOpaqueEXT op = {};
  op.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
  op.albedoConstant = {0.8f, 0.85f, 0.9f};
  op.opacityConstant = 1.0f;
  op.roughnessConstant = 0.15f;
  op.metallicConstant = 0.0f;
  op.useDrawCallAlphaState = 0;
  op.blendType_hasvalue = 1;
  op.blendType_value = 0;      // alpha
  op.alphaTestType = 7;        // always
  remixapi_MaterialInfo mi = {};
  mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
  mi.pNext = &op;
  mi.hash = 0x67A3D3C0FFEE4001ull;
  mi.albedoTexture = g_rainTex;
  mi.emissiveIntensity = 0.0f;
  mi.filterMode = 1;
  mi.wrapModeU = mi.wrapModeV = 1;  // texture edges are transparent: the wrap mode does not matter
  remixapi_ErrorCode r = g_remix.CreateMaterial(&mi, &g_rainMat);
  if (r != REMIXAPI_ERROR_CODE_SUCCESS) { logf("rain: CreateMaterial error %d", static_cast<int>(r)); return false; }
  const float h = g_cfg.rainHalf;
  remixapi_HardcodedVertex v[4] = {};
  const float xy[4][2] = {{-h, -h}, {h, -h}, {h, h}, {-h, h}};
  for (int i = 0; i < 4; ++i) {
    v[i].position[0] = xy[i][0]; v[i].position[1] = xy[i][1]; v[i].position[2] = 0.0f;
    v[i].normal[2] = -1.0f;
    v[i].texcoord[0] = xy[i][0] > 0 ? 1.0f : 0.0f; v[i].texcoord[1] = xy[i][1] > 0 ? 1.0f : 0.0f;
    v[i].color = 0xFFFFFFFFu;
  }
  const uint32_t idx[6] = {0, 2, 1, 0, 3, 2};  // clockwise seen from below: the face points down
  remixapi_MeshInfoSurfaceTriangles tri = {};
  tri.vertices_values = v; tri.vertices_count = 4;
  tri.indices_values = idx; tri.indices_count = 6;
  tri.material = g_rainMat;
  remixapi_MeshInfo mesh = {};
  mesh.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
  mesh.hash = 0x67A3D3C0FFEE4002ull;
  mesh.surfaces_values = &tri; mesh.surfaces_count = 1;
  r = g_remix.CreateMesh(&mesh, &g_rainMesh);
  if (r != REMIXAPI_ERROR_CODE_SUCCESS) { logf("rain: CreateMesh error %d", static_cast<int>(r)); return false; }
  logf("rain: emitter created (%ls)", g_rainTex);
  return true;
}

void drawRain() {
  if (!g_cfg.rainParticles || g_rainFailed) return;
  const float rain = Rain();
  if (!(rain > 0.02f) || rain > 2.0f) return;
  if (!g_rainMesh) {
    if (!g_remix.CreateMaterial || !g_remix.CreateMesh || !g_remix.DrawInstance || !createRain()) { g_rainFailed = true; return; }
  }
  const float q = std::round(rain * 10.0f) / 10.0f;  // keep the system description stable between frames
  const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
  const Vec3 fwd = at<Vec3>(0x6FACF8 + 0x14);
  const float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
  const float ax = fl > 1e-3f ? fwd.x / fl : 0.0f, ay = fl > 1e-3f ? fwd.y / fl : 0.0f;
  float colLo[4] = {0.75f, 0.8f, 0.85f, g_cfg.rainAlpha * 0.6f};
  float colHi[4] = {0.9f, 0.93f, 0.96f, g_cfg.rainAlpha};
  remixapi_Float4D cMin = {colLo[0], colLo[1], colLo[2], colLo[3]}, cMax = {colHi[0], colHi[1], colHi[2], colHi[3]};
  remixapi_Float2D sMin = {g_cfg.rainWidth * 0.8f, g_cfg.rainLength * 0.7f}, sMax = {g_cfg.rainWidth, g_cfg.rainLength};
  remixapi_Float3D vMax = {-1.0f, -1.0f, -1.0f};
  float rot0 = 0.0f;
  remixapi_InstanceInfoParticleSystemEXT ps = {};
  ps.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT;
  ps.maxNumParticles = static_cast<uint32_t>(g_cfg.rainMax);
  ps.alignParticlesToVelocity = 1;
  ps.enableCollisionDetection = 1;
  ps.hideEmitter = 1;
  ps.minColor = {&cMin, 1}; ps.maxColor = {&cMax, 1};
  ps.minRotationSpeed = {&rot0, 1}; ps.maxRotationSpeed = {&rot0, 1};
  ps.minSize = {&sMin, 1}; ps.maxSize = {&sMax, 1};
  ps.maxVelocity = {&vMax, 1};
  ps.minTimeToLive = 3.0f; ps.maxTimeToLive = 4.0f;
  ps.initialVelocityFromNormal = 6.0f;
  ps.gravityForce = -9.8f;
  ps.dragCoefficient = 1.1f;           // terminal speed 9.8 / 1.1 = 8.9 m/s
  ps.spawnRatePerSecond = g_cfg.rainRate * q;
  ps.collisionThickness = 0.3f;
  ps.collisionRestitution = 0.0f;
  ps.billboardType = 1;                // upright, turned to the camera
  ps.collisionMode = 2;                // kill
  remixapi_InstanceInfo inst = {};
  inst.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
  inst.pNext = &ps;
  inst.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER | REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING;
  inst.mesh = g_rainMesh;
  inst.transform = {{{1, 0, 0, cam.x + ax * g_cfg.rainAhead},
                     {0, 1, 0, cam.y + ay * g_cfg.rainAhead},
                     {0, 0, 1, cam.z + g_cfg.rainHeight}}};
  inst.doubleSided = 1;
  const remixapi_ErrorCode r = g_remix.DrawInstance(&inst);
  if (g_rainPartLogs < 6 && (r != REMIXAPI_ERROR_CODE_SUCCESS || (g_frame % 600) == 0)) {
    ++g_rainPartLogs;
    logf("rain: draw %d, rain %.2f -> %g /s at (%.0f %.0f %.0f)", static_cast<int>(r), rain, ps.spawnRatePerSecond,
         cam.x, cam.y, cam.z);
  }
}

void profPresent() {
  if (!g_cfg.frameStats) return;
  const int64_t now = qpcNow();
  if (g_prof.ms == 0.0) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    g_prof.ms = 1000.0 / static_cast<double>(f.QuadPart);
    g_prof.last = g_prof.win = now;
    return;
  }
  const float dt = static_cast<float>((now - g_prof.last) * g_prof.ms);
  g_prof.last = now;
  if (g_prof.n < 8192) g_prof.dt[g_prof.n++] = dt;
  double plug = 0.0;
  for (int i = 0; i < kPfCount; ++i) { plug += g_prof.part[i]; g_prof.partWin[i] += g_prof.part[i]; }
  g_prof.plugMaxWin = (std::max)(g_prof.plugMaxWin, plug);
  const unsigned untex = g_untexDraws[0] + g_untexDraws[1];
  if (g_cfg.hitchMs > 0.0f && dt > g_cfg.hitchMs && g_frame > 300 && g_prof.hitchLogs < 500) {
    ++g_prof.hitchLogs;
    const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
    logf("hitch %.0f ms, frame %u: plugin %.2f ms (frame %.2f lights %.2f scan %.2f draws %.2f), options set %u%s%s, "
         "untextured draws %u, cam (%.0f %.0f %.0f)", dt, g_frame, plug, g_prof.part[kPfFrame], g_prof.part[kPfLights],
         g_prof.part[kPfLampScan], g_prof.part[kPfDraw], g_prof.opts, g_prof.opts ? " last " : "", g_prof.opts ? g_prof.optKey : "",
         untex - g_prof.untexMark, cam.x, cam.y, cam.z);
  }
  g_prof.untexMark = untex;
  g_prof.optsWin += g_prof.opts; g_prof.opts = 0;
  for (double& v : g_prof.part) v = 0.0;
  const double win = (now - g_prof.win) * g_prof.ms;
  if (win < 10000.0 || g_prof.n == 0) return;
  float* d = g_prof.dt; const unsigned n = g_prof.n;
  double sum = 0.0; unsigned o33 = 0, o50 = 0, o100 = 0; float mx = 0.0f;
  for (unsigned i = 0; i < n; ++i) { sum += d[i]; mx = (std::max)(mx, d[i]); o33 += d[i] > 33.4f; o50 += d[i] > 50.0f; o100 += d[i] > 100.0f; }
  const unsigned k = n / 100;  // 1% low = the mean of the slowest 1% of frames, as fps
  std::nth_element(d, d + (n - 1 - k), d + n);
  double slow = 0.0; for (unsigned i = n - 1 - k; i < n; ++i) slow += d[i];
  logf("frames: %u in %.1f s, %.1f fps, 1%% low %.1f fps, max %.0f ms, over 33 ms %u, 50 ms %u, 100 ms %u | plugin "
       "%.3f ms/frame (frame %.3f lights %.3f scan %.3f draws %.3f), max %.2f; options set %u", n, win / 1000.0,
       n * 1000.0 / sum, 1000.0 * (k + 1) / slow, mx, o33, o50, o100,
       (g_prof.partWin[0] + g_prof.partWin[1] + g_prof.partWin[2] + g_prof.partWin[3]) / n, g_prof.partWin[kPfFrame] / n,
       g_prof.partWin[kPfLights] / n, g_prof.partWin[kPfLampScan] / n, g_prof.partWin[kPfDraw] / n, g_prof.plugMaxWin,
       g_prof.optsWin);
  g_prof.n = 0; g_prof.win = now; g_prof.optsWin = 0; g_prof.plugMaxWin = 0.0;
  for (double& v : g_prof.partWin) v = 0.0;
}

void __cdecl onPresent() {
  profPresent();
  ProfScope ps(kPfLights);
  updateDynLights();
  if (g_cfg.abPeriod > 0) {
    const int phase = static_cast<int>((GetTickCount() / 1000u / static_cast<unsigned>(g_cfg.abPeriod)) % 4u);
    if (phase != g_abPhase) {
      g_abPhase = phase;
      for (int i = 0; i < 2; ++i) {
        const bool off = (phase >> i) & 1;
        if (g_cfg.abKey[i][0]) g_remix.SetConfigVariable(g_cfg.abKey[i], off ? g_cfg.abOff[i] : g_cfg.abOn[i]);
        else if (i == 0) g_abDomeOn = !off;
      }
      logf("ab: phase %d", phase);
    }
  }
  if (g_domeLight && g_abDomeOn) g_remix.DrawLightInstance(g_domeLight);
  if (g_sunLight) g_remix.DrawLightInstance(g_sunLight);
  if (g_fillLight) g_remix.DrawLightInstance(g_fillLight);
  drawRain();
}

void tryInitRemix() {
  if (g_remixReady || g_initTries >= 30 || (g_frame % 60) != 1) return;
  ++g_initTries;
  if (!GetModuleHandleA("d3d9.dll")) { logf("remix init %d: d3d9.dll not loaded", g_initTries); return; }
  const remixapi_ErrorCode r = remixapi::bridge_initRemixApi(&g_remix);
  if (r != REMIXAPI_ERROR_CODE_SUCCESS || !g_remix.SetConfigVariable || !g_remix.CreateLight) {
    logf("remix init %d: error %d", g_initTries, static_cast<int>(r));
    return;
  }
  g_remixReady = true;
  const remixapi_ErrorCode cb = remixapi::bridge_setRemixApiCallbacks(nullptr, nullptr, &onPresent);
  logf("remix init %d: ok, present callback %d", g_initTries, static_cast<int>(cb));
}

void setOption(const char* key, float v) {
  char val[32];
  snprintf(val, sizeof val, "%.4f", v);
  const remixapi_ErrorCode r = g_remix.SetConfigVariable(key, val);
  ++g_prof.opts; g_prof.optKey = key;
  if (r != REMIXAPI_ERROR_CODE_SUCCESS) logf("SetConfigVariable %s=%s -> error %d", key, val, static_cast<int>(r));
}

void updateDome(float r, float g, float b) {
  remixapi_LightInfoDomeEXT dome = {};
  dome.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT;
  dome.transform.matrix[0][0] = dome.transform.matrix[1][1] = dome.transform.matrix[2][2] = 1.0f;
  dome.colorTexture = g_domePath;
  remixapi_LightInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  info.pNext = &dome;
  info.hash = kDomeHash;
  info.radiance = {r, g, b};
  if (g_domeLight) g_remix.DestroyLight(g_domeLight);
  g_domeLight = nullptr;
  remixapi_LightHandle h = nullptr;
  const remixapi_ErrorCode e = g_remix.CreateLight(&info, &h);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { logf("CreateLight dome -> error %d", static_cast<int>(e)); return; }
  g_domeLight = h;
}

// --- Dome=2: sky gradient dome --------------------------------------------------------------------
// GTA III draws its sky gradient in screen space, so Remix sees no sky: misses are black (no skylight,
// black daytime sky). The plugin writes the timecycle sky colours (top at the zenith, bottom at the
// horizon) into a small lat-long texture and uses it as the Remix dome light: it is both the visible
// sky and the sky light. Remix maps it with theta = acos(dir.z) (z up, row 0 = zenith), like the game.
// The texture is linear RGBA8 normalised to its brightest texel, the radiance carries the level.
// Each update gets a new file name (the asset loader may cache by path); old files are deleted.
int      g_skyTop[3] = {-1, -1, -1}, g_skyBot[3] = {-1, -1, -1};
unsigned g_skySeq = 0;
DWORD    g_skyTick = 0;
char     g_skyDir[MAX_PATH] = {};

bool writeSkyDds(const char* file, const int top[3], const int bot[3], float& level) {
  constexpr int W = 8, H = 64;
  float lin[H][3];
  float m = 1e-4f;
  for (int r = 0; r < H; ++r) {
    const float theta = (r + 0.5f) / H * 3.14159265f;
    const float elev = 1.5707963f - theta;
    for (int c = 0; c < 3; ++c) {
      float v;
      if (elev >= 0.0f) {
        const float s = std::pow(std::sin(elev), g_cfg.skyCurve);
        v = bot[c] + (top[c] - bot[c]) * s;
      } else {
        v = bot[c] * g_cfg.skyGround;
      }
      lin[r][c] = std::pow(clampf(v / 255.0f, 0.0f, 1.0f), 2.2f);
      m = (std::max)(m, lin[r][c]);
    }
  }
  uint8_t px[H][W][4];
  for (int r = 0; r < H; ++r)
    for (int x = 0; x < W; ++x) {
      for (int c = 0; c < 3; ++c) px[r][x][c] = static_cast<uint8_t>(clampf(lin[r][c] / m, 0.0f, 1.0f) * 255.0f + 0.5f);
      px[r][x][3] = 255;
    }
  uint32_t hdr[37] = {};
  hdr[0] = 0x20534444;            // "DDS "
  hdr[1] = 124;                   // header size
  hdr[2] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x8;  // caps, height, width, pixelformat, pitch
  hdr[3] = H;
  hdr[4] = W;
  hdr[5] = W * 4;                 // pitch
  hdr[19] = 32;                   // pixel format size
  hdr[20] = 0x4;                  // DDPF_FOURCC
  hdr[21] = 0x30315844;           // "DX10"
  hdr[27] = 0x1000;               // DDSCAPS_TEXTURE
  hdr[32] = 28;                   // DXGI_FORMAT_R8G8B8A8_UNORM
  hdr[33] = 3;                    // D3D10_RESOURCE_DIMENSION_TEXTURE2D
  hdr[35] = 1;                    // array size
  FILE* f = fopen(file, "wb");
  if (!f) return false;
  const bool ok = fwrite(hdr, sizeof hdr, 1, f) == 1 && fwrite(px, sizeof px, 1, f) == 1;
  fclose(f);
  level = m;
  return ok;
}

void updateSkyDome() {
  const int top[3] = {SkyTopR(), SkyTopG(), SkyTopB()};
  const int bot[3] = {SkyBotR(), SkyBotG(), SkyBotB()};
  int diff = 0;
  for (int i = 0; i < 3; ++i) diff = (std::max)(diff, (std::max)(std::abs(top[i] - g_skyTop[i]), std::abs(bot[i] - g_skyBot[i])));
  const DWORD now = GetTickCount();
  if (g_skyTop[0] >= 0 && (diff < 3 || now - g_skyTick < 2000)) return;
  if (!g_skyDir[0]) {
    snprintf(g_skyDir, sizeof g_skyDir, "%s\\gta3_remix_sky", g_dir);
    CreateDirectoryA(g_skyDir, nullptr);
    for (unsigned i = 0; i < 10000; ++i) {  // files of earlier runs (written by this plugin only)
      char old[MAX_PATH];
      snprintf(old, sizeof old, "%s\\sky_%04u.dds", g_skyDir, i);
      if (!DeleteFileA(old) && i > 64) break;
    }
  }
  char file[MAX_PATH];
  snprintf(file, sizeof file, "%s\\sky_%04u.dds", g_skyDir, g_skySeq % 10000);
  float level = 0.0f;
  if (!writeSkyDds(file, top, bot, level)) {
    logf("sky dome: cannot write %s", file);
    g_skyTick = now;
    return;
  }
  MultiByteToWideChar(CP_ACP, 0, file, -1, g_domePath, MAX_PATH);
  const float rad = level * g_cfg.domeScale;
  updateDome(rad, rad, rad);
  if (g_cfg.fog == 2 && g_cfg.fogSky > 0.0f) {
    // fix15 (v23, owner: fog should grow stronger with distance): Remix blends to the D3D fog colour taken as
    // linear radiance (colour/255 x rtx.fogColorScale), the visible horizon is DomeScale x linear(sky bottom).
    // Scale picked on the brightest channel so far objects fade into the horizon, as in the original.
    int c = 0;
    for (int i = 1; i < 3; ++i) if (bot[i] > bot[c]) c = i;
    const float v = (std::max)(bot[c], 1) / 255.0f;
    const float lin = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    const float k = g_cfg.fogSky * g_cfg.domeScale * lin / v;
    setOption("rtx.fogColorScale", k);
    if (g_skySeq < 3 || g_skySeq % 50 == 0) logf("fog colour scale %.4f (sky bottom %d)", k, bot[c]);
  }
  if (g_skySeq < 3 || g_skySeq % 50 == 0)
    logf("sky dome #%u: top (%d %d %d) bottom (%d %d %d) level %.4f radiance %.4f handle %p", g_skySeq, top[0], top[1],
         top[2], bot[0], bot[1], bot[2], level, rad, g_domeLight);
  if (g_skySeq >= 8) {
    char old[MAX_PATH];
    snprintf(old, sizeof old, "%s\\sky_%04u.dds", g_skyDir, (g_skySeq - 8) % 10000);
    DeleteFileA(old);
  }
  ++g_skySeq;
  g_skyTick = now;
  for (int i = 0; i < 3; ++i) { g_skyTop[i] = top[i]; g_skyBot[i] = bot[i]; }
}

// fix19 SkyPass: no dome light, the game's own sky is the Remix sky (matte + probe) at rtx.skyBrightness; the fog
// colour follows the horizon (sky bottom) the same way as with the Dome=2 gradient.
int      g_skyPassBot = -1;
unsigned g_skyPassLogs = 0;
void updateSkyPassFog() {
  if (g_skyPassBot < 0) setOption("rtx.skyBrightness", g_cfg.skyBrightness);
  if (g_cfg.fog != 2 || g_cfg.fogSky <= 0.0f) { g_skyPassBot = 0; return; }
  const int bot[3] = {SkyBotR(), SkyBotG(), SkyBotB()};
  int c = 0;
  for (int i = 1; i < 3; ++i) if (bot[i] > bot[c]) c = i;
  if (g_skyPassBot >= 0 && std::abs(bot[c] - g_skyPassBot) < 3) return;
  g_skyPassBot = bot[c];
  const float v = (std::max)(bot[c], 1) / 255.0f;
  const float lin = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
  const float k = g_cfg.fogSky * g_cfg.skyBrightness * lin / v;
  setOption("rtx.fogColorScale", k);
  if (g_skyPassLogs < 3 || g_skyPassLogs % 50 == 0) logf("sky pass: fog colour scale %.4f (sky bottom %d)", k, bot[c]);
  ++g_skyPassLogs;
}

bool g_moonOn = false;  // fix43: the distant light is the moon now
void updateSun(const Vec3& dir, const float rad[3]) {
  remixapi_LightInfoDistantEXT d = {};
  d.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT;
  d.direction = {dir.x, dir.y, dir.z};
  d.angularDiameterDegrees = kSunDiameterDeg;
  d.volumetricRadianceScale = g_moonOn ? g_cfg.moonVolumetric : 1.0f;
  remixapi_LightInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  info.pNext = &d;
  info.hash = kSunHash;
  info.radiance = {rad[0], rad[1], rad[2]};
  if (g_sunLight) g_remix.DestroyLight(g_sunLight);
  g_sunLight = nullptr;
  remixapi_LightHandle h = nullptr;
  const remixapi_ErrorCode e = g_remix.CreateLight(&info, &h);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { logf("CreateLight sun -> error %d", static_cast<int>(e)); return; }
  g_sunLight = h;
  if (g_sunUpdates++ == 0)
    logf("sun created: dir (%.3f %.3f %.3f) radiance (%.3f %.3f %.3f) diameter %.2f deg, handle %p",
         dir.x, dir.y, dir.z, rad[0], rad[1], rad[2], kSunDiameterDeg, h);
}

// Fill (v21 vs the original, 12.12): GTA III lights its world with prelight baked into the vertices plus a flat
// ambient and directional light without shadows, so unlit night streets and interiors are as readable as lit ones.
// Remix drops the baked light; with only the sky dome (night sky 40/255 -> radiance ~0.03) and lamp spheres, unlit
// places came out 2.5-8x darker than the original (mean luma, same frames). The fill is an invisible distant light
// straight down with a wide disc (soft, shadows only under big overhangs); the visible sky stays as it is.
void updateFill() {
  if (!g_cfg.fill) return;
  const float k = g_cfg.fillScale;
  const float rad[3] = {k * (AmbR() + DirR()), k * (AmbG() + DirG()), k * (AmbB() + DirB())};
  float d = 0.0f;
  for (int i = 0; i < 3; ++i) d = (std::max)(d, std::fabs(rad[i] - g_fillRad[i]) / (std::max)(rad[i], 1e-3f));
  if (g_fillLight && d < g_cfg.minChange) return;
  remixapi_LightInfoDistantEXT dl = {};
  dl.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT;
  dl.direction = {0.0f, 0.0f, -1.0f};
  dl.angularDiameterDegrees = g_cfg.fillAngle;
  dl.volumetricRadianceScale = g_cfg.fillVolumetric;
  remixapi_LightInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  info.pNext = &dl;
  info.hash = 0x67A3D3C0FFEE3001ull;
  info.radiance = {rad[0], rad[1], rad[2]};
  if (g_fillLight) g_remix.DestroyLight(g_fillLight);
  g_fillLight = nullptr;
  remixapi_LightHandle h = nullptr;
  const remixapi_ErrorCode e = g_remix.CreateLight(&info, &h);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { logf("CreateLight fill -> error %d", static_cast<int>(e)); return; }
  g_fillLight = h;
  for (int i = 0; i < 3; ++i) g_fillRad[i] = rad[i];
  if (g_fillUpdates++ < 3 || g_fillUpdates % 50 == 0)
    logf("fill #%u: radiance (%.3f %.3f %.3f) diameter %.0f deg", g_fillUpdates, rad[0], rad[1], rad[2], g_cfg.fillAngle);
}

// --- car lights: CShadows::StoreCarLightShadow calls -> Remix spot lights -----------------------
// The game asks for a light pool per car each frame (front: headlight pool, rear: red tail pool).
// With NoStoredShadows the pools are not drawn, so the plugin turns each request into lights at
// the car: two spots at the front, one dim red at the back. Car matrix: CPlaceable at veh+4
// (right +0x04, forward +0x14, up +0x24, pos +0x34).
struct CarLightCfg {
  int   enabled   = 0;
  float headRad   = 20.0f;   // radiance of one headlight (scaled by the normalized game colour)
  float headRadius = 0.1f;
  float headCone  = 35.0f;   // degrees
  float headSoft  = 0.3f;
  float headFocus = 1.0f;
  float tilt      = 0.12f;   // aim down: dir = normalize(forward - up * tilt)
  float front     = 2.1f;    // metres ahead of the car origin
  float side      = 0.6f;    // metres left/right
  float height    = 0.0f;
  float rearRad   = 2.0f;
  float rear      = 2.2f;
  float tailRad   = 0.0f;    // fix46: tail lights of every lit car (CarPool), red radiance; 0 = off
  float tailCone  = 60.0f;
  int   cyclePeriod = 0;     // >0: multiply both radiances by 1, 10, 100 in turn every N seconds
  int   holdMs    = 250;     // keep a car's lights this long after its last request (the game skips frames)
  // fix19 (owner v27: headlight light weak and not on every car): HeadSource=1 puts each headlight spot at the
  // headlight corona the game registers in CAutomobile::PreRender (ids car+0xE / car+0xF, model light position),
  // for every car whose headlights are on; the old way placed two spots at fixed offsets from the car origin
  // wherever StoreCarLightShadow was called (only cars near the camera, inside long vehicles).
  int   headSource = 0;
  float headAhead  = 0.15f;  // HeadSource=1: spot this far ahead of the corona (out of the lamp glass)
  // fix19 (owner: light from lamps should be directional): AddLight call sites of the 2dfx lamps become spots aimed
  // down with this cone (0 = sphere as before)
  float lampCone   = 0.0f;
  float lampSoft   = 0.3f;
  float lampDrop   = 0.0f;
  float lampGain   = 1.0f;   // lamp (2dfx) light radiance x this   // move the lamp spot this far down, out of the lamp head mesh
  uintptr_t lampSite[8] = {};
  int   lampSiteN  = 0;
  // CPointLights::AddLight (1.1 EN 0x510980, 23 call sites, cdecl 13 dwords): the game's own point lights
  // near the camera (street lamps at night, fires, explosions, muzzle flashes, siren lights). Only
  // type 0 (LIGHT_POINT) with a positive colour becomes a Remix sphere light; directional (1), darken (2)
  // and fog-only (3, 4) are skipped. radiance = colour * PointRadiance * (range / PointRefRange)^2.
  int   points    = 0;
  float ptRad     = 200.0f;
  float ptRadius  = 0.2f;
  float ptRef     = 10.0f;
  float ptMaxRange = 40.0f;
  int   ptFadeMs  = 300;      // fade lights in/out over this time instead of popping
  uintptr_t ptSkip[16] = {};  // call sites to ignore (default: car tail lights, the plugin draws its own)
  int   ptSkipN   = 0;
  float ptMaxK    = 0.0f;     // PointMaxRadiance: cap of the radiance factor (0 = none)
  // fix23 (owner v32: lamps on the bridge do not light, light depends on the camera): LampWorld=1 makes every lit
  // 2dfx light of the map a Remix light, by the game's own rule (CEntity::ProcessLightsForEntity 0x4FA610 decides
  // on/off/flicker; its corona call 0x4FA9D0 is the "lit" signal, range 0 lamps included), and runs that function
  // for every light-bearing entity within LampRange of the camera, not only for those the renderer pre-renders.
  int   lampWorld  = 0;
  float lampRange  = 120.0f;
  float lampShadowK = 1.5f;   // range-0 lamps: light range = light pool size x this, else corona size x LampSizeK
  float lampSizeK  = 4.0f;
  float lampSmallK = 0.0f;
  bool  lampSiblings = false;  // fix39: corona-only lights take the range of the model's real lamps
  float coronaNear = 1.0f;     // fix39: lamp corona brightness at <= CoronaNearDist (1 = unchanged)
  float coronaNearDist = 30.0f;
  float coronaNearEnd = 0.0f;   // fix41: corona dimming ends here (0 = LampRange, as in fix39/40)
  int   coronaPeriod = 0;
  float bulbRadius = 0.0f;     // fix40: glowing bulb sphere at each lit lamp (m, 0 = off)
  float bulbEmissive = 20.0f;
  int   lampFar = 0;            // fix40: lamps beyond the game's per-light corona distance, up to LampRange
  float lampFarRange = 0.0f;    // fix45: [Lights] LampFarRange - LampFar lamps up to this (0 = LampRange)
  int   lampFadeMs = 0;       // fix27: each lamp light fades in/out over this (keyed per lamp; 0 = hard on/off)    // fix24: radiance factor of corona-only lights (0 = by range like the others)
  // fix23: CarPool=1 - headlights of every car in the vehicle pool within CarRange whose lights are on by the game's
  // rule (CAutomobile::PreRender 0x5381E7: clock, fog, wet roads; flag veh+0x1F5 bit 6), not only pre-rendered ones
  int   carPool    = 0;
  float carRange   = 150.0f;
} g_car;

struct CarReq { uintptr_t veh; uintptr_t id; Vec3 pool; float r, g, b; DWORD t; };
constexpr int        kMaxCarReq = 64;
CarReq               g_carReq[kMaxCarReq];
int                  g_carReqN = 0;
struct PtReq { Vec3 p; float range, r, g, b; bool lamp; };
constexpr int        kMaxPt = 256;
PtReq                g_pt[kMaxPt];
int                  g_ptN = 0;
constexpr int        kMaxHead = 128;
constexpr int        kMaxLamp = 768;
constexpr int        kMaxDyn = kMaxCarReq * 2 + kMaxPt + kMaxHead + kMaxLamp + 2 * 110;
struct HeadReq { uintptr_t veh, id; Vec3 p; float r, g, b; DWORD t; };
HeadReq              g_head[kMaxHead];
int                  g_headN = 0;
uintptr_t            g_origRegCorona = 0;
uintptr_t            g_autoVtbl = 0;      // CAutomobile vtable, learned from the StoreCarLightShadow calls
unsigned             g_headLogged = 0;
unsigned             g_headRear = 0;  // tail-light coronas skipped by hookHeadCorona
remixapi_LightHandle g_dynLight[kMaxDyn] = {};
int                  g_dynLightN = 0;
unsigned             g_dynFrame = ~0u;
uintptr_t            g_origCarLight = 0;
uintptr_t            g_origAddLight = 0;
int                  g_carCyclePhase = -1;
unsigned             g_carLogged = 0;
struct PtSite { uintptr_t site; unsigned calls, used; };
struct PtTrack { Vec3 p; float range, r, g, b, w; bool seen, lamp; uint32_t id; };
constexpr int        kMaxTrack = 256;
PtTrack              g_ptTrack[kMaxTrack];
int                  g_ptTrackN = 0;
uint32_t             g_ptNextId = 0;
DWORD                g_ptLastTick = 0;
PtSite               g_ptSite[32] = {};
int                  g_ptSiteN = 0;
DWORD                g_ptLogTick = 0;
unsigned             g_ptMax = 0;

void loadCarLights(const char* path) {
  auto f = [&](const char* k, float d) {
    char buf[64], defs[64];
    snprintf(defs, sizeof defs, "%g", d);
    GetPrivateProfileStringA("Lights", k, defs, buf, sizeof buf, path);
    return static_cast<float>(atof(buf));
  };
  g_car.enabled    = GetPrivateProfileIntA("Lights", "CarLights", g_car.enabled, path);
  g_car.headRad    = f("HeadRadiance", g_car.headRad);
  g_car.headRadius = f("HeadRadius", g_car.headRadius);
  g_car.headCone   = f("HeadCone", g_car.headCone);
  g_car.headSoft   = f("HeadSoftness", g_car.headSoft);
  g_car.headFocus  = f("HeadFocus", g_car.headFocus);
  g_car.tilt       = f("HeadTilt", g_car.tilt);
  g_car.front      = f("FrontOffset", g_car.front);
  g_car.side       = f("SideOffset", g_car.side);
  g_car.height     = f("HeightOffset", g_car.height);
  g_car.rearRad    = f("RearRadiance", g_car.rearRad);
  g_car.rear       = f("RearOffset", g_car.rear);
  g_car.tailRad    = f("TailRadiance", g_car.tailRad);
  g_car.tailCone   = f("TailCone", g_car.tailCone);
  g_car.headSource = GetPrivateProfileIntA("Lights", "HeadSource", g_car.headSource, path);
  g_car.headAhead  = f("HeadAhead", g_car.headAhead);
  g_car.lampCone   = f("LampCone", g_car.lampCone);
  g_car.lampSoft   = f("LampSoftness", g_car.lampSoft);
  g_car.lampDrop   = f("LampDrop", g_car.lampDrop);
  g_car.lampGain   = f("LampGain", g_car.lampGain);
  {
    char lamps[256];
    GetPrivateProfileStringA("Lights", "LampSites", "4FAC26,4FAC93", lamps, sizeof lamps, path);
    for (char* s = lamps; *s && g_car.lampSiteN < 8;) {
      char* end = nullptr;
      const unsigned long v = strtoul(s, &end, 16);
      if (end == s) { ++s; continue; }
      if (v) g_car.lampSite[g_car.lampSiteN++] = v;
      s = end;
    }
    logf("car lights: HeadSource=%d ahead %g; lamps: cone %g softness %g drop %g gain %g at %d sites (%s)", g_car.headSource,
         g_car.headAhead, g_car.lampCone, g_car.lampSoft, g_car.lampDrop, g_car.lampGain, g_car.lampSiteN, lamps);
  }
  g_car.cyclePeriod = GetPrivateProfileIntA("Lights", "CyclePeriod", g_car.cyclePeriod, path);
  g_car.holdMs     = GetPrivateProfileIntA("Lights", "HoldMs", g_car.holdMs, path);
  g_car.points     = GetPrivateProfileIntA("Lights", "PointLights", g_car.points, path);
  g_car.ptRad      = f("PointRadiance", g_car.ptRad);
  g_car.ptRadius   = f("PointRadius", g_car.ptRadius);
  g_car.ptRef      = f("PointRefRange", g_car.ptRef);
  g_car.ptMaxRange = f("PointMaxRange", g_car.ptMaxRange);
  g_car.ptFadeMs   = GetPrivateProfileIntA("Lights", "PointFadeMs", g_car.ptFadeMs, path);
  g_car.ptMaxK     = f("PointMaxRadiance", g_car.ptMaxK);
  g_car.lampWorld  = GetPrivateProfileIntA("Lights", "LampWorld", g_car.lampWorld, path);
  g_car.lampRange  = f("LampRange", g_car.lampRange);
  g_car.lampShadowK = f("LampShadowK", g_car.lampShadowK);
  g_car.lampSizeK  = f("LampSizeK", g_car.lampSizeK);
  g_car.lampSmallK = f("LampSmallRadiance", g_car.lampSmallK);
  g_car.lampSiblings = f("LampSiblings", 0.0f) != 0.0f;
  g_car.coronaNear = (std::min)(1.0f, (std::max)(0.0f, f("CoronaNear", g_car.coronaNear)));
  g_car.coronaNearDist = f("CoronaNearDist", g_car.coronaNearDist);
  g_car.coronaNearEnd = f("CoronaNearEnd", g_car.coronaNearEnd);
  g_car.coronaPeriod = static_cast<int>(f("CoronaNearPeriod", 0.0f));
  g_car.bulbRadius = f("BulbRadius", g_car.bulbRadius);
  g_car.bulbEmissive = f("BulbEmissive", g_car.bulbEmissive);
  g_car.lampFar = static_cast<int>(f("LampFar", 0.0f));
  g_car.lampFarRange = f("LampFarRange", 0.0f);
  g_car.lampFadeMs = static_cast<int>(f("LampFadeMs", 0.0f));
  g_car.carPool    = GetPrivateProfileIntA("Lights", "CarPool", g_car.carPool, path);
  g_car.carRange   = f("CarRange", g_car.carRange);
  logf("fix23 lights: LampWorld=%d range %g shadowK %g sizeK %g; CarPool=%d range %g; PointMaxRadiance %g", g_car.lampWorld,
       g_car.lampRange, g_car.lampShadowK, g_car.lampSizeK, g_car.carPool, g_car.carRange, g_car.ptMaxK);
  logf("fix39 lights: LampSiblings=%d LampGain %g LampSmallRadiance %g CoronaNear %g at %g m, period %d s",
       g_car.lampSiblings ? 1 : 0, g_car.lampGain, g_car.lampSmallK, g_car.coronaNear, g_car.coronaNearDist,
       g_car.coronaPeriod);
  logf("fix40 bulbs: BulbRadius %g m, BulbEmissive %g; LampFar=%d LampRange %g", g_car.bulbRadius, g_car.bulbEmissive,
       g_car.lampFar, g_car.lampRange);
  if (g_car.ptRef <= 0.0f) g_car.ptRef = 10.0f;
  char skip[256];
  GetPrivateProfileStringA("Lights", "PointSkip", "5399C3,539A39", skip, sizeof skip, path);
  for (char* s = skip; *s && g_car.ptSkipN < 16;) {
    char* end = nullptr;
    const unsigned long v = strtoul(s, &end, 16);
    if (end == s) { ++s; continue; }
    if (v) g_car.ptSkip[g_car.ptSkipN++] = v;
    s = end;
  }
  logf("car lights: %d head %g r %g cone %g soft %g tilt %g offsets %g/%g/%g rear %g@%g cycle %ds hold %dms",
       g_car.enabled, g_car.headRad, g_car.headRadius, g_car.headCone, g_car.headSoft, g_car.tilt, g_car.front,
       g_car.side, g_car.height, g_car.rearRad, g_car.rear, g_car.cyclePeriod, g_car.holdMs);
  logf("point lights: %d radiance %g radius %g ref range %g max range %g, skip %d sites (%s)", g_car.points,
       g_car.ptRad, g_car.ptRadius, g_car.ptRef, g_car.ptMaxRange, g_car.ptSkipN, skip);
}

void __cdecl hookCarLight(void* veh, uintptr_t id, void* tex, Vec3* pos, float fx, float fy, float sx, float sy,
                          unsigned r, unsigned g, unsigned b, float maxView) {
  if (veh && !g_autoVtbl) g_autoVtbl = at<uintptr_t>(reinterpret_cast<uintptr_t>(veh));
  if (g_car.enabled && veh && pos) {
    const DWORD now = GetTickCount();
    int i = 0;
    while (i < g_carReqN && g_carReq[i].id != id) ++i;
    if (i == kMaxCarReq) {  // full: reuse the oldest
      i = 0;
      for (int k = 1; k < g_carReqN; ++k)
        if (now - g_carReq[k].t > now - g_carReq[i].t) i = k;
    }
    if (i == g_carReqN) ++g_carReqN;
    g_carReq[i] = {reinterpret_cast<uintptr_t>(veh), id, *pos, (r & 0xFF) / 255.0f, (g & 0xFF) / 255.0f,
                   (b & 0xFF) / 255.0f, now};
  }
  reinterpret_cast<void(__cdecl*)(void*, uintptr_t, void*, Vec3*, float, float, float, float, unsigned, unsigned,
                                  unsigned, float)>(g_origCarLight)(veh, id, tex, pos, fx, fy, sx, sy, r, g, b, maxView);
}

// CCoronas::RegisterCorona (1.1 EN 0x4FA160, 14 dwords, caller cleans 0x38) at the four headlight calls of
// CAutomobile::PreRender: id = car (left) / car + 1 (right), colour already scaled by the game.
void __cdecl hookHeadCorona(uintptr_t id, uint32_t r, uint32_t g, uint32_t b, uint32_t a, Vec3* pos, float size,
                            float dist, uint32_t type, uint32_t flare, uint32_t refl, uint32_t los, uint32_t streak,
                            float angle) {
  if (g_car.enabled && g_car.headSource && pos && (a & 0xFF) && ((r | g | b) & 0xFF)) {
    const uintptr_t veh = (id & 1) ? id - 1 : id;
    // v29: the same ids also carry the red tail-light coronas (log: rgb 68 0 0), which put the "headlight" spot
    // at the back of the car shining into the body. Keep only coronas ahead of the car's centre.
    const Vec3 fwd = at<Vec3>(veh + 0x14), cp = at<Vec3>(veh + 0x34);
    const Vec3 rel = {pos->x - cp.x, pos->y - cp.y, pos->z - cp.z};
    if ((rel.x * fwd.x + rel.y * fwd.y + rel.z * fwd.z) < 0.5f) { ++g_headRear; goto orig; }
    const DWORD now = GetTickCount();
    int i = 0;
    while (i < g_headN && g_head[i].id != id) ++i;
    if (i == kMaxHead) {
      i = 0;
      for (int k = 1; k < g_headN; ++k)
        if (now - g_head[k].t > now - g_head[i].t) i = k;
    }
    if (i == g_headN) ++g_headN;
    g_head[i] = {veh, id, *pos, (r & 0xFF) / 255.0f, (g & 0xFF) / 255.0f, (b & 0xFF) / 255.0f, now};
    if (g_headLogged < 4) {
      ++g_headLogged;
      logf("head corona: veh %p id +0x%X pos (%.2f %.2f %.2f) rgb %u %u %u a %u size %.2f", reinterpret_cast<void*>(veh),
           static_cast<unsigned>(id - veh), pos->x, pos->y, pos->z, r & 0xFF, g & 0xFF, b & 0xFF, a & 0xFF, size);
    }
  }
orig:
  reinterpret_cast<void(__cdecl*)(uintptr_t, uint32_t, uint32_t, uint32_t, uint32_t, Vec3*, float, float, uint32_t,
                                  uint32_t, uint32_t, uint32_t, uint32_t, float)>(g_origRegCorona)(
      id, r, g, b, a, pos, size, dist, type, flare, refl, los, streak, angle);
}

// ---- fix23 LampWorld ----
uintptr_t g_plfeEnt = 0;        // entity whose 2dfx lights ProcessLightsForEntity is running for
bool      g_offscreen = false;  // our own extra call: record lights only, no coronas / pools / game point lights
uintptr_t g_origPlfe = 0, g_origLampCorona = 0, g_origLampShadow = 0;
bool      g_lampPassOk = false;  // all hooks in place: our extra calls cannot reach the game's coronas/pools/lights
struct LampReq { uint32_t key; Vec3 p; float range, r, g, b; bool small; };
// fix27: lamp tracks - a lamp keeps its light while the game skips it for a frame or two (it is processed only in
// some frames, and the off-screen scan refreshes every 30 frames); weight ramps over LampFadeMs both ways.
struct LampTrack { LampReq q; float w; bool seen; };
LampReq   g_lamp[kMaxLamp];
int       g_lampN = 0;
constexpr int kSeen = 2048;     // entities the game itself processed this frame (open addressing, frame-stamped)
uintptr_t g_seenEnt[kSeen] = {};
unsigned  g_seenFrame[kSeen] = {};
uintptr_t g_lampEnt[1024];
int       g_lampEntN = 0;
unsigned  g_lampScanFrame = 0;
uint8_t   g_modelLight[5500] = {};  // 0 unknown, 1 has a light 2dfx, 2 none
unsigned  g_lampStat[5] = {};       // lit lamps seen this minute: by game, offscreen, range 0, entity list size, far (fix40)
unsigned  g_lampLogs = 0;
DWORD     g_lampLogTick = 0;

inline unsigned seenSlot(uintptr_t e) { return (static_cast<unsigned>(e) * 2654435761u) >> 21; }
void markSeen(uintptr_t e) {
  for (unsigned k = 0, i = seenSlot(e); k < 16; ++k, i = (i + 1) & (kSeen - 1))
    if (g_seenFrame[i] != g_frame || g_seenEnt[i] == e) { g_seenFrame[i] = g_frame; g_seenEnt[i] = e; return; }
}
bool seenNow(uintptr_t e) {
  for (unsigned k = 0, i = seenSlot(e); k < 16; ++k, i = (i + 1) & (kSeen - 1)) {
    if (g_seenFrame[i] != g_frame) return false;
    if (g_seenEnt[i] == e) return true;
  }
  return false;
}
uintptr_t modelInfo(uintptr_t ent) {
  const int model = at<short>(ent + 0x5C);
  return model > 0 && model < 5500 ? at<uintptr_t>(0x83D408 + 4u * model) : 0;
}
// CBaseModelInfo: +0x20 2dfx array (CEffect2d, 0x34 bytes each: pos 0, rgba 0xC, type 0x10 (0 = light), dist 0x14,
// range 0x18, size 0x1C, shadow size 0x20, light type 0x24, flags 0x28), +0x2B count (Get2dEffect 0x4F6BB0).
bool modelHasLight(int model) {
  if (model <= 0 || model >= 5500) return false;
  if (g_modelLight[model]) return g_modelLight[model] == 1;
  const uintptr_t mi = at<uintptr_t>(0x83D408 + 4u * model);
  if (!mi) return false;
  const uintptr_t fx = at<uintptr_t>(mi + 0x20);
  const unsigned n = at<uint8_t>(mi + 0x2B);
  bool has = false;
  for (unsigned i = 0; fx && i < n && !has; ++i) has = at<uint8_t>(fx + 0x34 * i + 0x10) == 0;
  g_modelLight[model] = has ? 1 : 2;
  return has;
}
// fix44 (owner v53: half of the far bridge lamps off): 2dfx positions are relative to the model origin, and the
// bridge deck nbbridgerdb carries lamps up to 251 m from its origin. The entity scan tested the origin against
// LampRange, so a deck whose origin was out of range lost all its lamps, near ones included. Reach = the farthest
// light 2dfx of the model; the scan takes an entity if origin distance - reach <= LampRange.
float g_modelReach[5500];
float modelLightReach(int model) {
  if (model <= 0 || model >= 5500) return 0.0f;
  float& r = g_modelReach[model];
  if (r != 0.0f) return r < 0.0f ? 0.0f : r;
  const uintptr_t mi = at<uintptr_t>(0x83D408 + 4u * model);
  const uintptr_t fx = mi ? at<uintptr_t>(mi + 0x20) : 0;
  const unsigned n = mi ? at<uint8_t>(mi + 0x2B) : 0;
  float best = 0.0f;
  for (unsigned i = 0; fx && i < n; ++i) {
    if (at<uint8_t>(fx + 0x34 * i + 0x10) != 0) continue;
    const Vec3 p = at<Vec3>(fx + 0x34 * i);
    best = (std::max)(best, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
  }
  r = best > 0.0f ? (std::min)(best, 1000.0f) : -1.0f;
  return best > 0.0f ? r : 0.0f;
}

// CEntity::PreRender -> ProcessLightsForEntity (call 0x474BC0, thiscall, ecx = entity)
void __fastcall hookPlfe(uintptr_t ent, uintptr_t) {
  markSeen(ent);
  g_plfeEnt = ent;
  reinterpret_cast<void(__thiscall*)(uintptr_t)>(g_origPlfe)(ent);
  g_plfeEnt = 0;
}

DWORD g_lampOnTick = 0;  // fix40: last time the game lit a lamp corona (far lamps follow the game's on/off)
// The lamp's corona (CCoronas::RegisterCorona 0x4FA1C0 at 0x4FA9D0, 14 dwords, id = entity + effect index):
// called with the effect colour when the light is on, with black when it flickers off.
void __cdecl hookLampCorona(uintptr_t id, uint32_t r, uint32_t g, uint32_t b, uint32_t a, Vec3* pos, float size,
                            float dist, uint32_t tex, uint32_t flare, uint32_t refl, uint32_t los, uint32_t streak,
                            float angle) {
  const uintptr_t ent = g_plfeEnt;
  if (ent && pos && ((r | g | b) & 0xFF)) g_lampOnTick = GetTickCount();
  if (ent && pos && ((r | g | b) & 0xFF)) {
    const uintptr_t mi = modelInfo(ent);
    const unsigned i = static_cast<unsigned>(id - ent);
    const uintptr_t fxs = mi ? at<uintptr_t>(mi + 0x20) : 0;
    if (fxs && i < at<uint8_t>(mi + 0x2B)) {
      const uintptr_t fx = fxs + 0x34 * i;
      float range = at<float>(fx + 0x18);
      const float shadow = at<float>(fx + 0x20);
      // fix39 (owner v48: Callahan bridge - one side's road lights light the road, the other side's do not): the
      // deck model nbbridgerdb (1143) carries both range-18 lamps and corona-only (range 0) ones. A corona-only
      // light of a model that also has real lamps takes the range of the model's largest lamp, so both sides
      // light the same. Only nbbridgerdb has this mix in the PC map data (underlight1 has range 6 and 18).
      if (range <= 0.0f && g_car.lampSiblings) {
        const unsigned n = at<uint8_t>(mi + 0x2B);
        float best = 0.0f;
        for (unsigned j = 0; j < n; ++j) {
          const uintptr_t f2 = fxs + 0x34 * j;
          if (at<uint8_t>(f2 + 0x24) == 0) best = (std::max)(best, at<float>(f2 + 0x18));
        }
        range = best;
      }
      float lr = range > 0.0f ? range : shadow > 0.0f ? shadow * g_car.lampShadowK : size * g_car.lampSizeK;
      lr = (std::max)(1.0f, (std::min)(lr, g_car.ptMaxRange));
      ++g_lampStat[g_offscreen ? 1 : 0];
      if (range <= 0.0f) ++g_lampStat[2];
      if (g_lampLogs < 16 && !g_offscreen) {
        ++g_lampLogs;
        logf("lamp: model %d fx %u pos (%.1f %.1f %.1f) rgb %u %u %u range %.1f size %.2f shadow %.2f dist %.0f "
             "type %u flags 0x%X -> light range %.1f", at<short>(ent + 0x5C), i, pos->x, pos->y, pos->z, r & 0xFF,
             g & 0xFF, b & 0xFF, range, size, shadow, dist, at<uint8_t>(fx + 0x24), at<uint8_t>(fx + 0x28), lr);
      }
      float k = at<float>(0x8F6090);  // the game scales lamp point lights by this (sprite brightness)
      if (!(k > 0.0f && k <= 1.0f)) k = 1.0f;
      if (g_lampN < kMaxLamp)
        g_lamp[g_lampN++] = {static_cast<uint32_t>(id), *pos, lr, (r & 0xFF) / 255.0f * k, (g & 0xFF) / 255.0f * k,
                             (b & 0xFF) / 255.0f * k, range <= 0.0f};
    }
  }
  // fix39 (owner v48: is a halo needed where a real light now shines?): lamp coronas dimmed near the camera, where
  // the Remix lamp light and the fog do the glow; full again at LampRange. CoronaNearPeriod > 0 alternates
  // dimmed / original every N seconds within one run for comparison (plugin side only, no Remix option toggled).
  if (!g_offscreen && pos && g_car.coronaNear < 1.0f) {
    bool on = true;
    if (g_car.coronaPeriod > 0) {
      const unsigned ph = GetTickCount() / 1000u / static_cast<unsigned>(g_car.coronaPeriod);
      on = (ph & 1u) != 0u;
      static unsigned lastPh = ~0u;
      if (ph != lastPh) { lastPh = ph; logf("corona near: phase %u %s (f%u)", ph, on ? "DIMMED" : "original", g_frame); }
    }
    if (on) {
      const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
      const float dx = pos->x - cam.x, dy = pos->y - cam.y, dz = pos->z - cam.z;
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      // fix41 (owner v50: lit objects seen less far): with LampRange 200 the ramp kept far coronas at ~half
      const float end = g_car.coronaNearEnd > 0.0f ? g_car.coronaNearEnd : g_car.lampRange;
      const float span = (std::max)(1.0f, end - g_car.coronaNearDist);
      const float t = (std::min)(1.0f, (std::max)(0.0f, (d - g_car.coronaNearDist) / span));
      const float m = g_car.coronaNear + (1.0f - g_car.coronaNear) * t;
      auto sc = [m](uint32_t c) { return (c & ~0xFFu) | static_cast<uint32_t>((c & 0xFFu) * m + 0.5f); };
      r = sc(r); g = sc(g); b = sc(b);
    }
  }
  if (!g_offscreen)
    reinterpret_cast<void(__cdecl*)(uintptr_t, uint32_t, uint32_t, uint32_t, uint32_t, Vec3*, float, float, uint32_t,
                                    uint32_t, uint32_t, uint32_t, uint32_t, float)>(g_origLampCorona)(
        id, r, g, b, a, pos, size, dist, tex, flare, refl, los, streak, angle);
}

// The lamp's light pool on the ground (0x5132B0 at 0x4FAE40, 17 dwords): skipped in our extra calls.
void __cdecl hookLampShadow(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5,
                            uint32_t a6, uint32_t a7, uint32_t a8, uint32_t a9, uint32_t a10, uint32_t a11,
                            uint32_t a12, uint32_t a13, uint32_t a14, uint32_t a15, uint32_t a16) {
  if (g_offscreen) return;
  reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                  uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                  uint32_t)>(g_origLampShadow)(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12,
                                                               a13, a14, a15, a16);
}

// Run the game's light rule for light-bearing entities near the camera that the renderer did not pre-render.
// Entity list from the pools (CPools::Initialise 0x4A1873..: buildings 0x8F2CB8, treadables 0x8F261C, objects
// 0x880DD8, dummies 0x8F2CCC; CPool = entries, flags (0x80 = free), size), rebuilt every 30 frames.
void lampWorldPass() {
  if (!g_car.lampWorld || !g_lampPassOk) return;
  // fix59: timed as its own part (subtracted from the light part by the caller's scope - see updateDynLights)
  const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
  // fix45: game-lamp range now only in the scan reach below (r2 was unused)
  // fix45 (owner v55: far bridge lamps on the action side still dark): far lamps reach further than game lamps
  const float farR = (std::max)(g_car.lampRange, g_car.lampFar ? g_car.lampFarRange : 0.0f), farR2 = farR * farR;
  if (!g_lampScanFrame || g_frame - g_lampScanFrame >= 30) {
    g_lampScanFrame = g_frame;
    g_lampEntN = 0;
    struct P { uintptr_t addr; unsigned size; };
    static const P pools[] = {{0x8F2CB8, 0x64}, {0x8F261C, 0x94}, {0x880DD8, 0x19C}, {0x8F2CCC, 0x70}};
    for (const P& pl : pools) {
      const uintptr_t pool = at<uintptr_t>(pl.addr);
      if (!pool) continue;
      const uintptr_t ents = at<uintptr_t>(pool), flags = at<uintptr_t>(pool + 4);
      const int n = at<int>(pool + 8);
      if (!ents || !flags || n <= 0 || n > 20000) continue;
      for (int i = 0; i < n && g_lampEntN < 1024; ++i) {
        if (at<uint8_t>(flags + i) & 0x80) continue;
        const uintptr_t e = ents + pl.size * static_cast<unsigned>(i);
        const short model = at<short>(e + 0x5C);
        if (!modelHasLight(model)) continue;
        const Vec3 p = at<Vec3>(e + 0x34);
        const float dx = p.x - cam.x, dy = p.y - cam.y, dz = p.z - cam.z;
        const float reach = farR + modelLightReach(model);
        if (dx * dx + dy * dy + dz * dz <= reach * reach) g_lampEnt[g_lampEntN++] = e;
      }
    }
    g_lampStat[3] = (std::max)(g_lampStat[3], static_cast<unsigned>(g_lampEntN));
  }
  g_offscreen = true;
  for (int i = 0; i < g_lampEntN; ++i) {
    const uintptr_t e = g_lampEnt[i];
    if (seenNow(e)) continue;
    g_plfeEnt = e;
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(g_origPlfe)(e);
  }
  g_plfeEnt = 0;
  g_offscreen = false;
  // fix40 (owner v49: light sources could reach further): the game registers a lamp only within its 2dfx corona
  // distance (100 m for almost every lamp), so LampRange alone does not reach further. Lamps of the scanned
  // entities beyond that distance (and within LampRange) are added here from the map data: always-on and night
  // lamps (light types 0/1), only while the game itself keeps lighting lamps (a lit corona in the last 2 s).
  if (g_car.lampFar && GetTickCount() - g_lampOnTick < 2000u) {
    float k = at<float>(0x8F6090);
    if (!(k > 0.0f && k <= 1.0f)) k = 1.0f;
    for (int i = 0; i < g_lampEntN; ++i) {
      const uintptr_t e = g_lampEnt[i];
      const uintptr_t mi = modelInfo(e);
      const uintptr_t fxs = mi ? at<uintptr_t>(mi + 0x20) : 0;
      if (!fxs) continue;
      const unsigned n = at<uint8_t>(mi + 0x2B);
      const Vec3 rt = at<Vec3>(e + 0x04), fw = at<Vec3>(e + 0x14), up = at<Vec3>(e + 0x24), ep = at<Vec3>(e + 0x34);
      for (unsigned j = 0; j < n && g_lampN < kMaxLamp; ++j) {
        const uintptr_t fx = fxs + 0x34 * j;
        if (at<uint8_t>(fx + 0x10) != 0) continue;           // not a light
        if (at<uint8_t>(fx + 0x24) > 1) continue;            // flickering / flashing lights: leave to the game
        const Vec3 lp = at<Vec3>(fx);
        const Vec3 wp{ep.x + rt.x * lp.x + fw.x * lp.y + up.x * lp.z, ep.y + rt.y * lp.x + fw.y * lp.y + up.y * lp.z,
                      ep.z + rt.z * lp.x + fw.z * lp.y + up.z * lp.z};
        const float dx = wp.x - cam.x, dy = wp.y - cam.y, dz = wp.z - cam.z;
        const float d2 = dx * dx + dy * dy + dz * dz, fd = at<float>(fx + 0x14);
        if (d2 <= fd * fd || d2 > farR2) continue;           // the game handles it / out of range
        const uint8_t cr = at<uint8_t>(fx + 0x0C), cg = at<uint8_t>(fx + 0x0D), cb = at<uint8_t>(fx + 0x0E);
        if (!(cr | cg | cb)) continue;
        float range = at<float>(fx + 0x18);
        if (range <= 0.0f && g_car.lampSiblings) {
          for (unsigned t = 0; t < n; ++t)
            if (at<uint8_t>(fxs + 0x34 * t + 0x10) == 0) range = (std::max)(range, at<float>(fxs + 0x34 * t + 0x18));
        }
        const float shadow = at<float>(fx + 0x20), size = at<float>(fx + 0x1C);
        float lr = range > 0.0f ? range : shadow > 0.0f ? shadow * g_car.lampShadowK : size * g_car.lampSizeK;
        lr = (std::max)(1.0f, (std::min)(lr, g_car.ptMaxRange));
        g_lamp[g_lampN++] = {static_cast<uint32_t>(e + j), wp, lr, cr / 255.0f * k, cg / 255.0f * k, cb / 255.0f * k,
                             range <= 0.0f};
        ++g_lampStat[4];
      }
    }
  }
}

void __cdecl hookAddLight(unsigned type, float px, float py, float pz, float dx, float dy, float dz, float range,
                          float r, float g, float b, unsigned fog, unsigned shadows) {
  const uintptr_t site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
  if (g_plfeEnt && g_origLampCorona) {  // fix23: a 2dfx lamp - its Remix light comes from hookLampCorona
    if (!g_offscreen)
      reinterpret_cast<void(__cdecl*)(unsigned, float, float, float, float, float, float, float, float, float, float,
                                      unsigned, unsigned)>(g_origAddLight)(type, px, py, pz, dx, dy, dz, range, r, g,
                                                                           b, fog, shadows);
    return;
  }
  if (g_car.points) {
    int s = 0;
    while (s < g_ptSiteN && g_ptSite[s].site != site) ++s;
    if (s == g_ptSiteN && s < 32) {
      g_ptSite[g_ptSiteN++] = {site, 0, 0};
      logf("point light: first call from 0x%X type %u pos (%.1f %.1f %.1f) range %.1f rgb (%.2f %.2f %.2f) fog %u",
           static_cast<unsigned>(site), type & 0xFF, px, py, pz, range, r, g, b, fog & 0xFF);
    }
    bool skip = (type & 0xFF) != 0 || range <= 0.0f || r < 0.0f || g < 0.0f || b < 0.0f || r + g + b < 0.01f;
    for (int k = 0; k < g_car.ptSkipN && !skip; ++k) skip = g_car.ptSkip[k] == site;
    if (s < 32) { ++g_ptSite[s].calls; if (!skip) ++g_ptSite[s].used; }
    bool lamp = false;
    for (int k = 0; k < g_car.lampSiteN && !lamp; ++k) lamp = g_car.lampSite[k] == site;
    if (!skip && g_ptN < kMaxPt) g_pt[g_ptN++] = {{px, py, pz}, (std::min)(range, g_car.ptMaxRange), r, g, b, lamp};
  }
  reinterpret_cast<void(__cdecl*)(unsigned, float, float, float, float, float, float, float, float, float, float,
                                  unsigned, unsigned)>(g_origAddLight)(type, px, py, pz, dx, dy, dz, range, r, g, b,
                                                                       fog, shadows);
}

inline Vec3 add(Vec3 a, Vec3 b, float s) { return {a.x + b.x * s, a.y + b.y * s, a.z + b.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 norm(Vec3 a) { const float l = std::sqrt(dot(a, a)); return l > 1e-6f ? Vec3{a.x / l, a.y / l, a.z / l} : a; }

// cone <= 0: plain sphere light (no shaping).
// fix44 (owner v53: the game began to stutter): each light was re-sent with CreateLight every frame - ~150 lights,
// each call crossing the 32-bit -> 64-bit bridge. A light whose parameters did not change since the last frame
// (a lamp at full fade, a parked car) now only gets DrawLightInstance. Entries go when the light is destroyed.
struct LightKey { float v[13]; };
struct LightCached { remixapi_LightHandle h; LightKey k; };
std::unordered_map<uint64_t, LightCached> g_lightCache;
std::unordered_map<remixapi_LightHandle, uint64_t> g_lightCacheBy;
// fix45: hash of every live client handle. Through the bridge each CreateLight returns a NEW client handle, while
// the Remix side keys the light by its hash (rtx_remix_api.cpp: handle = info->hash); DestroyLight of any old client
// handle removes the light of that hash. The per-frame destroy of last frame's handles therefore deleted the light
// just re-created with the same hash: before fix45 every light was removed and re-added each frame (no RTXDI
// temporal reuse - noisy, unstable lamps), and in v54 (LightReuse) the reused lights vanished.
std::unordered_map<remixapi_LightHandle, uint64_t> g_handleHash;
unsigned g_lightReused = 0, g_lightSent = 0;
void addSpot(uint64_t hash, Vec3 p, Vec3 dir, float rad[3], float radius, float cone, float soft, float focus) {
  if (g_dynLightN >= kMaxDyn) return;
  const LightKey key = {{p.x, p.y, p.z, dir.x, dir.y, dir.z, rad[0], rad[1], rad[2], radius, cone, soft, focus}};
  if (g_cfg.lightReuse) {
    const auto it = g_lightCache.find(hash);
    if (it != g_lightCache.end() && std::memcmp(&it->second.k, &key, sizeof key) == 0) {
      for (int i = 0; i < g_dynLightN; ++i) if (g_dynLight[i] == it->second.h) return;  // twice this frame
      g_dynLight[g_dynLightN++] = it->second.h;
      g_remix.DrawLightInstance(it->second.h);
      ++g_lightReused;
      return;
    }
  }
  remixapi_LightInfoSphereEXT s = {};
  s.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
  s.position = {p.x, p.y, p.z};
  s.radius = radius;
  s.shaping_hasvalue = cone > 0.0f ? 1 : 0;
  s.shaping_value.direction = {dir.x, dir.y, dir.z};
  s.shaping_value.coneAngleDegrees = cone;
  s.shaping_value.coneSoftness = soft;
  s.shaping_value.focusExponent = focus;
  s.volumetricRadianceScale = 1.0f;
  remixapi_LightInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  info.pNext = &s;
  info.hash = hash;
  info.radiance = {rad[0], rad[1], rad[2]};
  remixapi_LightHandle h = nullptr;
  const remixapi_ErrorCode e = g_remix.CreateLight(&info, &h);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
    static unsigned errN = 0;  // fix30: own counter (g_carLogged was used up by the car light lines)
    if (errN < 50) { ++errN; logf("CreateLight f%u hash %016llX -> error %d", g_frame, hash, static_cast<int>(e)); }
    return;
  }
  g_dynLight[g_dynLightN++] = h;
  g_remix.DrawLightInstance(h);
  g_handleHash[h] = hash;
  ++g_lightSent;
  if (g_cfg.lightReuse) {
    const auto it = g_lightCache.find(hash);
    if (it != g_lightCache.end() && it->second.h != h) g_lightCacheBy.erase(it->second.h);
    g_lightCache[hash] = {h, key};
    g_lightCacheBy[h] = hash;
  }
}

// Called from onPresent. Lights are rebuilt once per game frame (g_frame, counted in CGame::Process); an
// extra Present without a game frame (menus, loading) redraws the existing ones.
// fix40 (owner v49: dimmed near coronas are fine, but the lamp head should glow a little to look real): a small
// emissive sphere at each lit lamp's corona point. Most lamp models share one palette texture over pole and head
// (lampost_16clr), so an emissive texture would light the whole post; the bulb is drawn by the plugin instead.
// Particle category: drawn in the unordered translucency layer - it does not block the lamp's own light (the
// Remix sphere light sits right below it) and, with enableEmissiveParticlesInIndirectRays = False, adds no second
// light to the scene. Materials are cached per quantised lamp colour; fade = sphere scale x track weight.
constexpr int kBulbMat = 32;
struct BulbMat { uint32_t key; remixapi_MaterialHandle h; };
BulbMat g_bulbMat[kBulbMat];
int g_bulbMatN = 0;
remixapi_MeshHandle g_bulbMesh[kBulbMat] = {};  // one sphere mesh per colour material
bool g_bulbFailed = false;
unsigned g_bulbLogs = 0;

remixapi_MaterialHandle bulbMaterial(float r, float g, float b) {
  const float m = (std::max)(r, (std::max)(g, b));
  if (!(m > 0.0f)) return nullptr;
  const uint32_t qr = static_cast<uint32_t>(r / m * 7.0f + 0.5f), qg = static_cast<uint32_t>(g / m * 7.0f + 0.5f),
                 qb = static_cast<uint32_t>(b / m * 7.0f + 0.5f);
  const uint32_t key = qr | qg << 3 | qb << 6;
  for (int i = 0; i < g_bulbMatN; ++i) if (g_bulbMat[i].key == key) return g_bulbMat[i].h;
  if (g_bulbMatN >= kBulbMat) return g_bulbMat[0].h;
  remixapi_MaterialInfoOpaqueEXT op = {};
  op.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
  op.albedoConstant = {1.0f, 1.0f, 1.0f};
  op.opacityConstant = 1.0f;
  op.roughnessConstant = 0.3f;
  op.metallicConstant = 0.0f;
  op.useDrawCallAlphaState = 0;
  op.alphaTestType = 7;  // always
  remixapi_MaterialInfo mi = {};
  mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
  mi.pNext = &op;
  mi.hash = 0x67A3D3C0FFEE5000ull | key;
  mi.emissiveIntensity = g_car.bulbEmissive;
  mi.emissiveColorConstant = {qr / 7.0f, qg / 7.0f, qb / 7.0f};
  mi.filterMode = 1;
  mi.wrapModeU = mi.wrapModeV = 1;
  remixapi_MaterialHandle h = nullptr;
  const remixapi_ErrorCode e = g_remix.CreateMaterial(&mi, &h);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { logf("bulbs: CreateMaterial error %d - bulbs off", static_cast<int>(e)); g_bulbFailed = true; return nullptr; }
  g_bulbMat[g_bulbMatN++] = {key, h};
  return h;
}

bool createBulbMesh(remixapi_MaterialHandle mat, int slot) {
  constexpr int kLon = 10, kLat = 6;
  remixapi_HardcodedVertex v[(kLon + 1) * (kLat + 1)] = {};
  uint32_t idx[kLon * kLat * 6];
  int n = 0, k = 0;
  for (int la = 0; la <= kLat; ++la) {
    const float th = 3.14159265f * la / kLat;
    for (int lo = 0; lo <= kLon; ++lo, ++n) {
      const float ph = 6.2831853f * lo / kLon;
      const float x = std::sin(th) * std::cos(ph), y = std::sin(th) * std::sin(ph), z = std::cos(th);
      v[n].position[0] = x; v[n].position[1] = y; v[n].position[2] = z;
      v[n].normal[0] = x; v[n].normal[1] = y; v[n].normal[2] = z;
      v[n].texcoord[0] = static_cast<float>(lo) / kLon; v[n].texcoord[1] = static_cast<float>(la) / kLat;
      v[n].color = 0xFFFFFFFFu;
    }
  }
  for (int la = 0; la < kLat; ++la)
    for (int lo = 0; lo < kLon; ++lo) {
      const uint32_t a = la * (kLon + 1) + lo, b = a + kLon + 1;
      idx[k++] = a; idx[k++] = b; idx[k++] = a + 1;
      idx[k++] = a + 1; idx[k++] = b; idx[k++] = b + 1;
    }
  remixapi_MeshInfoSurfaceTriangles tri = {};
  tri.vertices_values = v; tri.vertices_count = n;
  tri.indices_values = idx; tri.indices_count = k;
  tri.material = mat;
  remixapi_MeshInfo mesh = {};
  mesh.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
  mesh.hash = 0x67A3D3C0FFEE5100ull + static_cast<uint64_t>(slot);
  mesh.surfaces_values = &tri; mesh.surfaces_count = 1;
  const remixapi_ErrorCode e = g_remix.CreateMesh(&mesh, &g_bulbMesh[slot]);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { logf("bulbs: CreateMesh error %d - bulbs off", static_cast<int>(e)); return false; }
  logf("bulbs: sphere mesh %d created (%d vertices)", slot, n);
  return true;
}

void drawBulb(const Vec3& p, float r, float g, float b, float w) {
  if (g_car.bulbRadius <= 0.0f || g_bulbFailed || w <= 0.0f) return;
  if (!g_remix.CreateMaterial || !g_remix.CreateMesh || !g_remix.DrawInstance) { g_bulbFailed = true; return; }
  remixapi_MaterialHandle mat = bulbMaterial(r, g, b);
  if (!mat) return;
  int mi = 0;
  for (; mi < g_bulbMatN; ++mi) if (g_bulbMat[mi].h == mat) break;
  if (mi >= g_bulbMatN) return;
  if (!g_bulbMesh[mi] && !createBulbMesh(mat, mi)) { g_bulbFailed = true; return; }
  const float s = g_car.bulbRadius * w;
  remixapi_InstanceInfo inst = {};
  inst.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
  inst.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE | REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING;
  inst.mesh = g_bulbMesh[mi];
  inst.transform = {{{s, 0, 0, p.x}, {0, s, 0, p.y}, {0, 0, s, p.z}}};
  inst.doubleSided = 0;
  const remixapi_ErrorCode e = g_remix.DrawInstance(&inst);
  if (g_bulbLogs < 4 && (e != REMIXAPI_ERROR_CODE_SUCCESS || g_bulbLogs == 0)) {
    ++g_bulbLogs;
    logf("bulbs: draw %d at (%.1f %.1f %.1f) colour %.2f %.2f %.2f, %d materials", static_cast<int>(e), p.x, p.y, p.z, r, g, b, g_bulbMatN);
  }
}

void updateDynLights() {
  if (g_frame == g_dynFrame) {
    for (int i = 0; i < g_dynLightN; ++i) g_remix.DrawLightInstance(g_dynLight[i]);
    return;
  }
  g_dynFrame = g_frame;
  // fix29 (owner v37: headlights, his own most of all, drop out now and then): every light used to be destroyed
  // and created again each frame. A Remix API light is keyed by its hash (handle = hash); CreateLight on a live
  // handle overwrites it and keeps its light-buffer index (RtLight::copyFrom leaves m_bufferIdx alone), which RTXDI
  // needs to map last frame's reservoirs to this frame. Destroy + create made each light new every frame: no
  // temporal reuse, the moving headlight pools came and went. Now lights are re-created in place and destroyed
  // only when a frame passed without them.
  {
    static remixapi_LightHandle prev[kMaxDyn];
    static int prevN = 0;
    std::sort(g_dynLight, g_dynLight + g_dynLightN);
    static std::unordered_map<uint64_t, int> liveHash;
    liveHash.clear();
    for (int i = 0; i < g_dynLightN; ++i) {
      const auto hh = g_handleHash.find(g_dynLight[i]);
      if (hh != g_handleHash.end()) liveHash[hh->second] = 1;
    }
    for (int i = 0; i < prevN; ++i)
      if (!std::binary_search(g_dynLight, g_dynLight + g_dynLightN, prev[i])) {
        const auto hh = g_handleHash.find(prev[i]);
        const bool known = hh != g_handleHash.end();
        const uint64_t hash = known ? hh->second : 0;
        if (known) g_handleHash.erase(hh);
        if (g_cfg.hashDestroy && known && liveHash.count(hash)) continue;  // same light, newer handle: keep it
        g_remix.DestroyLight(prev[i]);
        const auto it = g_lightCacheBy.find(prev[i]);
        if (it != g_lightCacheBy.end()) {
          const auto c = g_lightCache.find(it->second);
          if (c != g_lightCache.end() && c->second.h == prev[i]) g_lightCache.erase(c);
          g_lightCacheBy.erase(it);
        }
        if (known) {  // a cached handle of the same hash must not outlive the light
          const auto c = g_lightCache.find(hash);
          if (c != g_lightCache.end()) { g_lightCacheBy.erase(c->second.h); g_lightCache.erase(c); }
        }
      }
    std::copy(g_dynLight, g_dynLight + g_dynLightN, prev);
    prevN = g_dynLightN;
  }
  g_dynLightN = 0;

  if (g_car.lampWorld && g_origLampCorona) {
    {
      const int64_t t0 = g_prof.ms > 0.0 ? qpcNow() : 0;
      lampWorldPass();
      if (t0) {  // moved from the light part (its scope in onPresent is still open) to the scan part
        const double t = (qpcNow() - t0) * g_prof.ms;
        g_prof.part[kPfLampScan] += t; g_prof.part[kPfLights] -= t;
      }
    }
    static LampTrack tracks[kMaxLamp];
    static int trackN = 0;
    static DWORD lastTick = 0;
    const DWORD tnow = GetTickCount();
    const float dt = lastTick ? (std::min)((tnow - lastTick) / 1000.0f, 0.25f) : 0.0f;
    lastTick = tnow;
    const float step = g_car.lampFadeMs > 0 ? dt * 1000.0f / g_car.lampFadeMs : 1.0f;
    // fix59: key -> track index (was a linear search per lamp: ~600 lamps x ~500 tracks a frame)
    static std::unordered_map<uint32_t, int> trackOf;
    trackOf.clear();
    for (int j = 0; j < trackN; ++j) { tracks[j].seen = false; trackOf.emplace(tracks[j].q.key, j); }
    for (int i = 0; i < g_lampN; ++i) {
      const auto f = trackOf.find(g_lamp[i].key);
      int j = f != trackOf.end() ? f->second : trackN;
      if (j < trackN) {
        if (tracks[j].seen) continue;  // the same lamp twice this frame
      } else {
        if (trackN >= kMaxLamp) continue;
        j = trackN++;
        tracks[j].w = g_car.lampFadeMs > 0 ? 0.0f : 1.0f;
        trackOf.emplace(g_lamp[i].key, j);
      }
      tracks[j].q = g_lamp[i];
      tracks[j].seen = true;
    }
    for (int j = 0; j < trackN;) {
      LampTrack& t = tracks[j];
      {  // fix30 diag (owner v38: lamp light near the camera snaps off): log gaps of lamps within 25 m
        static unsigned diagN = 0;
        const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
        const float dx = t.q.p.x - cam.x, dy = t.q.p.y - cam.y, dz = t.q.p.z - cam.z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < 25.0f && diagN < 400 && ((!t.seen && t.w >= 1.0f) || (t.seen && t.w <= 0.0f) || (t.seen && t.w < 1.0f && t.w > 0.0f && t.w + step >= 1.0f))) {
          ++diagN;
          logf("lamp diag f%u: key %08X dist %.1f %s (w %.2f) range %.1f small %d; scanned ents %d, scan age %u",
               g_frame, t.q.key, d, !t.seen ? "LOST" : t.w <= 0.0f ? "NEW" : "back to full", t.w, t.q.range,
               t.q.small, g_lampEntN, g_frame - g_lampScanFrame);
        }
      }
      t.w = (std::min)(1.0f, (std::max)(0.0f, t.w + (t.seen ? step : -step)));
      if (!t.seen && t.w <= 0.0f) { t = tracks[--trackN]; continue; }
      ++j;
    }
    for (int i = 0; i < trackN; ++i) {
      const LampReq& q = tracks[i].q;
      const float w = tracks[i].w;
      if (w <= 0.0f) continue;
      float k = g_car.ptRad * (q.range / g_car.ptRef) * (q.range / g_car.ptRef) * g_car.lampGain;
      // v33: corona-only lights (bridge road lights, bollards) at range 1.5 got k ~4.5 - invisible on the road
      if (q.small && g_car.lampSmallK > 0.0f) k = g_car.lampSmallK;
      if (g_car.ptMaxK > 0.0f) k = (std::min)(k, g_car.ptMaxK);
      k *= w;
      float rad[3] = {q.r * k, q.g * k, q.b * k};
      // lamps with a game point light (street lamps): downward cone below the lamp head; corona-only lights
      // (bridge road lights, signs, beacons): plain sphere where the corona is
      const bool cone = g_car.lampCone > 0.0f && !q.small;
      const Vec3 lp = cone ? Vec3{q.p.x, q.p.y, q.p.z - g_car.lampDrop} : q.p;
      addSpot(0x67A3D3C0FFEE4000ull ^ (static_cast<uint64_t>(q.key) << 12), lp, Vec3{0.0f, 0.0f, -1.0f}, rad,
              g_car.ptRadius, cone ? g_car.lampCone : 0.0f, cone ? g_car.lampSoft : 0.0f, cone ? 1.0f : 0.0f);
      drawBulb(q.p, q.r, q.g, q.b, w);
    }
    g_lampN = 0;
    const DWORD tl = GetTickCount();
    if (tl - g_lampLogTick > 60000) {
      g_lampLogTick = tl;
      logf("lamp world: lit lamp calls by the game %u, extra (off screen) %u, of them corona-only %u; entities in range "
           "max %u; far lamps %u; lights now %d; light calls sent %u reused %u", g_lampStat[0], g_lampStat[1],
           g_lampStat[2], g_lampStat[3], g_lampStat[4], g_dynLightN, g_lightSent, g_lightReused);
      g_lightSent = g_lightReused = 0;
      g_lampStat[0] = g_lampStat[1] = g_lampStat[2] = g_lampStat[3] = g_lampStat[4] = 0;
    }
  }

  if (g_car.points) {
    // Fade: the game adds lights only near the camera, so they pop in and out; each request is matched to the
    // nearest tracked light within 2 m (moving lights keep their track) and its weight ramps over PointFadeMs.
    const DWORD tnow = GetTickCount();
    const float dt = g_ptLastTick ? (std::min)((tnow - g_ptLastTick) / 1000.0f, 0.25f) : 0.0f;
    g_ptLastTick = tnow;
    const float step = g_car.ptFadeMs > 0 ? dt * 1000.0f / g_car.ptFadeMs : 1.0f;
    for (int j = 0; j < g_ptTrackN; ++j) g_ptTrack[j].seen = false;
    for (int i = 0; i < g_ptN; ++i) {
      const PtReq& q = g_pt[i];
      int best = -1;
      float bestD = 4.0f;
      for (int j = 0; j < g_ptTrackN; ++j) {
        if (g_ptTrack[j].seen) continue;
        const float dx = g_ptTrack[j].p.x - q.p.x, dy = g_ptTrack[j].p.y - q.p.y, dz = g_ptTrack[j].p.z - q.p.z;
        const float d = dx * dx + dy * dy + dz * dz;
        if (d < bestD) { bestD = d; best = j; }
      }
      if (best < 0) {
        if (g_ptTrackN >= kMaxTrack) continue;
        best = g_ptTrackN++;
        g_ptTrack[best].w = g_car.ptFadeMs > 0 ? 0.0f : 1.0f;
        g_ptTrack[best].id = ++g_ptNextId;
      }
      PtTrack& t = g_ptTrack[best];
      t.p = q.p; t.range = q.range; t.r = q.r; t.g = q.g; t.b = q.b; t.seen = true; t.lamp = q.lamp;
    }
    for (int j = 0; j < g_ptTrackN;) {
      PtTrack& t = g_ptTrack[j];
      t.w = t.seen ? (std::min)(1.0f, t.w + step) : (std::max)(0.0f, t.w - step);
      if (!t.seen && t.w <= 0.0f) { t = g_ptTrack[--g_ptTrackN]; continue; }
      ++j;
    }
    for (int j = 0; j < g_ptTrackN; ++j) {
      const PtTrack& t = g_ptTrack[j];
      if (t.w <= 0.0f) continue;
      const float k = g_car.ptRad * (t.range / g_car.ptRef) * (t.range / g_car.ptRef) * t.w;
      float kl = t.lamp ? k * g_car.lampGain : k;
      if (g_car.ptMaxK > 0.0f) kl = (std::min)(kl, g_car.ptMaxK);
      float rad[3] = {t.r * kl, t.g * kl, t.b * kl};
      const bool cone = t.lamp && g_car.lampCone > 0.0f;
      const Vec3 lp = cone ? Vec3{t.p.x, t.p.y, t.p.z - g_car.lampDrop} : t.p;
      addSpot(0x67A3D3C0FFEE2000ull ^ (static_cast<uint64_t>(t.id) << 16), lp, Vec3{0.0f, 0.0f, -1.0f}, rad,
              g_car.ptRadius, cone ? g_car.lampCone : 0.0f, cone ? g_car.lampSoft : 0.0f, cone ? 1.0f : 0.0f);
    }
    g_ptMax = (std::max)(g_ptMax, static_cast<unsigned>(g_ptN));
    g_ptN = 0;
    const DWORD now = GetTickCount();
    if (now - g_ptLogTick > 60000) {
      g_ptLogTick = now;
      char line[512];
      int n = snprintf(line, sizeof line, "point lights: max %u per frame; calls/used by site:", g_ptMax);
      for (int s = 0; s < g_ptSiteN && n < static_cast<int>(sizeof line) - 32; ++s)
        n += snprintf(line + n, sizeof line - n, " %X:%u/%u", static_cast<unsigned>(g_ptSite[s].site),
                      g_ptSite[s].calls, g_ptSite[s].used);
      logf("%s", line);
      g_ptMax = 0;
    }
  }

  if (!g_car.enabled) return;
  const DWORD now = GetTickCount();
  for (int i = 0; i < g_carReqN;) {  // drop requests the game stopped sending
    if (now - g_carReq[i].t > static_cast<DWORD>(g_car.holdMs)) g_carReq[i] = g_carReq[--g_carReqN];
    else ++i;
  }
  if (g_car.headSource) {
    for (int i = 0; i < g_headN;) {
      if (now - g_head[i].t > static_cast<DWORD>(g_car.holdMs)) g_head[i] = g_head[--g_headN];
      else ++i;
    }
    for (int i = 0; i < g_headN; ++i) {
      const HeadReq& q = g_head[i];
      const Vec3 fwd = at<Vec3>(q.veh + 0x14), up = at<Vec3>(q.veh + 0x24);
      const float fl = dot(fwd, fwd);
      if (fl < 0.9f || fl > 1.1f) continue;  // not a car matrix
      const float m = (std::max)(q.r, (std::max)(q.g, q.b));
      float rad[3] = {1.0f, 1.0f, 1.0f};
      if (m > 0.0f) { rad[0] = q.r / m; rad[1] = q.g / m; rad[2] = q.b / m; }
      for (int k = 0; k < 3; ++k) rad[k] *= g_car.headRad;
      const Vec3 dir = norm(add(fwd, up, -g_car.tilt));
      addSpot(0x67A3D3C0FFEE3000ull ^ (static_cast<uint64_t>(q.id) << 8), add(q.p, dir, g_car.headAhead), dir, rad,
              g_car.headRadius, g_car.headCone, g_car.headSoft, g_car.headFocus);
    }
  }
  float scale = 1.0f;
  if (g_car.cyclePeriod > 0) {
    const int phase = static_cast<int>((GetTickCount() / 1000u / static_cast<unsigned>(g_car.cyclePeriod)) % 3u);
    scale = phase == 0 ? 1.0f : phase == 1 ? 10.0f : 100.0f;
    if (phase != g_carCyclePhase) { g_carCyclePhase = phase; logf("car lights: scale x%g", scale); }
  }
  // fix22: the lamps where the game puts them - CVehicleModelInfo headlight dummy (model info + 0x74, read by
  // CAutomobile::PreRender at 0x53857C), mirrored in x; fixed offsets only if the dummy looks wrong.
  auto headlights = [&](uintptr_t veh, uint64_t h, float sc) {
    const Vec3 right = at<Vec3>(veh + 0x04), fwd = at<Vec3>(veh + 0x14), up = at<Vec3>(veh + 0x24);
    const Vec3 pos = at<Vec3>(veh + 0x34);
    float rad[3] = {g_car.headRad * sc, g_car.headRad * sc, g_car.headRad * sc};
    const Vec3 dir = norm(add(fwd, up, -g_car.tilt));
    Vec3 hl = {g_car.side, g_car.front, g_car.height};
    const uintptr_t mi = modelInfo(veh);
    if (mi) {
      const Vec3 dm = at<Vec3>(mi + 0x74);
      if (std::fabs(dm.x) < 3.0f && dm.y > 0.3f && dm.y < 8.0f && std::fabs(dm.z) < 3.0f) hl = {std::fabs(dm.x), dm.y, dm.z};
    }
    static short dummyModels[64];
    static unsigned dummyLogs = 0;
    const short mdl = at<short>(veh + 0x5C);
    bool seen = false;
    for (unsigned k = 0; k < dummyLogs; ++k) seen |= dummyModels[k] == mdl;
    if (!seen && dummyLogs < 64) {
      dummyModels[dummyLogs++] = mdl;
      logf("car headlights: veh %p model %d dummy (%.2f %.2f %.2f)%s", reinterpret_cast<void*>(veh), at<short>(veh + 0x5C),
           hl.x, hl.y, hl.z, mi ? "" : " (no model info - fixed offsets)");
    }
    const Vec3 c = add(add(pos, fwd, hl.y + g_car.headAhead), up, hl.z);
    addSpot(h ^ 1, add(c, right, -hl.x), dir, rad, g_car.headRadius, g_car.headCone, g_car.headSoft, g_car.headFocus);
    addSpot(h ^ 2, add(c, right, hl.x), dir, rad, g_car.headRadius, g_car.headCone, g_car.headSoft, g_car.headFocus);
    // fix46 (owner v56: red tail lights should give at least a little light): two weak red spots at the model's
    // tail-light dummy (model info + 0x80), aimed back and down; off since fix10 by a GPU-hang suspicion that v17
    // disproved. Fixed offsets when the dummy looks wrong.
    if (g_car.tailRad > 0.0f) {
      Vec3 tl = {hl.x, -g_car.rear, hl.z};
      if (mi) {
        const Vec3 dm = at<Vec3>(mi + 0x80);
        if (std::fabs(dm.x) < 3.0f && dm.y < -0.3f && dm.y > -9.0f && std::fabs(dm.z) < 3.0f) tl = {std::fabs(dm.x), dm.y, dm.z};
      }
      float tr[3] = {g_car.tailRad * sc, 0.06f * g_car.tailRad * sc, 0.04f * g_car.tailRad * sc};
      const Vec3 tdir = norm(add(Vec3{-fwd.x, -fwd.y, -fwd.z}, up, -0.35f));
      const Vec3 tc = add(add(pos, fwd, tl.y - 0.15f), up, tl.z);
      addSpot(h ^ 5, add(tc, right, -tl.x), tdir, tr, 0.06f, g_car.tailCone, 0.6f, 1.0f);
      addSpot(h ^ 6, add(tc, right, tl.x), tdir, tr, 0.06f, g_car.tailCone, 0.6f, 1.0f);
    }
  };
  if (g_car.carPool && g_autoVtbl) {
    // fix23: every car of the vehicle pool (CPools 0x943294, 0x5A8 per slot) within CarRange. Lights on by the
    // game's rule of CAutomobile::PreRender (0x5381E7): after 20:00 / before 7:00 with a per-car minute
    // (random seed +0x5A & 63), or seed / 50000 below fog (0x885AA4) or wet roads (0x8F60AC); abandoned cars
    // (status 4) keep their flag (+0x1F5 bit 6), wrecked (5) never; models 122/126/131 have none.
    const uintptr_t pool = at<uintptr_t>(0x943294);
    const uintptr_t ents = pool ? at<uintptr_t>(pool) : 0, flags = pool ? at<uintptr_t>(pool + 4) : 0;
    const int n = pool ? at<int>(pool + 8) : 0;
    const Vec3 cam = at<Vec3>(0x6FACF8 + 0x34);
    const unsigned hr = at<uint8_t>(0x95CF5F), mn = at<uint8_t>(0x95CF80);
    const float fog = at<float>(0x885AA4), wet = at<float>(0x8F60AC), ks = at<float>(0x600578);
    static DWORD poolLogTick = 0;
    int lit = 0, autos = 0, other = 0, parked = 0, wrecked = 0, beyond = 0, offRule = 0;
    int pReason = -1;  // fix30 diag: player's car this frame: -1 none in pool, 0 lit, 1 model, 2 wrecked, 3 off, 4 beyond, 5 matrix
    for (int i = 0; ents && flags && n > 0 && n <= 1000 && i < n; ++i) {
      if (at<uint8_t>(flags + i) & 0x80) continue;
      const uintptr_t v = ents + 0x5A8u * static_cast<unsigned>(i);
      if (at<uintptr_t>(v) != g_autoVtbl) { ++other; continue; }
      ++autos;
      const int model = at<short>(v + 0x5C);
      const unsigned status = at<uint8_t>(v + 0x50) >> 3;
      if (model == 122 || model == 126 || model == 131) { if (status == 0) pReason = 1; continue; }
      if (status == 5) { ++wrecked; if (status == 0) pReason = 2; continue; }
      const unsigned seed = at<uint16_t>(v + 0x5A);
      const bool rule = hr > 20 || (hr > 19 && mn > (seed & 63)) || hr < 7 || (hr < 8 && mn < (seed & 63)) ||
                        seed * ks < fog || seed * ks < wet;
      const bool on = status == 4 ? (at<uint8_t>(v + 0x1F5) & 0x40) != 0 : rule;
      if (status == 0) {  // fix27: the player's car (owner v35: his own headlights do not light)
        static DWORD playerLogTick = 0;
        if (GetTickCount() - playerLogTick > 3000) {
          playerLogTick = GetTickCount();
          const Vec3 pp = at<Vec3>(v + 0x34), ff = at<Vec3>(v + 0x14);
          logf("player car: veh %p model %d on %d (rule %d, game flag %d) pos (%.1f %.1f %.1f) fwd (%.2f %.2f %.2f) "
               "cam dist %.1f lights so far %d", reinterpret_cast<void*>(v), model, on, rule,
               (at<uint8_t>(v + 0x1F5) & 0x40) != 0, pp.x, pp.y, pp.z, ff.x, ff.y, ff.z,
               std::sqrt((pp.x - cam.x) * (pp.x - cam.x) + (pp.y - cam.y) * (pp.y - cam.y) + (pp.z - cam.z) * (pp.z - cam.z)),
               g_dynLightN);
        }
      }
      if (!on) { ++(status == 4 ? parked : offRule); if (status == 0) pReason = 3; continue; }
      const Vec3 p = at<Vec3>(v + 0x34);
      const float dx = p.x - cam.x, dy = p.y - cam.y, dz = p.z - cam.z;
      if (dx * dx + dy * dy + dz * dz > g_car.carRange * g_car.carRange) { ++beyond; if (status == 0) pReason = 4; continue; }
      const float fl = dot(at<Vec3>(v + 0x14), at<Vec3>(v + 0x14));
      if (fl < 0.9f || fl > 1.1f) { if (status == 0) pReason = 5; continue; }
      headlights(v, 0x67A3D3C0FFEE5000ull ^ (static_cast<uint64_t>(v) << 8), scale);
      if (status == 0) pReason = 0;
      ++lit;
    }
    {  // fix30 diag (owner v38: his own headlights drop out): every change of the player's car light state
      static int lastReason = -2;
      static unsigned since = 0, diagN = 0;
      if (pReason != lastReason) {
        static const char* names[] = {"no car", "LIT", "model without lights", "wrecked", "OFF by rule", "beyond range", "bad matrix"};
        if (diagN < 300) { ++diagN; logf("player lights f%u: %s (was %s for %u frames), dyn lights %d", g_frame, names[pReason + 1], lastReason >= -1 ? names[lastReason + 1] : "-", g_frame - since, g_dynLightN); }
        lastReason = pReason;
        since = g_frame;
      }
    }
    if (GetTickCount() - poolLogTick > 20000) {
      poolLogTick = GetTickCount();
      logf("car pool at %02u:%02u: lit %d; cars %d (other vehicles %d), parked unlit %d, off by rule %d, wrecked %d, "
           "beyond %g %d; untextured car draws paint %u glass %u", hr, mn, lit, autos, other, parked, offRule, wrecked,
           g_car.carRange, beyond, g_untexDraws[0], g_untexDraws[1]);
    }
  }
  for (int i = 0; i < g_carReqN; ++i) {
    const CarReq& q = g_carReq[i];
    const Vec3 right = at<Vec3>(q.veh + 0x04), fwd = at<Vec3>(q.veh + 0x14), up = at<Vec3>(q.veh + 0x24);
    const Vec3 pos = at<Vec3>(q.veh + 0x34);
    const float fl = dot(fwd, fwd);
    if (fl < 0.9f || fl > 1.1f) continue;  // not a car matrix: layout assumption wrong
    const Vec3 d = {q.pool.x - pos.x, q.pool.y - pos.y, q.pool.z - pos.z};
    const bool front = dot(d, fwd) > 0.0f;
    if (g_carLogged < 4) {
      ++g_carLogged;
      logf("car light: veh %p id %X pos (%.1f %.1f %.1f) fwd (%.2f %.2f %.2f) pool (%.1f %.1f %.1f) rgb (%.2f %.2f %.2f) %s",
           reinterpret_cast<void*>(q.veh), static_cast<unsigned>(q.id), pos.x, pos.y, pos.z, fwd.x, fwd.y, fwd.z,
           q.pool.x, q.pool.y, q.pool.z, q.r, q.g, q.b, front ? "front" : "rear");
    }
    const uint64_t h = 0x67A3D3C0FFEE1000ull ^ (static_cast<uint64_t>(q.id) << 8);
    if (front) {
      if (g_car.headSource || (g_car.carPool && g_autoVtbl)) continue;  // fix19 coronas / fix23 vehicle pool
      headlights(q.veh, h, scale);
    } else if (g_car.rearRad > 0.0f) {
      float rad[3] = {g_car.rearRad * scale, 0.05f * g_car.rearRad * scale, 0.05f * g_car.rearRad * scale};
      const Vec3 c = add(add(pos, fwd, -g_car.rear), up, g_car.height);
      // Remix rejects a shaping direction that is not normalized (car matrices are only ~unit length)
      addSpot(h ^ 3, c, norm(Vec3{-fwd.x, -fwd.y, -fwd.z}), rad, g_car.headRadius, 70.0f, 0.5f, 1.0f);
    }
  }
}

float g_lodWas = -1.0f;
unsigned g_clipLogs = 0;
float    g_gameFarClip = 0.0f;   // timecycle far clip of this frame, before FarClip
float    g_lastFogM = -1.0f;
unsigned g_fogLogs = 0;

// Remix skips the game's D3D fog while volumetrics are on, and RW ties the D3D fog end to the far clip, which
// FarClip raises. Feed the volumetric medium from the game's own far clip instead (rtx.conf sets its colour).
// fix25: the mod's emissive materials (neon, strip lights, night windows) at full strength at night, EmissiveDay by
// day; ramps 18-21 and 5-8 h on the game clock (0x95CF5F hours, 0x95CF80 minutes).
// fix28 (owner: twice the traffic): CCarCtrl::CarDensityMultiplier 0x5EC8B4 / MaxNumberOfCarsInUse 0x5EC8B8
// (exe 1.1: 1.0 / 12) and CPopulation::PedDensityMultiplier 0x5FA354 / MaxNumberOfPedsInUse 0x5FA35C (1.0 / 25),
// addresses from plugin-sdk for 1.1, defaults read from gta3.exe. Mission scripts set the multipliers themselves
// (SET_CAR/PED_DENSITY_MULTIPLIER): a value we did not write is the script's new base and gets scaled again.
struct TrafficVar { uintptr_t a; bool isInt; float base, wrote; };
// fix31 (owner v39: cars and peds still appear out of thin air): every reader of TheCamera.GenerationDistMultiplier
// (0x6FADE8: car spawn 120 m, removal 90/130 m, parked car generators 120 m, ped spawn 50/40 m and removal 65/51 m,
// vehicle LOD 70/90/60/150 m and fade 100 m in CVisibilityPlugins::SetRenderWareCamera) reads g_genDist instead,
// which is the game's value x GenerationScale. The game rewrites 0x6FADE8 every frame from FOV and aspect.
// fix32 (owner v40: the cars are gone - pool 1-9 of 48 with x1.6): car readers have their own scale (default 1),
// the ped readers keep GenerationScale.
float g_genDist = 1.0f, g_carGenDist = 1.0f;
void patchGenerationDist() {
  static const uintptr_t carSites[] = {0x4168F9, 0x41691D, 0x41699E, 0x4169C2, 0x416A35, 0x416AA8, 0x417ACB, 0x417B52,
                                       0x418577, 0x528EEB, 0x5430D9};
  static const uintptr_t pedSites[] = {0x4F3B33, 0x4F3B4A, 0x4F4018, 0x4F404A};
  const float base = at<float>(0x6FADE8) > 0.1f ? at<float>(0x6FADE8) : 1.0f;  // 0 before the camera exists
  g_genDist = base * g_cfg.genScale; g_carGenDist = base * g_cfg.carGenScale;
  int n = 0;
  for (int grp = 0; grp < 2; ++grp)
  for (uintptr_t s : grp ? std::vector<uintptr_t>(std::begin(pedSites), std::end(pedSites)) : std::vector<uintptr_t>(std::begin(carSites), std::end(carSites))) {
    if ((grp ? g_cfg.genScale : g_cfg.carGenScale) == 1.0f) continue;
    float* var = grp ? &g_genDist : &g_carGenDist;
    const uint8_t op = at<uint8_t>(s), modrm = at<uint8_t>(s + 1);
    if (!((op == 0xD8 && modrm == 0x0D) || (op == 0xD9 && modrm == 0x05)) || at<uint32_t>(s + 2) != 0x6FADE8) {
      logf("generation distance: 0x%X is not fmul/fld [0x6FADE8] - skipped", s); continue;
    }
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(s + 2), 4, PAGE_EXECUTE_READWRITE, &old)) continue;
    at<uint32_t>(s + 2) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(var));
    VirtualProtect(reinterpret_cast<void*>(s + 2), 4, old, &old);
    ++n;
  }
  FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
  logf("generation distance: %d readers scaled (cars x%g, peds x%g)", n, g_cfg.carGenScale, g_cfg.genScale);
}
void updateTraffic() {
  if (g_cfg.genScale != 1.0f || g_cfg.carGenScale != 1.0f) {
    const float base = at<float>(0x6FADE8) > 0.1f ? at<float>(0x6FADE8) : 1.0f;
    g_genDist = base * g_cfg.genScale; g_carGenDist = base * g_cfg.carGenScale;
    static unsigned last = 0;
    if (g_frame - last > 3600) { last = g_frame; logf("generation distance: game %.3f, car spawn %.0f m, ped spawn %.0f m", at<float>(0x6FADE8), 120.0f * g_carGenDist, 50.0f * g_genDist); }
  }
  static TrafficVar v[4] = {{0x5EC8B4, false, -1, -1}, {0x5EC8B8, true, -1, -1}, {0x5FA354, false, -1, -1}, {0x5FA35C, true, -1, -1}};
  const float k[4] = {g_cfg.carDensity, g_cfg.carDensity, g_cfg.pedDensity, g_cfg.pedDensity};
  for (int i = 0; i < 4; ++i) {
    if (k[i] == 1.0f) continue;
    const float now = v[i].isInt ? static_cast<float>(at<int>(v[i].a)) : at<float>(v[i].a);
    if (now == v[i].wrote) continue;  // still ours
    v[i].base = now;
    const float want = now * k[i];
    if (v[i].isInt) { at<int>(v[i].a) = static_cast<int>(want + 0.5f); v[i].wrote = static_cast<float>(at<int>(v[i].a)); }
    else { at<float>(v[i].a) = want; v[i].wrote = want; }
    logf("traffic: %s base %g -> %g", i == 0 ? "car density" : i == 1 ? "max cars" : i == 2 ? "ped density" : "max peds",
         now, v[i].wrote);
  }
}
float g_lastEmissive = -1.0f, g_lastExposure = 100.0f;
void updateEmissive() {
  if (g_cfg.emissiveDay <= 0.0f && g_cfg.nightExposure == 0.0f) return;
  const float h = at<uint8_t>(0x95CF5F) + at<uint8_t>(0x95CF80) / 60.0f;
  float night = h >= 21.0f || h < 5.0f ? 1.0f : h >= 8.0f && h < 18.0f ? 0.0f : h >= 18.0f ? (h - 18.0f) / 3.0f
                                                                                          : (8.0f - h) / 3.0f;
  // fix26: night a bit darker than auto exposure makes it - exposure bias ramps with the same clock
  if (g_cfg.nightExposure != 0.0f) {
    const float ev = g_cfg.exposureBase + g_cfg.nightExposure * night;
    if (std::fabs(ev - g_lastExposure) > 0.02f) {
      setOption("rtx.tonemap.exposureBias", ev);
      static unsigned evLogs = 0;
      if (evLogs < 30) { ++evLogs; logf("exposure bias: %.2f at %.2f h", ev, h); }
      g_lastExposure = ev;
    }
  }
  if (g_cfg.emissiveDay <= 0.0f) return;
  const float v = g_cfg.emissiveDay + (1.0f - g_cfg.emissiveDay) * night;
  if (!changed(g_lastEmissive, v, 0.02f)) return;
  setOption("rtx.emissiveIntensity", v);
  static unsigned logs = 0;
  if (logs < 30) { ++logs; logf("emissive: %.2f at %.2f h", v, h); }
  g_lastEmissive = v;
}

// fix42 (owner: wet surfaces, idea from the FEAR port's wet floors): Remix 1.6.1 has no wetness, but its global
// opaque-material scales can be changed at runtime. Wetness follows the game's rain (0x8E2CB0): wets in ~20 s,
// dries in ~2 min; roughness and albedo of every opaque surface scale down with it (glossier, darker).
void updateWet() {
  if (g_cfg.wetRough <= 0.0f && g_cfg.wetDark <= 0.0f) return;
  static float wet = 0.0f, lastSet = -1.0f;
  static DWORD last = 0;
  const DWORD now = GetTickCount();
  const float dt = last ? (std::min)((now - last) / 1000.0f, 0.5f) : 0.0f;
  last = now;
  const float rain = Rain();
  if (rain > 0.1f) wet = (std::min)(1.0f, wet + dt / 20.0f * (std::min)(1.0f, rain));
  else wet = (std::max)(0.0f, wet - dt / 120.0f);
  if (std::fabs(wet - lastSet) < 0.02f && !(wet == 0.0f && lastSet != 0.0f)) return;
  setOption("rtx.opaqueMaterial.roughnessScale", 1.0f - g_cfg.wetRough * wet);
  setOption("rtx.opaqueMaterial.albedoScale", 1.0f - g_cfg.wetDark * wet);
  static unsigned logs = 0;
  if (logs < 40) { ++logs; logf("wet: %.2f (rain %.2f) -> roughnessScale %.2f albedoScale %.2f", wet, rain,
                                1.0f - g_cfg.wetRough * wet, 1.0f - g_cfg.wetDark * wet); }
  lastSet = wet;
}

void updateFog() {
  if (g_cfg.fog != 1 || g_gameFarClip <= 0.0f) return;
  float units = g_cfg.fogK * g_gameFarClip + g_cfg.fogB;
  if (units < 20.0f) units = 20.0f;
  const float metres = units / 100.0f;  // Remix metres = 100 units at sceneScale 1
  if (!changed(g_lastFogM, metres, 0.02f)) return;
  setOption("rtx.volumetrics.transmittanceMeasurementDistanceMeters", metres);
  if (g_fogLogs < 40) { ++g_fogLogs; logf("fog: game far clip %g -> transmittance distance %g units", g_gameFarClip, units); }
  g_lastFogM = metres;
}

// Draw distance: written every frame (the menu and the timecycle overwrite them). Each write is guarded by
// a plausible current value, so a wrong address is logged and left alone.
void applyDrawDistance() {
  if (g_cfg.lodScale > 0.0f) {
    float& lod = at<float>(0x5F7054);
    if (g_lodWas < 0.0f) {
      g_lodWas = lod;
      const bool ok = lod >= 0.5f && lod <= 2.0f;
      logf("draw distance: ms_lodDistScale was %g -> %g%s", lod, g_cfg.lodScale, ok ? "" : " (implausible - left alone)");
      if (!ok) g_cfg.lodScale = 0.0f;
    }
    if (g_cfg.lodScale > 0.0f && lod != g_cfg.lodScale && lod >= 0.5f && lod <= 2.0f) lod = g_cfg.lodScale;
  }
  {
    const float clip = at<float>(0x8F608C);  // CTimeCycle::Update rewrites it every frame from timecyc.dat
    if (clip >= 20.0f && clip <= 5000.0f) g_gameFarClip = clip;  // read before the raise below
  }
  if (g_cfg.farClip > 0.0f) {
    float& clip = at<float>(0x8F608C);
    if (clip >= 20.0f && clip < g_cfg.farClip) {
      if (g_clipLogs < 3) { ++g_clipLogs; logf("draw distance: far clip %g -> %g", clip, g_cfg.farClip); }
      clip = g_cfg.farClip;
    }
  }
  if (g_cfg.streamMB > 0) {
    uint32_t& mem = at<uint32_t>(0x880F3C);
    const uint32_t want = static_cast<uint32_t>(g_cfg.streamMB) << 20;
    static bool logged = false;
    if (!logged) { logged = true; logf("streaming memory now %u bytes (%u MB), want %d MB", mem, mem >> 20, g_cfg.streamMB); }
    if (mem >= 0x3200000u && mem < want) { logf("streaming memory %u MB -> %d MB", mem >> 20, g_cfg.streamMB); mem = want; }
  }
}

// CVisibilityPlugins::SetRenderWareCamera (1.1 EN 0x528E90) recomputes the squared vehicle/ped LOD, fade and
// component-cull distances from TheCamera.LODDistMultiplier on every render camera set. Overwritten right after.
// Squares of 20/70/90/100/60/150/25/60/70 m at multiplier 1; a value outside 100..1e6 means a wrong address.
uintptr_t g_origSetRwCam = 0;
bool g_lodLogged = false;
void __cdecl hookSetRwCamera(void* cam) {
  reinterpret_cast<void(__cdecl*)(void*)>(g_origSetRwCam)(cam);
  if (g_cfg.lodMax <= 0.0f) return;
  static const uintptr_t kDist[] = {0x8F2C78, 0x885AD8, 0x885AE0, 0x8E2864, 0x8E2B38, 0x8E2B40, 0x8F2C88, 0x8F2C8C, 0x8E2CE8};
  if (!g_lodLogged) {
    g_lodLogged = true;
    bool ok = true;
    // vehicle distances scale with GenerationDistMultiplier, still 0 on the first (loading) call: allow 0 there
    for (int i = 0; i < 9; ++i) {
      const float v = at<float>(kDist[i]);
      const bool lodMult = i == 0 || i >= 6;  // cull comps and ped distances use LODDistMultiplier (never 0)
      ok = ok && v <= 1.0e6f && (lodMult ? v >= 100.0f : v >= 0.0f);
    }
    logf("LOD distances (sq) cull %g veh %g/%g fade %g big %g/%g ped %g/%g fade %g, x%g each%s", at<float>(kDist[0]),
         at<float>(kDist[1]), at<float>(kDist[2]), at<float>(kDist[3]), at<float>(kDist[4]), at<float>(kDist[5]),
         at<float>(kDist[6]), at<float>(kDist[7]), at<float>(kDist[8]), g_cfg.lodMax,
         ok ? "" : " (implausible - left alone)");
    if (!ok) { g_cfg.lodMax = 0.0f; return; }
  }
  // scale, not overwrite: the game compares them against each other (hi < lo < fade), equal values broke that
  for (uintptr_t a : kDist) at<float>(a) *= g_cfg.lodMax * g_cfg.lodMax;
}

// RenderWare D3D8 keeps its own deferred state cache: RwD3D8SetRenderState (1.1 EN 0x5B3FB0) and
// RwD3D8SetTextureStageState (0x5B4020) store the wanted value (RS 0x6622F0 + 8*state, TSS 0x6618A8 +
// 8*(stage*32+type)) and the draw wrappers flush it. Going through them keeps that cache consistent.
inline int rwSetRS(uint32_t st, uint32_t v) { return reinterpret_cast<int(__cdecl*)(uint32_t, uint32_t)>(0x5B3FB0)(st, v); }
inline int rwSetTSS(uint32_t stage, uint32_t type, uint32_t v) {
  return reinterpret_cast<int(__cdecl*)(uint32_t, uint32_t, uint32_t)>(0x5B4020)(stage, type, v);
}
inline uint32_t rwRS(uint32_t st) { return at<uint32_t>(0x6622F0 + 8 * st); }
inline uint32_t rwTSS(uint32_t stage, uint32_t type) { return at<uint32_t>(0x6618A8 + 8 * (stage * 32 + type)); }
constexpr uint32_t kRsLighting = 137, kRsDiffuseSrc = 145, kRsTFactor = 60;
constexpr uint32_t kTssColorOp = 1, kTssColorArg2 = 3, kTssAlphaOp = 4, kTssAlphaArg2 = 6;
constexpr uint32_t kTaDiffuse = 0, kTaTFactor = 3, kTopSelectArg1 = 2, kTopModulate = 4;

// Material colour: the atomic render callback (draw loop 1.1 EN 0x5DFDA2) passes each mesh's material colour to
// RwD3D8SetSurfaceProperties (0x5BB750), which puts it in D3DMATERIAL8 for D3D lighting (diffuse source MATERIAL).
// Remix ignores D3DMATERIAL and maps D3DTA_DIFFUSE with diffuse source MATERIAL to nothing, so car paint (the
// per-car body colour) and the alpha of glass were lost: cars showed the bare texture and windows were opaque.
// Remix does take D3DRS_TEXTUREFACTOR when a stage argument selects it. For lit meshes with a non-white modulated
// material colour the diffuse arguments of stage 0 point at TFACTOR = that colour for this one draw, restored
// right after it (hooks on the two draw calls of the loop).
struct TfSave { bool on; uint32_t arg2c, arg2a, aop, tf; } g_tf = {};
struct MatPending { bool on; bool fx; uint8_t rgba[4]; const char* tex; } g_mat = {};
void untexRestore();  // fix57, defined with the device helpers below
unsigned g_fxCalls = 0, g_fxPending = 0, g_fxApplied = 0, g_skipSrc = 0, g_skipUnlit = 0, g_loopApplied = 0;
struct FxSeen { uint32_t rgba; const char* tex; } g_fxSeen[64];
int g_fxSeenN = 0;
uintptr_t g_origSurf = 0, g_origDrawIdx = 0, g_origDraw = 0;
unsigned  g_tfDraws = 0, g_tfLogs = 0;

void tfRestore() {
  untexRestore();
  if (!g_tf.on) return;
  g_tf.on = false;
  rwSetTSS(0, kTssColorArg2, g_tf.arg2c);
  rwSetTSS(0, kTssAlphaArg2, g_tf.arg2a);
  rwSetTSS(0, kTssAlphaOp, g_tf.aop);
  rwSetRS(kRsTFactor, g_tf.tf);
}

constexpr uint32_t kRsAlphaBlend = 27;
uint32_t g_alphaSeen[48] = {};
int      g_alphaSeenN = 0;
void noteAlphaMat(const uint8_t* rgba) {  // each distinct translucent material colour once, with its draw state
  uint32_t c;
  memcpy(&c, rgba, 4);
  for (int i = 0; i < g_alphaSeenN; ++i) if (g_alphaSeen[i] == c) return;
  if (g_alphaSeenN >= 48) return;
  g_alphaSeen[g_alphaSeenN++] = c;
  logf("matcolor alpha: rgba %u %u %u %u lighting %u blend %u colorop %u alphaop %u", rgba[0], rgba[1], rgba[2], rgba[3],
       rwRS(kRsLighting), rwRS(kRsAlphaBlend), rwTSS(0, kTssColorOp), rwTSS(0, kTssAlphaOp));
}

// fix14 (v22, owner 12.12: fire, smoke, raindrops and lamp glows show through characters; coronas as solid
// squares): CSprite projects every particle/corona to the screen itself and flushes them as RwIm2D (pretransformed,
// 1/rhw = camera depth) - Remix puts such draws over the frame without depth. The flush (CSprite::FlushSpriteBuffer
// 0x51C750) is redirected: each vertex goes back to camera space (x/W*z, y/H*z, z; CSprite::CalcScreenCoors 0x51C5D0
// with TheCamera's view matrix 0x7095F0) and to the world, and the quads are drawn as RwIm3D, so Remix traces them
// as translucent geometry occluded by the scene. Same render states, texture and vertex colours.
struct Im2DV { float x, y, z, rhw; uint32_t col; float u, v; };
struct Im3DV { float x, y, z, nx, ny, nz; uint32_t col; float u, v; };
Im3DV    g_s3d[4096];
uint16_t g_s3dIdx[4096];
uintptr_t g_origSpriteIm2D = 0;
unsigned g_spriteFlushes = 0, g_spriteVerts = 0;

// --- fix19 (owner v27: corona halos, no clouds, horizon a visible gradient, no rain) ----------------------------
// Remix 1.6.1 facts this rests on (d3d9_rtx.cpp, rtx_types.cpp, composite.slang):
//  * a dome light replaces the whole visible sky, so Dome=2 painted the horizon as a wide gradient;
//  * a draw whose viewport MinZ >= rtx.skyMinZThreshold (1.0) is "sky": rasterized into the sky matte (what primary
//    misses show) and the sky probe (what indirect rays see). The game's own sky rects, clouds, sun and moon are
//    re-issued as world-space Im3D with MinZ = MaxZ = 1, so the visible sky is the original one;
//  * an orthographic draw with z-write off starts the RT frame; everything after it is plain raster over the traced
//    image (no depth). Coronas, the auto-aim marker and rain are moved behind such a draw at the end of RenderEffects
//    and look as in the original; a corona hidden behind buildings or cars is dropped by the game's own LOS test.
inline void rwSet(uint32_t st, uintptr_t v) { reinterpret_cast<int(__cdecl*)(uint32_t, uintptr_t)>(0x5A4680)(st, v); }
inline uintptr_t rwGet(uint32_t st) {
  uintptr_t v = 0;
  reinterpret_cast<int(__cdecl*)(uint32_t, uintptr_t*)>(0x5A46D0)(st, &v);
  return v;
}
constexpr uint32_t kRwRaster = 1, kRwZTest = 6, kRwZWrite = 8, kRwSrcBlend = 10, kRwDstBlend = 11, kRwVtxAlpha = 12,
                   kRwFog = 14, kRwCull = 20;
inline void* d3dDev() { return at<void*>(0x662EF0); }  // IDirect3DDevice8* (RwD3D8 1.1 EN)
template <typename F> F d3dFn(void* dev, int idx) { return reinterpret_cast<F>((*reinterpret_cast<void***>(dev))[idx]); }
struct D3DVP8 { DWORD x, y, w, h; float minZ, maxZ; };
using Im2DFn = int(__cdecl*)(int, Im2DV*, int);
inline Im2DFn rwIm2D() { return reinterpret_cast<Im2DFn>(0x5A46F0); }

struct Unproj { float i[9]; float tx, ty, tz, w, h; bool ok; };
Unproj makeUnproj() {
  Unproj u = {};
  const float* M = reinterpret_cast<const float*>(0x7095F0);
  const float a = M[0], b = M[4], c = M[8], d = M[1], e = M[5], f = M[9], g = M[2], h = M[6], k = M[10];
  const float det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
  const int W = at<int>(0x8F4420), H = at<int>(0x8F4424);
  if (std::fabs(det) < 1e-12f || W <= 0 || H <= 0) return u;
  const float id = 1.0f / det;
  const float m[9] = {(e * k - f * h) * id, (c * h - b * k) * id, (b * f - c * e) * id,
                      (f * g - d * k) * id, (a * k - c * g) * id, (c * d - a * f) * id,
                      (d * h - e * g) * id, (b * g - a * h) * id, (a * e - b * d) * id};
  memcpy(u.i, m, sizeof m);
  u.tx = M[12]; u.ty = M[13]; u.tz = M[14];
  u.w = static_cast<float>(W); u.h = static_cast<float>(H);
  u.ok = true;
  return u;
}
// screen (x, y) at camera depth zp -> world; zp = 0 gives the camera position
inline Vec3 unproj(const Unproj& u, float sx, float sy, float zp) {
  const float cx = sx / u.w * zp - u.tx, cy = sy / u.h * zp - u.ty, cz = zp - u.tz;
  return {u.i[0] * cx + u.i[1] * cy + u.i[2] * cz, u.i[3] * cx + u.i[4] * cy + u.i[5] * cz,
          u.i[6] * cx + u.i[7] * cy + u.i[8] * cz};
}
inline void drawIm3D(int prim, int n, const uint16_t* idx, int ni) {
  if (!reinterpret_cast<void*(__cdecl*)(void*, int, void*, int)>(0x5B69E0)(g_s3d, n, nullptr, 1)) return;
  reinterpret_cast<int(__cdecl*)(int, const uint16_t*, int)>(0x5B6AE0)(prim, idx, ni);
  reinterpret_cast<int(__cdecl*)()>(0x5B6AB0)();
}

// ---- sky pass
int       g_skyDepth = 0;
D3DVP8    g_skyVp = {};
bool      g_skyVpOk = false;
uintptr_t g_skyPrimSave = 0, g_skyIdxSave = 0;
unsigned  g_skyDraws = 0, g_skyLogs = 0;
int skyDraw(int prim, const Im2DV* v, int n, const uint16_t* idx, int ni) {
  if (!v || n <= 0 || n > 4096) return 1;
  const Unproj u = makeUnproj();
  if (!u.ok) return 1;
  const Vec3 cam = unproj(u, 0.0f, 0.0f, 0.0f);
  for (int i = 0; i < n; ++i) {
    const Vec3 p = unproj(u, v[i].x, v[i].y, 1.0f);
    const Vec3 d = norm(Vec3{p.x - cam.x, p.y - cam.y, p.z - cam.z});
    Im3DV& o = g_s3d[i];
    o.x = cam.x + d.x * g_cfg.skyDist;
    o.y = cam.y + d.y * g_cfg.skyDist;
    o.z = cam.z + d.z * g_cfg.skyDist;
    o.nx = o.ny = 0.0f;
    o.nz = 1.0f;
    o.col = v[i].col;
    o.u = v[i].u;
    o.v = v[i].v;
    g_s3dIdx[i] = static_cast<uint16_t>(i);
  }
  ++g_skyDraws;
  if (g_skyLogs < 6) {
    ++g_skyLogs;
    logf("sky pass: draw prim %d, %d verts%s, v0 screen (%.0f %.0f) col %08X raster %p", prim, n, idx ? " indexed" : "",
         v[0].x, v[0].y, v[0].col, reinterpret_cast<void*>(rwGet(kRwRaster)));
  }
  drawIm3D(prim, n, idx ? idx : g_s3dIdx, idx ? ni : n);
  return 1;
}
int __cdecl skyIm2D(int prim, Im2DV* v, int n) { return skyDraw(prim, v, n, nullptr, 0); }
int __cdecl skyIm2DIdx(int prim, Im2DV* v, int n, uint16_t* idx, int ni) { return skyDraw(prim, v, n, idx, ni); }

void skyBegin() {
  if (g_skyDepth++) return;
  g_skyVpOk = false;
  if (void* dev = d3dDev()) {
    if (d3dFn<long(__stdcall*)(void*, D3DVP8*)>(dev, 41)(dev, &g_skyVp) == 0) {  // GetViewport
      D3DVP8 vp = g_skyVp;
      vp.minZ = 1.0f;
      vp.maxZ = 1.0f;
      g_skyVpOk = d3dFn<long(__stdcall*)(void*, const D3DVP8*)>(dev, 40)(dev, &vp) == 0;  // SetViewport
    }
  }
  if (const uintptr_t eng = at<uintptr_t>(0x661228)) {
    g_skyPrimSave = at<uintptr_t>(eng + 0x30);
    g_skyIdxSave = at<uintptr_t>(eng + 0x34);
    at<uintptr_t>(eng + 0x30) = reinterpret_cast<uintptr_t>(&skyIm2D);
    at<uintptr_t>(eng + 0x34) = reinterpret_cast<uintptr_t>(&skyIm2DIdx);
  }
}
void skyEnd() {
  if (--g_skyDepth) return;
  if (const uintptr_t eng = at<uintptr_t>(0x661228)) {
    if (g_skyPrimSave) at<uintptr_t>(eng + 0x30) = g_skyPrimSave;
    if (g_skyIdxSave) at<uintptr_t>(eng + 0x34) = g_skyIdxSave;
  }
  if (g_skyVpOk) {
    void* dev = d3dDev();
    if (dev) d3dFn<long(__stdcall*)(void*, const D3DVP8*)>(dev, 40)(dev, &g_skyVp);
  }
}

// Full sphere behind the game's rects, so the sky probe (GI, reflections) holds the whole sky and not only the part
// on screen: timecycle bottom colour up to the horizon, blended to the top colour over SkyBand degrees.
uint16_t g_sphereIdx[2048];
void drawSkySphere() {
  const Unproj u = makeUnproj();
  if (!u.ok) return;
  const Vec3 cam = unproj(u, 0.0f, 0.0f, 0.0f);
  const int top[3] = {SkyTopR(), SkyTopG(), SkyTopB()};
  const int bot[3] = {SkyBotR(), SkyBotG(), SkyBotB()};
  const float b = g_cfg.skyBand;
  float el[16];
  int R = 0;
  el[R++] = -90.0f; el[R++] = -10.0f; el[R++] = 0.0f;
  for (int i = 1; i <= 5; ++i) el[R++] = b * i / 5.0f;
  for (int i = 1; i <= 3; ++i) { const float e = b + (90.0f - b) * i / 3.0f; if (e > el[R - 1] + 0.5f) el[R++] = e; }
  constexpr int S = 24;
  int nv = 0;
  for (int r = 0; r < R; ++r) {
    const float t = el[r] <= 0.0f ? 0.0f : (std::min)(el[r] / b, 1.0f);
    const float s = t * t * (3.0f - 2.0f * t);
    uint32_t c[3];
    for (int k = 0; k < 3; ++k) c[k] = static_cast<uint32_t>(clampf(bot[k] + (top[k] - bot[k]) * s, 0.0f, 255.0f));
    const uint32_t col = 0xFF000000u | (c[0] << 16) | (c[1] << 8) | c[2];
    const float er = el[r] * 0.01745329f;
    for (int a = 0; a <= S; ++a) {
      const float az = a * 6.2831853f / S;
      Im3DV& o = g_s3d[nv++];
      o.x = cam.x + std::cos(er) * std::cos(az) * g_cfg.skyDist;
      o.y = cam.y + std::cos(er) * std::sin(az) * g_cfg.skyDist;
      o.z = cam.z + std::sin(er) * g_cfg.skyDist;
      o.nx = o.ny = 0.0f;
      o.nz = 1.0f;
      o.col = col;
      o.u = o.v = 0.0f;
    }
  }
  int ni = 0;
  for (int r = 0; r + 1 < R; ++r)
    for (int a = 0; a < S; ++a) {
      const uint16_t p0 = static_cast<uint16_t>(r * (S + 1) + a), p1 = static_cast<uint16_t>(p0 + 1);
      const uint16_t q0 = static_cast<uint16_t>(p0 + S + 1), q1 = static_cast<uint16_t>(q0 + 1);
      g_sphereIdx[ni++] = p0; g_sphereIdx[ni++] = q0; g_sphereIdx[ni++] = p1;
      g_sphereIdx[ni++] = p1; g_sphereIdx[ni++] = q0; g_sphereIdx[ni++] = q1;
    }
  const uint32_t st[] = {kRwRaster, kRwZTest, kRwZWrite, kRwVtxAlpha, kRwFog, kRwCull};
  const uintptr_t set[] = {0, 0, 0, 0, 0, 1};  // no texture, no depth, opaque, no fog, cull none
  uintptr_t old[6];
  for (int i = 0; i < 6; ++i) { old[i] = rwGet(st[i]); rwSet(st[i], set[i]); }
  drawIm3D(3, nv, g_sphereIdx, ni);  // rwPRIMTYPETRILIST
  for (int i = 0; i < 6; ++i) rwSet(st[i], old[i]);
}

uintptr_t g_origSkyBg = 0, g_origSkyHz = 0, g_origClouds = 0;
// v28: DoRWStuffStartOfFrame_Horizon ends with "call RenderBackground; ret" and returns its EAX as "camera began
// update" (0 = skip the frame), and 0x48D210 is "call RenderHorizon; ret" - the wrappers must pass EAX through,
// or Idle skips RenderScene and the screen keeps the last loading splash.
int __cdecl hookSkyBg(int a, int b, int c, int d, int e, int f, int g) {  // CClouds::RenderBackground (7 shorts)
  skyBegin();
  drawSkySphere();
  const int r = reinterpret_cast<int(__cdecl*)(int, int, int, int, int, int, int)>(g_origSkyBg)(a, b, c, d, e, f, g);
  skyEnd();
  return r;
}
int __cdecl hookSkyHz() {
  skyBegin();
  const int r = reinterpret_cast<int(__cdecl*)()>(g_origSkyHz)();
  skyEnd();
  return r;
}
int __cdecl hookClouds() {
  skyBegin();
  const int r = reinterpret_cast<int(__cdecl*)()>(g_origClouds)();
  skyEnd();
  return r;
}

// ---- raster phase
int      g_raster = 0, g_coronaPass = 0;
bool     g_defCoronas = false, g_defWeapons = false, g_defStreaks = false, g_defRefl = false;
unsigned g_injects = 0, g_losTests = 0, g_losHidden = 0, g_losLogTick = 0, g_depthPasses = 0;
void __cdecl nopPass() {}

// Rain streaks (CWeather::RenderRainStreaks 0x524790): Im3D TRILIST, ONE/ONE, texture = RwTexture [0x88061C].
// v30/v31: drawn after the RT frame they come out as white diamonds and full-screen white-outs, i.e. the texture
// reads as white. The hook at 0x524CE9 logs the raster (size, depth, format) and the first vertices once, and with
// StreakTex=1 binds a dim A8R8G8B8 streak texture of ours for the call (device Get/SetTexture = vtable 60/61).
uintptr_t g_origStreakDraw = 0;
void*     g_streakTex = nullptr;
unsigned  g_streakLogs = 0;
void* makeStreakTex(void* dev) {
  if (g_streakTex) return g_streakTex;
  void* t = nullptr;
  if (d3dFn<long(__stdcall*)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**)>(dev, 20)(dev, 64, 64, 1, 0, 21, 1, &t) < 0 || !t) {
    logf("rain streaks: CreateTexture failed");
    return nullptr;
  }
  struct LockedRect { int pitch; void* bits; } lr = {};
  if (d3dFn<long(__stdcall*)(void*, UINT, LockedRect*, const RECT*, DWORD)>(t, 16)(t, 0, &lr, nullptr, 0) >= 0 && lr.bits) {
    static const float lineX[] = {6.5f, 19.0f, 33.5f, 47.0f, 58.5f};
    for (int y = 0; y < 64; ++y) {
      DWORD* row = reinterpret_cast<DWORD*>(static_cast<char*>(lr.bits) + y * lr.pitch);
      for (int x = 0; x < 64; ++x) {
        float v = 0.0f;
        for (int k = 0; k < 5; ++k) {
          const float dx = x + 0.5f - lineX[k];
          const float along = 0.55f + 0.45f * std::sin((y + 13 * k) * 0.098f);
          v += std::exp(-dx * dx / 1.4f) * along;
        }
        v = (std::min)(1.0f, v) * 0.3f;
        const DWORD a = static_cast<DWORD>(v * 255.0f), r = static_cast<DWORD>(v * 0.85f * 255.0f),
                    g = static_cast<DWORD>(v * 0.9f * 255.0f), b = static_cast<DWORD>(v * 255.0f);
        row[x] = (a << 24) | (r << 16) | (g << 8) | b;
      }
    }
    d3dFn<long(__stdcall*)(void*, UINT)>(t, 17)(t, 0);
  }
  g_streakTex = t;
  return t;
}
int __cdecl hookStreakDraw(int prim, void* idx, int n) {
  if (g_streakLogs < 1) {
    ++g_streakLogs;
    const uintptr_t tex = at<uintptr_t>(0x88061C);
    const uintptr_t ras = tex ? at<uintptr_t>(tex) : 0;
    if (ras)
      logf("rain streaks: raster %p %dx%d depth %d type %u flags %u private %u format 0x%X palette %p; prim %d indices %d verts %d",
           reinterpret_cast<void*>(ras), at<int>(ras + 0xC), at<int>(ras + 0x10), at<int>(ras + 0x14), at<uint8_t>(ras + 0x20),
           at<uint8_t>(ras + 0x21), at<uint8_t>(ras + 0x22), at<uint8_t>(ras + 0x23) << 8, at<void*>(ras + 0x8), prim, n,
           at<int>(0x8F602C));
    else
      logf("rain streaks: no texture raster (texture %p)", reinterpret_cast<void*>(tex));
    for (int i = 0; i < 3; ++i) {
      const uintptr_t v = 0x8622E0 + 36u * i;
      logf("rain streaks: v%d (%.2f %.2f %.2f) col %08X uv (%.3f %.3f)", i, at<float>(v), at<float>(v + 4), at<float>(v + 8),
           at<uint32_t>(v + 24), at<float>(v + 28), at<float>(v + 32));
    }
  }
  void* dev = d3dDev();
  void* old = nullptr;
  bool swapped = false;
  if (g_cfg.streakTex && dev) {
    void* t = makeStreakTex(dev);
    if (t && d3dFn<long(__stdcall*)(void*, DWORD, void**)>(dev, 60)(dev, 0, &old) >= 0) {
      d3dFn<long(__stdcall*)(void*, DWORD, void*)>(dev, 61)(dev, 0, t);
      swapped = true;
    }
  }
  const int r = reinterpret_cast<int(__cdecl*)(int, void*, int)>(g_origStreakDraw)(prim, idx, n);
  if (swapped) {
    d3dFn<long(__stdcall*)(void*, DWORD, void*)>(dev, 61)(dev, 0, old);
    if (old) d3dFn<unsigned long(__stdcall*)(void*)>(old, 2)(old);
  }
  return r;
}

// The traced frame leaves the game's depth buffer as cleared (Remix never writes RT depth back), so every z-tested
// raster draw after it passes. Re-submit RenderScene's entity passes with colour writes off (D3DRS_COLORWRITEENABLE
// 168, device SetRenderState/GetRenderState = vtable 50/51): depth of roads, buildings, cars and peds, nothing seen.
// Order as in RenderScene 0x48E0F0: RenderRoads 0x4A79A0, RenderEverythingBarRoads 0x4A7A20 (clears and refills the
// sorted vehicle list itself), 0x4A7BD0 (boats), RenderFadingInEntities 0x4A7A00, 0x4A7B90 (sorted vehicles/peds).
void depthPrepass() {
  void* dev = d3dDev();
  if (!dev) return;
  DWORD cw = 0xF;
  if (d3dFn<long(__stdcall*)(void*, DWORD, DWORD*)>(dev, 51)(dev, 168, &cw) < 0) cw = 0xF;
  d3dFn<long(__stdcall*)(void*, DWORD, DWORD)>(dev, 50)(dev, 168, 0);
  static const uintptr_t kPass[] = {0x4A79A0, 0x4A7A20, 0x4A7BD0, 0x4A7A00, 0x4A7B90};
  for (uintptr_t f : kPass) reinterpret_cast<void(__cdecl*)()>(f)();
  d3dFn<long(__stdcall*)(void*, DWORD, DWORD)>(dev, 50)(dev, 168, cw);
  if (++g_depthPasses == 1) logf("raster phase: first depth pass at frame %u (colour write was 0x%X)", g_frame, cw);
}

void triggerInjection() {
  void* dev = d3dDev();
  if (!dev) return;
  float saved[16];
  if (d3dFn<long(__stdcall*)(void*, DWORD, float*)>(dev, 38)(dev, 3, saved) != 0) {  // GetTransform(PROJECTION)
    static bool logged = false;
    if (!logged) { logged = true; logf("raster phase: GetTransform failed - no RT injection trigger"); }
    return;
  }
  static const float kOrtho[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  d3dFn<long(__stdcall*)(void*, DWORD, const float*)>(dev, 37)(dev, 3, kOrtho);
  const uint32_t st[] = {kRwRaster, kRwZTest, kRwZWrite, kRwVtxAlpha, kRwSrcBlend, kRwDstBlend};
  const uintptr_t set[] = {0, 0, 0, 1, 5, 6};  // no texture, no depth, alpha blend SRCALPHA/INVSRCALPHA
  uintptr_t old[6];
  for (int i = 0; i < 6; ++i) { old[i] = rwGet(st[i]); rwSet(st[i], set[i]); }
  Im2DV tri[3] = {{0, 0, 0, 1, 0, 0, 0}, {2, 0, 0, 1, 0, 0, 0}, {0, 2, 0, 1, 0, 0, 0}};  // alpha 0: invisible
  rwIm2D()(3, tri, 3);
  for (int i = 0; i < 6; ++i) rwSet(st[i], old[i]);
  d3dFn<long(__stdcall*)(void*, DWORD, const float*)>(dev, 37)(dev, 3, saved);
  if (++g_injects == 1) logf("raster phase: first RT injection trigger at frame %u", g_frame);
}

// Coronas: the original relies on the z-buffer, which holds nothing after a traced frame. The game's
// CWorld::GetIsLineOfSightClear (1.1 EN 0x4AEB90, the call CCoronas::Render makes for its LOS-checked coronas:
// buildings + vehicles, see-through ignored) from the camera to a point CoronaLOSPull short of the corona.
struct LosEntry { int qx, qy, qz; DWORD t; bool vis; };
LosEntry g_los[256];
int      g_losN = 0, g_losNext = 0, g_losCalls = 0;
unsigned g_losFrame = ~0u;
bool coronaVisible(const Im2DV* v, int n) {
  float sx = 0.0f, sy = 0.0f;
  for (int i = 0; i < n; ++i) { sx += v[i].x; sy += v[i].y; }
  sx /= n; sy /= n;
  if (v[0].rhw <= 1e-6f) return true;
  const Unproj u = makeUnproj();
  if (!u.ok) return true;
  const Vec3 cam = unproj(u, 0.0f, 0.0f, 0.0f);
  const Vec3 p = unproj(u, sx, sy, 1.0f / v[0].rhw);
  const Vec3 d = {cam.x - p.x, cam.y - p.y, cam.z - p.z};
  const float len = std::sqrt(dot(d, d));
  if (len < g_cfg.coronaLosPull + 0.3f) return true;
  const Vec3 e = add(p, d, g_cfg.coronaLosPull / len);
  const int qx = static_cast<int>(std::floor(p.x * 2.0f)), qy = static_cast<int>(std::floor(p.y * 2.0f)),
            qz = static_cast<int>(std::floor(p.z * 2.0f));
  const DWORD now = GetTickCount();
  for (int k = 0; k < g_losN; ++k)
    if (g_los[k].qx == qx && g_los[k].qy == qy && g_los[k].qz == qz && now - g_los[k].t < 100) return g_los[k].vis;
  if (g_losFrame != g_frame) { g_losFrame = g_frame; g_losCalls = 0; }
  if (g_losCalls >= 96) return true;
  ++g_losCalls;
  ++g_losTests;
  const bool vis = reinterpret_cast<bool(__cdecl*)(const Vec3*, const Vec3*, bool, bool, bool, bool, bool, bool, bool)>(
      0x4AEB90)(&cam, &e, true, true, false, false, false, true, false);
  LosEntry& s = g_losN < 256 ? g_los[g_losN++] : g_los[g_losNext++ & 255];
  s = {qx, qy, qz, now, vis};
  return vis;
}

// Rain: CParticle raindrops (raindrop1..4 rasters 0x87BE90, rainsmall 0x648FE4) are kept out of the traced frame
// (rtx.conf ignoreTextures) and drawn here after it, as the original's thin streaks.
struct RainBatch { int prim, first, n; uintptr_t raster, src, dst, va; };
Im2DV     g_rainV[8192];
RainBatch g_rainB[128];
int       g_rainVN = 0, g_rainBN = 0;
unsigned  g_rainDrawn = 0, g_rainLogs = 0;
bool isRainRaster(uintptr_t r) {
  if (!r) return false;
  for (int i = 0; i < 4; ++i) if (r == at<uintptr_t>(0x87BE90 + 4 * i)) return true;
  return r == at<uintptr_t>(0x648FE4);
}
bool deferRain(int prim, const Im2DV* v, int n) {
  const uintptr_t r = rwGet(kRwRaster);
  if (!isRainRaster(r)) return false;
  if (g_rainBN < 128 && g_rainVN + n <= 8192) {
    memcpy(&g_rainV[g_rainVN], v, n * sizeof(Im2DV));
    g_rainB[g_rainBN++] = {prim, g_rainVN, n, r, rwGet(kRwSrcBlend), rwGet(kRwDstBlend), rwGet(kRwVtxAlpha)};
    g_rainVN += n;
  }
  return true;
}
void replayRain() {
  if (!g_rainBN) return;
  const uint32_t st[] = {kRwRaster, kRwSrcBlend, kRwDstBlend, kRwVtxAlpha, kRwZTest, kRwZWrite};
  uintptr_t old[6];
  for (int i = 0; i < 6; ++i) old[i] = rwGet(st[i]);
  rwSet(kRwZTest, 0);
  rwSet(kRwZWrite, 0);
  for (int i = 0; i < g_rainBN; ++i) {
    const RainBatch& b = g_rainB[i];
    rwSet(kRwRaster, b.raster);
    rwSet(kRwSrcBlend, b.src);
    rwSet(kRwDstBlend, b.dst);
    rwSet(kRwVtxAlpha, b.va);
    rwIm2D()(b.prim, &g_rainV[b.first], b.n);
  }
  for (int i = 0; i < 6; ++i) rwSet(st[i], old[i]);
  g_rainDrawn += g_rainVN;
  if (g_rainLogs < 3) { ++g_rainLogs; logf("rain: %d batches, %d verts drawn after the RT frame", g_rainBN, g_rainVN); }
  g_rainBN = g_rainVN = 0;
}

int __cdecl hookSpriteFlush(int prim, Im2DV* v, int n) {
  auto im2d = reinterpret_cast<int(__cdecl*)(int, Im2DV*, int)>(g_origSpriteIm2D);
  if (g_skyDepth) return skyIm2D(prim, v, n);
  if (g_raster) return im2d(prim, v, n);
  if (g_cfg.rasterPhase && v && n > 0 && deferRain(prim, v, n)) return 1;
  if (!g_cfg.sprite3d || !v || n <= 0 || n > 4096) return im2d(prim, v, n);
  const float* M = reinterpret_cast<const float*>(0x7095F0);
  // camera = A * world + p, A columns at M[0], M[4], M[8]
  const float a = M[0], b = M[4], c = M[8], d = M[1], e = M[5], f = M[9], g = M[2], h = M[6], k = M[10];
  const float det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
  const int W = at<int>(0x8F4420), H = at<int>(0x8F4424);
  if (std::fabs(det) < 1e-12f || W <= 0 || H <= 0) return im2d(prim, v, n);
  const float id = 1.0f / det;
  const float i00 = (e * k - f * h) * id, i01 = (c * h - b * k) * id, i02 = (b * f - c * e) * id;
  const float i10 = (f * g - d * k) * id, i11 = (a * k - c * g) * id, i12 = (c * d - a * f) * id;
  const float i20 = (d * h - e * g) * id, i21 = (b * g - a * h) * id, i22 = (a * e - b * d) * id;
  for (int i = 0; i < n; ++i) {
    const float z = v[i].rhw > 1e-6f ? 1.0f / v[i].rhw : 1.0f;
    const float zp = (std::max)(z - g_cfg.spritePull, z * 0.5f);
    const float cx = v[i].x / W * zp - M[12], cy = v[i].y / H * zp - M[13], cz = zp - M[14];
    Im3DV& o = g_s3d[i];
    o.x = i00 * cx + i01 * cy + i02 * cz;
    o.y = i10 * cx + i11 * cy + i12 * cz;
    o.z = i20 * cx + i21 * cy + i22 * cz;
    o.nx = o.ny = 0.0f;
    o.nz = 1.0f;
    o.col = v[i].col;
    o.u = v[i].u;
    o.v = v[i].v;
    g_s3dIdx[i] = static_cast<uint16_t>(i);
  }
  ++g_spriteFlushes;
  g_spriteVerts += n;
  if (g_spriteFlushes == 1)
    logf("sprite3d: first flush %d verts, v0 screen (%.1f %.1f) 1/rhw %.2f -> world (%.2f %.2f %.2f)", n, v[0].x,
         v[0].y, 1.0f / v[0].rhw, g_s3d[0].x, g_s3d[0].y, g_s3d[0].z);
  // RwIm3DTransform(verts, n, NULL = world space, rwIM3D_VERTEXUV) / RenderIndexedPrimitive / End
  if (!reinterpret_cast<void*(__cdecl*)(void*, int, void*, int)>(0x5B69E0)(g_s3d, n, nullptr, 1)) return 1;
  reinterpret_cast<int(__cdecl*)(int, uint16_t*, int)>(0x5B6AE0)(prim, g_s3dIdx, n);
  reinterpret_cast<int(__cdecl*)()>(0x5B6AB0)();
  return 1;
}

// CSprite::RenderOneXLUSprite (0x51CEE7) and its rotate variant (0x51D7CD): coronas, sun, moon, auto-aim marker
int __cdecl hookSpriteOne(int prim, Im2DV* v, int n) {
  if (g_skyDepth) return skyIm2D(prim, v, n);
  if (g_raster) {
    if (g_coronaPass && g_cfg.coronaLos && v && n > 0 && !coronaVisible(v, n)) { ++g_losHidden; return 1; }
    return rwIm2D()(prim, v, n);
  }
  if (g_cfg.sprite3d && g_cfg.corona3d) return hookSpriteFlush(prim, v, n);
  return rwIm2D()(prim, v, n);
}

// fix13 (v21 capture: car body = bare texture, Kuruma/van glass opaque): vehicles go through the MatFX render
// callback (SetSurfaceProperties at 0x5D0F5D, then the texture, diffuse source and stage ops are set inside the
// per-mesh renderer, and the env-map renderer writes TFACTOR = env coefficient 0x32323232). So the colour is only
// remembered here and applied right before the draw call (default loop and plain MatFX renderer), after the game
// has set everything else; EnvMapOff sends env-map meshes to the plain MatFX renderer.
int __cdecl hookSurfaceProps(const uint8_t* rgba, const void* surf, int modulate) {
  const int r = reinterpret_cast<int(__cdecl*)(const uint8_t*, const void*, int)>(g_origSurf)(rgba, surf, modulate);
  tfRestore();
  g_mat.on = false;
  if (!rgba || !modulate || at<uint32_t>(reinterpret_cast<uintptr_t>(rgba)) == 0xFFFFFFFFu) return r;
  g_mat.on = true;
  g_mat.fx = false;
  memcpy(g_mat.rgba, rgba, 4);
  g_mat.tex = nullptr;
  return r;
}

// fix14 (v22: the same car showed paint + see-through glass but no wheels in some frames, grey body + white glass
// in others): the pending colour from SetSurfaceProperties could reach the draw of another mesh when the MatFX
// renderer of the first one was not hooked. The MatFX per-mesh call is wrapped instead: the colour is taken from
// this mesh's own material (instance data +0x10) and cleared after its draw. Same rule as RW: D3D lighting on and
// the geometry modulates material colour (flag 0x40).
uintptr_t g_fxPlain = 0x5CEE40;
int __cdecl hookFxPlain(const uint8_t* inst, uint32_t flags, void* tex) {
  ++g_fxCalls;
  tfRestore();
  g_mat.on = false;
  const uint8_t* mat = inst ? at<const uint8_t*>(reinterpret_cast<uintptr_t>(inst) + 0x10) : nullptr;
  if (mat && (flags & 0x40) && rwRS(kRsLighting) && at<uint32_t>(reinterpret_cast<uintptr_t>(mat) + 4) != 0xFFFFFFFFu) {
    g_mat.on = true;
    g_mat.fx = true;
    memcpy(g_mat.rgba, mat + 4, 4);
    const uintptr_t t = at<uintptr_t>(reinterpret_cast<uintptr_t>(mat));
    g_mat.tex = t ? reinterpret_cast<const char*>(t + 0x10) : "";
    ++g_fxPending;
  }
  const int r = reinterpret_cast<int(__cdecl*)(const uint8_t*, uint32_t, void*)>(g_fxPlain)(inst, flags, tex);
  g_mat.on = false;
  return r;
}
// fix16: the MatFX effect jump table (0x5D1020, index = effect - 1) is bump 0x5D0100, ENV MAP 0x5CF980, bump-env
// 0x5D0100, dual 0x5CEFE0 - fix13-15 redirected the bump renderer, so env-mapped car paint and glass never got here.
// Env map call (0x5D0FA8): (inst, flags, 0, material texture, env texture).
int __cdecl hookFxEnv(const uint8_t* inst, uint32_t flags, void*, void* matTex, void*) { return hookFxPlain(inst, flags, matTex); }

// fix57 (owner 13.12: "all cars glossy, with reflections"): vehicle materials without a texture (Xbox cars: black and
// grey trim, some windows, the paint of a few boats/helis) reach Remix untextured, so no mod material can match them
// and they stay matte legacy surfaces. For such a MatFX mesh the draw gets a 32x32 white texture of ours (opaque
// paint / translucent glass: two textures, two Remix hashes, materials in mod.usda); stage 0 modulates it with the
// TFACTOR material colour, so the colour on screen is unchanged. Device Get/SetTexture (vtable 60/61) around the one
// draw: RW's texture cache still holds NULL, and NULL is what is put back.
void*    g_untexTex[2] = {nullptr, nullptr};
struct UntexSave { bool on; void* old; uint32_t cop, carg1; } g_ut = {};
unsigned g_untexDraws[2] = {0, 0}, g_untexLogs = 0;
void* makeUntexTex(void* dev, int glass) {
  if (g_untexTex[glass]) return g_untexTex[glass];
  void* t = nullptr;
  if (d3dFn<long(__stdcall*)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**)>(dev, 20)(dev, 32, 32, 1, 0, 21, 1, &t) < 0 || !t) {
    logf("car untextured: CreateTexture failed");
    return nullptr;
  }
  struct LockedRect { int pitch; void* bits; } lr = {};
  if (d3dFn<long(__stdcall*)(void*, UINT, LockedRect*, const RECT*, DWORD)>(t, 16)(t, 0, &lr, nullptr, 0) >= 0 && lr.bits) {
    const DWORD px = glass ? 0xFFFEFEFEu : 0xFFFFFFFFu;  // two pictures -> two hashes (see tools/car_gloss.py)
    for (int y = 0; y < 32; ++y) {
      DWORD* row = reinterpret_cast<DWORD*>(static_cast<char*>(lr.bits) + y * lr.pitch);
      for (int x = 0; x < 32; ++x) row[x] = px;
    }
    d3dFn<long(__stdcall*)(void*, UINT)>(t, 17)(t, 0);
  }
  g_untexTex[glass] = t;
  logf("car untextured: %s texture %p created", glass ? "glass" : "paint", t);
  return t;
}
void untexBind(bool glass) {
  void* dev = d3dDev();
  if (!dev) return;
  void* t = makeUntexTex(dev, glass ? 1 : 0);
  void* old = nullptr;
  if (!t || d3dFn<long(__stdcall*)(void*, DWORD, void**)>(dev, 60)(dev, 0, &old) < 0) return;
  d3dFn<long(__stdcall*)(void*, DWORD, void*)>(dev, 61)(dev, 0, t);
  g_ut = {true, old, rwTSS(0, kTssColorOp), rwTSS(0, 2)};
  rwSetTSS(0, 2, 2);                          // COLORARG1 = D3DTA_TEXTURE
  rwSetTSS(0, kTssColorOp, kTopModulate);     // texture x TFACTOR (arg2, set by tfApply)
  ++g_untexDraws[glass ? 1 : 0];
  if (g_untexLogs < 6) {
    ++g_untexLogs;
    logf("car untextured: %s, colour %u %u %u %u, colorop was %u arg1 %u, old texture %p", glass ? "glass" : "paint",
         g_mat.rgba[0], g_mat.rgba[1], g_mat.rgba[2], g_mat.rgba[3], g_ut.cop, g_ut.carg1, old);
  }
}
void untexRestore() {
  if (!g_ut.on) return;
  g_ut.on = false;
  rwSetTSS(0, kTssColorOp, g_ut.cop);
  rwSetTSS(0, 2, g_ut.carg1);
  void* dev = d3dDev();
  if (dev) d3dFn<long(__stdcall*)(void*, DWORD, void*)>(dev, 61)(dev, 0, g_ut.old);
  if (g_ut.old) d3dFn<unsigned long(__stdcall*)(void*)>(g_ut.old, 2)(g_ut.old);
}
void tfApply() {
  if (!g_mat.on) return;
  g_mat.on = false;
  // RW sets the diffuse source to COLOR1 for meshes with vertex colours (prelight), MATERIAL otherwise; Remix only
  // sees vertex colours, so a MATERIAL source means the colour is lost, lit or not
  if (rwRS(kRsDiffuseSrc) != 0) { ++g_skipSrc; return; }
  // fix16 (v22-v24: bridge deck gone at 2:55, fine in v21): D3D uses the material colour only with lighting on;
  // unlit meshes show vertex colour (or white) in the original, so they are left as they are
  if (!rwRS(kRsLighting)) { ++g_skipUnlit; return; }
  const uint8_t* rgba = g_mat.rgba;
  if (g_mat.fx) {
    ++g_fxApplied;
    uint32_t c;
    memcpy(&c, rgba, 4);
    bool seen = false;
    for (int i = 0; i < g_fxSeenN; ++i) seen |= g_fxSeen[i].rgba == c && g_fxSeen[i].tex == g_mat.tex;
    if (!seen && g_fxSeenN < 64) {
      g_fxSeen[g_fxSeenN++] = {c, g_mat.tex};
      logf("matfx colour: tex '%.32s' rgba %u %u %u %u colorop %u arg1 %u arg2 %u alphaop %u blend %u", g_mat.tex,
           rgba[0], rgba[1], rgba[2], rgba[3], rwTSS(0, kTssColorOp), rwTSS(0, 2), rwTSS(0, kTssColorArg2),
           rwTSS(0, kTssAlphaOp), rwRS(kRsAlphaBlend));
    }
  } else {
    ++g_loopApplied;
  }
  if (rgba[3] != 0xFF) noteAlphaMat(rgba);
  g_tf = {true, rwTSS(0, kTssColorArg2), rwTSS(0, kTssAlphaArg2), rwTSS(0, kTssAlphaOp), rwRS(kRsTFactor)};
  const uint32_t argb = (static_cast<uint32_t>(rgba[3]) << 24) | (static_cast<uint32_t>(rgba[0]) << 16) |
                        (static_cast<uint32_t>(rgba[1]) << 8) | rgba[2];
  rwSetRS(kRsTFactor, argb);
  if (g_tf.arg2c == kTaDiffuse) rwSetTSS(0, kTssColorArg2, kTaTFactor);
  if (g_tf.arg2a == kTaDiffuse) rwSetTSS(0, kTssAlphaArg2, kTaTFactor);
  if (g_tf.aop == kTopSelectArg1 && rgba[3] != 0xFF) rwSetTSS(0, kTssAlphaOp, kTopModulate);  // texture alpha only
  // fix57b (free3: 0 draws): the game gives untextured vehicle materials its white texture gpWhiteTexture
  // (particle.txd "white", renamed "@hite"; hash 91A9AFD3AD9EB82E is shared with particles) - those count too
  if (g_cfg.carUntex && g_mat.fx && g_mat.tex && (!*g_mat.tex || *g_mat.tex == '@')) untexBind(rgba[3] != 0xFF);
  ++g_tfDraws;
  if (g_tfLogs < 12) {
    ++g_tfLogs;
    logf("matcolor: rgba %u %u %u %u, stage0 colorop %u arg2 %u alphaop %u arg2 %u", rgba[0], rgba[1], rgba[2],
         rgba[3], rwTSS(0, kTssColorOp), g_tf.arg2c, g_tf.aop, g_tf.arg2a);
  }
}
int __cdecl hookDrawIdx(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {
  if (g_mat.on) { ProfScope ps(kPfDraw); tfApply(); }  // fix59: timed only when there is work (QPC per draw)
  const int r = reinterpret_cast<int(__cdecl*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)>(g_origDrawIdx)(a, b, c, d, e);
  if (g_tf.on || g_ut.on) { ProfScope ps(kPfDraw); tfRestore(); }
  return r;
}
int __cdecl hookDraw(uint32_t a, uint32_t b, uint32_t c) {
  if (g_mat.on) { ProfScope ps(kPfDraw); tfApply(); }  // fix59: timed only when there is work (QPC per draw)
  const int r = reinterpret_cast<int(__cdecl*)(uint32_t, uint32_t, uint32_t)>(g_origDraw)(a, b, c);
  if (g_tf.on || g_ut.on) { ProfScope ps(kPfDraw); tfRestore(); }
  return r;
}

// Im2D diagnostic: Remix treats the first pre-transformed (RwIm2D) draw of a frame as UI and rasterizes every
// later draw, so an Im2D draw in the middle of the 3D scene makes the rest of the world see-through or flat.
// Log every game function that calls RwIm2DRenderPrimitive / RenderIndexedPrimitive (RwEngineInstance 0x661228,
// dOpenDevice +0x30 / +0x34) while RenderScene (0x48E0F0) or RenderEffects (0x48E150) runs.
int       g_phase = 0;  // 1 = RenderScene, 2 = RenderEffects
uintptr_t g_origScene = 0, g_origEffects = 0, g_origIm2D = 0, g_origIm2DIdx = 0;
struct Im2DSite { uintptr_t ret; int phase; unsigned n; };
Im2DSite  g_im2d[64] = {};
int       g_im2dCount = 0;
DWORD     g_t0 = 0;

void noteIm2D(uintptr_t ret) {
  if (!g_phase) return;
  for (int i = 0; i < g_im2dCount; ++i)
    if (g_im2d[i].ret == ret && g_im2d[i].phase == g_phase) { ++g_im2d[i].n; return; }
  if (g_im2dCount >= 64) return;
  g_im2d[g_im2dCount++] = {ret, g_phase, 1};
  logf("im2d during %s: caller 0x%X (frame %u, t+%.1f s)", g_phase == 1 ? "RenderScene" : "RenderEffects", ret,
       g_frame, (GetTickCount() - g_t0) / 1000.0f);
}
int __cdecl hookIm2D(int type, void* v, int n) {
  noteIm2D(reinterpret_cast<uintptr_t>(_ReturnAddress()));
  return reinterpret_cast<int(__cdecl*)(int, void*, int)>(g_origIm2D)(type, v, n);
}
int __cdecl hookIm2DIdx(int type, void* v, int n, void* idx, int ni) {
  noteIm2D(reinterpret_cast<uintptr_t>(_ReturnAddress()));
  return reinterpret_cast<int(__cdecl*)(int, void*, int, void*, int)>(g_origIm2DIdx)(type, v, n, idx, ni);
}
// Fog=2 (fix13, owner 12.12: "the original fog looked right"): rtx.enableVolumetricLighting = False makes Remix
// apply the game's own D3D fog in the composite (linear to the fog colour, like the original). RW sets FOGEND to
// the camera far plane, which FarClip raises to 2000; put it back to the timecycle far clip for this frame.
unsigned g_fogEndLogs = 0;
void __cdecl hookRenderScene() {
  if (g_cfg.fog == 2 && g_gameFarClip > 0.0f) {
    uint32_t bits;
    const float fogEnd = g_gameFarClip * g_cfg.fogEndScale;
    memcpy(&bits, &fogEnd, 4);
    if (g_fogEndLogs < 8 && rwRS(37) != bits) {
      ++g_fogEndLogs;
      float was;
      const uint32_t w = rwRS(37);
      memcpy(&was, &w, 4);
      logf("fog end %g -> %g (start %08X, colour %08X)", was, fogEnd, rwRS(36), rwRS(34));
    }
    rwSetRS(37, bits);
    // fix16 (v24 cutscene: grey veil right in front of the camera): rain timecycles put the fog start at -30, so with
    // the fog colour now as bright as the horizon a character 5 m away was 15% fog
    const uint32_t sb = rwRS(36);
    float start;
    memcpy(&start, &sb, 4);
    const float minStart = fogEnd * g_cfg.fogStartMin;
    if (start < minStart) {
      memcpy(&bits, &minStart, 4);
      rwSetRS(36, bits);
    }
  }
  g_phase = 1; reinterpret_cast<void(__cdecl*)()>(g_origScene)(); g_phase = 0;
}
void __cdecl hookRenderEffects() {
  g_phase = 2; reinterpret_cast<void(__cdecl*)()>(g_origEffects)(); g_phase = 0;
  if (!g_cfg.rasterPhase) return;
  // after the last traced effect (first-person vehicle): start the RT frame, then the original 2D-style passes
  triggerInjection();
  g_raster = 1;
  bool useDepth = g_cfg.depthPass != 0, useStreaks = g_defStreaks;
  if (g_cfg.abCycle > 0) {
    static DWORD t0 = 0;
    static int last = -1;
    const DWORD now = GetTickCount();
    if (!t0) t0 = now;
    const DWORD el = (now - t0) / 1000u;
    const int st = el < static_cast<DWORD>(g_cfg.abUntil) ? static_cast<int>((el / g_cfg.abCycle) % 4u) : 3;
    useStreaks = g_defStreaks && (st & 1);
    useDepth = g_cfg.depthPass && (st & 2);
    if (st != last) {
      last = st;
      logf("ab state %d at +%u s: rain streaks %s, depth pass %s", st, el, useStreaks ? "on" : "off",
           useDepth ? "on" : "off");
    }
  }
  if (useDepth) depthPrepass();
  if (g_defRefl) reinterpret_cast<void(__cdecl*)()>(0x4F9C20)();
  if (g_defCoronas) { g_coronaPass = 1; reinterpret_cast<void(__cdecl*)()>(0x4F9090)(); g_coronaPass = 0; }
  if (g_defWeapons) reinterpret_cast<void(__cdecl*)()>(0x564EB0)();
  if (useStreaks) reinterpret_cast<void(__cdecl*)()>(0x524790)();
  replayRain();
  g_raster = 0;
  const DWORD now = GetTickCount();
  if (now - g_losLogTick > 60000) {
    g_losLogTick = now;
    logf("raster phase: %u injections, %u depth passes, corona LOS tests %u hidden %u, sky draws %u, rain verts %u,"
         " head coronas behind the car centre %u", g_injects, g_depthPasses, g_losTests, g_losHidden, g_skyDraws,
         g_rainDrawn, g_headRear);
  }
}

void hookIm2DPointers() {  // RwEngineInstance exists once RW is started; done once from the first game frame
  if (!g_cfg.im2dLog || g_origIm2D) return;
  const uintptr_t eng = at<uintptr_t>(0x661228);
  if (!eng) return;
  uintptr_t& prim = at<uintptr_t>(eng + 0x30);
  uintptr_t& idx  = at<uintptr_t>(eng + 0x34);
  if (prim < 0x401000 || prim >= 0x700000 || idx < 0x401000 || idx >= 0x700000) {
    logf("im2d: engine pointers 0x%X / 0x%X implausible - not hooked", prim, idx);
    g_cfg.im2dLog = 0;
    return;
  }
  g_origIm2D = prim; g_origIm2DIdx = idx;
  prim = reinterpret_cast<uintptr_t>(&hookIm2D);
  idx  = reinterpret_cast<uintptr_t>(&hookIm2DIdx);
  logf("im2d: hooked RwIm2DRenderPrimitive 0x%X and RenderIndexedPrimitive 0x%X", g_origIm2D, g_origIm2DIdx);
}

// Diagnostics: in the video the picture sometimes jumps for one frame to another viewpoint (same moment, other
// camera). Log jumps of the game camera (TheCamera 1.1 EN 0x6FACF8, matrix pos at +0x34) to tell a game-side
// camera switch from a Remix-side one.
float    g_camLast[3] = {};
bool     g_camHave = false;
unsigned g_camLogs = 0;
DWORD    g_camT0 = 0;

void logCameraJump() {
  const float* p = reinterpret_cast<const float*>(0x6FACF8 + 0x34);
  if (!g_camT0) g_camT0 = GetTickCount();
  if (g_camHave) {
    const float dx = p[0] - g_camLast[0], dy = p[1] - g_camLast[1], dz = p[2] - g_camLast[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > 4.0f && g_camLogs < 400) {
      ++g_camLogs;
      logf("camera jump %.1f m at frame %u (t+%.2f s): (%.1f %.1f %.1f) -> (%.1f %.1f %.1f)", sqrtf(d2), g_frame,
           (GetTickCount() - g_camT0) / 1000.0f, g_camLast[0], g_camLast[1], g_camLast[2], p[0], p[1], p[2]);
    }
  }
  g_camLast[0] = p[0]; g_camLast[1] = p[1]; g_camLast[2] = p[2];
  g_camHave = true;
}

void readTimecycle() {
  const float raw[6] = {RawDirR(), RawDirG(), RawDirB(), RawAmbR(), RawAmbG(), RawAmbB()};
  static unsigned bad = 0;
  for (int i = 0; i < 6; ++i) {
    if (std::isfinite(raw[i]) && raw[i] >= 0.0f && raw[i] <= 4.0f) { g_tc[i] = raw[i]; continue; }
    if (bad++ < 20)
      logf("timecycle %s %c = %g (%08X) out of range at %02d:%02d - kept %.3f", i < 3 ? "dir" : "amb", "rgb"[i % 3], raw[i],
           *reinterpret_cast<const unsigned*>(&raw[i]), Hours(), Minutes(), g_tc[i]);
  }
}

void onFrame() {
  ProfScope ps(kPfFrame);
  if (++g_frame == 1) logf("first game frame");  // tools\record-run.ps1 starts recording on this line
  if (g_frame % 900 == 0)
    logf("frame %u: matfx calls %u pending %u applied %u, loop applied %u, skipped (vertex colour src) %u (unlit) %u; sprites %u flushes %u verts",
         g_frame, g_fxCalls, g_fxPending, g_fxApplied, g_loopApplied, g_skipSrc, g_skipUnlit, g_spriteFlushes, g_spriteVerts);
  if (g_frame == 1) g_t0 = GetTickCount();
  hookIm2DPointers();
  applyDrawDistance();
  logCameraJump();
  if (g_cfg.trails >= 0 && BlurOn() != static_cast<uint8_t>(g_cfg.trails)) {
    logf("Trails: BlurOn %d -> %d", BlurOn(), g_cfg.trails);
    BlurOn() = static_cast<uint8_t>(g_cfg.trails);
  }
  tryInitRemix();

  readTimecycle();
  const Vec3  sun  = VectorToSun()[CurrentStoredValue() & 15];
  const float dirL = lum(DirR(), DirG(), DirB());
  const float ambL = lum(AmbR(), AmbG(), AmbB());

  float up = 1.0f;
  if (g_cfg.sunFade) {
    up = clampf((sun.z - g_cfg.sunFadeLo) / (g_cfg.sunFadeHi - g_cfg.sunFadeLo), 0.0f, 1.0f);
    up = up * up * (3.0f - 2.0f * up);  // smoothstep
  }
  const float sunI = clampf(g_cfg.sunScale * up, 0.0f, 100.0f);
  const float k    = g_cfg.domeScale * g_cfg.sunScale;
  const float dome[3] = {AmbR() * k, AmbG() * k, AmbB() * k};

  const int minuteOfDay = Hours() * 60 + Minutes();
  if (minuteOfDay != g_lastLogMinute && (minuteOfDay % g_cfg.logEveryMin) == 0) {
    g_lastLogMinute = minuteOfDay;
    logf("t=%02d:%02d sun=(%.2f %.2f %.2f) dir=(%.3f %.3f %.3f) L%.3f amb=(%.3f %.3f %.3f) L%.3f "
         "skyTop=(%d %d %d) skyBot=(%d %d %d) rain=%.2f weather=%d->%d %.2f | out sun=%.3f dome=(%.3f %.3f %.3f)%s",
         Hours(), Minutes(), sun.x, sun.y, sun.z, DirR(), DirG(), DirB(), dirL, AmbR(), AmbG(), AmbB(), ambL,
         SkyTopR(), SkyTopG(), SkyTopB(), SkyBotR(), SkyBotG(), SkyBotB(), Rain(), OldWeather(), NewWeather(),
         WeatherInterp(), sunI, dome[0], dome[1], dome[2],
         !g_cfg.control ? " (log only)" : (g_cfg.dome ? (g_domeLight ? "" : " (no dome yet)") : " (dome off)"));
    if (g_cfg.sunLight)
      logf("  own sun: %s, %u updates%s", g_sunLight ? "on" : "NOT CREATED", g_sunUpdates,
           sun.z < 0.0f && g_cfg.moonScale > 0.0f ? " (moon)" : "");
  }

  {  // diagnostic: sudden sun steps (dark bridge frames) with the camera heading at that moment
    static float lastL = -1.0f; static unsigned steps = 0;
    const float L = dirL * sunI;
    if (lastL >= 0.0f && std::fabs(L - lastL) > 0.2f * (lastL > 0.05f ? lastL : 0.05f) && steps < 400) {
      ++steps;
      const float* at3 = reinterpret_cast<const float*>(0x6FACF8 + 0x24);
      logf("sun step %.3f -> %.3f at frame %u (t+%.2f s), sun.z %.3f, cam fwd (%.2f %.2f %.2f)", lastL, L, g_frame,
           (GetTickCount() - g_camT0) / 1000.0f, sun.z, at3[0], at3[1], at3[2]);
    }
    lastL = L;
  }
  if (!g_remixReady) return;
  if (g_cfg.sunLight) {
    const float n = std::sqrt(sun.x * sun.x + sun.y * sun.y + sun.z * sun.z);
    Vec3 dir = n > 1e-6f ? Vec3{-sun.x / n, -sun.y / n, -sun.z / n} : Vec3{0.0f, 0.0f, -1.0f};
    float rad[3] = {DirR() * sunI, DirG() * sunI, DirB() * sunI};
    // fix42 (owner v51: is moonlight there at all?): at night the game's sun vector is below the horizon (z -0.5 at
    // 02:00), so the light shone up from under the ground - no moonlight. CClouds draws the moon opposite the sun:
    // light from there with the game's night directional colour (0.39 grey-blue) x MoonScale, faded in over the
    // first 0.15 of sun depth so dusk/dawn do not jump.
    const bool moon = g_cfg.moonScale > 0.0f && n > 1e-6f && sun.z < 0.0f;
    const bool moonFlip = moon != g_moonOn;
    g_moonOn = moon;
    if (moon) {
      dir = Vec3{-dir.x, -dir.y, -dir.z};
      const float mk = g_cfg.moonScale * (std::min)(1.0f, -sun.z / n / 0.15f);
      for (float& c : rad) c *= mk;
    }
    const float dot = dir.x * g_lastSunDir.x + dir.y * g_lastSunDir.y + dir.z * g_lastSunDir.z;
    if (moonFlip || (!g_sunLight && g_frame % 60 == 0) || (g_sunLight && dot < 0.99995f) ||  // ~0.6 degree
        changed(g_lastSunRad[0], rad[0], g_cfg.minChange) || changed(g_lastSunRad[1], rad[1], g_cfg.minChange) ||
        changed(g_lastSunRad[2], rad[2], g_cfg.minChange)) {
      updateSun(dir, rad);
      g_lastSunDir = dir;
      for (int i = 0; i < 3; ++i) g_lastSunRad[i] = rad[i];
    }
  }
  if (g_cfg.dome == 2) updateSkyDome();
  else if (g_cfg.skyPass) updateSkyPassFog();
  updateFill();
  updateFog();
  updateEmissive();
  updateWet();
  updateTraffic();
  if (!g_cfg.control) return;
  if (changed(g_lastSun, sunI, g_cfg.minChange)) {
    setOption("rtx.lightConversionDistantLightFixedIntensity", sunI);
    g_lastSun = sunI;
  }
  if (g_cfg.dome == 1 && (changed(g_lastDome[0], dome[0], g_cfg.minChange) ||
                     changed(g_lastDome[1], dome[1], g_cfg.minChange) ||
                     changed(g_lastDome[2], dome[2], g_cfg.minChange))) {
    const bool first = g_lastDome[0] < 0.0f;
    updateDome(dome[0], dome[1], dome[2]);
    for (int i = 0; i < 3; ++i) g_lastDome[i] = dome[i];
    if (first) logf("dome created: radiance (%.3f %.3f %.3f), handle %p", dome[0], dome[1], dome[2], g_domeLight);
  }
}

void __cdecl hookTimeCycleUpdate() {
  reinterpret_cast<void(__cdecl*)()>(g_origUpdate)();
  onFrame();
}

uintptr_t g_origBlurRender = 0;
unsigned  g_lastFilter[6] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
int       g_filterLogs = 0;

void __cdecl hookMotionBlurRender(void* cam, unsigned r, unsigned g, unsigned b, unsigned blur, int type,
                                  unsigned blurAlpha) {
  // CMBlur::OverlayRender replaces the colour and alpha for these types with fixed tints, so FilterScale
  // cannot reach them; IntroFilter=0 turns them into type 0 (plain overlay with alpha = blur = 0).
  if (!g_cfg.introFilter && (type == 3 || type == 5 || type == 6 || type == 8 || type == 9)) {
    type = 0;
    blur = 0;
  }
  const unsigned scaled = static_cast<unsigned>(static_cast<float>(blur) * g_cfg.filterScale + 0.5f);
  const unsigned now[6] = {r, g, b, blur, static_cast<unsigned>(type), blurAlpha};
  if (memcmp(now, g_lastFilter, sizeof now) != 0) {
    memcpy(g_lastFilter, now, sizeof now);
    if (g_filterLogs < 200 && (blur || type)) {
      ++g_filterLogs;
      logf("filter: rgb (%u %u %u) blur %u -> %u, type %d, blurAlpha %u", r, g, b, blur, scaled, type, blurAlpha);
    }
  }
  reinterpret_cast<void(__cdecl*)(void*, unsigned, unsigned, unsigned, unsigned, int, unsigned)>(g_origBlurRender)(
      cam, r, g, b, scaled > 255 ? 255 : scaled, type, blurAlpha);
}

// Stands in for CSprite2d::DrawRect / DrawRectXLU (cdecl, 5 pointer args, caller cleans).
void __cdecl skipRect(const void*, const void*, const void*, const void*, const void*) {}

// Redirects an E8 call at `site` (expected to reach `expected`) to `hook`; returns the old target or 0.
uintptr_t patchCall(uintptr_t site, uintptr_t expected, void* hook, const char* what) {
  uint8_t* p = reinterpret_cast<uint8_t*>(site);
  if (p[0] != 0xE8) { logf("%s: 0x%X is not a call (0x%02X) - not hooked", what, site, p[0]); return 0; }
  const uintptr_t target = site + 5 + at<int32_t>(site + 1);
  if (target != expected) logf("%s: call already redirected to 0x%X (another plugin) - chaining", what, target);
  DWORD old;
  if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) { logf("%s: VirtualProtect failed", what); return 0; }
  at<int32_t>(site + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  logf("%s: hooked call at 0x%X (orig 0x%X)", what, site, target);
  return target;
}

struct Pass { const char* key; uintptr_t site; uintptr_t target; };
constexpr Pass kPasses[] = {
    {"NoStaticShadows", 0x48E15F, 0x514800},  // CShadows::RenderStaticShadows
    {"NoStoredShadows", 0x48E164, 0x514220},  // CShadows::RenderStoredShadows
    {"NoCoronas",       0x48E178, 0x4F9090},  // CCoronas::Render
    {"NoFogEffect",     0x48E18C, 0x510E20},  // CPointLights::RenderFogEffect
    // CClouds::Render draws sun, moon, stars and clouds as RwIm2D (pre-transformed) sprites at the very start of
    // RenderScene. Remix takes the first pre-transformed/UI draw as the point to ray trace the frame and rasterizes
    // everything after it, so whenever the sun or a cloud was on screen the world came out as plain raster.
    {"NoClouds",        0x48E0F0, 0x4F6E70},
    // CCoronas::RenderReflections: lamp reflections on wet roads as Im2D sprites, called right after RenderRoads
    // and before buildings/cars/peds - Remix took it as UI and rasterized everything after the roads (v18 rain)
    {"NoCoronaReflections", 0x48E0FF, 0x4F9C20},
};

// fix47 (v57 225 s, "wedges"): the mission arrow over a car (C3dMarkers, arrow.dff: untextured, drawn by the game
// translucent and pulsing) comes out of Remix as a solid blue cone; near the camera it covers half the screen.
// C3dMarkers::Render (1.1 EN 0x51B630) calls C3dMarker::Render (0x51B3E0, thiscall) at 0x51B671 for each used marker
// of m_aMarkerArray (0x72D408, 32 x 0x78: +0x50 type (1 = arrow, m_pRpClumpArray 0x8E2838 slot 1 = arrow.dff),
// +0x74 m_fCameraRange). ArrowMinRange > 0: an arrow closer to the camera than that is not drawn (blip and the car
// stay); cylinders and other markers untouched.
float g_arrowMinRange = 0.0f;
uintptr_t g_origMarkerRender = 0;
unsigned g_arrowsHidden = 0;
void __fastcall hookMarkerRender(uint8_t* marker, void*) {
  if (*reinterpret_cast<uint16_t*>(marker + 0x50) == 1 && *reinterpret_cast<float*>(marker + 0x74) < g_arrowMinRange) {
    if (++g_arrowsHidden == 1 || g_arrowsHidden % 1000 == 0)
      logf("mission arrow hidden at %.1f m (%u frames so far)", *reinterpret_cast<float*>(marker + 0x74), g_arrowsHidden);
    return;
  }
  reinterpret_cast<void(__thiscall*)(void*)>(g_origMarkerRender)(marker);
}

void hookMarkers() {
  char path[MAX_PATH], buf[32];
  snprintf(path, sizeof path, "%s\\gta3_remix_sun.ini", g_dir);
  GetPrivateProfileStringA("Passes", "ArrowMinRange", "0", buf, sizeof buf, path);
  g_arrowMinRange = static_cast<float>(atof(buf));
  if (g_arrowMinRange <= 0.0f) return;
  g_origMarkerRender = patchCall(0x51B671, 0x51B3E0, reinterpret_cast<void*>(&hookMarkerRender), "C3dMarker::Render");
  if (g_origMarkerRender) logf("mission arrows hidden within %.1f m of the camera", g_arrowMinRange);
}

void disablePasses() {
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\gta3_remix_sun.ini", g_dir);
  for (const Pass& p : kPasses) {
    if (!GetPrivateProfileIntA("Passes", p.key, 0, path)) continue;
    uint8_t* s = reinterpret_cast<uint8_t*>(p.site);
    const uintptr_t target = p.site + 5 + at<int32_t>(p.site + 1);
    if (s[0] != 0xE8 || target != p.target) {
      logf("%s: 0x%X is not call 0x%X (0x%02X -> 0x%X) - left alone", p.key, p.site, p.target, s[0], target);
      continue;
    }
    DWORD old;
    if (!VirtualProtect(s, 5, PAGE_EXECUTE_READWRITE, &old)) { logf("%s: VirtualProtect failed", p.key); continue; }
    static const uint8_t kNop5[5] = {0x0F, 0x1F, 0x44, 0x00, 0x00};
    memcpy(s, kNop5, 5);
    VirtualProtect(s, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), s, 5);
    logf("%s: call 0x%X at 0x%X removed", p.key, p.target, p.site);
  }
}

// --- fix36: first-person view (owner 13.12: "as close as possible to the GTA VI mechanics") -------------------------
// The camera sits at the player's eyes: the head node ("Shead", CPed::m_apFrames[PED_HEAD] = +0x1A4 + 4, frame at
// AnimBlendFrameData +0x10) carried through its RW frame chain like CPedIK::GetComponentPosition, then by the ped
// matrix (+4). The animation moves it (walk bob, sitting in a car), the mouse turns the view (the game's follow cam
// keeps working underneath: aim, the player turns where the camera looks), in a vehicle the view follows the car.
// The head is shrunk so the camera does not look out through it; the body stays (look down: legs, in a car: arms).
// Hook: CCamera::Process (1.1 EN 0x46D3D0) builds its matrix, then calls CalculateDerivedValues (0x46EE80, frustum)
// and copies the matrix to the RW camera itself - we rewrite the matrix in front of that call, so culling, sound
// and the RW frame all see the first-person camera. Only follow-ped (4) and car/boat follow cams (18, 3, 22): aiming
// (sniper, rocket, M16), the game's own bumper cam, cutscenes and script cameras stay the game's.
// Offsets from plugin-sdk plugin_III (VALIDATE_OFFSET): CCamera.m_nActiveCam +0x76, m_asCams +0x1A4 (CCam 0x1A4,
// m_nCamMode +0xC short). CWorld::Players: plugin-sdk has only the 1.0 0x9412F0 (no reference in the 1.1 exe);
// 1.1 EN = 0x9414A8 and PlayerInFocus 0x95CF19 (260/201 code refs, "movzx PlayerInFocus; imul 4F; mov [x*4+Players]",
// FindPlayerPed 0x4A1240); CPlayerInfo 0x13C, m_pPed +0.
struct FpCfg {
  int   enabled  = 0;      // start in first person
  int   key      = 0x76;   // toggle key (VK, default F7)
  float up       = 0.07f;  // eyes above the head node, m (world up)
  float fwd      = 0.10f;  // eyes in front of the head node, m (horizontal view direction)
  float pitch    = 6.0f;   // degrees added upwards (the follow cams look down at the player)
  float smooth   = 0.5f;   // 0..0.95: low-pass of the head offset from the ped (bob without jitter)
  int   hideHead = 1;      // shrink the head node (it is also gone from shadows and mirrors)
  float headScale = 0.02f;
  int   vehRigid = 1;      // in a vehicle look along the car (game cam only when looking aside/behind)
  // fix63 (owner 13.12: "mouse smoothing and no head bob in first person, plus a free camera")
  float mouseSmooth = 0.06f; // s: time constant of the view direction low-pass (0 = off)
  int   noBob    = 1;      // on foot: eyes at a fixed point over the ped (head height slowly averaged), no walk bob
  int   freeKey  = 0x75;   // free camera toggle (VK, default F6)
  float freeSpeed = 8.0f;  // m/s, Shift x4; numpad 8/2/4/6 move, 9/3 up/down; the view follows the game camera
} g_fp;
uintptr_t g_origCdv = 0;
bool g_fpOn = false, g_fpKey = false, g_fpHave = false;
Vec3 g_fpOff{};
unsigned g_fpLogN = 0, g_fpLastLog = 0;
bool g_fcOn = false, g_fcKey = false;
Vec3 g_fcPos{};
float g_vYaw = 0.0f, g_vPitch = 0.0f;
Vec3 g_eyeL{};
bool g_vHave = false;
int64_t g_vT = 0;

inline Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
inline Vec3 vadd(Vec3 a, Vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vec3 vsub(Vec3 a, Vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3 vmul(Vec3 a, float k) { return v3(a.x * k, a.y * k, a.z * k); }
inline float vdot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 vcross(Vec3 a, Vec3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline Vec3 vnorm(Vec3 a) { const float l = std::sqrt(vdot(a, a)); return l > 1e-6f ? vmul(a, 1.0f / l) : a; }

// head node position in the ped's local space (through the frame chain, root excluded) and its frame; SEH-guarded
bool fpHeadLocal(uintptr_t ped, Vec3& local, uintptr_t& frame) {
  __try {
    // re3 PedNode: PED_TORSO 0, PED_MID 1, PED_HEAD 2 (fix37d: v46 used 1 = chest, 5 cm from the ped origin -> the
    // camera sat inside the torso and HideHead shrank the chest)
    const uintptr_t fd = at<uintptr_t>(ped + 0x1A4 + 4 * 2);
    if (fd < 0x10000) return false;
    uintptr_t f = at<uintptr_t>(fd + 0x10);
    if (f < 0x10000) return false;
    frame = f;
    float p[3] = {0.0f, 0.0f, 0.0f};
    int depth = 0;
    for (;;) {
      const uintptr_t parent = at<uintptr_t>(f + 4);
      if (!parent) break;                      // f is the clump frame: its matrix is the ped matrix
      if (++depth > 12) return false;
      const float* m = reinterpret_cast<const float*>(f + 0x10);  // RwFrame.modelling: right, up, at, pos
      float q[3];
      for (int i = 0; i < 3; ++i) q[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
      p[0] = q[0]; p[1] = q[1]; p[2] = q[2];
      f = parent;
    }
    if (!depth) return false;
    local = v3(p[0], p[1], p[2]);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void fpShrink(uintptr_t frame, float k) {
  __try {
    float* m = reinterpret_cast<float*>(frame + 0x10);
    for (int i = 0; i < 3; ++i) { m[i] *= k; m[4 + i] *= k; m[8 + i] *= k; }
  } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// fix55 (owner 13.12: free run, a key to mark what he noticed): MarkKey (default F9) writes a MARK line - player,
// camera position and view direction, game clock, frame - and beeps. tools/free-run.ps1 turns each MARK into frames
// from the run video and a log excerpt (video\<Name>-marks).
int g_markKey = 0x78;
bool g_markDown = false;
unsigned g_markN = 0;
void markUpdate(uintptr_t cam) {
  if (g_markKey <= 0) return;
  const bool down = (GetAsyncKeyState(g_markKey) & 0x8000) != 0;
  if (down && !g_markDown) {
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {
      ++g_markN;
      const Vec3 cp = *reinterpret_cast<Vec3*>(cam + 0x34), F = *reinterpret_cast<Vec3*>(cam + 0x14);
      float p[3] = {0.0f, 0.0f, 0.0f};
      const uintptr_t ped = at<uintptr_t>(0x9414A8 + at<uint8_t>(0x95CF19) % 2 * 0x13C);
      if (ped >= 0x10000) { const float* PM = reinterpret_cast<const float*>(ped + 4); p[0] = PM[12]; p[1] = PM[13]; p[2] = PM[14]; }
      logf("MARK %u f%u player (%.1f %.1f %.1f) cam (%.1f %.1f %.1f) dir (%.2f %.2f %.2f) clock %02u:%02u", g_markN,
           g_frame, p[0], p[1], p[2], cp.x, cp.y, cp.z, F.x, F.y, F.z, static_cast<unsigned>(Hours()),
           static_cast<unsigned>(Minutes()));
      MessageBeep(MB_ICONASTERISK);
    }
  }
  g_markDown = down;
}

// fix63: frame-time step (s), clamped; time-based smoothing of the view direction (yaw/pitch, yaw wrapped)
float viewDt() {
  const int64_t now = qpcNow();
  static double ms = 0.0;
  if (ms == 0.0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); ms = 1.0 / static_cast<double>(f.QuadPart); }
  const float dt = g_vT ? clampf(static_cast<float>((now - g_vT) * ms), 0.0f, 0.1f) : 0.0f;
  g_vT = now;
  return dt;
}
Vec3 smoothView(Vec3 F, float dt) {
  F = vnorm(F);
  const float yaw = std::atan2(F.y, F.x), pitch = std::asin(clampf(F.z, -1.0f, 1.0f));
  if (!g_vHave || g_fp.mouseSmooth <= 0.0f) { g_vYaw = yaw; g_vPitch = pitch; g_vHave = true; }
  else {
    const float k = 1.0f - std::exp(-dt / g_fp.mouseSmooth);
    float d = yaw - g_vYaw;
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    g_vYaw += d * k; g_vPitch += (pitch - g_vPitch) * k;
  }
  const float cp = std::cos(g_vPitch);
  return v3(std::cos(g_vYaw) * cp, std::sin(g_vYaw) * cp, std::sin(g_vPitch));
}
void camWrite(uintptr_t cam, Vec3 F, Vec3 pos, float pitchDeg) {
  F = vnorm(F);
  const Vec3 wup = v3(0.0f, 0.0f, 1.0f);
  const Vec3 L = vnorm(vcross(wup, F));             // the game's "right" is actually left: Up x Front
  const Vec3 U1 = vnorm(vcross(F, L));
  const float a = pitchDeg * 0.0174533f, c = std::cos(a), s = std::sin(a);
  const Vec3 F2 = vnorm(vadd(vmul(F, c), vmul(U1, s))), U2 = vnorm(vsub(vmul(U1, c), vmul(F, s)));
  *reinterpret_cast<Vec3*>(cam + 0x04) = vcross(U2, F2);
  *reinterpret_cast<Vec3*>(cam + 0x14) = F2;
  *reinterpret_cast<Vec3*>(cam + 0x24) = U2;
  *reinterpret_cast<Vec3*>(cam + 0x34) = pos;
}
bool keyDown(int vk) { return vk > 0 && (GetAsyncKeyState(vk) & 0x8000) != 0; }
bool gameFocused() { DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); return pid == GetCurrentProcessId(); }
// fix63 free camera: starts where the current camera is, moves on the numpad along the view, looks where the game
// camera looks (mouse as usual); the player stays where he is (the numpad is not bound on foot in GTA III defaults)
bool fcUpdate(uintptr_t cam, float dt) {
  const bool down = keyDown(g_fp.freeKey);
  if (down && !g_fcKey && gameFocused()) {
    g_fcOn = !g_fcOn; g_vHave = false;
    g_fcPos = *reinterpret_cast<Vec3*>(cam + 0x34);
    logf("free camera %s (f%u) at (%.1f %.1f %.1f)", g_fcOn ? "on" : "off", g_frame, g_fcPos.x, g_fcPos.y, g_fcPos.z);
  }
  g_fcKey = down;
  if (!g_fcOn) return false;
  const Vec3 F = smoothView(*reinterpret_cast<Vec3*>(cam + 0x14), dt);
  if (gameFocused()) {
    const Vec3 fh = vnorm(v3(F.x, F.y, 0.0f)), L = vnorm(vcross(v3(0.0f, 0.0f, 1.0f), fh));
    const float v = g_fp.freeSpeed * (keyDown(VK_SHIFT) ? 4.0f : 1.0f) * dt;
    Vec3 m{};
    if (keyDown(VK_NUMPAD8)) m = vadd(m, F);
    if (keyDown(VK_NUMPAD2)) m = vsub(m, F);
    if (keyDown(VK_NUMPAD4)) m = vadd(m, L);
    if (keyDown(VK_NUMPAD6)) m = vsub(m, L);
    if (keyDown(VK_NUMPAD9)) m = vadd(m, v3(0.0f, 0.0f, 1.0f));
    if (keyDown(VK_NUMPAD3)) m = vsub(m, v3(0.0f, 0.0f, 1.0f));
    if (vdot(m, m) > 0.0f) g_fcPos = vadd(g_fcPos, vmul(vnorm(m), v));
  }
  camWrite(cam, F, g_fcPos, 0.0f);
  return true;
}

void fpUpdate(uintptr_t cam) {
  markUpdate(cam);
  const float dt = viewDt();
  if (fcUpdate(cam, dt)) return;
  const bool down = (GetAsyncKeyState(g_fp.key) & 0x8000) != 0;
  if (down && !g_fpKey) {
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) { g_fpOn = !g_fpOn; g_fpHave = false; g_vHave = false; logf("first person %s (f%u)", g_fpOn ? "on" : "off", g_frame); }
  }
  g_fpKey = down;
  if (!g_fpOn) return;
  const int mode = at<int16_t>(cam + 0x1A4 + at<uint8_t>(cam + 0x76) % 3 * 0x1A4 + 0xC);
  const bool onFoot = mode == 4, inCar = mode == 18 || mode == 3 || mode == 22;
  if (!onFoot && !inCar) { g_fpHave = false; g_vHave = false; return; }
  const uintptr_t ped = at<uintptr_t>(0x9414A8 + at<uint8_t>(0x95CF19) % 2 * 0x13C);  // Players[PlayerInFocus].m_pPed
  if (ped < 0x10000) return;
  const float* PM = reinterpret_cast<const float*>(ped + 4);  // CMatrix: right, forward, up, pos
  const Vec3 pedPos = v3(PM[12], PM[13], PM[14]);
  Vec3 F = *reinterpret_cast<Vec3*>(cam + 0x14), U = *reinterpret_cast<Vec3*>(cam + 0x24);
  const Vec3 camPos = *reinterpret_cast<Vec3*>(cam + 0x34);
  Vec3 hl{}; uintptr_t frame = 0;
  const float dcam = std::sqrt(vdot(vsub(camPos, pedPos), vsub(camPos, pedPos)));
  bool headOk = dcam <= 40.0f && fpHeadLocal(ped, hl, frame);
  const float hlen = std::sqrt(vdot(hl, hl));
  if (headOk && (hlen < 0.25f || hlen > 1.5f)) {
    // implausible head position (wrong node): fixed eye height above the ped origin, head left as it is
    if (g_fpLogN < 20 && g_frame - g_fpLastLog > 300) {
      ++g_fpLogN; g_fpLastLog = g_frame;
      logf("first person: head node %.2f m from the ped origin - implausible, fixed eye height used", hlen);
    }
    hl = v3(0.0f, 0.0f, 0.62f); frame = 0;
  }
  if (!headOk) {
    if (g_fpLogN < 20 && g_frame - g_fpLastLog > 300) {
      ++g_fpLogN; g_fpLastLog = g_frame;
      logf("first person: skipped f%u mode %d ped %08X cam-ped %.1f m (head chain %s)", g_frame, mode,
           static_cast<unsigned>(ped), dcam, frame ? "ok" : "failed");
    }
    return;
  }
  // head in world = ped matrix * local; the offset from the ped is smoothed
  const Vec3 off = v3(PM[0] * hl.x + PM[4] * hl.y + PM[8] * hl.z, PM[1] * hl.x + PM[5] * hl.y + PM[9] * hl.z,
                      PM[2] * hl.x + PM[6] * hl.y + PM[10] * hl.z);
  const float k = g_fpHave ? clampf(1.0f - g_fp.smooth, 0.05f, 1.0f) : 1.0f;
  g_fpOff = vadd(g_fpOff, vmul(vsub(off, g_fpOff), k));
  if (onFoot && g_fp.noBob) {
    // fix63: no walk bob - the head's position in the ped's own space averaged over ~0.6 s (step bob x0.15, sway x0.3), then carried by the ped
    // matrix. fix65 (free9: the eye straight over the ped origin sat 0.3 m behind the head of a running ped - his own
    // shoulders in view): the forward lean is kept, only the per-step swing is filtered out
    g_eyeL = g_fpHave ? vadd(g_eyeL, vmul(vsub(hl, g_eyeL), 1.0f - std::exp(-dt / 0.6f))) : hl;
    g_fpOff = v3(PM[0] * g_eyeL.x + PM[4] * g_eyeL.y + PM[8] * g_eyeL.z, PM[1] * g_eyeL.x + PM[5] * g_eyeL.y + PM[9] * g_eyeL.z,
                 PM[2] * g_eyeL.x + PM[6] * g_eyeL.y + PM[10] * g_eyeL.z);
  }
  g_fpHave = true;
  if (inCar && g_fp.vehRigid) {
    const Vec3 car = vnorm(v3(PM[4], PM[5], PM[6]));  // a ped in a vehicle carries the vehicle's orientation
    const Vec3 fh = vnorm(v3(F.x, F.y, 0.0f)), ch = vnorm(v3(car.x, car.y, 0.0f));
    if (vdot(fh, ch) > 0.6f) F = car;               // looking left/right/behind: keep the game's camera
  }
  (void)U;
  F = smoothView(F, dt);
  const Vec3 wup = v3(0.0f, 0.0f, 1.0f);
  const Vec3 fh = vnorm(v3(F.x, F.y, 0.0f));
  const Vec3 pos = vadd(vadd(pedPos, g_fpOff), vadd(vmul(wup, g_fp.up), vmul(fh, g_fp.fwd)));
  camWrite(cam, F, pos, g_fp.pitch);
  if (g_fp.hideHead && frame) fpShrink(frame, g_fp.headScale);
  if (g_fpLogN < 40 && g_frame - g_fpLastLog > 600) {
    ++g_fpLogN; g_fpLastLog = g_frame;
    logf("first person f%u: mode %d head local (%.2f %.2f %.2f) offset (%.2f %.2f %.2f), third-person cam was %.1f m away",
         g_frame, mode, hl.x, hl.y, hl.z, off.x, off.y, off.z, dcam);
  }
}
void __fastcall hookCdv(void* cam, void*) {
  fpUpdate(reinterpret_cast<uintptr_t>(cam));
  reinterpret_cast<void(__thiscall*)(void*)>(g_origCdv)(cam);
}
void loadFirstPerson(const char* path) {
  auto f = [&](const char* k, float d) {
    char b[32]; GetPrivateProfileStringA("FirstPerson", k, "", b, sizeof b, path);
    return *b ? static_cast<float>(atof(b)) : d;
  };
  g_fp.enabled   = GetPrivateProfileIntA("FirstPerson", "Enabled", g_fp.enabled, path);
  g_fp.key       = GetPrivateProfileIntA("FirstPerson", "Key", g_fp.key, path);
  g_fp.up        = f("EyeUp", g_fp.up);
  g_fp.fwd       = f("EyeForward", g_fp.fwd);
  g_fp.pitch     = f("PitchUp", g_fp.pitch);
  g_fp.smooth    = clampf(f("Smooth", g_fp.smooth), 0.0f, 0.95f);
  g_fp.hideHead  = GetPrivateProfileIntA("FirstPerson", "HideHead", g_fp.hideHead, path);
  g_fp.headScale = clampf(f("HeadScale", g_fp.headScale), 0.001f, 1.0f);
  g_fp.vehRigid  = GetPrivateProfileIntA("FirstPerson", "VehicleRigid", g_fp.vehRigid, path);
  g_markKey      = GetPrivateProfileIntA("FirstPerson", "MarkKey", g_markKey, path);
  g_fp.mouseSmooth = clampf(f("MouseSmooth", g_fp.mouseSmooth), 0.0f, 0.5f);
  g_fp.noBob     = GetPrivateProfileIntA("FirstPerson", "NoBob", g_fp.noBob, path);
  g_fp.freeKey   = GetPrivateProfileIntA("FirstPerson", "FreeCamKey", g_fp.freeKey, path);
  g_fp.freeSpeed = clampf(f("FreeCamSpeed", g_fp.freeSpeed), 0.5f, 100.0f);
  logf("first person: MouseSmooth=%g NoBob=%d FreeCamKey=0x%X FreeCamSpeed=%g", g_fp.mouseSmooth, g_fp.noBob,
       g_fp.freeKey, g_fp.freeSpeed);
  g_fpOn = g_fp.enabled != 0;
  logf("first person: Enabled=%d Key=0x%X EyeUp=%g EyeForward=%g PitchUp=%g Smooth=%g HideHead=%d HeadScale=%g "
       "VehicleRigid=%d MarkKey=0x%X", g_fp.enabled, g_fp.key, g_fp.up, g_fp.fwd, g_fp.pitch, g_fp.smooth, g_fp.hideHead,
       g_fp.headScale, g_fp.vehRigid, g_markKey);
}
void installFirstPerson() {
  if (g_fp.key <= 0 && g_fp.freeKey <= 0) { logf("first person: Key=0 and FreeCamKey=0 - off"); return; }
  // the one call to CalculateDerivedValues inside CCamera::Process (re3: right before CDraw::SetFOV)
  uintptr_t found = 0; int n = 0;
  for (uintptr_t a = 0x46D3D0; a < 0x46D3D0 + 0x2800; ++a)
    if (at<uint8_t>(a) == 0xE8 && a + 5 + at<int32_t>(a + 1) == 0x46EE80) { found = a; ++n; }
  if (n != 1) { logf("first person: %d calls to CalculateDerivedValues in CCamera::Process (want 1) - off", n); return; }
  g_origCdv = patchCall(found, 0x46EE80, reinterpret_cast<void*>(&hookCdv), "first person (CalculateDerivedValues)");
}

bool install() {
  if (at<uint32_t>(kVersionProbe) != 0x53E58955) {
    logf("not GTA III 1.1 EN (probe 0x%08X) - plugin disabled", at<uint32_t>(kVersionProbe));
    return false;
  }
  uint8_t* site = reinterpret_cast<uint8_t*>(kCallSite);
  if (site[0] != 0xE8) { logf("call site 0x%X is not a call (0x%02X) - plugin disabled", kCallSite, site[0]); return false; }
  const uintptr_t target = kCallSite + 5 + at<int32_t>(kCallSite + 1);
  if (target != kUpdate) logf("call site already redirected to 0x%X (another plugin) - chaining", target);
  g_origUpdate = target;
  DWORD old;
  if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old)) { logf("VirtualProtect failed"); return false; }
  at<int32_t>(kCallSite + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&hookTimeCycleUpdate) - (kCallSite + 5));
  VirtualProtect(site, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), site, 5);
  logf("hooked CTimeCycle::Update call at 0x%X (orig 0x%X)", kCallSite, target);
  g_origBlurRender = patchCall(kBlurCallSite, kBlurRender, reinterpret_cast<void*>(&hookMotionBlurRender),
                               "CMBlur::MotionBlurRender");
  disablePasses();
  hookMarkers();
  if (g_cfg.matColor) {
    // atomic render callback draw loop: SetSurfaceProperties, then DrawIndexedPrimitive or DrawPrimitive wrapper
    patchGenerationDist();
    g_origSurf    = patchCall(0x5DFE38, 0x5BB750, reinterpret_cast<void*>(&hookSurfaceProps), "RwD3D8SetSurfaceProperties");
    g_origDrawIdx = patchCall(0x5DFE7A, 0x5BB370, reinterpret_cast<void*>(&hookDrawIdx), "atomic DrawIndexedPrimitive");
    g_origDraw    = patchCall(0x5DFE90, 0x5BB400, reinterpret_cast<void*>(&hookDraw), "atomic DrawPrimitive");
    // MatFX render callback (vehicles): SetSurfaceProperties 0x5D0F5D, plain per-mesh renderer 0x5CEE40 draws
    const bool fx = patchCall(0x5D0FE0, 0x5CEE40, reinterpret_cast<void*>(&hookFxPlain), "MatFX plain renderer") &&
                    patchCall(0x5CEEED, 0x5BB370, reinterpret_cast<void*>(&hookDrawIdx), "MatFX DrawIndexedPrimitive") &&
                    patchCall(0x5CEF03, 0x5BB400, reinterpret_cast<void*>(&hookDraw), "MatFX DrawPrimitive");
    if (!fx) logf("MatColor: MatFX path not fully hooked");
    if (g_cfg.envMapOff) {
      // env map (case 1) and bump env map (case 3) -> plain renderer: same first three args (mesh, flags, texture)
      int n = 0;
      n += patchCall(0x5D0FA8, 0x5CF980, reinterpret_cast<void*>(&hookFxEnv), "EnvMapOff env map") != 0;
      n += patchCall(0x5D0FBF, 0x5D0100, reinterpret_cast<void*>(&hookFxPlain), "EnvMapOff bump env map") != 0;
      logf("EnvMapOff: %d of 2 env-map renders redirected", n);
    }
    if (!g_origSurf || !g_origDrawIdx || !g_origDraw) {
      logf("MatColor: not all three calls hooked - surface hook bypassed");
      g_cfg.matColor = 0;
      if (g_origSurf) patchCall(0x5DFE38, reinterpret_cast<uintptr_t>(&hookSurfaceProps), reinterpret_cast<void*>(g_origSurf), "SetSurfaceProperties restore");
    }
  }
  if (g_cfg.sprite3d || g_cfg.rasterPhase || g_cfg.skyPass) {
    // CSprite::FlushSpriteBuffer: both RwIm2DRenderPrimitive calls (with and without the z-test toggle)
    // fix15: the call instructions (v23 used the return addresses 0x51C784/0x51C7AB logged by Im2DLog)
    g_origSpriteIm2D = patchCall(0x51C77F, 0x5A46F0, reinterpret_cast<void*>(&hookSpriteFlush), "sprite flush Im2D (ztest off)");
    const uintptr_t o2 = patchCall(0x51C7A6, 0x5A46F0, reinterpret_cast<void*>(&hookSpriteFlush), "sprite flush Im2D");
    if (!g_origSpriteIm2D) g_origSpriteIm2D = o2;
    if (!g_origSpriteIm2D) {
      logf("Sprite3D: flush calls not found - off");
      g_cfg.sprite3d = g_cfg.rasterPhase = g_cfg.skyPass = 0;
    }
    // fix17 (v25: headlights, lamp glows and siren lights there in some views, gone in others): coronas do not go
    // through the buffer - CSprite::RenderOneXLUSprite (0x51CB90, CCoronas) and its rotate/aspect variant (0x51D340)
    // draw their own 4-vertex fan (0x64C484) with RwIm2D. Remix rasterises pre-transformed draws without starting
    // the RT frame, so a corona drawn before the RT injection is painted over by the traced image.
    // fix19: one dispatcher (sky pass / raster phase with the LOS test / Corona3D / plain raster)
    if ((g_cfg.sprite3d && g_cfg.corona3d) || g_cfg.rasterPhase || g_cfg.skyPass) {
      const uintptr_t c1 = patchCall(0x51CEE7, 0x5A46F0, reinterpret_cast<void*>(&hookSpriteOne), "one XLU sprite Im2D");
      const uintptr_t c2 = patchCall(0x51D7CD, 0x5A46F0, reinterpret_cast<void*>(&hookSpriteOne), "one XLU sprite rotate Im2D");
      logf("single-sprite draws: %d of 2 hooked (Corona3D=%d)", (c1 ? 1 : 0) + (c2 ? 1 : 0), g_cfg.corona3d);
    }
  }
  if (g_cfg.rasterPhase) {
    // CCoronas::Render (0x48E178) and CWeaponEffects::Render (0x48E187) leave RenderEffects for the raster phase
    g_defCoronas = patchCall(0x48E178, 0x4F9090, reinterpret_cast<void*>(&nopPass), "defer CCoronas::Render") != 0;
    g_defWeapons = patchCall(0x48E187, 0x564EB0, reinterpret_cast<void*>(&nopPass), "defer CWeaponEffects::Render") != 0;
    // CWeather::RenderRainStreaks (0x48E12D) and CCoronas::RenderReflections (0x48E0FF) leave RenderScene
    if (g_cfg.deferStreaks) {
      g_defStreaks = patchCall(0x48E12D, 0x524790, reinterpret_cast<void*>(&nopPass), "defer rain streaks") != 0;
      if (g_defStreaks)
        g_origStreakDraw = patchCall(0x524CE9, 0x5B6AE0, reinterpret_cast<void*>(&hookStreakDraw), "rain streak draw");
      if (g_defStreaks && !g_origStreakDraw) g_defStreaks = false;  // no hook = the white-out path: keep them off
    }
    if (g_cfg.deferRefl)
      g_defRefl = patchCall(0x48E0FF, 0x4F9C20, reinterpret_cast<void*>(&nopPass), "defer corona reflections") != 0;
    logf("raster phase: coronas %s, weapon effects %s, rain streaks %s, corona reflections %s",
         g_defCoronas ? "deferred" : "NOT deferred (NoCoronas?)", g_defWeapons ? "deferred" : "NOT deferred",
         g_defStreaks ? "deferred" : "in RenderScene", g_defRefl ? "deferred" : "in RenderScene");
  }
  if (g_cfg.skyPass) {
    // DoRWStuffStartOfFrame_Horizon -> CClouds::RenderBackground (0x48D200), the horizon wrapper (0x48D210),
    // RenderScene -> CClouds::Render (0x48E0F0; NoClouds must be 0)
    g_origSkyBg  = patchCall(0x48D200, 0x4F7FE0, reinterpret_cast<void*>(&hookSkyBg), "sky pass RenderBackground");
    g_origSkyHz  = patchCall(0x48D210, 0x4F86D0, reinterpret_cast<void*>(&hookSkyHz), "sky pass RenderHorizon");
    g_origClouds = patchCall(0x48E0F0, 0x4F6E70, reinterpret_cast<void*>(&hookClouds), "sky pass CClouds::Render");
    if (!g_origSkyBg || !g_origSkyHz) logf("sky pass: background/horizon not hooked - the sky stays empty there");
    if (!g_origClouds) logf("sky pass: CClouds::Render not hooked (NoClouds=1?) - no clouds, sun or moon sprites");
  }
  if (g_cfg.im2dLog || g_cfg.fog == 2 || g_cfg.rasterPhase) {
    g_origScene   = patchCall(0x48E6B9, 0x48E0F0, reinterpret_cast<void*>(&hookRenderScene), "RenderScene");
    g_origEffects = patchCall(0x48E6C3, 0x48E150, reinterpret_cast<void*>(&hookRenderEffects), "RenderEffects");
    if (!g_origScene || !g_origEffects) { logf("Im2DLog: render phase hooks missing - off"); g_cfg.im2dLog = 0; }
  }
  if (g_cfg.lodMax > 0.0f) {
    const uintptr_t sites[] = {0x48D0B2, 0x48D1A2, 0x48E75C, 0x48E841};
    int n = 0;
    for (uintptr_t s : sites) {
      const uintptr_t t = patchCall(s, 0x528E90, reinterpret_cast<void*>(&hookSetRwCamera), "SetRenderWareCamera");
      if (t) { ++n; if (!g_origSetRwCam) g_origSetRwCam = t; }
    }
    if (n != 4 || !g_origSetRwCam) { logf("LodMax: %d of 4 SetRenderWareCamera calls hooked - off", n); g_cfg.lodMax = 0.0f; }
  }
  if (!g_cfg.skyRaster) {
    // The game paints the sky as 0..6 screen-space rects whose number depends on the camera pitch
    // (4 DrawRect in RenderBackground 1.1 EN 0x4F7FE0, DrawRectXLU + DrawRect in RenderHorizon 0x4F86D0).
    // rtx.skyDrawcallIdThreshold counts draw calls, so with a varying count world meshes (the bridge under the
    // player, buildings) were taken for sky and vanished frame to frame. With the rects gone the threshold is 0
    // and the sky is the Dome=2 gradient.
    struct Site { uintptr_t at, target; };
    const Site sites[] = {{0x4F8147, 0x51FC30}, {0x4F84F6, 0x51FC30}, {0x4F8590, 0x51FC30},
                          {0x4F8677, 0x51FC30}, {0x4F876C, 0x51FCB0}, {0x4F8897, 0x51FC30}};
    int n = 0;
    for (const Site& s : sites) n += patchCall(s.at, s.target, reinterpret_cast<void*>(&skipRect), "sky rect") != 0;
    logf("sky raster: %d of 6 sky rect draws removed", n);
  }
  if (g_car.enabled) {
    // CShadows::StoreCarLightShadow (1.1 EN 0x513C80 = 1.0 0x513A70 + 0x210), 12 args, caller cleans 0x30.
    // 0x53974D: front pool, 0x5397F7: rear pool (red 35,0,0), 0x537BDE: third caller.
    const uintptr_t sites[] = {0x53974D, 0x5397F7, 0x537BDE};
    for (uintptr_t s : sites) {
      const uintptr_t t = patchCall(s, 0x513C80, reinterpret_cast<void*>(&hookCarLight), "StoreCarLightShadow");
      if (t && !g_origCarLight) g_origCarLight = t;
    }
    if (!g_origCarLight) g_car.enabled = 0;
    if (g_car.enabled && g_car.headSource) {
      // v30: 0x539154/0x53926F/0x53935F/0x539400 (ids car+0xE/+0xF) are the tail lights. The headlight coronas
      // are the pairs 0x53897F/0x538AA5 and 0x538BCD/0x538CF3: id = car (ebp = this since 0x535D84) and car+1,
      // colour r = g = b.
      const uintptr_t heads[] = {0x53897F, 0x538AA5, 0x538BCD, 0x538CF3};
      int n = 0;
      for (uintptr_t s : heads) {
        const uintptr_t t = patchCall(s, 0x4FA160, reinterpret_cast<void*>(&hookHeadCorona), "headlight corona");
        if (t) { ++n; if (!g_origRegCorona) g_origRegCorona = t; }
      }
      logf("HeadSource: %d of 4 headlight corona calls hooked", n);
      if (!g_origRegCorona) g_car.headSource = 0;
    }
  }
  if (g_car.points) {
    // CPointLights::AddLight (1.1 EN 0x510980 = 1.0 0x510790 + 0x1F0); every caller pops 0x34 (13 dwords).
    const uintptr_t sites[] = {0x431863, 0x444984, 0x455CDC, 0x47492C, 0x479D1E, 0x4FAA72, 0x4FAB38, 0x4FAC26,
                               0x4FAC93, 0x537D17, 0x538082, 0x5398D2, 0x5399C3, 0x539A39, 0x55A633, 0x55A75A,
                               0x55DDC5, 0x55E241, 0x55EE01, 0x55F408, 0x560BF9, 0x562BAA, 0x563CEB};
    int n = 0;
    for (uintptr_t s : sites) {
      const uintptr_t t = patchCall(s, 0x510980, reinterpret_cast<void*>(&hookAddLight), "CPointLights::AddLight");
      if (t) { ++n; if (!g_origAddLight) g_origAddLight = t; }
    }
    logf("point lights: %d of %d AddLight calls hooked", n, static_cast<int>(sizeof sites / sizeof sites[0]));
    if (!g_origAddLight) g_car.points = 0;
  }
  if (g_car.lampWorld) {
    // fix23: CEntity::PreRender 0x474BC0 -> ProcessLightsForEntity 0x4FA610 (thiscall); inside it the lamp corona
    // 0x4FA9D0 -> 0x4FA1C0 and the light pool 0x4FAE40 -> 0x5132B0. AddLight sites inside need hookAddLight.
    g_origPlfe = patchCall(0x474BC0, 0x4FA610, reinterpret_cast<void*>(&hookPlfe), "ProcessLightsForEntity");
    g_origLampCorona = patchCall(0x4FA9D0, 0x4FA1C0, reinterpret_cast<void*>(&hookLampCorona), "lamp corona");
    g_origLampShadow = patchCall(0x4FAE40, 0x5132B0, reinterpret_cast<void*>(&hookLampShadow), "lamp light pool");
    g_lampPassOk = g_origPlfe && g_origLampCorona && g_origLampShadow && g_origAddLight;
    if (!g_lampPassOk)  // without all of them our extra calls would add game coronas / pools / lights
      logf("lamp world: hooks incomplete (plfe %d corona %d pool %d addlight %d) - extra pass off", g_origPlfe != 0,
           g_origLampCorona != 0, g_origLampShadow != 0, g_origAddLight != 0);
    else
      logf("lamp world: hooks in place");
  }
  installFirstPerson();
  return true;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(module);
    GetModuleFileNameA(module, g_dir, MAX_PATH);
    if (char* slash = strrchr(g_dir, '\\')) *slash = 0;
    char logPath[MAX_PATH];
    snprintf(logPath, sizeof logPath, "%s\\gta3_remix_sun.log", g_dir);
    g_log = fopen(logPath, "w");
    logf("gta3_remix_sun loaded from %s", g_dir);
    loadSettings();
    install();
  }
  return TRUE;
}
