// AliceMod: features from our Xbox 360 port, brought to the PC version as a MadnessPatch module.
// The logic, constants and look follow the port (alice_fov.cpp, alice_unlock_fx.cpp, the alice_aim_controls block of
// alice_movie_skip.cpp and alice_pc_menu.cpp). Here they sit on MadnessPatch's own hook points: its XInputGetState /
// XInputSetState path (SDL), its achievement toast, its ProcessEvent hook (camera update, viewport PostRender) and its
// Canvas drawing helpers (AchievementOverlay), so the menu is drawn by the game like MadnessPatch's achievement list.
#include "Common.hpp"
#include "Features.hpp"
#include "AliceMod.hpp"

#include <chrono>
#include <cstdarg>
#include <mutex>
#include <thread>
#include <unordered_map>

#pragma comment(lib, "winmm.lib")

extern safetyhook::InlineHook XInputGetStateHook; // SDLControllerInput.cpp: the real XInputGetState

namespace AliceMod
{
	namespace
	{
		using AO_DrawCtx = AchievementOverlay::DrawCtx;
		using AchievementOverlay::Srgb;

		// ---- Settings ([AliceMod] in MadnessPatch.ini) -----------------------------------------------------------

		struct Settings
		{
			double fov = 0.0;          // degrees added to the 70-degree play view, -20..40
			double aim = 0.0;          // 0 Original, 1 Half-pull Full-pull, 2 Swap, 3 Trigger mode, 4 Hold R3
			double lockTime = 0.5;     // s, 0.2..1.5
			double lockWindow = 0.25;  // s, 0.1..2.0
			double sound = 1.0;        // unlock chime
			double vibration = 1.0;    // unlock vibration
			double introSkip = 1.0;    // a press skips the intro movie on screen (read by IntroSkip.cpp at start)
			double ff = 1.0;           // hold B for 2 s to run the game faster
			double ffSpeed = 8.0;      // x, 2..8
			double probe = 1.0;        // stutter probe (StutterProbe.cpp), read at start
			double toastStyle = 0.0;   // AchievementOverlay::g_toastStyle
			double toastCorner = 0.0;  // AchievementOverlay::g_toastCorner
			double bloom = 100.0;      // % of the game's own bloom, 0..100
			double cutsceneFov = 1.0;  // cutscenes keep the game's own FOV
			double dxvkTexMem = 1024.0; // MB for DXVK's d3d9.textureMemory (DXVK default 100), -1 = leave DXVK's default
			double noAmp = 1.0;        // keep Scaleform's AMP profiler server from starting (DisableScaleformAMP)
		} g_cfg;

		struct Key { const char* name; double* value; double lo, hi; };
		const Key kKeys[] = {
			{ "FieldOfView", &g_cfg.fov, -20, 40 },
			{ "AimControls", &g_cfg.aim, 0, 4 },
			{ "AimLockTime", &g_cfg.lockTime, 0.2, 1.5 },
			{ "LockWindow", &g_cfg.lockWindow, 0.1, 2.0 },
			{ "UnlockSound", &g_cfg.sound, 0, 1 },
			{ "UnlockVibration", &g_cfg.vibration, 0, 1 },
			{ "PressToSkipIntros", &g_cfg.introSkip, 0, 1 },
			{ "HoldBFastForward", &g_cfg.ff, 0, 1 },
			{ "FastForwardSpeed", &g_cfg.ffSpeed, 2, 8 },
			{ "LogStutters", &g_cfg.probe, 0, 1 },
			{ "AchievementStyle", &g_cfg.toastStyle, 0, 5 },
			{ "AchievementPosition", &g_cfg.toastCorner, 0, 6 },
			{ "Bloom", &g_cfg.bloom, 0, 100 },
			{ "GameFOVInCutscenes", &g_cfg.cutsceneFov, 0, 1 },
			{ "DXVKTextureMemory", &g_cfg.dxvkTexMem, -1, 3072 },
			{ "DisableScaleformAMP", &g_cfg.noAmp, 0, 1 },
		};

