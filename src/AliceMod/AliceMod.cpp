// AliceMod: features from our Xbox 360 port, brought to the PC version as a MadnessPatch module.
// The logic, constants and look follow the port (alice_fov.cpp, alice_unlock_fx.cpp, the alice_aim_controls block of
// alice_movie_skip.cpp and alice_pc_menu.cpp). Here they sit on MadnessPatch's own hook points: its XInputGetState /
// XInputSetState path (SDL), its achievement toast, its ProcessEvent hook (camera update, viewport PostRender) and its
// Canvas drawing helpers (AchievementOverlay), so the menu is drawn by the game like MadnessPatch's achievement list.
#include "Common.hpp"
#include "Features.hpp"
#include "AliceMod.hpp"

#include <shlobj.h>

#include <chrono>
#include <cstdarg>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>

#pragma comment(lib, "winmm.lib")

extern safetyhook::InlineHook XInputGetStateHook; // SDLControllerInput.cpp: the real XInputGetState

namespace AliceMod
{
	AchievementOverlay::Texture& Wordmark();
	void DrawWordmark(AchievementOverlay::DrawCtx& d, float x, float y, float h, const FLinearColor& color);

	namespace
	{
		using AO_DrawCtx = AchievementOverlay::DrawCtx;
		using AchievementOverlay::Srgb;

		// ---- Settings ([AliceMod] in MadnessPatch.ini) -----------------------------------------------------------

		struct Settings
		{
			double fov = 0.0;          // degrees added to the 70-degree play view, -20..40
			double sound = 1.0;        // unlock chime
			double vibration = 1.0;    // unlock vibration
			double introSkip = 1.0;    // a press skips the intro movie on screen (read by IntroSkip.cpp at start)
			double ff = 1.0;           // hold B for 2 s to run the game faster
			double ffSpeed = 8.0;      // x, 2..8
			double toastStyle = 6.0;   // AchievementOverlay::g_toastStyle (6 = Steam's own toast)
			double toastCorner = 0.0;  // AchievementOverlay::g_toastCorner
			double bloom = 100.0;      // % of the game's own bloom, 0..100
			double cutsceneFov = 1.0;  // cutscenes keep the game's own FOV
			double dxvkTexMem = 512.0; // MB for DXVK's d3d9.textureMemory (DXVK default 100); 0 = managed textures in GPU-visible
			                        // buffers (no file-mapping staging copies, no 10 MB/submission upload throttle), -1 = leave DXVK's default
			double noAmp = 1.0;        // keep Scaleform's AMP profiler server from starting (DisableScaleformAMP)
			double prompts = 3.0;      // button prompts, [Input] UsePS3ControllerIcons: 0 auto, 1 Xbox 360, 2 PS3, 3 Steam Deck
			double matchDisplay = 1.0; // at start: resolution + frame cap from the screen's current mode
			double renderScale = 0.0;  // % of the output resolution the 3D scene renders at; 0 = auto
			double physx = 2.0;        // [AliceMod] PhysXLevel (0 off/low, 1 medium, 2 high), applied to the engine at start
			double mallocSpin = 4000;  // spin count for the engine's malloc lock (0 = the game's default, no spinning)
			double introMinShow = 0.8; // s each startup logo stays on screen (from its first frame) before a press stops it
			double nativeRes = 0.0;    // MatchDisplay output: 0 = up to 1080 lines (the screen's aspect), 1 = the screen's own
			double menuTicks = 2.0;    // ratchet tick on each menu step: 0 off, 1 soft, 2 firm
			double hysteriaBoom = 3.0; // rumble when Hysteria starts: 0 off, 1 weak, 2 medium, 3 strong
			double deathBoom = 3.0;    // rumble when Alice dies (her scream and its boom): 0 off, 1 weak, 2 medium, 3 strong
			double introBright = 125.0; // % brightness of the startup logo movies
			double introSat = 160.0;    // % colour (saturation) of the startup logo movies
			double cheshireInvert = 1.0; // the EA intro's Cheshire Cat with its colours inverted (black stays black)
			double plateX = 50.0, plateY = 67.75, plateW = 24.7; // ReDecked title plate: centre x/y and width, % of the screen
			double titleFast = 1.0;    // play the title menu's intro fast until Press Start is live (TitleFastForward)
		} g_cfg;

		struct Key { const char* name; double* value; double lo, hi; };
		const Key kKeys[] = {
			{ "FieldOfView", &g_cfg.fov, -20, 40 },
			{ "UnlockSound", &g_cfg.sound, 0, 1 },
			{ "UnlockVibration", &g_cfg.vibration, 0, 2 }, // 0 off, 1 full pattern, 2 light tap
			{ "PressToSkipIntros", &g_cfg.introSkip, 0, 1 },
			{ "HoldBFastForward", &g_cfg.ff, 0, 1 },
			{ "FastForwardSpeed", &g_cfg.ffSpeed, 2, 8 },
			{ "AchievementStyle", &g_cfg.toastStyle, 0, 6 },
			{ "AchievementPosition", &g_cfg.toastCorner, 0, 6 },
			{ "Bloom", &g_cfg.bloom, 0, 100 },
			{ "GameFOVInCutscenes", &g_cfg.cutsceneFov, 0, 1 },
			{ "DXVKTextureMemory", &g_cfg.dxvkTexMem, -1, 3072 },
			{ "DisableScaleformAMP", &g_cfg.noAmp, 0, 1 },
			{ "MatchDisplay", &g_cfg.matchDisplay, 0, 1 },
			{ "RenderScale", &g_cfg.renderScale, 0, 100 },
			{ "MallocLockSpin", &g_cfg.mallocSpin, 0, 100000 },
			{ "IntroMinShow", &g_cfg.introMinShow, 0.2, 3 },
			{ "MatchDisplayNative", &g_cfg.nativeRes, 0, 1 },
			{ "MenuRatchetTicks", &g_cfg.menuTicks, 0, 2 },
			{ "HysteriaRumbleLevel", &g_cfg.hysteriaBoom, 0, 3 },
			{ "DeathRumbleLevel", &g_cfg.deathBoom, 0, 3 },
			{ "FastTitleScreen", &g_cfg.titleFast, 0, 1 },
			{ "TitlePlateX", &g_cfg.plateX, 0, 100 },
			{ "TitlePlateY", &g_cfg.plateY, 0, 100 },
			{ "TitlePlateWidth", &g_cfg.plateW, 10, 100 },
			{ "IntroBrightness", &g_cfg.introBright, 100, 150 },
			{ "IntroColour", &g_cfg.introSat, 100, 175 },
			{ "InvertCheshireCat", &g_cfg.cheshireInvert, 0, 1 },
			{ "PhysXLevel", &g_cfg.physx, 0, 2 },
		};

		// DXVK's d3d9.textureMemory (default 100) puts a 32-bit game's managed textures in Windows file mappings the GPU
		// can't read (MAP_MODE_UNMAPPABLE): every upload is copied again into a 4 MB staging buffer, throttled to 10 MB
		// per submission with a GPU fence wait on 32-bit (D3D9DeviceEx::ThrottleAllocation), and views are mapped and
		// unmapped on the render thread. That thread also draws the Bink movies: the 23:26 log had loading-movie
		// freezes of 388-1937 ms with it in memcpy + Map/UnmapViewOfFile, and 360-480 ms in-game hitches with it idle
		// inside DrawPrimitive (exe+81D057, device vtable 0x144) waiting on DXVK. 0 selects MAP_MODE_BACKED
		// (DetermineMapMode: "textureMemory != 0 && Pool != DEFAULT" -> UNMAPPABLE): GPU-visible buffers, copied
		// directly. Costs address space (the exe is large-address-aware: 4 GB), logged as [mem] lines.
		// The retail exe ships Scaleform GFx's AMP profiler server switched on: AmpServer::OpenConnection (exe+A74B20)
		// starts a socket thread manager (UDP broadcast + listen threads) with the first movie. When the game toggles
		// AMP off during a load (AmpServer::ToggleAmpState -> CloseConnection), releasing that manager joins its
		// threads with WaitForSingleObject(INFINITE): the 12:58 log had the game thread blocked 1056 ms there right
		// after the menu press (exe+AD47F0 dtor -> exe+AD4480 shutdown -> join). Not opening the connection leaves
		// AmpServer's manager pointer null, which every AmpServer path checks except one send (exe+AD4180, only
		// reached on a client connection), so that one gets a null guard as well. A desktop AMP client can no
		// longer attach, which only Scaleform's developer tool did.
		safetyhook::InlineHook g_ampOpen, g_ampSend;
		std::atomic<int> g_ampBlocked{ 0 };

		void __fastcall AmpOpenConnection_Own(void*, void*)
		{
			if (g_ampBlocked.fetch_add(1) == 0) LogF("[amp] Scaleform AMP server start blocked (no profiler threads)");
		}

		void __fastcall AmpThreadSendMessage_Own(void* self, void*, void* msg)
		{
			if (self) g_ampSend.thiscall<void>(self, msg);
		}

		bool CodeMatches(uintptr_t at, const unsigned char* bytes, size_t n)
		{
			return at && memcmp(reinterpret_cast<const void*>(at), bytes, n) == 0;
		}

		void DisableAmp()
		{
			if (g_cfg.noAmp == 0) { LogF("[amp] Scaleform AMP left on (DisableScaleformAMP=0)"); return; }
			static const unsigned char kOpen[] = { 0x51, 0x53, 0x55, 0x8B, 0x2D };               // push ecx/ebx/ebp; mov ebp,[EnterCriticalSection]
			static const unsigned char kSend[] = { 0x56, 0x57, 0x8D, 0xB1, 0xF4, 0x00, 0x00, 0x00 }; // push esi/edi; lea esi,[ecx+0xF4]
			const uintptr_t open = GetAddress(Addr::AmpOpenConnection), send = GetAddress(Addr::AmpThreadSendMessage);
			if (!CodeMatches(open, kOpen, sizeof kOpen) || !CodeMatches(send, kSend, sizeof kSend))
			{
				LogF("[amp] AMP code not found in this build: left on");
				return;
			}
			g_ampSend = HookHelper::CreateHook(reinterpret_cast<void*>(send), &AmpThreadSendMessage_Own);
			if (!g_ampSend) { LogF("[amp] send guard hook failed: AMP left on"); return; }
			g_ampOpen = HookHelper::CreateHook(reinterpret_cast<void*>(open), &AmpOpenConnection_Own);
			LogF("[amp] Scaleform AMP server %s", g_ampOpen ? "disabled" : "hook failed: left on");
		}

		std::string g_dxvkConfigAtStart; // DXVK_CONFIG as Steam/Proton passed it (a restarted copy gets this back)
		bool g_dxvkConfigWasSet = false, g_dxvkConfigSeen = false;

		void ConfigureDXVK()
		{
			if (g_cfg.dxvkTexMem < 0) { LogF("[dxvk] d3d9.textureMemory left at DXVK's default"); return; }
			char opt[64];
			snprintf(opt, sizeof(opt), "d3d9.textureMemory = %d", (int)g_cfg.dxvkTexMem);
			char cur[1024] = "";
			const DWORD n = GetEnvironmentVariableA("DXVK_CONFIG", cur, sizeof(cur));
			if (!g_dxvkConfigSeen)
			{
				g_dxvkConfigSeen = true;
				g_dxvkConfigWasSet = n > 0 && n < sizeof(cur);
				g_dxvkConfigAtStart = g_dxvkConfigWasSet ? cur : "";
			}
			std::string v = (n > 0 && n < sizeof(cur)) ? std::string(cur) + "; " + opt : std::string(opt);
			SetEnvironmentVariableA("DXVK_CONFIG", v.c_str());
			LogF("[dxvk] DXVK_CONFIG=\"%s\"%s", v.c_str(), GetModuleHandleW(L"d3d9.dll") ? " (d3d9.dll already loaded, applies at device creation)" : "");
		}

		// ---- Match the display ------------------------------------------------------------------------------------
		// The game keeps whatever ResX/ResY its ini holds (1280x800 from the Deck's own screen), so on a 4K TV it ran
		// 1280x800 scaled by the compositor, with a 120 fps cap whatever the screen. At start (before the engine reads
		// its ini) this writes the screen's current mode into [SystemSettings] (Game Mode reports what gamescope gives
		// the game, the desktop the real mode), and caps the frame rate at the refresh rate. The 3D scene renders at
		// ScreenPercentage of that and is upscaled (UpscaleScreenPercentage), while the menus, HUD and text stay at
		// the full resolution; auto keeps the scene at about 1920x1080 worth of pixels so a 4K TV costs the GPU what
		// 1080p does.
		// The ini is read by the engine before AliceMod starts (and written back from memory when the game quits), so
		// the 01:02 run still ran 1280x800 with black bars. The size is forced where the viewport is created instead
		// (UpdateViewportRHI, as MadnessPatch's borderless mode does), and the scene percentage is set with the
		// engine's own "SCALE SET ScreenPercentage" on the first tick.
		int g_dispW = 0, g_dispH = 0;
		double g_dispPct = 100;

