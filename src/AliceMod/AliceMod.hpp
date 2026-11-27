#pragma once

// AliceMod: features from the Xbox 360 port, added to MadnessPatch.
//   - Field of view slider
//   - Achievement unlock chime + vibration pattern
//   - Menu ratchet ticks and a Hysteria boom (vibration)
//   - The PC Settings overlay (L3+R3 or F1)
// Settings live in MadnessPatch.ini under [AliceMod]; the log is AliceMod.log next to the DLL.
// Include after Common.hpp.

namespace AliceMod
{
	void Apply();                                    // from Init()
	void Resolve();                                  // with ResolveProcessEventFunctions()

	// Controller: called with the pad state the game is about to get; rewrites it in place.
	void FilterPad(XINPUT_STATE* state, bool connected);
	// True while the unlock pattern plays: the game's own rumble writes are dropped.
	bool BlockGameRumble();
	// MatchDisplay: the screen's mode for the game viewport (ResolutionHook's UpdateViewportRHI)
	bool DisplayOverride(int& w, int& h);

	void OnUnlock(int achvId);                       // a new achievement toast was pushed

	// ProcessEvent hook: camera FOV and drawing.
	void BeforeEvent(void* object, UFunction* function, void* params);
	void AfterEvent(void* object, UFunction* function);
	void OnPostRender(UCanvas* canvas);
	bool IsMenuOpen();

	// Startup intro movies (EA, Spicy Horse, Unreal): a fresh press of Start/A (or Enter/Space/Esc) skips the one on
	// screen, one movie per press. Called from IntroSkip.cpp's PlayMovie and SkipMovie hooks.
	void OnIntroMovie(const wchar_t* name, bool autoSkipped, void* movie);
	void OnIntrosDone();
	void OnSkipCheck();
	bool TakeIntroSkip();

	// Engine main loop (game thread), once per frame: hold-B fast-forward.
	void Tick();
	// A line in AliceMod.log.
	void LogF(const char* fmt, ...);

	// SteamToast.cpp: Steam's own achievement toast via the Steam UI's DevTools port (false: draw ours)
	namespace SteamToast
	{
		bool Show(const std::string& achId, const std::wstring& name, const std::wstring& desc, const std::wstring& iconPath);
	}

	// Stutter probe (StutterProbe.cpp): heartbeats; a watchdog logs what the threads do while one stalls.
	namespace Probe
	{
		void Start();
		void GameFrame();   // engine tick
		void RenderFrame(); // after Present
		void MovieFrame();  // a Bink frame drawn
		bool Presented();   // the first Present has happened
	}
}