		// DXVK pages managed texture memory in and out of 32-bit games' address space (d3d9.textureMemory, 100 MB by
		// default) with MapViewOfFile/UnmapViewOfFile on the render thread. While the engine streams in textures that
		// churn freezes the render thread, and the Bink movies are drawn there: the EA logo froze 795 ms on it, and it
		// shows in the first level load. The exe is large-address-aware (4 GB under WoW64), so the budget is raised
		// to 1 GB before d3d9 creates its device: textures map once and stay mapped. (An explicit budget, not 0, whose
		// meaning is not pinned down across DXVK versions.) DXVK reads DXVK_CONFIG when Direct3DCreate9 runs.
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

		void ConfigureDXVK()
		{
			if (g_cfg.dxvkTexMem < 0) { LogF("[dxvk] d3d9.textureMemory left at DXVK's default"); return; }
			char opt[64];
			snprintf(opt, sizeof(opt), "d3d9.textureMemory = %d", (int)g_cfg.dxvkTexMem);
			char cur[1024] = "";
			const DWORD n = GetEnvironmentVariableA("DXVK_CONFIG", cur, sizeof(cur));
			std::string v = (n > 0 && n < sizeof(cur)) ? std::string(cur) + "; " + opt : std::string(opt);
			SetEnvironmentVariableA("DXVK_CONFIG", v.c_str());
			LogF("[dxvk] DXVK_CONFIG=\"%s\"%s", v.c_str(), GetModuleHandleW(L"d3d9.dll") ? " (d3d9.dll already loaded, applies at device creation)" : "");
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
			if (wi != g_bloomWorldInfo)
			{
				g_bloomWorld.clear(); // the old map's objects are gone
				g_bloomWorldInfo = wi;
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

		// The front end: the AliceEntry map (title screen and main menus) or a controller in its main menu.
		AWorldInfo* g_feWorld = nullptr;
		bool g_feIsEntry = false;
		bool g_inCutscene = false;
		bool InFrontEnd(AWorldInfo* wi, APlayerController* pc)
		{
			if (pc && ((AAlicePlayerController*)pc)->bInMainMenu) return true;
			if (!wi) return false;
			if (wi != g_feWorld)
			{
				g_feWorld = wi;
				UObject* o = (UObject*)wi;
				while (o->Outer) o = o->Outer;
				const std::string map = o->GetName();
				g_feIsEntry = map.rfind("AliceEntry", 0) == 0;
				LogF("[alice] map %s%s", map.c_str(), g_feIsEntry ? " (front end: the game's own FOV)" : "");
			}
			return g_feIsEntry;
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
			static const Cue cues[6] = {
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
			};
			return cues[std::clamp(style, 0, 5)];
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
			static std::vector<uint8_t> wavs[6];
			std::lock_guard<std::mutex> lock(g_wavMutex);
			std::vector<uint8_t>& w = wavs[std::clamp(style, 0, 5)];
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

		void PlayFeedback(const char* why)
		{
			const int style = std::clamp((int)g_cfg.toastStyle, 0, 5);
			const bool sound = g_cfg.sound != 0, vibe = g_cfg.vibration != 0;
			const std::wstring file = sound ? DropInWav(style) : L"";
			Log("[unlock] %s: %ls sound %s%s, vibration %s (%s)", why, CueFor(style).key, sound ? "on" : "off",
				file.empty() ? "" : " (recording)", vibe ? "on" : "off", ControllerHelper::s_pGamepad ? "SDL pad" : "XInput");
			if (sound)
			{
				if (!file.empty())
					PlaySoundW(file.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
				else
					PlaySoundW(reinterpret_cast<LPCWSTR>(CueWav(style).data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
			}
			if (vibe)
			{
				std::vector<double> notes;
				const Cue& c = CueFor(style);
				for (const Voice& v : c.voices) if (v.amp >= 0.5) notes.push_back(v.at);
				std::thread(VibrationPattern, notes).detach();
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

		// ---- Aim controls (alice_aim_controls) ----------------------------------------------------------------------

		constexpr WORD kRS = XINPUT_GAMEPAD_RIGHT_THUMB, kLS = XINPUT_GAMEPAD_LEFT_THUMB;
		constexpr int kPress = 40, kRelease = 20, kFull = 235;
		constexpr double kDecide = 0.060, kTap = 0.060;

		enum class Pull { Idle, Deciding, Half, Full };

		struct Aim
		{
			bool aiming = false, lockOn = false, rsWas = false;
			bool tapActive = false, quitActive = false;
			double tapUntil = 0, quit0Until = 0, quit1Until = 0;
			Pull pull = Pull::Idle;
			double pullSince = 0, windowUntil = 0;
			bool aimLocked = false, windowOpen = false;
			int peak = 0;
			bool ltAims = false, m3Down = false;
		} g_aim;

		void AimFilter(XINPUT_GAMEPAD& g, double now)
		{
			Aim& a = g_aim;
			const int mode = (int)g_cfg.aim;
			const int lt = g.bLeftTrigger;
			const WORD held = g.wButtons;
			const bool rsDown = (held & (kRS | kLS)) == kRS; // not L3+R3 (the menu chord)
			const bool rsPress = rsDown && !a.rsWas;
			a.rsWas = rsDown;
			auto logPull = [&](const char* what) { Log("[trigger] %s (LT %d, peak %d)", what, lt, a.peak); };

			if (mode == 2 && rsPress)
			{
				a.lockOn = !a.lockOn;
				Log("[trigger] RS click: lock-on %s", a.lockOn ? "on" : "off");
			}
			if (mode != 2) a.lockOn = false;
			if (mode == 3 && rsPress)
			{
				a.ltAims = !a.ltAims;
				Log("[trigger] trigger mode: LT now %s (LT %d)", a.ltAims ? "Pepper Grinder" : "targeting", lt);
			}
			if (mode != 3) a.ltAims = false;

			if (mode == 1)
			{
				const double lockTime = std::clamp(g_cfg.lockTime, 0.1, 3.0);
				const double window = std::clamp(g_cfg.lockWindow, 0.05, 2.0);
				if (a.pull != Pull::Idle) a.peak = std::max(a.peak, lt);
				switch (a.pull)
				{
				case Pull::Idle:
					if (a.windowOpen && now >= a.windowUntil)
					{
						a.windowOpen = false;
						logPull("lock window closed, lock reset");
					}
					if (lt >= kPress)
					{
						a.peak = lt;
						a.pullSince = now;
						if (a.windowOpen)
						{
							a.windowOpen = false;
							a.pull = Pull::Half;
							a.aimLocked = true;
							logPull("Pepper Grinder, locked (lock window)");
						}
						else a.pull = Pull::Deciding;
					}
					break;
				case Pull::Deciding:
					if (lt >= kFull) { a.pull = Pull::Full; logPull("targeting (full pull from rest)"); }
					else if (lt < kRelease) { a.pull = Pull::Idle; logPull("tap, too short to aim"); }
					else if (now - a.pullSince >= kDecide)
					{
						a.pull = Pull::Half;
						a.aimLocked = false;
						a.pullSince = now;
						logPull("Pepper Grinder");
					}
					break;
				case Pull::Half:
					if (lt < kRelease)
					{
						a.pull = Pull::Idle;
						if (a.aimLocked)
						{
							a.windowOpen = true;
							a.windowUntil = now + window;
							logPull("Pepper Grinder off; lock window open");
						}
						else logPull("Pepper Grinder off");
					}
					else if (!a.aimLocked && now - a.pullSince >= lockTime)
					{
						a.aimLocked = true;
						logPull("Pepper Grinder locked (a full pull stays aiming)");
					}
					else if (!a.aimLocked && lt >= kFull)
					{
						a.pull = Pull::Full;
						logPull("targeting (full pull before the lock)");
					}
					break;
				case Pull::Full:
					if (lt < kRelease) { a.pull = Pull::Idle; logPull("targeting off"); }
					break;
				}
			}
			else
			{
				a.pull = Pull::Idle;
				a.windowOpen = a.aimLocked = false;
			}

			a.m3Down = lt >= kPress ? true : lt < kRelease ? false : a.m3Down;
			// Hold R3: aim while the right stick is held in (L3 alongside it doesn't count as letting go)
			const bool r3Held = (held & kRS) != 0;
			const bool enter = mode == 1 ? a.pull == Pull::Half : mode == 2 ? lt >= 64
				: mode == 3 ? a.ltAims && a.m3Down : mode == 4 && r3Held;
			const bool leave = mode == 1 ? a.pull != Pull::Half : mode == 2 ? lt < 32 : !enter;

			if (a.tapActive || a.quitActive)
			{
				if (a.tapActive && now >= a.tapUntil) a.tapActive = false;
				if (a.quitActive && now >= a.quit1Until) a.quitActive = false;
			}
			else if (!a.aiming && enter && !MoviePlaying())
			{
				a.aiming = true;
				a.tapActive = true;
				a.tapUntil = now + kTap;
				Log("[trigger] aim controls %d: aim (RS click in)", mode);
			}
			else if (a.aiming && (leave || mode == 0))
			{
				a.aiming = false;
				if (mode != 2)
				{
					a.tapActive = true; // EnterFPSByRS toggles: a second click leaves aim
					a.tapUntil = now + kTap;
				}
				else
				{
					a.quitActive = true; // LT off then on: a fresh press fires QuitFPS
					a.quit0Until = now + kTap;
					a.quit1Until = now + 2 * kTap;
				}
				Log("[trigger] aim controls %d: aim off (%s)", mode, mode == 4 ? "R3 let go, RS click out" : mode != 2 ? "RS click out" : "LT re-press");
			}

			// The buttons the game gets: the real RS click hidden in Swap and Trigger mode, our taps added.
			WORD out = held;
			if (mode == 2 || mode == 3 || mode == 4) out &= ~kRS;
			if (a.tapActive) out |= kRS;
			g.wButtons = out;

			const bool m1Hidden = a.pull == Pull::Deciding || a.pull == Pull::Half;
			int ltOut = a.quitActive ? (now < a.quit0Until ? 0 : 255)
				: a.lockOn ? 255
				: mode == 2 ? 0
				: mode == 1 && m1Hidden ? 0
				: mode == 3 && a.ltAims ? 0
				: lt;
			g.bLeftTrigger = (BYTE)ltOut;
		}


		// ---- Intro movies: one press skips one movie --------------------------------------------------------------

		constexpr double kIntroMinShow = 0.20;   // s a movie stays on screen before a press counts
		constexpr WORD kSkipButtons = XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A;

		std::atomic<bool> g_introActive{ false }, g_introSkipWanted{ false }, g_introSkipUsed{ false };
		std::atomic<double> g_introStart{ 0.0 };
		std::atomic<int> g_introSeq{ 0 }, g_skipChecks{ 0 };
		std::atomic<WORD> g_gameHeld{ 0 };       // the pad as the game last read it (FilterPad)
		std::atomic<double> g_gameHeldAt{ 0.0 };
		wchar_t g_introName[64] = L"";

		bool OurWindowFocused()
		{
			DWORD pid = 0;
			HWND fg = GetForegroundWindow();
			if (fg) GetWindowThreadProcessId(fg, &pid);
			return pid == GetCurrentProcessId();
		}

		WORD IntroHeld()
		{
			WORD held = 0;
			XINPUT_STATE st{};
			DWORD r = ERROR_DEVICE_NOT_CONNECTED;
			if (UseSDLControllerInput && XInputGetStateHook) r = XInputGetStateHook.stdcall<DWORD>(0, &st);
			else if (g_xinputGet) r = g_xinputGet.stdcall<DWORD>(0, &st);
			if (r == ERROR_SUCCESS) held |= st.Gamepad.wButtons & kSkipButtons;
			if (Now() - g_gameHeldAt.load() < 0.1) held |= g_gameHeld.load() & kSkipButtons;
			if (OurWindowFocused() && ((GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_SPACE) | GetAsyncKeyState(VK_ESCAPE)) & 0x8000))
				held |= 0x8000; // keyboard, as a button bit no pad uses here
			return held;
		}

		// Polls on its own thread: the game may not read the pad while it loads behind the startup movies.
		void IntroWatch()
		{
			WORD prev = IntroHeld(); // a button already held is not a press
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
					g_introSkipUsed = true;
					g_introSkipWanted = true;
					Log("[intro] skip %ls (%s, after %.2f s)", g_introName, (pressed & 0x8000) ? "keyboard" : "pad",
						Now() - g_introStart.load());
				}
				Sleep(10);
			}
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
				{ Kind::Slider, L"Bloom", &g_cfg.bloom,
				  L"How strong the glow around bright lights is. 100% is the game's own look; 0 turns it off.",
				  0, 100, 5, L"%.0f%%" },
				{ Kind::Header, L"Controls" },
				{ Kind::Choice, L"Aim controls", &g_cfg.aim,
				  L"Original: the game's own. Half-pull Full-pull: pull LT partway to aim the Pepper Grinder; pull it all the way "
				  L"in one go to target; once you have aimed for the lock time, a full pull keeps aiming. Swap: hold LT to aim, "
				  L"let go to stop; click the right stick to lock on, click again to let go. Trigger mode: click the right stick "
				  L"to switch LT between targeting and the Pepper Grinder. Hold R3: aim the Pepper Grinder only while you hold the "
				  L"right stick in; let go to stop.",
				  0, 4, 1, L"", { L"Original", L"Half-pull Full-pull", L"Swap", L"Trigger mode", L"Hold R3" } },
				{ Kind::Slider, L"Aim lock time", &g_cfg.lockTime,
				  L"Half-pull Full-pull: how long you aim the Pepper Grinder before a full pull keeps aiming instead of "
				  L"switching to targeting.", 0.2, 1.5, 0.05, L"%.2f s" },
				{ Kind::Slider, L"Lock window", &g_cfg.lockWindow,
				  L"Half-pull Full-pull: after you let go of a locked aim, a new pull within this time aims again, still locked, "
				  L"at any depth.", 0.1, 2.0, 0.05, L"%.2f s" },
				{ Kind::Header, L"Achievements" },
				{ Kind::Action, L"Open achievements list", nullptr,
				  L"Shows every achievement and your progress (also HOME, or L3 + D-pad up). Press B to close it." },
				{ Kind::Choice, L"Popup style", &g_cfg.toastStyle,
				  L"How the unlock popup looks; each style plays its own sound. Vibration works with every style.",
				  0, 5, 1, L"", { L"Alice", L"Xbox 360", L"Xbox One / Series X", L"PS3", L"PS4", L"PS5" } },
				{ Kind::Choice, L"Popup position", &g_cfg.toastCorner,
				  L"Where the unlock popup appears. Style default puts it where that console shows it.",
				  0, 6, 1, L"", { L"Style default", L"Top left", L"Top centre", L"Top right", L"Bottom left", L"Bottom centre",
				  L"Bottom right" } },
				{ Kind::Toggle, L"Unlock sound", &g_cfg.sound, L"The chosen style's unlock sound. A recording placed in Achievements\\sounds (alice, x360, xone, ps3, ps4, ps5 .wav) plays instead of the built-in one." },
				{ Kind::Toggle, L"Unlock vibration", &g_cfg.vibration,
				  L"A short controller pulse, timed to the unlock sound, with every popup style." },
				{ Kind::Action, L"Test unlock popup", nullptr,
				  L"Shows a sample popup in the chosen style and place, with the chime and vibration (whichever are on), "
				  L"without unlocking anything." },
				{ Kind::Header, L"Speed" },
				{ Kind::Toggle, L"Hold B to fast-forward", &g_cfg.ff,
				  L"Hold B for 2 seconds to speed up any scene, including talks with no skip prompt; let go to return to "
				  L"normal. Runs at the fast-forward speed below." },
				{ Kind::Slider, L"Fast-forward speed", &g_cfg.ffSpeed,
				  L"How many times faster the game runs while you hold B.", 2, 8, 1, L"%.0fx" },
				{ Kind::Header, L"Startup" },
				{ Kind::Toggle, L"Skip intros with a press", &g_cfg.introSkip,
				  L"Each press of Start or A skips the logo movie on screen: one movie per press, so spamming shows each "
				  L"one for a split second. Takes effect the next time the game starts." },
				{ Kind::Header, L"Diagnostics" },
				{ Kind::Toggle, L"Log stutters", &g_cfg.probe,
				  L"Writes what the game was doing during each hitch or frozen loading screen to AliceMod.log. "
				  L"Takes effect the next time the game starts." },
			};
			return items;
		}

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
				if (wcscmp(item.label, L"Open achievements list") == 0)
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
			case Kind::Slider: swprintf(buf, 64, item.fmt, *item.value); break;
			case Kind::Choice: return item.choices[std::clamp((int)*item.value, 0, (int)item.choices.size() - 1)];
			case Kind::Toggle: return *item.value != 0 ? L"On" : L"Off";
			case Kind::Action: return L"Play";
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
			const float tw = TextW(d, title, titlePx), ty = y0 + 30 * s;
			Text(d, title, (W - tw) * 0.5f, ty, titlePx, cBlood);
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
			Ornament(d, x0 + 120 * s, x1 - 120 * s, listBottom + 14 * s, s, inkSoft);
			{
				static AchievementOverlay::WrappedText wrap;
				AchievementOverlay::WrapText(d, items[g_sel].help, right - left, smallPx / g_unitH, wrap);
				float hy = listBottom + 28 * s;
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
		g_log = _fsopen((SystemHelper::GetModulePath() + "\\AliceMod.log").c_str(), "w", _SH_DENYWR);
		LoadSettings();
		ConfigureDXVK();
		DisableAmp();
		AchievementOverlay::g_onToast = &OnUnlock;
		Log("[alice] AliceMod loaded: FOV %+.0f, aim controls %d, lock time %.2f s, lock window %.2f s, unlock sound %d, "
			"unlock vibration %d, SDL input %d", g_cfg.fov, (int)g_cfg.aim, g_cfg.lockTime, g_cfg.lockWindow, (int)g_cfg.sound,
			(int)g_cfg.vibration, (int)UseSDLControllerInput);
		if (!UseSDLControllerInput)
		{
			g_xinputGet = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputGetState", &XInputGetState_Own);
			g_xinputSet = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputSetState", &XInputSetState_Own);
		}
		std::thread([] { for (int i = 0; i < 6; i++) CueWav(i); }).detach(); // synthesise the sounds ahead of the first unlock
		if (g_cfg.probe != 0) Probe::Start();
		BlackUntilFirstFrame();
	}

	void Resolve()
	{
		g_updateCam = UFunction::FindFunction("Function AliceGame.AlicePlayerCamera.UpdateCamera");
		Log("[alice] camera update %s", g_updateCam ? "found" : "NOT found (no FOV change)");
	}

	bool IsMenuOpen() { return g_open; }

	void OnIntroMovie(const wchar_t* name, bool autoSkipped)
	{
		if (g_introActive && g_skipChecks.load())
			Log("[intro] %ls: skip check ran %d times", g_introName, g_skipChecks.load());
		g_skipChecks = 0;
		wcsncpy_s(g_introName, name, _TRUNCATE);
		g_introSkipWanted = false;
		g_introSkipUsed = autoSkipped; // MadnessPatch's auto skip already takes this one
		g_introStart = Now();
		g_introSeq++;
		Log("[intro] %ls starts%s", name, autoSkipped ? " (auto skipped by MadnessPatch)" : "");
		if (g_cfg.introSkip != 0 && !g_introActive.exchange(true))
			std::thread(IntroWatch).detach();
	}

	void OnIntrosDone()
	{
		if (g_skipChecks.load()) Log("[intro] %ls: skip check ran %d times", g_introName, g_skipChecks.load());
		if (g_introActive.exchange(false)) Log("[intro] intros done (loading movie)");
		g_introSkipWanted = false;
	}

	void OnSkipCheck() { g_skipChecks++; }

	bool TakeIntroSkip() { return g_introSkipWanted.exchange(false); }


	bool BlockGameRumble() { return Now() < g_rumbleUntil.load(); }

	void OnUnlock(int achvId)
	{
		char why[32];
		snprintf(why, sizeof(why), "achievement %d", achvId);
		PlayFeedback(why);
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
		AimFilter(g, now);
	}

	void BeforeEvent(void* object, UFunction* function)
	{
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

	void Tick()
	{
		Probe::GameFrame();

		AAlicePlayerController* pc = g_State.AlicePlayerController;
		AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
		BloomTick(pc, wi);
		if (wi != g_ffWorld)
		{
			if (g_ffOn) Log("[ff] new map: fast-forward off");
			g_ffOn = false; // the old world is gone; the new one starts at its own speed
			g_ffWorld = wi;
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
			Log("[ff] B held but blocked: setting %d, pad seen %.2f s ago, menu %d, front end %d",
				(int)g_cfg.ff, now - g_padSeenAt.load(), (int)g_open, (int)InFrontEnd(wi, pc));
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