		std::wstring EngineIni()
		{
			wchar_t docs[MAX_PATH] = L"";
			if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, docs))) return L"";
			return std::wstring(docs) + L"\\My Games\\Alice Madness Returns\\AliceGame\\Config\\AliceEngine.ini";
		}

		void MatchDisplay()
		{
			if (g_cfg.matchDisplay == 0) { LogF("[display] MatchDisplay off: the ini's resolution and MaxFPS %d", MaxFPS); return; }
			DEVMODEW dm{};
			dm.dmSize = sizeof(dm);
			if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 400)
			{
				LogF("[display] could not read the screen mode: left as it is");
				return;
			}
			int w = (int)dm.dmPelsWidth, h = (int)dm.dmPelsHeight;
			const int hz = dm.dmDisplayFrequency > 1 ? (int)dm.dmDisplayFrequency : 60;
			const std::wstring ini = EngineIni();
			if (ini.empty() || GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
			{
				LogF("[display] screen %dx%d at %d Hz; no AliceEngine.ini yet (first start): MadnessPatch's AutoResolution sets it", w, h, hz);
				return;
			}
			const wchar_t* S = L"SystemSettings";
			const int oldW = GetPrivateProfileIntW(S, L"ResX", 0, ini.c_str()), oldH = GetPrivateProfileIntW(S, L"ResY", 0, ini.c_str());
			// The 01:08 run at a true 3840x2160 output ran 22 fps with the GPU 99-100% busy (post-processing and the menus
			// at full size), so by default the output keeps the screen's aspect but stops at 1080 lines: 1920x1080 on a
			// 4K TV, exactly half each way, so it scales evenly and fills the screen.
			const int sw = w, sh = h;
			if (g_cfg.nativeRes == 0 && h > 1080)
			{
				const int lines = (w * 10 == h * 16) ? 1200 : 1080; // 16:10 screens keep 1200 lines, the rest 1080
				w = (int)std::lround((double)w * lines / h) & ~1;
				h = lines;
			}
			double pct = g_cfg.renderScale;
			// auto: about 1.5 MP of scene (1920x1080 output ran 55 fps GPU-bound at 100%; 85% there is ~72% of the pixels)
			if (pct <= 0) pct = std::min(100.0, std::floor(100.0 * std::sqrt(1.5e6 / ((double)w * h)) + 0.5));
			pct = std::clamp(pct, 25.0, 100.0);
			wchar_t v[32];
			swprintf(v, 32, L"%d", w); WritePrivateProfileStringW(S, L"ResX", v, ini.c_str());
			swprintf(v, 32, L"%d", h); WritePrivateProfileStringW(S, L"ResY", v, ini.c_str());
			swprintf(v, 32, L"%.6f", pct); WritePrivateProfileStringW(S, L"ScreenPercentage", v, ini.c_str());
			WritePrivateProfileStringW(S, L"UpscaleScreenPercentage", L"True", ini.c_str());
			const int oldCap = MaxFPS;
			// Over 90 Hz (a 120 Hz TV) the cap is half the refresh: the Deck's GPU can't hold 120 at TV sizes, and 60 on a
			// 120 Hz screen shows every frame for exactly two refreshes (no uneven pacing).
			MaxFPS = hz > 90 ? hz / 2 : hz; // EnginePointers writes it to MaxSmoothedFrameRate
			g_dispW = w; g_dispH = h; g_dispPct = pct;
			LogF("[display] screen %dx%d at %d Hz: game %dx%d -> %dx%d (%s), 3D scene at %.0f%% (%dx%d, %s), frame cap %d -> %d",
				sw, sh, hz, oldW, oldH, w, h, g_cfg.nativeRes ? "native" : "up to 1080 lines", pct, (int)(w * pct / 100), (int)(h * pct / 100),
				g_cfg.renderScale <= 0 ? "auto" : "set", oldCap, MaxFPS);
		}

		void ApplyToastLook()
		{
			AchievementOverlay::g_toastStyle = (int)g_cfg.toastStyle;
			AchievementOverlay::g_toastCorner = (int)g_cfg.toastCorner;
		}

		void LoadSettings()
		{
			for (const Key& k : kKeys)
				*k.value = std::clamp((double)IniHelper::ReadFloat("AliceMod", k.name, (float)*k.value), k.lo, k.hi);
			g_cfg.prompts = std::clamp(UsePS3ControllerIcons, 0, 3);
			ApplyToastLook();
		}

		void SaveSettings()
		{
			for (const Key& k : kKeys)
			{
				char buf[32];
				const double v = *k.value;
				if (v == floor(v)) snprintf(buf, sizeof(buf), "%d", (int)v);
				else snprintf(buf, sizeof(buf), "%.2f", v);
				IniHelper::iniReader["AliceMod"][k.name] = buf;
			}
			IniHelper::iniReader["Input"]["UsePS3ControllerIcons"] = std::to_string((int)g_cfg.prompts);
			try { IniHelper::Save(); } catch (...) {}
		}

		// ---- Log (AliceMod.log next to the DLL) --------------------------------------------------------------------

		FILE* g_log = nullptr;
		std::mutex g_logMutex;

		void Log(const char* fmt, ...);
		double Now();
	}

	void LogF(const char* fmt, ...)
	{
		if (!g_log) return;
		char buf[2048];
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(buf, sizeof(buf), fmt, ap);
		va_end(ap);
		Log("%s", buf);
	}

	namespace
	{
		void Log(const char* fmt, ...)
		{
			if (!g_log) return;
			SYSTEMTIME t;
			GetLocalTime(&t);
			std::lock_guard<std::mutex> lock(g_logMutex);
			fprintf(g_log, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
			va_list ap;
			va_start(ap, fmt);
			vfprintf(g_log, fmt, ap);
			va_end(ap);
			fputc('\n', g_log);
			fflush(g_log);
		}

		double Now()
		{
			using namespace std::chrono;
			return duration<double>(steady_clock::now().time_since_epoch()).count();
		}

		std::atomic<double> g_lastPostRender{ 0.0 };
		// PostRender stops during movies and loading screens.
		bool MoviePlaying() { return Now() - g_lastPostRender.load() > 0.25; }

		// ---- Hold B to fast-forward (the port's alice_hold_b_fast_forward) -------------------------------------------
		// Scales GameInfo->DebugGameSpeed, which the engine folds into WorldInfo->TimeDilation every frame (see Tick):
		// MadnessPatch's high-FPS fixes divide TimeDilation back out, and the game's own slow motion is kept.

		constexpr double kFFHold = 2.0;          // s B is held before the game speeds up
		std::atomic<double> g_bDownSince{ 0.0 }; // 0 = B up
		std::atomic<double> g_padSeenAt{ 0.0 };
		std::atomic<bool> g_ffOn{ false };
		AWorldInfo* g_ffWorld = nullptr;
		uint32_t g_ffGen = 0;
		AGameInfo* g_ffGame = nullptr;
		float g_ffBase = 1.0f, g_ffWritten = 0.0f;

		void NoteB(WORD buttons, double now)
		{
			g_padSeenAt = now;
			if (!(buttons & XINPUT_GAMEPAD_B)) g_bDownSince = 0.0;
			else if (g_bDownSince.load() == 0.0) g_bDownSince = now;
		}

		// ---- Bloom -----------------------------------------------------------------------------------------------------
		// The engine blends its bloom strength every frame toward the values set by the map, its post-process volumes,
		// the player's override and the camera, so those sources are scaled (not the blended result): each one keeps its
		// original, and a value the game writes anew becomes the new original. 100% writes the originals back.

		struct ScaledF { float orig, written; };
		std::unordered_map<float*, ScaledF> g_bloomKeep;  // the player's settings and the post-process chains
		std::unordered_map<float*, ScaledF> g_bloomWorld; // this map's settings, volumes and camera
		AWorldInfo* g_bloomWorldInfo = nullptr;
		uint32_t g_bloomGen = 0;
		uint32_t WorldGen(AWorldInfo* wi);
		std::atomic<double> g_mapChangedAt{ 0.0 }; // when WorldGen last saw a new map

		float BloomFactor() { return (float)(std::clamp(g_cfg.bloom, 0.0, 100.0) / 100.0); }

		void ScaleF(std::unordered_map<float*, ScaledF>& m, float* f, float k)
		{
			auto it = m.find(f);
			if (it == m.end()) it = m.emplace(f, ScaledF{ *f, 0.0f }).first;
			else if (*f != it->second.written) it->second.orig = *f; // the game set a new value
			it->second.written = it->second.orig * k;
			*f = it->second.written;
		}

		void ScaleChain(UPostProcessChain* chain, float k)
		{
			static UClass* bloomClass = UDOFAndBloomEffect::StaticClass();
			if (!chain || !bloomClass) return;
			for (int32_t i = 0; i < chain->Effects.size(); i++)
			{
				UPostProcessEffect* e = chain->Effects[i];
				if (e && e->IsA(bloomClass)) ScaleF(g_bloomKeep, &((UDOFAndBloomEffect*)e)->BloomScale, k);
			}
		}

		void BloomTick(AAlicePlayerController* pc, AWorldInfo* wi)
		{
			const float k = BloomFactor();
			const uint32_t gen = WorldGen(wi);
			if (wi != g_bloomWorldInfo || gen != g_bloomGen)
			{
				g_bloomWorld.clear(); // the old map's objects are gone
				g_bloomWorldInfo = wi;
				g_bloomGen = gen;
			}
			if (g_State.AliceEngine) ScaleChain(g_State.AliceEngine->DefaultPostProcess, k);
			if (wi)
			{
				ScaleF(g_bloomWorld, &wi->DefaultPostProcessSettings.Bloom_Scale, k);
				int guard = 0;
				for (APostProcessVolume* v = wi->HighestPriorityPostProcessVolume; v && guard < 1024; v = v->NextLowerPriorityVolume, guard++)
					ScaleF(g_bloomWorld, &v->Settings.Bloom_Scale, k);
			}
			static UClass* localPlayerClass = ULocalPlayer::StaticClass();
			if (pc && pc->Player && localPlayerClass && pc->Player->IsA(localPlayerClass))
			{
				ULocalPlayer* lp = (ULocalPlayer*)pc->Player;
				ScaleF(g_bloomKeep, &lp->PostProcessSettingsOverride.Bloom_Scale, k);
				ScaleChain(lp->PlayerPostProcess, k);
			}
		}

		// ---- Which map is loaded -------------------------------------------------------------------------------------
		// A WorldInfo pointer alone can't tell maps apart: after a map change the new WorldInfo is often allocated at
		// the old one's address (the 23:26 log: one "[alice] map AliceEntry" line for a whole session that went into
		// Chapter 1, so the front-end check stayed on and blocked the FOV and fast-forward). A map counts as new when
		// the pointer, its package (pointer or name), its GameInfo changes, or its clock runs backwards.
		std::atomic<bool> g_introsPlaying{ false }; // from the first startup logo until the first map (colour boost)
		struct WorldId { AWorldInfo* wi; UObject* pkg; uint64_t pkgName; AGameInfo* game; float time; };
		WorldId g_world{};
		uint32_t g_worldGen = 0;
		bool g_feIsEntry = false;
		bool g_inCutscene = false;

		uint32_t WorldGen(AWorldInfo* wi)
		{
			if (!wi) return g_worldGen;
			UObject* o = (UObject*)wi;
			for (int guard = 0; o->Outer && guard < 16; guard++) o = o->Outer;
			uint64_t name = 0;
			memcpy(&name, &o->Name, sizeof(name));
			const float t = wi->TimeSeconds;
			if (wi != g_world.wi || o != g_world.pkg || name != g_world.pkgName || wi->Game != g_world.game ||
				t + 0.5f < g_world.time)
			{
				g_worldGen++;
				g_mapChangedAt = Now();
				const std::string map = o->GetName();
				g_feIsEntry = map.rfind("AliceEntry", 0) == 0;
				g_introsPlaying = false; // the logos are over once a map is up
				LogF("[alice] map %s%s", map.c_str(), g_feIsEntry ? " (front end: the game's own FOV, no fast-forward)" : "");
			}
			g_world = { wi, o, name, wi->Game, t };
			return g_worldGen;
		}

		// The front end is the AliceEntry map (title screen and main menus) while no Alice is being played there: no
		// pawn, or the controller is in its main menu. A chapter map is never the front end, whatever bInMainMenu says.
		bool InFrontEnd(AWorldInfo* wi, APlayerController* pc)
		{
			if (!wi) return false;
			WorldGen(wi);
			if (!g_feIsEntry) return false;
			const bool fe = !pc || !pc->Pawn || ((AAlicePlayerController*)pc)->bInMainMenu;
			static int s_logged = -1;
			if ((int)fe != s_logged)
			{
				s_logged = (int)fe;
				LogF("[alice] AliceEntry %s (pawn %d, bInMainMenu %d)", fe ? "front end" : "with a pawn in play: not the front end",
					pc && pc->Pawn ? 1 : 0, pc ? (int)((AAlicePlayerController*)pc)->bInMainMenu : -1);
			}
			return fe;
		}

		// ---- Rumble -------------------------------------------------------------------------------------------------

		safetyhook::InlineHook g_xinputGet, g_xinputSet; // only when MadnessPatch's SDL input is off
		std::atomic<double> g_rumbleUntil{ 0.0 };
		thread_local bool t_ourRumble = false;

		void SendRumble(uint16_t low, uint16_t high, uint32_t ms)
		{
			if (ControllerHelper::s_pGamepad)
			{
				SDL_RumbleGamepad(ControllerHelper::s_pGamepad, low, high, ms);
				return;
			}
			XINPUT_VIBRATION v{ low, high };
			t_ourRumble = true;
			if (g_xinputSet) g_xinputSet.stdcall<DWORD>(0, &v);
			else if (HMODULE x = GetModuleHandleW(L"XINPUT1_3.dll"))
				if (auto set = reinterpret_cast<DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*)>(GetProcAddress(x, "XInputSetState")))
					set(0, &v);
			t_ourRumble = false;
		}

		// ---- Unlock feedback (alice_unlock_fx.cpp) ---------------------------------------------------------------

		constexpr int kRate = 48000;
		constexpr double kTwoPi = 6.283185307179586;

		// One sound per popup style. Each is synthesised here (a stand-in shaped after that console's unlock sound);
		// a real recording dropped in as Achievements/sounds/<key>.wav (16-bit PCM) plays instead.
		// The vibration taps land on the same note times.
		struct Voice { double at, hz, amp, decay; int timbre; }; // timbre: 0 bell, 1 soft synth, 2 pluck, 3 glass
		struct Cue { const wchar_t* key; double length; std::vector<Voice> voices; double whoosh; };

		const Cue& CueFor(int style)
		{
			static const Cue cues[7] = {
				// Alice: the rising E chime
				{ L"alice", 1.8, { { 0.00, 659.26, 1.0, 3.0, 0 }, { 0.11, 987.77, 1.0, 3.0, 0 }, { 0.22, 1318.51, 1.0, 3.0, 0 } }, 0.0 },
				// Xbox 360: the soft two-note synth "bloop", second note a fifth up, rounded and short
				{ L"x360", 1.0, { { 0.00, 587.33, 0.9, 7.0, 1 }, { 0.10, 880.00, 1.0, 5.0, 1 } }, 0.0 },
				// Xbox One / Series: a short airy swell, then a bright three-note glassy chord
				{ L"xone", 1.6, { { 0.20, 1046.50, 0.8, 4.0, 3 }, { 0.20, 1318.51, 0.6, 4.0, 3 }, { 0.20, 1567.98, 0.5, 4.0, 3 } }, 0.20 },
				// PS3: one quiet bell "ding" with a faint echo
				{ L"ps3", 1.6, { { 0.00, 1567.98, 1.0, 3.5, 0 }, { 0.16, 1567.98, 0.25, 4.0, 0 } }, 0.0 },
				// PS4: two quick soft plucks going up
				{ L"ps4", 1.2, { { 0.00, 1174.66, 0.9, 6.0, 2 }, { 0.09, 1760.00, 1.0, 5.0, 2 } }, 0.0 },
				// PS5: a light glassy arpeggio
				{ L"ps5", 1.6, { { 0.00, 1318.51, 0.7, 4.5, 3 }, { 0.07, 1661.22, 0.8, 4.5, 3 }, { 0.14, 1975.53, 1.0, 3.5, 3 } }, 0.0 },
				// Steam: a stand-in; sounds/steam.wav (Steam's own achievement sound, copied from the local Steam install) plays instead
				{ L"steam", 1.2, { { 0.00, 1174.66, 0.8, 5.0, 3 }, { 0.08, 1567.98, 1.0, 4.0, 3 } }, 0.0 },
			};
			return cues[std::clamp(style, 0, 6)];
		}

		std::vector<float> Render(const Cue& cue)
		{
			const int frames = int(kRate * cue.length);
			std::vector<float> out(size_t(frames) * 2, 0.0f);
			uint32_t noise = 0x1234567;
			double lp = 0.0;
			for (int i = 0; i < frames; ++i)
			{
				const double t = double(i) / kRate;
				double l = 0, r = 0;
				for (size_t n = 0; n < cue.voices.size(); ++n)
				{
					const Voice& v = cue.voices[n];
					const double u = t - v.at;
					if (u < 0) continue;
					const double f = v.hz;
					double x = 0;
					switch (v.timbre)
					{
						case 0: // bell: inharmonic partials
							x = std::min(1.0, u / 0.003) * (std::sin(kTwoPi * f * u) * std::exp(-u * v.decay) +
								0.30 * std::sin(kTwoPi * f * 2.76 * u) * std::exp(-u * v.decay * 2.2) +
								0.12 * std::sin(kTwoPi * f * 5.40 * u) * std::exp(-u * v.decay * 4.0));
							break;
						case 1: // soft synth: slow attack, slight upward glide, a little FM body
						{
							const double glide = f * (1.0 + 0.015 * std::exp(-u * 30.0));
							const double fm = 0.8 * std::exp(-u * 8.0) * std::sin(kTwoPi * glide * 2.0 * u);
							x = std::min(1.0, u / 0.02) * std::exp(-u * v.decay) * std::sin(kTwoPi * glide * u + fm);
							break;
						}
						case 2: // pluck
							x = std::min(1.0, u / 0.002) * (std::sin(kTwoPi * f * u) * std::exp(-u * v.decay) +
								0.25 * std::sin(kTwoPi * f * 2.0 * u) * std::exp(-u * v.decay * 2.5));
							break;
						default: // glass: pure with a shimmering octave
							x = std::min(1.0, u / 0.004) * std::exp(-u * v.decay) * (std::sin(kTwoPi * f * u) +
								0.2 * std::sin(kTwoPi * f * 2.003 * u) * (0.6 + 0.4 * std::sin(kTwoPi * 5.0 * u)));
							break;
					}
					const double pan = cue.voices.size() > 1 ? 0.35 + 0.3 * double(n) / (cue.voices.size() - 1) : 0.5;
					l += v.amp * x * (1.0 - pan) * 2.0;
					r += v.amp * x * pan * 2.0;
				}
				if (cue.whoosh > 0 && t < cue.whoosh + 0.25)
				{
					noise = noise * 1664525u + 1013904223u;
					const double w = (double(noise >> 8) / 8388608.0 - 1.0);
					lp += (w - lp) * 0.08; // soft low-pass
					const double env = t < cue.whoosh ? t / cue.whoosh : std::exp(-(t - cue.whoosh) * 14.0);
					l += 0.5 * lp * env; r += 0.5 * lp * env;
				}
				out[size_t(i) * 2] = float(l);
				out[size_t(i) * 2 + 1] = float(r);
			}
			float peak = 0;
			for (const float s : out) peak = std::max(peak, std::fabs(s));
			if (peak > 0) for (float& s : out) s *= 0.45f / peak;
			return out;
		}

		std::vector<uint8_t> ToWav(const std::vector<float>& s)
		{
			const uint32_t data = uint32_t(s.size() * 2), riff = 36 + data, fmtLen = 16, rate = kRate, bps = rate * 4;
			const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
			std::vector<uint8_t> w;
			auto put = [&](const void* p, size_t n) { w.insert(w.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
			put("RIFF", 4); put(&riff, 4); put("WAVEfmt ", 8); put(&fmtLen, 4); put(&pcm, 2); put(&ch, 2);
			put(&rate, 4); put(&bps, 4); put(&align, 2); put(&bits, 2); put("data", 4); put(&data, 4);
			for (const float v : s)
			{
				const int16_t q = int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
				put(&q, 2);
			}
			return w;
		}

		// Synthesised WAVs, built once per style (PlaySound with SND_MEMORY needs the buffer to stay alive)
		std::mutex g_wavMutex;
		const std::vector<uint8_t>& CueWav(int style)
		{
			static std::vector<uint8_t> wavs[7];
			std::lock_guard<std::mutex> lock(g_wavMutex);
			std::vector<uint8_t>& w = wavs[std::clamp(style, 0, 6)];
			if (w.empty()) w = ToWav(Render(CueFor(style)));
			return w;
		}

		std::wstring DropInWav(int style)
		{
			wchar_t path[MAX_PATH];
			HMODULE self = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&CueFor, &self);
			if (!GetModuleFileNameW(self, path, MAX_PATH)) return L"";
			std::wstring p = path;
			p = p.substr(0, p.find_last_of(L'\\') + 1) + L"Achievements\\sounds\\" + CueFor(style).key + L".wav";
			return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES ? p : L"";
		}

		// Firm taps on every note but the last, then a full pulse on the last that fades out.
		void VibrationPattern(std::vector<double> notes)
		{
			const double start = Now();
			auto at = [&](double s) {
				const double wait = start + s - Now();
				if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
			};
			if (notes.empty()) notes.push_back(0.0);
			const double last = notes.back();
			g_rumbleUntil = start + last + 0.7; // the game's per-frame rumble writes would replace the pattern
			for (size_t i = 0; i + 1 < notes.size(); ++i)
			{
				if (i > 0 && notes[i] - notes[i - 1] < 0.03) continue; // a chord: one tap
				at(notes[i]);
				SendRumble(0xFFFF, 0xFFFF, 90);
			}
			at(last);
			for (int step = 0; step < 12; ++step)
			{
				const double k = 1.0 - step / 12.0;
				SendRumble(uint16_t(0xFFFF * k), uint16_t(0xFFFF * k), 70);
				at(last + 0.05 * (step + 1));
			}
			SendRumble(0, 0, 0);
		}

		// Light: one short, soft tap on the sound's last note, for controllers with strong motors (an Xbox/PlayStation
		// pad in a hand), where the full pattern feels like a lot.
		void LightTap(double at)
		{
			const double start = Now();
			g_rumbleUntil = start + at + 0.3;
			const double wait = start + at - 0.06 - Now(); // 60 ms ahead of the note: the motor needs time to spin up
			if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
			SendRumble(0x7000, 0x2C00, 60);
			std::this_thread::sleep_for(std::chrono::milliseconds(60));
			SendRumble(0, 0, 0);
		}

		// ---- Menu ratchet ticks and the Hysteria boom ------------------------------------------------------------

		void HoldRumble(double until) // keep the game's own (per-frame) rumble writes from cutting ours short
		{
			double cur = g_rumbleUntil.load();
			while (cur < until && !g_rumbleUntil.compare_exchange_weak(cur, until)) {}
		}

		// One ratchet tooth: a short, sharp pulse on both actuators, so it feels like a click in the middle of the
		// Deck rather than a buzz in one hand. SDL stops it by itself after `ms`; the XInput path needs a stop.
		void MenuTooth(bool big = false)
		{
			if (g_cfg.menuTicks == 0) return;
			const bool firm = g_cfg.menuTicks >= 2;
			uint16_t lo = firm ? 0x9000 : 0x4000, hi = firm ? 0xD000 : 0x7000;
			uint32_t ms = firm ? 28 : 20;
			if (big) { lo = firm ? 0xE000 : 0x8000; hi = 0xFFFF; ms += 14; } // a bigger jump: a heavier tooth
			static double s_last = 0.0;
			const double now = Now();
			if (now - s_last < 0.035) return; // one step can reach us twice (the flash call and the sound): one tooth
			s_last = now;
			HoldRumble(now + ms / 1000.0 + 0.02);
			SendRumble(lo, hi, ms);
			if (!ControllerHelper::s_pGamepad)
				std::thread([ms] { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); SendRumble(0, 0, 0); }).detach();
		}

		// Hysteria: BOOM. Two full-strength hits back to back (the blast and its echo), then a heavy rumble that rolls
		// off over about 1.5 s. Weak and Medium are the same shape at lower strength. Both motors run flat out at
		// Strong: on the Deck the haptics are only as big as the strength and the length of the pulse.
		void HysteriaBoom(int level)
		{
			const double k = level >= 3 ? 1.0 : level == 2 ? 0.7 : 0.42;
			auto amp = [&](double v) { return uint16_t(std::clamp(v * k, 0.0, 1.0) * 0xFFFF); };
			const double start = Now();
			HoldRumble(start + 2.3);
			SendRumble(amp(1.0), amp(1.0), 400);          // the blast
			std::this_thread::sleep_for(std::chrono::milliseconds(380));
			SendRumble(amp(0.25), amp(0.1), 60);          // a breath
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			SendRumble(amp(1.0), amp(1.0), 320);          // the echo
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			for (int step = 0; step < 30; ++step)         // the rumble rolling away
			{
				const double t = 1.0 - step / 30.0;
				SendRumble(amp(0.95 * t + 0.05), amp(0.8 * t * t), 80);
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
			}
			SendRumble(0, 0, 0);
		}

		// Death: one heavy hit with her scream, then a shorter roll-off than Hysteria's.
		void DeathBoom(int level)
		{
			const double k = level >= 3 ? 1.0 : level == 2 ? 0.7 : 0.42;
			auto amp = [&](double v) { return uint16_t(std::clamp(v * k, 0.0, 1.0) * 0xFFFF); };
			HoldRumble(Now() + 1.4);
			SendRumble(amp(1.0), amp(1.0), 450);
			std::this_thread::sleep_for(std::chrono::milliseconds(430));
			for (int step = 0; step < 18; ++step)
			{
				const double t = 1.0 - step / 18.0;
				SendRumble(amp(0.9 * t + 0.05), amp(0.6 * t * t), 80);
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
			}
			SendRumble(0, 0, 0);
		}

		std::atomic<double> g_deathAt{ 0.0 };
		// Only a real death: Alice in play with no health left. Continue / Load Checkpoint also passes the controller
		// through its Dead state (the 04:28 log: "died" on the title screen, 0.2 s before Chapter1 loaded).
		bool ReallyDead(const char* how)
		{
			AAlicePlayerController* pc = g_State.AlicePlayerController;
			AAlicePawn* pawn = pc ? pc->MyAlicePawn : nullptr;
			const char* no = !pc ? "no controller" : !pawn ? "no pawn" : pawn->Health > 0 ? "health above 0"
				: InFrontEnd(pc->WorldInfo, pc) ? "front end" : Now() - g_mapChangedAt.load() < 3.0 ? "map just loaded" : nullptr;
			if (no)
			{
				static double s_logged = 0.0;
				if (Now() - s_logged > 2.0) { s_logged = Now(); Log("[haptics] %s ignored: %s (a load, not a death)", how, no); }
				return false;
			}
			return true;
		}
		void OnAliceDeath(const char* how)
		{
			if (!ReallyDead(how)) return;
			const double now = Now();
			if (now - g_deathAt.load() < 4.0) return; // one death, one boom (the event and the health check both see it)
			g_deathAt = now;
			Log("[haptics] Alice died (%s)%s", how, g_cfg.deathBoom != 0 ? ": boom" : "");
			if (g_cfg.deathBoom != 0) std::thread(DeathBoom, (int)g_cfg.deathBoom).detach();
		}
		UFunction* g_deadBegin = nullptr;      // AlicePlayerController.Dead.BeginState: plays DeathSound as she dies
		UFunction* g_deathParticles = nullptr; // AlicePawn.PlayDeathParticleAndSound: DeathSoundFX, later (logged only)

		// The pause menu (Start in play): its flash calls AliceGfxMovie_inGameMenu.PlaySound(Index) with the name of
		// the sound for each step (script in AliceGame.u: "HandMoveSound", "HandMoveBigSound", "SliderSound",
		// "OptionHighLightSound", plus Open/Close/Select/SelectBack/StartPage/UpgradeWeaponSuccess, which get no tick).
		UFunction* g_pauseMenuSound = nullptr;

		void PlayCue(int style)
		{
			const std::wstring file = DropInWav(style);
			if (!file.empty())
				PlaySoundW(file.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
			else
				PlaySoundW(reinterpret_cast<LPCWSTR>(CueWav(style).data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
		}

		void PlayFeedback(const char* why, int achvId)
		{
			const int style = std::clamp((int)g_cfg.toastStyle, 0, 6);
			const bool sound = g_cfg.sound != 0, vibe = g_cfg.vibration != 0;
			const std::wstring file = sound ? DropInWav(style) : L"";
			Log("[unlock] %s: %ls sound %s%s, vibration %s (%s)", why, CueFor(style).key, sound ? "on" : "off",
				file.empty() ? "" : " (recording)", !vibe ? "off" : g_cfg.vibration >= 2 ? "light tap" : "full",
				ControllerHelper::s_pGamepad ? "SDL pad" : "XInput");
			(void)achvId;
			if (sound) PlayCue(style); // Steam: its own achievement sound, sounds/steam.wav
			if (vibe)
			{
				std::vector<double> notes;
				const Cue& c = CueFor(style);
				for (const Voice& v : c.voices) if (v.amp >= 0.5) notes.push_back(v.at);
				if (g_cfg.vibration >= 2) std::thread(LightTap, notes.empty() ? 0.0 : notes.back()).detach();
				else std::thread(VibrationPattern, notes).detach();
			}
		}

		// ---- FOV (alice_fov.cpp) -------------------------------------------------------------------------------------

		UFunction* g_updateCam = nullptr;
		void* g_fovCam = nullptr;
		float g_fovWritten = 0.0f, g_fovOriginal = 0.0f;
		int g_fovLogs = 0;
		float g_fovLogged = -1.0f;

		float ScaledFov(float fov)
		{
			constexpr double kNormal = 70.0, kHalfRad = 3.14159265358979323846 / 360.0;
			const double extra = std::clamp(g_cfg.fov, -20.0, 40.0);
			if (extra == 0.0 || !(fov > 1.0f && fov < 179.0f))
				return fov;
			const double k = std::tan((kNormal + extra) * kHalfRad) / std::tan(kNormal * kHalfRad);
			return (float)std::min(std::atan(k * std::tan(fov * kHalfRad)) / kHalfRad, 170.0);
		}

		// ---- Pad buttons the menu chord uses --------------------------------------------------------------------
		constexpr WORD kRS = XINPUT_GAMEPAD_RIGHT_THUMB, kLS = XINPUT_GAMEPAD_LEFT_THUMB;
		constexpr int kRelease = 20;

		// ---- Intro movies: one press skips one movie --------------------------------------------------------------

		constexpr double kIntroMinShow = 0.05;   // s a movie stays on screen before a press counts
		constexpr WORD kSkipButtons = XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A;

		std::atomic<bool> g_introActive{ false }, g_introSkipWanted{ false }, g_introSkipUsed{ false };
		std::atomic<double> g_introStart{ 0.0 };
		std::atomic<int> g_introSeq{ 0 }, g_skipChecks{ 0 };
		std::atomic<WORD> g_gameHeld{ 0 };       // the pad as the game last read it (FilterPad)
		std::atomic<double> g_gameHeldAt{ 0.0 };
		wchar_t g_introName[64] = L"";
		std::atomic<double> g_lastTickAt{ 0.0 };   // the engine loop's last tick (it reads the pad there)
		std::atomic<void*> g_movie{ nullptr };    // FFullScreenMovieBink, from MadnessPatch's PlayMovie hook

		// ---- How a skip is carried out ---------------------------------------------------------------------------
		// FFullScreenMovieBink (Current build) keeps the startup playlist at [+0x80] (32-byte entries), count [+0x84],
		// index [+0x8C], a "stop the list after this movie" flag [+0x90] and the open Bink handle [+0x54].
		// The game's own skip (exe+174E90, reached through the SkippableMovies input) does NOT stop a startup movie
		// that isn't the last: the first press only sets [+0x90], the movie plays to its end, and only a second press
		// stops it. That, plus nothing reading the pad until the engine loop ran, was the late EA/Cheshire skip.
		// Here a press is handed to the movie's own thread: the movie Tick (exe+176DA0, a virtual called by the
		// render thread's tickables) calls StopMovie(1) (exe+172230: closes the Bink and opens the next playlist entry,
		// exactly the game's own stop path) before it decodes the next frame. The game's skip is switched off while
		// the startup movies play, so one press never skips two movies.
		using MovieTickFn = void(__thiscall*)(void*, float);
		using MovieStopFn = void(__thiscall*)(void*, int);
		using TickablesFn = void(__cdecl*)();
		safetyhook::InlineHook g_movieTickHook, g_nativeSkipHook, g_renderCmdHook;
		MovieStopFn g_movieStop = nullptr;
		TickablesFn g_tickables = nullptr;
		std::atomic<int> g_skipRequestSeq{ 0 };    // the g_introSeq a press asked to skip (0 = none)
		std::atomic<double> g_skipRequestAt{ 0.0 };
		std::atomic<double> g_movieTickAt{ 0.0 };  // the movie's last Tick (render thread)
		std::atomic<int> g_boosts{ 0 };            // movie ticks run between render commands (see RenderCommand)

		bool CodeAt(uintptr_t va, const unsigned char* bytes, size_t n)
		{
			return Addresses::g_build == GameBuild::Current &&
				memcmp((const void*)(Addresses::g_moduleBase + (va - 0x400000)), bytes, n) == 0;
		}
		uintptr_t Va(uintptr_t va) { return Addresses::g_moduleBase + (va - 0x400000); }

		// Each logo is seen before a press can stop it: a press counts from IntroMinShow after the movie's first tick
		// with its Bink open (its first frame). An earlier press waits for that moment, so spamming shows every logo
		// for that long. The 00:57 log had EA stopped 0.05 s in, before its first frame was on screen.
		int g_shownSeq = 0;
		double g_shownAt = 0.0;

		void __fastcall MovieTick_Own(void* movie, void*, float dt)
		{
			g_movieTickAt = Now();
			uint8_t* m = (uint8_t*)movie;
			const bool open = *(void**)(m + 0x54) != nullptr;
			if (open && g_shownSeq != g_introSeq.load()) { g_shownSeq = g_introSeq.load(); g_shownAt = Now(); }
			const int want = g_skipRequestSeq.load();
			if (want != 0)
			{
				const bool fresh = Now() - g_skipRequestAt.load() < 6.0;
				const bool seen = g_shownSeq == want && Now() - g_shownAt >= g_cfg.introMinShow;
				if (want == g_introSeq.load() && fresh && g_introActive.load() && open && !seen)
				{
					// not on screen long enough yet: keep the request
				}
				else if (want == g_introSeq.load() && fresh && g_introActive.load() && open)
				{
					g_skipRequestSeq = 0;
					const int index = *(int*)(m + 0x8C), count = *(int*)(m + 0x84);
					wchar_t name[64];
					wcsncpy_s(name, g_introName, _TRUNCATE);
					const double ms = (Now() - g_skipRequestAt.load()) * 1000;
					g_movieStop(movie, 1);
					Log("[intro] skipped %ls on the movie thread %.0f ms after the press, %.2f s after its first frame (playlist %d of %d)",
						name, ms, Now() - g_shownAt, index, count);
				}
				else if (!fresh || want != g_introSeq.load())
					g_skipRequestSeq = 0; // that movie already ended
			}
			g_movieTickHook.thiscall<void>(movie, dt);
		}

		void __fastcall NativeSkip_Own(void* movie, void*)
		{
			if (g_introActive.load()) return; // the startup movies: the press is handled in MovieTick_Own
			g_nativeSkipHook.thiscall<void>(movie);
		}

		// The render thread runs every queued command before it ticks its tickables (exe+1E6BD0, which tick the movie
		// player), so a burst of work - a loading map's textures being created (IDirect3DDevice9::CreateTexture, the
		// 324-382 ms EA-logo freeze) or shaders - froze the movie until the queue drained (2 s on the Chapter 1
		// loading screen). exe+1E5550 runs before every command; after it, while a movie is open and has not ticked
		// for 30 ms, the tickables run once in between. The engine queues the very same call as a command of its own
		// (exe+C33680), so it is safe between commands.
		int __cdecl RenderCommand_Own()
		{
			const int r = g_renderCmdHook.ccall<int>();
			const double now = Now();
			const double last = g_movieTickAt.load();
			void* m = g_movie.load();
			if (m && last > 0 && now - last > 0.030 && *(void**)((uint8_t*)m + 0x54) != nullptr)
			{
				g_movieTickAt = now; // also rate-limits the extra calls if the tickables decline to tick
				g_boosts++;
				g_tickables();
			}
			return r;
		}

		// GMalloc (exe global 0x13EF938) is an FMallocThreadSafeProxy (vtable 0x12C9950): every allocation in the
		// game takes one CRITICAL_SECTION at proxy+0xC (TryEnter, then Enter) around the real allocator. The launch
		// profile had the main thread blocked in that Enter 14% of the 15.4 s to the first frame, against the async
		// loading and decompression threads. With no spin count every contended Enter sleeps in the kernel and is
		// woken again (a Wine futex wait + wake per allocation); a spin count lets the waiter spin through the few
		// hundred nanoseconds the holder needs.
		void SpinMallocLock()
		{
			if (g_cfg.mallocSpin <= 0 || Addresses::g_build != GameBuild::Current) return;
			std::thread([] {
				for (int i = 0; i < 1200; i++)
				{
					uint8_t* proxy = *(uint8_t**)Va(0x13EF938);
					if (proxy && *(uintptr_t*)proxy == Va(0x12C9950))
					{
						const DWORD old = SetCriticalSectionSpinCount((LPCRITICAL_SECTION)(proxy + 0xC), (DWORD)g_cfg.mallocSpin);
						Log("[malloc] engine malloc lock spin count %lu -> %d", old, (int)g_cfg.mallocSpin);
						return;
					}
					Sleep(i < 100 ? 1 : 50);
				}
				Log("[malloc] engine malloc proxy not found: lock left as it is");
			}).detach();
		}

		// ---- Launch file-open trace ----------------------------------------------------------------------------------
		// The launch profile had the main thread inside NtCreateFile (CreateFileW from exe+688BA) in ~12% of samples.
		// Every CreateFileW until the engine loop's first tick is timed here and summed up once as [files] lines.
		struct OpenRec { std::wstring path; double ms; bool ok; DWORD tid; };
		std::mutex g_openMutex;
		std::vector<OpenRec> g_opens;
		std::atomic<bool> g_openTrace{ true };
		safetyhook::InlineHook g_createFileHook;
		DWORD g_mainTid = 0;

		// Missing localization files. UE3's Localize() retries every .INT file it doesn't find on every lookup: the 01:01
		// trace had 21,416 CreateFileW calls before the engine loop, 21,037 of them misses like
		// Localization\INT\SFX_Dollmaker.INT (882 times in each of 4 folders), 2.05 s on the main thread. A file
		// found missing under a Localization folder is remembered, and the next read-only open of it fails at once
		// with the same error (the install's .INT files don't appear while the game runs).
		std::shared_mutex g_missMutex;
		std::unordered_set<std::wstring> g_missing;
		std::atomic<int> g_missHits{ 0 };

		bool LocalizationPath(const std::wstring& lower)
		{
			return lower.find(L"\\localization\\") != std::wstring::npos;
		}

		HANDLE WINAPI CreateFileW_Own(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
		{
			std::wstring lower;
			const bool cacheable = name && disp == OPEN_EXISTING && !(access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA));
			if (cacheable)
			{
				lower = name;
				for (auto& c : lower) c = towlower(c);
				if (LocalizationPath(lower))
				{
					std::shared_lock<std::shared_mutex> lk(g_missMutex);
					if (g_missing.count(lower)) { g_missHits++; SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
				}
				else lower.clear();
			}
			if (!g_openTrace.load())
			{
				HANDLE h = g_createFileHook.stdcall<HANDLE>(name, access, share, sa, disp, flags, tmpl);
				const DWORD err = GetLastError();
				if (h == INVALID_HANDLE_VALUE && !lower.empty() && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND))
				{
					std::unique_lock<std::shared_mutex> lk(g_missMutex);
					g_missing.insert(lower);
				}
				SetLastError(err);
				return h;
			}
			LARGE_INTEGER a, b, f;
			QueryPerformanceCounter(&a);
			HANDLE h = g_createFileHook.stdcall<HANDLE>(name, access, share, sa, disp, flags, tmpl);
			const DWORD err = GetLastError();
			if (h == INVALID_HANDLE_VALUE && !lower.empty() && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND))
			{
				std::unique_lock<std::shared_mutex> lk(g_missMutex);
				g_missing.insert(lower);
			}
			QueryPerformanceCounter(&b); QueryPerformanceFrequency(&f);
			{
				std::lock_guard<std::mutex> lk(g_openMutex);
				if (g_opens.size() < 200000)
					g_opens.push_back({ name ? name : L"(null)", (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, h != INVALID_HANDLE_VALUE, GetCurrentThreadId() });
			}
			SetLastError(err);
			return h;
		}

		void ReportOpens()
		{
			if (!g_openTrace.exchange(false)) return;
			std::vector<OpenRec> v;
			{ std::lock_guard<std::mutex> lk(g_openMutex); v.swap(g_opens); }
			double total = 0, failMs = 0, mainMs = 0; int fails = 0, mainN = 0;
			std::unordered_map<std::wstring, std::pair<int, double>> per;
			for (auto& r : v)
			{
				total += r.ms;
				if (!r.ok) { fails++; failMs += r.ms; }
				if (r.tid == g_mainTid) { mainN++; mainMs += r.ms; }
				auto& e = per[r.path]; e.first++; e.second += r.ms;
			}
			Log("[files] %zu CreateFileW calls until the engine loop: %.0f ms in all; %d failed (%.0f ms); %d on the main thread (%.0f ms); %zu distinct paths; %d missing localization files answered from memory",
				v.size(), total, fails, failMs, mainN, mainMs, per.size(), g_missHits.load());
			std::vector<std::pair<double, std::wstring>> top;
			for (auto& [k, e] : per) top.push_back({ e.second, k });
			std::sort(top.rbegin(), top.rend());
			for (size_t i = 0; i < top.size() && i < 15; i++)
				Log("[files]   %6.1f ms x%d %ls", top[i].first, per[top[i].second].first, top[i].second.c_str());
			std::vector<std::pair<int, std::wstring>> most;
			for (auto& [k, e] : per) most.push_back({ e.first, k });
			std::sort(most.rbegin(), most.rend());
			for (size_t i = 0; i < most.size() && i < 8; i++)
				Log("[files]   opened %d times: %ls", most[i].first, most[i].second.c_str());
			int shown = 0;
			for (auto& r : v) if (!r.ok && shown < 12) { Log("[files]   failed %.2f ms: %ls", r.ms, r.path.c_str()); shown++; }
		}

		void TraceOpens()
		{
			g_openTrace = false;
			g_mainTid = GetCurrentThreadId();
			g_createFileHook = HookHelper::CreateHookAPI(L"kernel32.dll", "CreateFileW", &CreateFileW_Own);
			if (!g_createFileHook) { g_openTrace = false; Log("[files] CreateFileW trace hook failed"); }
		}

		void HookMoviePlayer()
		{
			static const unsigned char kTick[] = { 0x55, 0x8B, 0xEC, 0x0F, 0x57, 0xC9, 0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1 };
			static const unsigned char kStop[] = { 0x55, 0x8B, 0xEC, 0x0F, 0x57, 0xC0, 0x53, 0x56, 0x8B, 0xF1 };
			static const unsigned char kSkip[] = { 0x83, 0x79, 0x5C, 0x00, 0xDB, 0x41, 0x44, 0x56, 0xDC, 0x49, 0x4C };
			static const unsigned char kCmd[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8D, 0x45, 0xF8, 0x50 };
			static const unsigned char kTickables[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0xF6, 0x05 };
			if (!CodeAt(0x576DA0, kTick, sizeof kTick) || !CodeAt(0x572230, kStop, sizeof kStop) ||
				!CodeAt(0x574E90, kSkip, sizeof kSkip) || !CodeAt(0x5E5550, kCmd, sizeof kCmd) ||
				!CodeAt(0x5E6BD0, kTickables, sizeof kTickables))
			{
				Log("[intro] movie player code not found in this build: press-to-skip and movie smoothing off");
				return;
			}
			g_movieStop = (MovieStopFn)Va(0x572230);
			g_tickables = (TickablesFn)Va(0x5E6BD0);
			if (g_cfg.introSkip != 0)
			{
				g_movieTickHook = HookHelper::CreateHook((void*)Va(0x576DA0), &MovieTick_Own);
				if (g_movieTickHook) g_nativeSkipHook = HookHelper::CreateHook((void*)Va(0x574E90), &NativeSkip_Own);
			}
			else
				g_movieTickHook = HookHelper::CreateHook((void*)Va(0x576DA0), &MovieTick_Own); // the tick time only
			if (g_movieTickHook) g_renderCmdHook = HookHelper::CreateHook((void*)Va(0x5E5550), &RenderCommand_Own);
			Log("[intro] movie hooks: tick %d, skip %d, ticks between render commands %d",
				(bool)g_movieTickHook, (bool)g_nativeSkipHook, (bool)g_renderCmdHook);
		}

		void RequestSkip()
		{
			g_skipRequestAt = Now();
			g_skipRequestSeq = g_introSeq.load();
		}

		bool OurWindowFocused()
		{
			DWORD pid = 0;
			HWND fg = GetForegroundWindow();
			if (fg) GetWindowThreadProcessId(fg, &pid);
			return pid == GetCurrentProcessId();
		}

		WORD g_heldSdl = 0, g_heldGame = 0; // last sources, for the press log
		WORD IntroHeld()
		{
			WORD held = 0;
			g_heldSdl = g_heldGame = 0;
			XINPUT_STATE st{};
			DWORD r = ERROR_DEVICE_NOT_CONNECTED;
			if (UseSDLControllerInput) r = ControllerHelper::PollController(&st, InvertABXYButtons, InvertShoulderTriggers);
			else if (g_xinputGet) r = g_xinputGet.stdcall<DWORD>(0, &st);
			if (r == ERROR_SUCCESS) { g_heldSdl = st.Gamepad.wButtons; held |= st.Gamepad.wButtons & kSkipButtons; }
			if (Now() - g_gameHeldAt.load() < 0.1) { g_heldGame = g_gameHeld.load(); held |= g_gameHeld.load() & kSkipButtons; }
			if (OurWindowFocused() && ((GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_SPACE) | GetAsyncKeyState(VK_ESCAPE)) & 0x8000))
				held |= 0x8000; // keyboard, as a button bit no pad uses here
			return held;
		}

		// Polls on its own thread: the game may not read the pad while it loads behind the startup movies.
		void IntroWatch()
		{
			WORD prev = IntroHeld(); // a button already held is not a press
			Log("[intro] watching for presses (pad %04X, game pad %04X at start)", g_heldSdl, g_heldGame);
			int seq = g_introSeq.load();
			while (g_introActive.load())
			{
				const WORD held = IntroHeld();
				const int nowSeq = g_introSeq.load();
				if (nowSeq != seq) { seq = nowSeq; prev |= held; } // a new movie: a hold carried over is not a press
				const WORD pressed = held & ~prev;
				prev = held;
				if (pressed && !g_introSkipUsed.load() && Now() - g_introStart.load() >= kIntroMinShow)
				{
					const bool handled = (bool)g_movieTickHook;
					if (handled) { g_introSkipUsed = true; RequestSkip(); }
					Log("[intro] press on %ls (%s, after %.2f s; pad %04X, game pad %04X, new %04X)%s", g_introName,
						(pressed & 0x8000) ? "keyboard" : "pad", Now() - g_introStart.load(), g_heldSdl, g_heldGame, pressed,
						handled ? "" : ": no movie hook, left to the game");
				}
				Sleep(10);
			}
		}

		// ---- Restart the game -------------------------------------------------------------------------------------
		// A new copy of the exe is started with the same command line and environment (so Steam, achievements and the
		// Steam Input layout carry on); our DllMain in it waits for this process to be gone (ALICEMOD_RESTART_WAIT),
		// then this one ends. The Steam session stays up: pressure-vessel keeps running while any game process lives.
		// Progress is the game's own: everything up to the last checkpoint save, like Quit.
		double g_restartArmedAt = 0.0;

		bool RestartGame()
		{
			SaveSettings();
			wchar_t exe[MAX_PATH];
			if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return false;
			std::wstring dir = exe;
			dir.resize(dir.find_last_of(L"\\/") + 1);
			wchar_t pid[16];
			swprintf(pid, 16, L"%lu", GetCurrentProcessId());
			SetEnvironmentVariableW(L"ALICEMOD_RESTART_WAIT", pid);
			if (g_dxvkConfigSeen) SetEnvironmentVariableA("DXVK_CONFIG", g_dxvkConfigWasSet ? g_dxvkConfigAtStart.c_str() : nullptr);
			std::wstring cmd = GetCommandLineW();
			STARTUPINFOW si{ sizeof(si) };
			PROCESS_INFORMATION pi{};
			const BOOL ok = CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi);
			const DWORD err = GetLastError();
			SetEnvironmentVariableW(L"ALICEMOD_RESTART_WAIT", nullptr);
			if (!ok) { if (g_dxvkConfigSeen) ConfigureDXVK(); SetLastError(err); return false; }
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
			TerminateProcess(GetCurrentProcess(), 0);
			return true;
		}

		// ---- The PC Settings menu -----------------------------------------------------------------------------------

		enum class Kind { Header, Slider, Choice, Toggle, Action };

		struct Item
		{
			Kind kind;
			const wchar_t* label;
			double* value = nullptr;
			const wchar_t* help = L"";
			double lo = 0, hi = 0, step = 0;
			const wchar_t* fmt = L"";
			std::vector<const wchar_t*> choices = {};
		};

		const std::vector<Item>& Items()
		{
			static const std::vector<Item> items = {
				{ Kind::Header, L"Display" },
				{ Kind::Slider, L"Field of view", &g_cfg.fov,
				  L"Widens or narrows the camera. 0 is the game's own view; zoomed shots keep their framing.",
				  -20, 40, 1, L"%.0f deg" },
				{ Kind::Toggle, L"Game FOV in cutscenes", &g_cfg.cutsceneFov,
				  L"Cutscenes use the game's own view, so a wide field of view does not show past the edges of the "
				  L"scenery. Gameplay keeps the field of view above." },
				{ Kind::Choice, L"Button prompts", &g_cfg.prompts,
				  L"Which controller's buttons the game shows, changed at once. Steam Deck: dark A/B/X/Y, L1/R1/L2/R2, "
				  L"View and Menu. The Controls page drawing changes the next time that page opens.",
				  0, 3, 1, L"", { L"Auto", L"Xbox 360", L"PlayStation 3", L"Steam Deck" } },
				{ Kind::Toggle, L"Match the display", &g_cfg.matchDisplay,
				  L"At start the game takes the screen's own resolution and refresh rate as its frame cap: the Deck's "
				  L"screen handheld, the TV's mode when docked. Takes effect the next time the game starts." },
				{ Kind::Choice, L"Output resolution", &g_cfg.nativeRes,
				  L"Up to 1080p: fills a 4K TV at 1920x1080 (half each way, so it scales evenly); the Deck's GPU runs "
				  L"that smoothly. Native: the TV's own 4K, sharper but about 22 fps on the Deck. Next start.",
				  0, 1, 1, L"", { L"Up to 1080p", L"Native" } },
				{ Kind::Slider, L"3D render scale", &g_cfg.renderScale,
				  L"How much of that resolution the 3D scene renders at (menus and text stay sharp). Auto keeps it near "
				  L"1080p worth of pixels, so a 4K TV runs like 1080p. Takes effect the next time the game starts.",
				  0, 100, 5, L"%.0f%%" },
				{ Kind::Choice, L"NVIDIA PhysX effects", &g_cfg.physx,
				  L"The extra debris, particles and cloth the PC version adds. On the Deck they run on the CPU (PhysX's "
				  L"GPU path is NVIDIA-only), so Medium and High can cost frame rate in busy fights. Applies from the next "
				  L"area load; a restart makes sure every effect follows it.",
				  0, 2, 1, L"", { L"Off", L"Medium", L"High" } },
				{ Kind::Slider, L"Bloom", &g_cfg.bloom,
				  L"How strong the glow around bright lights is. 100% is the game's own look; 0 turns it off.",
				  0, 100, 5, L"%.0f%%" },
				{ Kind::Action, L"Restart game", nullptr,
				  L"Closes the game and starts it again straight away, for settings that apply at the next start. "
				  L"Press A twice to confirm. Progress since the last checkpoint is lost, like Quit." },
				{ Kind::Header, L"Achievements" },
				{ Kind::Action, L"Open achievements list", nullptr,
				  L"Shows every achievement and your progress (also HOME, or L3 + D-pad up). Press B to close it." },
				{ Kind::Action, L"Wipe achievements", nullptr,
				  L"Locks every achievement again and clears their progress, for this game profile. Press A twice to "
				  L"confirm. Achievements your current save already proves (finished chapters, kill counts) come back "
				  L"when the game next checks them: start a new game for a completely fresh run." },
				{ Kind::Choice, L"Popup style", &g_cfg.toastStyle,
				  L"How the unlock popup looks; each style plays its own sound. Steam: the Big Picture / Game Mode "
				  L"achievement toast with Steam's own sound (a look-alike: nothing reaches your Steam profile). "
				  L"Vibration works with every style.",
				  0, 6, 1, L"", { L"Alice", L"Xbox 360", L"Xbox One / Series X", L"PS3", L"PS4", L"PS5", L"Steam" } },
				{ Kind::Choice, L"Popup position", &g_cfg.toastCorner,
				  L"Where the unlock popup appears. Style default puts it where that console shows it.",
				  0, 6, 1, L"", { L"Style default", L"Top left", L"Top centre", L"Top right", L"Bottom left", L"Bottom centre",
				  L"Bottom right" } },
				{ Kind::Toggle, L"Unlock sound", &g_cfg.sound, L"The chosen style's unlock sound. A recording placed in Achievements\\sounds (alice, x360, xone, ps3, ps4, ps5 .wav) plays instead of the built-in one." },
				{ Kind::Choice, L"Unlock vibration", &g_cfg.vibration,
				  L"Full: taps timed to the unlock sound, then a long fading pulse (made for the Deck's own motors). "
				  L"Light tap: one short, soft tap, for an Xbox or PlayStation controller.",
				  0, 2, 1, L"", { L"Off", L"Full", L"Light tap" } },
				{ Kind::Action, L"Test unlock popup", nullptr,
				  L"Shows a sample popup in the chosen style and place, with the chime and vibration (whichever are on), "
				  L"without unlocking anything." },
				{ Kind::Header, L"Vibration" },
				{ Kind::Choice, L"Menu ratchet ticks", &g_cfg.menuTicks,
				  L"In the pause menu (Start during play): a short click each time the hand moves to another item, like "
				  L"the teeth of a ratchet. Bigger jumps give a heavier click.",
				  0, 2, 1, L"", { L"Off", L"Soft", L"Firm" } },
				{ Kind::Choice, L"Hysteria rumble", &g_cfg.hysteriaBoom,
				  L"A big boom of vibration the moment Hysteria starts: two heavy hits, then a rumble rolling away. "
				  L"If it still feels small, raise the Deck's own vibration strength in Steam settings.",
				  0, 3, 1, L"", { L"Off", L"Weak", L"Medium", L"Strong" } },
				{ Kind::Choice, L"Death rumble", &g_cfg.deathBoom,
				  L"A heavy boom of vibration when Alice dies, with her scream.",
				  0, 3, 1, L"", { L"Off", L"Weak", L"Medium", L"Strong" } },
				{ Kind::Header, L"Speed" },
				{ Kind::Toggle, L"Hold B to fast-forward", &g_cfg.ff,
				  L"Hold B for 2 seconds to speed up any scene, including talks with no skip prompt; let go to return to "
				  L"normal. Runs at the fast-forward speed below." },
				{ Kind::Slider, L"Fast-forward speed", &g_cfg.ffSpeed,
				  L"How many times faster the game runs while you hold B.", 2, 8, 1, L"%.0fx" },
				{ Kind::Header, L"Startup" },
				{ Kind::Toggle, L"Skip intros with a press", &g_cfg.introSkip,
				  L"Each press of Start or A skips the logo movie on screen once it has shown for a moment: one movie per "
				  L"press, so spamming still shows every logo briefly. Takes effect the next time the game starts." },
				{ Kind::Toggle, L"Fast title screen", &g_cfg.titleFast,
				  L"The title screen's opening animation plays quickly, so Press Start works within a moment instead of "
				  L"after about 5 seconds. Every frame of the animation still plays, just faster." },
				{ Kind::Slider, L"Intro movie brightness", &g_cfg.introBright,
				  L"How bright the logo movies at startup are. 100% is the original.", 100, 150, 5, L"%.0f%%" },
				{ Kind::Slider, L"Intro movie colour", &g_cfg.introSat,
				  L"How vivid the colours of the logo movies at startup are. 100% is the original.", 100, 175, 5, L"%.0f%%" },
				{ Kind::Toggle, L"Inverted Cheshire Cat", &g_cfg.cheshireInvert,
				  L"The Cheshire Cat in the EA logo movie with its colours inverted: as the logo shatters, every colour "
				  L"turns to its opposite while black stays black." },
			};
			return items;
		}

		double g_wipeArmedAt = 0.0, g_wipedAt = 0.0; // Wipe achievements: first press arms it for 4 s
		std::atomic<int> g_physxWanted{ -1 };
		std::atomic<bool> g_open{ false };
		bool g_swallow = false;        // after closing: the game sees a neutral pad until everything is let go
		bool g_chordWas = false;
		size_t g_sel = 1;
		float g_scroll = 0;
		WORD g_menuPrev = 0;
		bool g_dirPrev[4] = {};
		double g_nextRepeat[4] = {};

		void SetOpen(bool open, const char* how)
		{
			if (open == g_open) return;
			g_open = open;
			if (!open) g_swallow = true;
			Log("[menu] PC Settings %s (%s)", open ? "opened" : "closed", how);
		}

		void Move(int dir)
		{
			const auto& it = Items();
			size_t i = g_sel;
			do { i = (i + it.size() + dir) % it.size(); } while (it[i].kind == Kind::Header);
			g_sel = i;
		}

		void Change(const Item& item, int dir)
		{
			switch (item.kind)
			{
			case Kind::Slider:
			{
				double v = std::round((*item.value + dir * item.step) / item.step) * item.step;
				if (item.value == &g_cfg.renderScale) // Auto, then 25..100
					v = (*item.value <= 0 && dir > 0) ? 25.0 : (v < 25.0 ? 0.0 : v);
				*item.value = std::clamp(v, item.lo, item.hi);
				break;
			}
			case Kind::Choice:
			{
				const int n = (int)item.choices.size();
				*item.value = (double)(((int)*item.value + dir + n) % n);
				break;
			}
			case Kind::Toggle:
				*item.value = *item.value != 0 ? 0.0 : 1.0;
				break;
			case Kind::Action:
				if (dir <= 0) return;
				if (wcscmp(item.label, L"Restart game") == 0)
				{
					const double now = Now();
					if (now - g_restartArmedAt > 4.0) { g_restartArmedAt = now; return; }
					g_restartArmedAt = 0.0;
					if (!RestartGame()) Log("[menu] restart failed: %lu", GetLastError());
					return;
				}
				else if (wcscmp(item.label, L"Wipe achievements") == 0)
				{
					const double now = Now();
					if (now - g_wipeArmedAt > 4.0) { g_wipeArmedAt = now; Log("[menu] wipe achievements: press again to confirm"); return; }
					g_wipeArmedAt = 0.0;
					const bool saved = AchievementOverlay::WipeAchievements();
					g_wipedAt = now;
					Log("[menu] achievements wiped%s", saved ? " and saved" : " (no profile loaded yet: in memory only)");
				}
				else if (wcscmp(item.label, L"Open achievements list") == 0)
				{
					SetOpen(false, "open achievements list");
					AchievementOverlay::g_visible = true;
					Log("[menu] achievements list opened");
				}
				else
				{
					Log("[menu] test unlock popup");
					AchievementOverlay::PushToast(0); // its callback plays the chime and vibration
				}
				return;
			default:
				return;
			}
			Log("[menu] %ls = %.2f", item.label, *item.value);
			if (item.value == &g_cfg.prompts)
			{
				UsePS3ControllerIcons = (int)g_cfg.prompts; // LivePromptsTick switches the icons from the next frame
			}
			if (item.value == &g_cfg.physx) g_physxWanted = (int)g_cfg.physx; // applied by Tick on the game thread
			ApplyToastLook();
			SaveSettings();
		}

		bool Repeat(int i, bool tapped, bool held, double now)
		{
			if (tapped) { g_nextRepeat[i] = now + 0.35; return true; }
			if (!held) { g_nextRepeat[i] = 0; return false; }
			if (g_nextRepeat[i] != 0 && now >= g_nextRepeat[i]) { g_nextRepeat[i] = now + 0.09; return true; }
			return false;
		}

		void MenuPad(const XINPUT_GAMEPAD& g, double now)
		{
			const WORD b = g.wButtons;
			const WORD pressed = b & ~g_menuPrev;
			g_menuPrev = b;
			const bool dir[4] = {
				(b & XINPUT_GAMEPAD_DPAD_UP) || g.sThumbLY > 16000,
				(b & XINPUT_GAMEPAD_DPAD_DOWN) || g.sThumbLY < -16000,
				(b & XINPUT_GAMEPAD_DPAD_LEFT) || g.sThumbLX < -16000,
				(b & XINPUT_GAMEPAD_DPAD_RIGHT) || g.sThumbLX > 16000,
			};
			bool fire[4];
			for (int i = 0; i < 4; i++)
			{
				fire[i] = Repeat(i, dir[i] && !g_dirPrev[i], dir[i], now);
				g_dirPrev[i] = dir[i];
			}
			if (fire[0]) Move(-1);
			if (fire[1]) Move(1);
			const Item& item = Items()[g_sel];
			if (fire[2]) Change(item, -1);
			if (fire[3]) Change(item, 1);
			if (pressed & XINPUT_GAMEPAD_A) Change(item, 1);
			if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) SetOpen(false, "B/Start");
		}

		// Keyboard: F1 toggles; while open the arrows, Enter/Space and Esc/Backspace drive it and the game gets nothing.
		WNDPROC g_prevWndProc = nullptr;
		HWND g_hWnd = nullptr;

		LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
		{
			if (msg == WM_KEYDOWN && wParam == VK_F1)
			{
				if (!(lParam & (1 << 30)) && (g_open || !AchievementOverlay::IsVisible()))
					SetOpen(!g_open, "F1");
				return 0;
			}
			if (msg == WM_KEYUP && wParam == VK_F1)
				return 0;
			if (g_open)
			{
				switch (msg)
				{
				case WM_KEYDOWN:
				{
					const Item& item = Items()[g_sel];
					switch (wParam)
					{
					case VK_UP: Move(-1); break;
					case VK_DOWN: Move(1); break;
					case VK_LEFT: Change(item, -1); break;
					case VK_RIGHT: Change(item, 1); break;
					case VK_RETURN: case VK_SPACE: if (!(lParam & (1 << 30))) Change(item, 1); break;
					case VK_ESCAPE: case VK_BACK: SetOpen(false, "keyboard"); break;
					}
					return 0;
				}
				case WM_MOUSEWHEEL:
					Change(Items()[g_sel], GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? 1 : -1);
					return 0;
				case WM_SYSKEYDOWN:
					if (wParam == VK_F4) break;
					return 0;
				case WM_CHAR: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
				case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK:
					return 0;
				default: break;
				}
			}
			return CallWindowProc(g_prevWndProc, hWnd, msg, wParam, lParam);
		}

		void InstallWndProc()
		{
			if (g_prevWndProc) return;
			HWND hWnd = nullptr;
			EnumWindows(AchievementOverlay::FindGameWindowProc, reinterpret_cast<LPARAM>(&hWnd));
			if (!hWnd) return;
			g_hWnd = hWnd;
			g_prevWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtr(hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProc)));
			Log("[menu] keyboard hook %s", g_prevWndProc ? "installed (F1)" : "failed");
		}

		// ---- Drawing (Canvas, through MadnessPatch's AchievementOverlay helpers) ------------------------------------

		enum TexId { TDisc, TDiamond, TTri, TCount };
		AchievementOverlay::Texture g_tex[TCount];
		bool g_texBuilt = false;

		void BuildTextures()
		{
			if (g_texBuilt) return;
			g_texBuilt = true;
			for (int id = 0; id < TCount; id++)
			{
				const int n = 64;
				std::vector<uint8_t> px(size_t(n) * n * 4);
				for (int y = 0; y < n; y++)
					for (int x = 0; x < n; x++)
					{
						int hits = 0;
						for (int sy = 0; sy < 4; sy++)
							for (int sx = 0; sx < 4; sx++)
							{
								const float fx = (x + (sx + 0.5f) / 4) / n * 2 - 1, fy = (y + (sy + 0.5f) / 4) / n * 2 - 1;
								bool in = false;
								if (id == TDisc) in = fx * fx + fy * fy <= 0.94f;
								else if (id == TDiamond) in = fabsf(fx) + fabsf(fy) <= 0.97f;
								else in = fx >= -0.7f && fx <= 1.0f && fabsf(fy) <= (1.0f - fx) / 1.7f * 0.97f; // points right
								hits += in;
							}
						uint8_t* o = &px[(size_t(y) * n + x) * 4];
						o[0] = o[1] = o[2] = 255;
						o[3] = uint8_t(hits * 255 / 16);
					}
				if (UTexture2D* t = AchievementOverlay::CreateEngineTexture(px, n, n, true, true))
					g_tex[id] = { t, n, n };
			}
		}

		FLinearColor Lin(int r, int g, int b, int a = 255) { return Srgb((uint8_t)r, (uint8_t)g, (uint8_t)b, a / 255.0f); }

		void Shape(AO_DrawCtx& d, TexId id, float cx, float cy, float rx, float ry, const FLinearColor& c, bool mirror = false)
		{
			const auto& t = g_tex[id];
			if (mirror) AchievementOverlay::DrawTex(d, t, cx - rx, cy - ry, rx * 2, ry * 2, (float)t.w, 0, -(float)t.w, (float)t.h, c);
			else AchievementOverlay::DrawTex(d, t, cx - rx, cy - ry, rx * 2, ry * 2, c);
		}

		void Rect(AO_DrawCtx& d, float x0, float y0, float x1, float y1, const FLinearColor& c)
		{
			AchievementOverlay::FillRect(d, x0, y0, x1 - x0, y1 - y0, c);
		}

		void Frame(AO_DrawCtx& d, float x0, float y0, float x1, float y1, float t, const FLinearColor& c)
		{
			Rect(d, x0, y0, x1, y0 + t, c);
			Rect(d, x0, y1 - t, x1, y1, c);
			Rect(d, x0, y0, x0 + t, y1, c);
			Rect(d, x1 - t, y0, x1, y1, c);
		}

		// A ragged red brush stroke behind the selected line, like the game's menus.
		void BrushStroke(AO_DrawCtx& d, float ax, float ay, float bx, float by, float s)
		{
			const float h = by - ay;
			const FLinearColor core = Lin(139, 16, 16, 235), edge = Lin(110, 10, 10, 170);
			const float r = h * 0.38f;
			Rect(d, ax + 10 * s + r, ay + h * 0.12f, bx - 10 * s - r, by - h * 0.12f, core);
			Shape(d, TDisc, ax + 10 * s + r, ay + h * 0.5f, r, r, core);
			Shape(d, TDisc, bx - 10 * s - r, ay + h * 0.5f, r, r, core);
			const int blobs = std::max(6, int((bx - ax) / (26 * s)));
			for (int i = 0; i <= blobs; ++i)
			{
				const float t = float(i) / float(blobs);
				const float x = ax + 14 * s + t * (bx - ax - 28 * s);
				const float wobble = std::sin(float(i) * 2.17f) * 0.18f + std::sin(float(i) * 5.3f) * 0.08f;
				const float rr = h * (0.34f + std::fabs(wobble) * 0.25f);
				Shape(d, TDisc, x, ay + h * (0.5f + wobble * 0.25f), rr, rr, edge);
			}
			for (int i = 0; i < 5; ++i)
			{
				const float k = float(i), rr = (3.5f - 0.5f * k) * s;
				Shape(d, TDisc, ax + (2 + k * 3) * s, ay + h * (0.3f + 0.1f * k), rr, rr, edge);
				Shape(d, TDisc, bx - (2 + k * 3) * s, ay + h * (0.7f - 0.1f * k), rr, rr, edge);
			}
		}

		void Ornament(AO_DrawCtx& d, float x0, float x1, float y, float s, const FLinearColor& c)
		{
			const float cx = (x0 + x1) * 0.5f, t = std::max(1.0f, 1.2f * s);
			Rect(d, x0, y - t * 0.5f, cx - 12 * s, y + t * 0.5f, c);
			Rect(d, cx + 12 * s, y - t * 0.5f, x1, y + t * 0.5f, c);
			Shape(d, TDiamond, cx, y, 5 * s, 5 * s, c);
			Shape(d, TDiamond, cx - 18 * s, y, 2.5f * s, 2.5f * s, c);
			Shape(d, TDiamond, cx + 18 * s, y, 2.5f * s, 2.5f * s, c);
		}

		void Triangle(AO_DrawCtx& d, float cx, float cy, float r, int dir, const FLinearColor& c)
		{
			Shape(d, TTri, cx, cy, r, r, c, dir < 0);
		}

		float g_unitH = 16.0f;
		float TextW(AO_DrawCtx& d, const wchar_t* t, float px) { return AchievementOverlay::TextWidth(d, t, px / g_unitH); }
		void Text(AO_DrawCtx& d, const wchar_t* t, float x, float y, float px, const FColor& c)
		{
			AchievementOverlay::DrawTextLine(d, t, x, y, px / g_unitH, c);
		}

		std::wstring ValueText(const Item& item)
		{
			wchar_t buf[64] = L"";
			switch (item.kind)
			{
			case Kind::Slider:
				if (item.value == &g_cfg.renderScale && *item.value <= 0) return L"Auto";
				swprintf(buf, 64, item.fmt, *item.value);
				break;
			case Kind::Choice: return item.choices[std::clamp((int)*item.value, 0, (int)item.choices.size() - 1)];
			case Kind::Toggle: return *item.value != 0 ? L"On" : L"Off";
			case Kind::Action:
				if (wcscmp(item.label, L"Open achievements list") == 0) return L"View achievements";
				if (wcscmp(item.label, L"Restart game") == 0) return Now() - g_restartArmedAt < 4.0 ? L"Press A again" : L"Restart";
				if (wcscmp(item.label, L"Wipe achievements") == 0)
					return Now() - g_wipedAt < 3.0 ? L"Wiped" : Now() - g_wipeArmedAt < 4.0 ? L"Press A again" : L"Wipe";
				return L"Play";
			default: break;
			}
			return buf;
		}

		void DrawMenu(UCanvas* canvas)
		{
			BuildTextures();
			UFont* font = AchievementOverlay::PickFont();
			if (!font || !canvas->DefaultTexture) return;

			AO_DrawCtx d;
			d.canvas = canvas;
			d.white = canvas->DefaultTexture;
			d.whiteU = (float)canvas->DefaultTexture->SizeX;
			d.whiteV = (float)canvas->DefaultTexture->SizeY;

			UFont* prevFont = canvas->Font;
			FColor prevColor = canvas->DrawColor;
			float pOX = canvas->OrgX, pOY = canvas->OrgY, pCX = canvas->ClipX, pCY = canvas->ClipY;
			canvas->OrgX = canvas->OrgY = 0.0f;
			canvas->ClipX = (float)canvas->SizeX * 4.0f;
			canvas->ClipY = (float)canvas->SizeY * 4.0f;
			AchievementOverlay::UseFont(d, font);
			g_unitH = d.fontUnitHeight > 1.0f ? d.fontUnitHeight : 16.0f;

			const float W = (float)canvas->SizeX, H = (float)canvas->SizeY;
			const float s = std::min(W / 1280.0f, H / 800.0f);
			const FLinearColor ink = Lin(42, 26, 18), inkSoft = Lin(92, 70, 52), blood = Lin(122, 14, 14);
			const FColor cInk(42, 26, 18), cInkSoft(92, 70, 52), cBlood(122, 14, 14), cSel(244, 232, 210), cDim(120, 104, 86);
			const FLinearColor sel = Lin(244, 232, 210);
			const float titlePx = 44 * s, bodyPx = 25 * s, smallPx = 19 * s;

			Rect(d, 0, 0, W, H, Lin(8, 4, 3, 190));

			// The card: aged paper (a vertical gradient), ink border, an inner rule, diamonds at the corners.
			const float w = 780 * s, h = 740 * s;
			const float x0 = (W - w) * 0.5f, y0 = (H - h) * 0.5f, x1 = x0 + w, y1 = y0 + h;
			const int strips = 48;
			for (int i = 0; i < strips; i++)
			{
				const float t = (i + 0.5f) / strips;
				const auto mix = [&](int a, int b) { return int(a + (b - a) * t + 0.5f); };
				Rect(d, x0, y0 + h * i / strips, x1, y0 + h * (i + 1) / strips + 1, Lin(mix(232, 205), mix(216, 184), mix(182, 143)));
			}
			Frame(d, x0, y0, x1, y1, std::max(1.0f, 3.0f * s), ink);
			const float in = 9 * s;
			Frame(d, x0 + in, y0 + in, x1 - in, y1 - in, std::max(1.0f, 1.0f * s), inkSoft);
			for (float cx : { x0 + in, x1 - in })
				for (float cy : { y0 + in, y1 - in })
					Shape(d, TDiamond, cx, cy, 6 * s, 6 * s, ink);

			// Title.
			const wchar_t* title = L"PC SETTINGS";
			const float ty = y0 + 30 * s;
			if (const auto& wm = Wordmark(); wm.tex)
			{
				const float wh = titlePx * 2.0f, ww = wh * wm.w / wm.h; // the word fills about half the image's height
				DrawWordmark(d, (W - ww) * 0.5f, ty + titlePx * 0.5f - wh * 0.5f, wh, Srgb(122, 14, 14));
			}
			else
			{
				const float tw = TextW(d, title, titlePx);
				Text(d, title, (W - tw) * 0.5f, ty, titlePx, cBlood);
			}
			const float titleH = titlePx;
			Ornament(d, x0 + 120 * s, x1 - 120 * s, ty + titleH + 12 * s, s, ink);

			// The list, scrolling inside the card and following the selection.
			const auto& items = Items();
			const float left = x0 + 56 * s, right = x1 - 56 * s;
			const float rowH = 32 * s, headerH = 30 * s;
			const float listTop = ty + titleH + 34 * s, listBottom = y1 - 150 * s, viewH = listBottom - listTop;
			float contentH = 0, selTop = 0, selBottom = 0;
			for (size_t i = 0; i < items.size(); ++i)
			{
				const bool header = items[i].kind == Kind::Header;
				if (header && i + 1 == g_sel) selTop = contentH;
				if (i == g_sel)
				{
					if (i == 0 || items[i - 1].kind != Kind::Header) selTop = contentH;
					selBottom = contentH + rowH;
				}
				contentH += header ? headerH : rowH;
			}
			if (selTop < g_scroll) g_scroll = selTop;
			if (selBottom > g_scroll + viewH) g_scroll = selBottom - viewH;
			g_scroll = std::clamp(g_scroll, 0.0f, std::max(0.0f, contentH - viewH));

			d.clipTop = listTop;
			d.clipBottom = listBottom;
			float y = listTop - g_scroll;
			for (size_t i = 0; i < items.size(); ++i)
			{
				const Item& item = items[i];
				if (item.kind == Kind::Header)
				{
					y += 6 * s;
					std::wstring caps = item.label;
					for (auto& ch : caps) ch = (wchar_t)towupper(ch);
					Text(d, caps.c_str(), left, y + 8 * s, smallPx, cInkSoft);
					const float lx = left + TextW(d, caps.c_str(), smallPx) + 12 * s;
					const float ly = y + 8 * s + smallPx * 0.55f;
					Rect(d, lx, ly, right, ly + std::max(1.0f, s), inkSoft);
					y += headerH - 6 * s;
					continue;
				}
				const bool isSel = i == g_sel;
				if (isSel) BrushStroke(d, left - 18 * s, y, right + 18 * s, y + rowH, s);
				const FColor text = isSel ? cSel : cInk;
				const float textY = y + (rowH - bodyPx) * 0.5f;
				Text(d, item.label, left, textY, bodyPx, text);

				const std::wstring value = ValueText(item);
				const float vw = TextW(d, value.c_str(), bodyPx);
				const float vx = right - vw;
				const float my = y + rowH * 0.5f;
				if (item.kind == Kind::Slider)
				{
					const float barW = 150 * s, bx1 = vx - 18 * s, bx0 = bx1 - barW;
					const float t = (float)((*item.value - item.lo) / (item.hi - item.lo));
					Rect(d, bx0, my - 0.75f * s, bx1, my + 0.75f * s + 0.5f, isSel ? sel : ink);
					Shape(d, TDiamond, bx0 + t * barW, my, 6 * s, 6 * s, isSel ? sel : blood);
				}
				Text(d, value.c_str(), vx, textY, bodyPx, text);
				if (isSel)
				{
					Triangle(d, right + 8 * s, my, 6 * s, 1, sel);
					Triangle(d, item.kind == Kind::Slider ? vx - 186 * s : vx - 14 * s, my, 6 * s, -1, sel);
				}
				y += rowH;
			}
			d.clipTop = -1.0e9f;
			d.clipBottom = 1.0e9f;
			if (contentH > viewH)
			{
				const float sx = right + 30 * s, t0 = listTop + viewH * (g_scroll / contentH);
				Rect(d, sx, listTop, sx + std::max(1.0f, s), listBottom, inkSoft);
				Rect(d, sx - 2 * s, t0, sx + 2 * s, t0 + viewH * (viewH / contentH), ink);
			}

			// What the selected setting does, below the list.
			Ornament(d, x0 + 120 * s, x1 - 120 * s, listBottom + 26 * s, s, inkSoft); // below the clip line, clear of a half-scrolled row
			{
				static AchievementOverlay::WrappedText wrap;
				AchievementOverlay::WrapText(d, items[g_sel].help, right - left, smallPx / g_unitH, wrap);
				float hy = listBottom + 40 * s;
				for (const auto& line : wrap.lines)
				{
					Text(d, line.c_str(), left, hy, smallPx, cInk);
					hy += smallPx * 1.15f;
				}
			}

			// Prompts.
			const float py = y1 - 34 * s;
			float px = left;
			auto prompt = [&](const wchar_t* letter, const FLinearColor& col, const wchar_t* label) {
				Shape(d, TDisc, px + 11 * s, py, 11 * s, 11 * s, col);
				const float lw = TextW(d, letter, smallPx * 0.8f);
				Text(d, letter, px + 11 * s - lw * 0.5f, py - smallPx * 0.4f, smallPx * 0.8f, FColor(255, 255, 255));
				Text(d, label, px + 28 * s, py - smallPx * 0.55f, smallPx, cInk);
				px += 28 * s + TextW(d, label, smallPx) + 26 * s;
			};
			prompt(L"A", Lin(84, 160, 40), L"Change");
			Triangle(d, px + 5 * s, py, 6 * s, -1, ink);
			Triangle(d, px + 19 * s, py, 6 * s, 1, ink);
			Text(d, L"Adjust", px + 32 * s, py - smallPx * 0.55f, smallPx, cInk);
			px += 32 * s + TextW(d, L"Adjust", smallPx) + 26 * s;
			prompt(L"B", Lin(196, 40, 32), L"Close");
			const wchar_t* keys = L"F1 / L3+R3";
			Text(d, keys, right - TextW(d, keys, smallPx * 0.85f), py - smallPx * 0.45f, smallPx * 0.85f, cInkSoft);

			canvas->Font = prevFont;
			canvas->DrawColor = prevColor;
			canvas->OrgX = pOX; canvas->OrgY = pOY; canvas->ClipX = pCX; canvas->ClipY = pCY;
		}

		// A small ">> 8x" in the top right corner while fast-forward runs.
		void DrawFFBadge(UCanvas* canvas)
		{
			UFont* font = AchievementOverlay::PickFont();
			if (!font || !canvas->DefaultTexture) return;
			AO_DrawCtx d;
			d.canvas = canvas;
			d.white = canvas->DefaultTexture;
			d.whiteU = (float)canvas->DefaultTexture->SizeX;
			d.whiteV = (float)canvas->DefaultTexture->SizeY;
			UFont* prevFont = canvas->Font;
			FColor prevColor = canvas->DrawColor;
			float pOX = canvas->OrgX, pOY = canvas->OrgY, pCX = canvas->ClipX, pCY = canvas->ClipY;
			canvas->OrgX = canvas->OrgY = 0.0f;
			canvas->ClipX = (float)canvas->SizeX * 4.0f;
			canvas->ClipY = (float)canvas->SizeY * 4.0f;
			AchievementOverlay::UseFont(d, font);
			g_unitH = d.fontUnitHeight > 1.0f ? d.fontUnitHeight : 16.0f;

			const float W = (float)canvas->SizeX, H = (float)canvas->SizeY, s = std::min(W / 1280.0f, H / 800.0f);
			wchar_t text[32];
			swprintf(text, 32, L">> %.0fx", g_cfg.ffSpeed);
			const float px = 26 * s, tw = TextW(d, text, px), pad = 12 * s;
			const float x1 = W - 28 * s, y0 = 24 * s, x0 = x1 - tw - pad * 2, y1 = y0 + px + pad;
			Rect(d, x0, y0, x1, y1, Lin(8, 4, 3, 170));
			Text(d, text, x0 + pad, y0 + pad * 0.5f, px, FColor(244, 232, 210));

			canvas->Font = prevFont;
			canvas->DrawColor = prevColor;
			canvas->OrgX = pOX; canvas->OrgY = pOY; canvas->ClipX = pCX; canvas->ClipY = pCY;
		}

		// ---- XInput hooks used only when MadnessPatch's SDL input is off ------------------------------------------

		DWORD WINAPI XInputGetState_Own(DWORD index, XINPUT_STATE* state)
		{
			const DWORD r = g_xinputGet.stdcall<DWORD>(index, state);
			if (index == 0) FilterPad(state, r == ERROR_SUCCESS);
			return r;
		}

		DWORD WINAPI XInputSetState_Own(DWORD index, XINPUT_VIBRATION* v)
		{
			if (!t_ourRumble && BlockGameRumble()) return ERROR_SUCCESS;
			return g_xinputSet.stdcall<DWORD>(index, v);
		}
	}

	// ---- Public ---------------------------------------------------------------------------------------------------

	// Launch screen: from window creation to the first Present the game draws nothing, and under Proton/gamescope
	// the bare window shows white. Until that first frame, keep every window of the process filled black.
	void BlackUntilFirstFrame()
	{
		std::thread([] {
			const ULONGLONG t0 = GetTickCount64();
			ULONGLONG shown = 0;
			while (!Probe::Presented() && GetTickCount64() - t0 < 120000)
			{
				EnumWindows([](HWND w, LPARAM shownPtr) -> BOOL {
					DWORD pid = 0;
					GetWindowThreadProcessId(w, &pid);
					if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) return TRUE;
					auto& first = *(ULONGLONG*)shownPtr;
					if (!first)
					{
						first = GetTickCount64();
						LogF("[launch] game window visible, painting it black until the first frame");
					}
					HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
					if ((HBRUSH)GetClassLongPtrW(w, GCLP_HBRBACKGROUND) != black)
						SetClassLongPtrW(w, GCLP_HBRBACKGROUND, (LONG_PTR)black);
					if (HDC dc = GetDC(w))
					{
						RECT r;
						GetClientRect(w, &r);
						FillRect(dc, &r, black);
						ReleaseDC(w, dc);
					}
					return TRUE;
				}, (LPARAM)&shown);
				Sleep(8);
			}
			LogF("[launch] first frame %.1f s after start%s", (GetTickCount64() - t0) / 1000.0,
				shown ? "" : " (no window was visible before it)");
			if (shown) LogF("[launch] window was black-filled for %.1f s", (GetTickCount64() - shown) / 1000.0);
		}).detach();
	}

	void Apply()
	{
		{
			// Opt-in log: only when an AliceMod.log already sits next to the DLL (create an empty one to turn it on)
			const std::string logPath = SystemHelper::GetModulePath() + "\\AliceMod.log";
			if (GetFileAttributesA(logPath.c_str()) != INVALID_FILE_ATTRIBUTES) g_log = fopen(logPath.c_str(), "w");
		}
		LoadSettings();
		LivePromptsLoad();
		InstallTitleMark();
		ConfigureDXVK();
		DisableAmp();
		TraceOpens(); // the missing-localization cache always; the timing trace with LogStutters
		HookMoviePlayer();
		SpinMallocLock();
		MatchDisplay();
		if (AchievementSupport) AchievementOverlay::PreDecodeIcons();
		AchievementOverlay::g_onToast = &OnUnlock;
		Log("[alice] AliceMod loaded: FOV %+.0f, unlock sound %d, "
			"unlock vibration %d, SDL input %d", g_cfg.fov, (int)g_cfg.sound,
			(int)g_cfg.vibration, (int)UseSDLControllerInput);
		if (!UseSDLControllerInput)
		{
			g_xinputGet = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputGetState", &XInputGetState_Own);
			g_xinputSet = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputSetState", &XInputSetState_Own);
		}
		std::thread([] { for (int i = 0; i < 6; i++) CueWav(i); }).detach(); // synthesise the sounds ahead of the first unlock
		BlackUntilFirstFrame();
	}

	void Resolve()
	{
		g_updateCam = UFunction::FindFunction("Function AliceGame.AlicePlayerCamera.UpdateCamera");
		Log("[alice] camera update %s", g_updateCam ? "found" : "NOT found (no FOV change)");
		g_pauseMenuSound = UFunction::FindFunction("Function AliceGame.AliceGfxMovie_inGameMenu.PlaySound");
		g_deadBegin = UFunction::FindFunction("Function AliceGame.AlicePlayerController.Dead.BeginState");
		g_deathParticles = UFunction::FindFunction("Function AliceGame.AlicePawn.PlayDeathParticleAndSound");
		Log("[haptics] death events: Dead.BeginState %s, PlayDeathParticleAndSound %s", g_deadBegin ? "found" : "NOT found",
			g_deathParticles ? "found" : "NOT found");
		Log("[haptics] pause menu PlaySound %s", g_pauseMenuSound ? "found" : "NOT found (no ratchet ticks)");
		if (g_State.AliceEngine)
		{
			// ReDecked's choice wins over the engine ini (a fresh Proton prefix starts at 0): Tick applies it through the
			// game's own handler and writes it to AliceEngine.ini, so later starts already have it.
			Log("[physx] PhysXLevel %d at start, ReDecked setting %d", g_State.AliceEngine->PhysXLevel, (int)g_cfg.physx);
			if (g_State.AliceEngine->PhysXLevel != (int)g_cfg.physx) g_physxWanted = (int)g_cfg.physx;
		}
	}

	bool IsMenuOpen() { return g_open; }

	std::atomic<bool> g_introIsEA{ false }; // Intro_EA.bik: its EA logo shatters into the Cheshire Cat at ~5 s

	// Render thread, every Bink draw. The Cheshire Cat inversion runs the saturation through zero to its negative:
	// every colour turns to its opposite hue at the same brightness, so black (and greys) stay as they are. It fades
	// in over 5.0-5.8 s of Intro_EA from its first drawn frame, while the logo shatters.
	bool IntroColour(float& gain, float& saturation, float& black)
	{
		if (!g_introsPlaying.load()) return false;
		static int s_seq = -1;
		static double s_first = 0.0;
		const int seq = g_introSeq.load();
		if (seq != s_seq) { s_seq = seq; s_first = Now(); }
		gain = (float)(g_cfg.introBright / 100.0);
		saturation = (float)(g_cfg.introSat / 100.0);
		black = 0.0f;
		if (g_introIsEA.load() && g_cfg.cheshireInvert != 0)
		{
			const float k = std::clamp((float)(Now() - s_first - 5.0) / 0.8f, 0.0f, 1.0f);
			saturation *= 1.0f - 2.0f * k;
			// The cat's faint dark-red smoke inverts to a visible purple/teal haze ("eyebrows and a beard"):
			// levels up to 20/255 go to black first
			black = k * (20.0f / 255.0f);
		}
		return gain != 1.0f || saturation != 1.0f || black != 0.0f;
	}

	void OnIntroMovie(const wchar_t* name, bool autoSkipped, void* movie)
	{
		if (movie) g_movie = movie;
		if (g_introActive && g_skipChecks.load())
			Log("[intro] %ls: skip check ran %d times", g_introName, g_skipChecks.load());
		g_skipChecks = 0;
		wcsncpy_s(g_introName, name, _TRUNCATE);
		g_introSkipWanted = false;
		g_introSkipUsed = autoSkipped; // MadnessPatch's auto skip already takes this one
		g_introStart = Now();
		g_introSeq++;
		g_introIsEA = _wcsicmp(name, L"Intro_EA.bik") == 0;
		g_introsPlaying = true;
		Log("[intro] %ls starts%s", name, autoSkipped ? " (auto skipped by MadnessPatch)" : "");
		if (g_cfg.introSkip != 0 && !g_introActive.exchange(true))
			std::thread(IntroWatch).detach();
	}

	void OnIntrosDone()
	{
		g_introsPlaying = false;
		if (g_skipChecks.load()) Log("[intro] %ls: skip check ran %d times", g_introName, g_skipChecks.load());
		if (g_introActive.exchange(false)) Log("[intro] intros done (loading movie)");
		g_introSkipWanted = false;
	}

	void OnSkipCheck() { g_skipChecks++; }

	bool TakeIntroSkip() { return g_introSkipWanted.exchange(false); }


	bool BlockGameRumble() { return Now() < g_rumbleUntil.load(); }

	bool DisplayOverride(int& w, int& h)
	{
		if (g_dispW <= 0) return false;
		static int s_logged = 0;
		if (s_logged++ < 4 && (w != g_dispW || h != g_dispH)) Log("[display] viewport %dx%d -> %dx%d (the screen's mode)", w, h, g_dispW, g_dispH);
		w = g_dispW; h = g_dispH;
		return true;
	}

	void OnUnlock(int achvId)
	{
		char why[32];
		snprintf(why, sizeof(why), "achievement %d", achvId);
		PlayFeedback(why, achvId);
	}

	void FilterPad(XINPUT_STATE* state, bool connected)
	{
		if (!state) return;
		const double now = Now();
		XINPUT_GAMEPAD& g = state->Gamepad;
		if (!connected) { g = {}; g_bDownSince = 0.0; return; }
		NoteB(g_open ? 0 : g.wButtons, now);
		if (g_introActive.load()) { g_gameHeld = g.wButtons; g_gameHeldAt = now; }

		// The menu stops drawing during movies and loading: close it so the pad is not blocked unseen.
		if (g_open && MoviePlaying()) SetOpen(false, "no longer drawn");

		const bool chord = (g.wButtons & (kLS | kRS)) == (kLS | kRS);
		if (chord && !g_chordWas && (g_open || !AchievementOverlay::IsVisible()))
		{
			SetOpen(!g_open, "L3+R3");
			if (g_open)
			{
				g_menuPrev = g.wButtons; // the chord is not a press in the menu
				for (bool& b : g_dirPrev) b = true;
			}
		}
		g_chordWas = chord;

		if (g_open)
		{
			MenuPad(g, now);
			g = {};
			return;
		}
		if (g_swallow)
		{
			if (g.wButtons == 0 && g.bLeftTrigger < kRelease && g.bRightTrigger < kRelease) g_swallow = false;
			else { g = {}; return; }
		}
	}

	void BeforeEvent(void* object, UFunction* function, void* params)
	{
		if (function && function == g_deadBegin) OnAliceDeath("Dead state");
		if (function && function == g_deathParticles)
			Log("[haptics] death particles + DeathSoundFX, %.2f s after the death", Now() - g_deathAt.load());
		if (function && function == g_pauseMenuSound && params)
		{
			const std::string snd = ((UAliceGfxMovie_inGameMenu_execPlaySoundWin_Params*)params)->Index.ToString();
			const bool big = snd == "HandMoveBigSound";
			const bool tooth = big || snd == "HandMoveSound" || snd == "SliderSound" || snd == "OptionHighLightSound";
			static int s_logged = 0;
			if (s_logged < 40) { s_logged++; Log("[haptics] pause menu sound %s%s", snd.c_str(), tooth ? (big ? ": big tooth" : ": tooth") : ""); }
			if (tooth) MenuTooth(big);
		}
		if (!g_updateCam || function != g_updateCam || !object) return;
		// If the camera script blends from last frame's value, give it back the unscaled one.
		ACamera* cam = (ACamera*)object;
		if (cam == g_fovCam && cam->CameraCache.POV.FOV == g_fovWritten)
			cam->CameraCache.POV.FOV = g_fovOriginal;
	}

	void AfterEvent(void* object, UFunction* function)
	{
		if (!g_updateCam || function != g_updateCam || !object) return;
		ACamera* cam = (ACamera*)object;
		if (cam->WorldInfo == g_bloomWorldInfo) ScaleF(g_bloomWorld, &cam->CamPostProcessSettings.Bloom_Scale, BloomFactor());
		const float fov = cam->CameraCache.POV.FOV;
		// Title screen and main menus keep the game's view: widened, it shows past the menu set
		// (a white screen at launch, red bars at the sides).
		if (InFrontEnd(cam->WorldInfo, cam->PCOwner))
		{
			g_fovCam = nullptr;
			return;
		}
		// Cutscenes: the controller is in cinematic mode, or a matinee camera holds the view
		const bool cine = g_cfg.cutsceneFov != 0 && ((cam->PCOwner && cam->PCOwner->bCinematicMode) ||
			(cam->ViewTarget.Target && cam->ViewTarget.Target->IsA(ACameraActor::StaticClass())));
		if (cine != g_inCutscene)
		{
			g_inCutscene = cine;
			Log("[fov] %s", cine ? "cutscene: the game's own FOV" : "cutscene over: FOV setting back on");
		}
		if (cine)
		{
			g_fovCam = nullptr;
			return;
		}
		if (g_fovLogs < 40 && fabsf(fov - g_fovLogged) >= 2.0f)
		{
			g_fovLogs++;
			g_fovLogged = fov;
			Log("[fov] game %.1f -> %.1f (setting %+.0f)", fov, ScaledFov(fov), g_cfg.fov);
		}
		g_fovCam = cam;
		g_fovOriginal = fov;
		g_fovWritten = ScaledFov(fov);
		cam->CameraCache.POV.FOV = g_fovWritten;
	}

	// Title screen: the title menu movie (AliceGfxMovie_titlePlayerMenu) plays ~5 s of intro animation before its
	// frame calls TitleOnStartShown, which sets bIsShowingPressStart; InputKey ignores Start until then. Instead of
	// cutting into the timeline (the 05:00 build jumped to that frame, skipping the actions of the frames before it,
	// and the menu glitched), the movie is advanced with extra 1/30 s steps through the game's own GFxMovie.Advance:
	// every frame and its ActionScript runs in order, just sooner. Stops once Press Start is live, after 4 s, or on
	// any doubt (no movie, movie closed, map change).
	// The title menu movie of the current AliceEntry visit (null elsewhere). Checked live before every use: the
	// object must still sit at its slot in GObjects (destroyed objects are cleared from it) with its movie open.
	UAliceGfxMovie_titlePlayerMenu* g_titleMovie = nullptr;
	uint32_t g_titleGen = ~0u;

	bool TitleLive()
	{
		UAliceGfxMovie_titlePlayerMenu* m = g_titleMovie;
		if (!m || g_titleGen != g_worldGen || !g_feIsEntry) return false;
		auto* objs = UObject::GObjObjects();
		const int32_t i = ((UObject*)m)->ObjectInternalInteger;
		if (!objs || i < 0 || i >= (int32_t)objs->size() || objs->at(i) != (UObject*)m) return false;
		return m->pMovie.Dummy != 0;
	}

	void TrackTitle(AWorldInfo* wi, uint32_t gen)
	{
		static double s_lookAt = 0.0;
		if (gen != g_titleGen) { g_titleGen = gen; g_titleMovie = nullptr; }
		if (!wi || !g_feIsEntry) { g_titleMovie = nullptr; return; }
		if (g_titleMovie && TitleLive()) return;
		g_titleMovie = nullptr;
		const double now = Now();
		if (now - s_lookAt < 0.05) return;
		s_lookAt = now;
		for (UAliceGfxMovie_titlePlayerMenu* m : UObject::FindAllOf<UAliceGfxMovie_titlePlayerMenu>())
			if (m->pMovie.Dummy) { g_titleMovie = m; break; }
	}

	// Title screen: the title menu movie plays ~5 s of intro animation before its frame calls TitleOnStartShown,
	// which sets bIsShowingPressStart; InputKey ignores Start until then. The movie is advanced with extra 1/30 s
	// steps through the game's own GFxMovie.Advance: every frame and its ActionScript runs in order, just sooner.
	// Stops once Press Start is live, after 4 s, or when the movie or map goes away.
	void TitleFastForward(uint32_t gen)
	{
		static uint32_t s_gen = ~0u;
		static bool s_done = true, s_started = false;
		static double s_start = 0.0, s_last = 0.0, s_owed = 0.0;
		const double now = Now();
		if (gen != s_gen) { s_gen = gen; s_done = !(g_cfg.titleFast != 0 && g_feIsEntry); s_started = false; s_owed = 0.0; }
		if (s_done) return;
		if (!TitleLive()) { if (s_started) s_done = true; return; }
		UAliceGfxMovie_titlePlayerMenu* t = g_titleMovie;
		if (!s_started) { s_started = true; s_start = now; s_last = now; }
		if (t->bIsShowingPressStart || now - s_start > 4.0) { s_done = true; return; }
		// 7 extra movie seconds per real second (8x in all), in whole 30 fps frames, at most 4 per game frame
		s_owed = std::min(s_owed + std::min(now - s_last, 0.1) * 7.0, 0.2);
		s_last = now;
		for (int i = 0; i < 4 && s_owed >= 1.0 / 30.0 && !t->bIsShowingPressStart; i++)
		{
			t->Advance(1.0f / 30.0f + 0.0005f);
			s_owed -= 1.0 / 30.0;
		}
	}

	// ---- ReDecked wordmark -------------------------------------------------------------------------------------------
	// Win32/ReDecked/wordmark.png: "ReDecked" in the title screen's own font (Arno Pro Bold), white on clear, 512x128,
	// generated at install from the player's AliceFonts.upk (tools/ReDecked/wordmark.py). Tinted when drawn.
	AchievementOverlay::Texture& Wordmark()
	{
		static AchievementOverlay::Texture s_tex;
		static bool s_tried = false;
		if (!s_tried)
		{
			s_tried = true;
			const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // the decoder may have been set up on another thread
			(void)com;
			std::vector<uint8_t> px; int w = 0, h = 0;
			const std::string path = SystemHelper::GetModulePath() + "\\ReDecked\\wordmark.png";
			if (AchievementOverlay::DecodePngToBgra(path.c_str(), 0, px, w, h))
			{
				s_tex.tex = AchievementOverlay::CreateEngineTexture(px, w, h, true, true);
				if (s_tex.tex) { s_tex.w = w; s_tex.h = h; }
			}
		}
		return s_tex;
	}

	// Draws the wordmark with its letters h px tall-ish (the image is h px high), left edge x, top y.
	void DrawWordmark(AO_DrawCtx& d, float x, float y, float h, const FLinearColor& color)
	{
		const auto& t = Wordmark();
		if (!t.tex) return;
		AchievementOverlay::DrawTex(d, t, x, y, h * t.w / t.h, h, color);
	}

	void Tick()
	{
		g_lastTickAt = Now();
		LivePromptsTick(g_lastTickAt);
		if (g_openTrace.load()) ReportOpens();

		if (g_dispW > 0 && g_State.AlicePlayerController)
		{
			static bool s_scaled = false;
			if (!s_scaled)
			{
				s_scaled = true;
				wchar_t cmd[96];
				swprintf(cmd, 96, L"SCALE SET ScreenPercentage %.0f", g_dispPct);
				g_State.AlicePlayerController->ConsoleCommand(FString(cmd), false);
				g_State.AlicePlayerController->ConsoleCommand(FString(L"SCALE SET UpscaleScreenPercentage True"), false);
				Log("[display] %ls", cmd);
			}
		}

		if (const int want = g_physxWanted.exchange(-1); want >= 0 && g_State.AliceEngine)
		{
			UAliceGameEngine* eng = g_State.AliceEngine;
			const int before = eng->PhysXLevel;
			eng->eventExecPhysXLevel(want); // the game's own options handler
			const int after = eng->PhysXLevel;
			if (after != want) eng->PhysXLevel = want; // the script refused (no NVIDIA GPU): set it anyway
			const std::wstring ini = EngineIni();
			wchar_t v[8]; swprintf(v, 8, L"%d", want);
			if (!ini.empty()) WritePrivateProfileStringW(L"Engine.Engine", L"PhysXLevel", v, ini.c_str());
			Log("[physx] PhysXLevel %d -> %d (game handler left %d)", before, want, after);
		}

		{
			static int s_boostsLogged = 0;
			static double s_boostAt = 0.0;
			const int b = g_boosts.load();
			if (b != s_boostsLogged && Now() - s_boostAt > 5.0)
			{
				Log("[movie] %d movie ticks run between render commands so far", b);
				s_boostsLogged = b;
				s_boostAt = Now();
			}
		}

		// Address space (32-bit game): DXVKTextureMemory 0 keeps all managed texture copies mapped
		{
			static double s_memAt = 0.0;
			static unsigned s_memPeak = 0;
			const double t = Now();
			if (t - s_memAt >= 30.0)
			{
				s_memAt = t;
				MEMORYSTATUSEX ms{ sizeof(ms) };
				if (GlobalMemoryStatusEx(&ms))
				{
					const unsigned used = (unsigned)((ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20);
					const unsigned total = (unsigned)(ms.ullTotalVirtual >> 20);
					if (used > s_memPeak + 64 || used + 512 > total)
					{
						s_memPeak = std::max(s_memPeak, used);
						LogF("[mem] address space %u of %u MB in use%s", used, total, used + 512 > total ? " (LOW: set DXVKTextureMemory = 1024)" : "");
					}
				}
			}
		}

		AAlicePlayerController* pc = g_State.AlicePlayerController;
		AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
		BloomTick(pc, wi);

		{
			static bool s_hysteria = false;
			static AAlicePawn* s_hysteriaPawn = nullptr;
			AAlicePawn* pawn = pc ? pc->MyAlicePawn : nullptr;
			const bool on = pawn && pawn->bInHysteriaMode;
			static bool s_alive = true;
			const bool alive = !pawn || pawn->Health > 0;
			if (pawn && s_alive && !alive) OnAliceDeath("health 0"); // ReallyDead() filters loads
			s_alive = alive;
			if (pawn != s_hysteriaPawn) { s_hysteriaPawn = pawn; s_hysteria = on; } // a new pawn: no boom for its state
			else if (on != s_hysteria)
			{
				s_hysteria = on;
				Log("[haptics] Hysteria %s%s (level %d)", on ? "starts" : "ends", on && g_cfg.hysteriaBoom != 0 ? ": boom" : "", (int)g_cfg.hysteriaBoom);
				if (on && g_cfg.hysteriaBoom != 0) std::thread(HysteriaBoom, (int)g_cfg.hysteriaBoom).detach();
			}
		}
		const uint32_t gen = WorldGen(wi);
		TrackTitle(wi, gen);
		SetTitleMark(TitleLive() && g_titleMovie->bIsShowingPressStart); // Press Start screen only, not the menus
		SetTitlePlate((float)g_cfg.plateX / 100.0f, (float)g_cfg.plateY / 100.0f, (float)g_cfg.plateW / 100.0f);
		TitleFastForward(gen);
		if (wi != g_ffWorld || gen != g_ffGen)
		{
			if (g_ffOn) Log("[ff] new map: fast-forward off");
			g_ffOn = false; // the old world is gone; the new one starts at its own speed
			g_ffWorld = wi;
			g_ffGen = gen;
		}
		if (!wi) return;

		const double now = Now(), down = g_bDownSince.load();
		const bool held = down > 0 && now - down >= kFFHold;
		const bool want = g_cfg.ff != 0 && held && now - g_padSeenAt.load() < 0.3 &&
			!g_open && !InFrontEnd(wi, pc);

		// Diagnostics: B presses, what blocks a hold, and how fast the game clock really runs
		static double s_lastDown = 0.0, s_blockLogged = 0.0, s_rateAt = 0.0;
		static float s_rateGame = 0.0f;
		if (down > 0 && s_lastDown == 0.0) s_lastDown = down;
		if (down == 0.0 && s_lastDown > 0)
		{
			Log("[ff] B released after %.2f s", now - s_lastDown);
			s_lastDown = 0.0;
		}
		if (held && !want && s_blockLogged != down)
		{
			s_blockLogged = down;
			Log("[ff] B held but blocked: setting %d, pad seen %.2f s ago, menu %d, front end %d (bInMainMenu %d, pawn %d)",
				(int)g_cfg.ff, now - g_padSeenAt.load(), (int)g_open, (int)InFrontEnd(wi, pc),
				pc ? (int)pc->bInMainMenu : -1, pc && pc->Pawn ? 1 : 0);
		}
		if (g_ffOn || want)
		{
			if (s_rateAt == 0.0) { s_rateAt = now; s_rateGame = wi->TimeSeconds; }
			else if (now - s_rateAt >= 0.5)
			{
				Log("[ff] game clock %.2fx real (TimeDilation %.2f, DeltaSeconds %.4f)",
					(wi->TimeSeconds - s_rateGame) / (now - s_rateAt), wi->TimeDilation, wi->DeltaSeconds);
				s_rateAt = now; s_rateGame = wi->TimeSeconds;
			}
		}
		else s_rateAt = 0.0;

		// The speed lever is GameInfo->DebugGameSpeed, not WorldInfo->TimeDilation: Alice's UWorld::Tick (exe+39A0C0
		// in the Current build) starts every frame with Game->SetGameSpeedEx(DebugGameSpeed * effect slow motion *
		// Matinee slomo), which overwrites TimeDilation before DeltaSeconds is scaled by it (exe+39A463). So a write
		// to TimeDilation never reached the clock (the 12:58 log: TimeDilation 1.00, clock 1.00x while B was held),
		// while DebugGameSpeed is multiplied in by the game itself, with its own slow motion still on top.
		AGameInfo* game = wi->Game;
		if (g_ffOn && game != g_ffGame) g_ffOn = false; // a new GameInfo starts at its own speed
		if (want && game)
		{
			if (!g_ffOn)
			{
				g_ffGame = game;
				g_ffBase = game->DebugGameSpeed > 0.0f ? game->DebugGameSpeed : 1.0f;
				g_ffOn = true;
				Log("[ff] B held %.1f s: game clock x%.0f (DebugGameSpeed %.2f, TimeDilation %.2f)",
					now - down, g_cfg.ffSpeed, game->DebugGameSpeed, wi->TimeDilation);
			}
			else if (game->DebugGameSpeed != g_ffWritten)
				g_ffBase = game->DebugGameSpeed; // something else changed it meanwhile: keep that, times ours
			g_ffWritten = g_ffBase * (float)g_cfg.ffSpeed;
			game->DebugGameSpeed = g_ffWritten;
		}
		else if (g_ffOn)
		{
			if (game && game == g_ffGame && game->DebugGameSpeed == g_ffWritten) game->DebugGameSpeed = g_ffBase;
			g_ffOn = false;
			Log("[ff] released: normal speed (DebugGameSpeed %.2f)", game ? game->DebugGameSpeed : 0.0f);
		}
	}

	void OnPostRender(UCanvas* canvas)
	{
		g_lastPostRender = Now();
		if (!canvas || canvas->SizeX <= 0 || canvas->SizeY <= 0) return;
		InstallWndProc();
		if (g_open) DrawMenu(canvas);
		else if (g_ffOn) DrawFFBadge(canvas);
	}
}
