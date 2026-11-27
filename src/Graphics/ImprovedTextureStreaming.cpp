#include "Common.hpp"
#include "Features.hpp"
#include <atomic>

safetyhook::InlineHook GetWantedMips;
static SafetyHookInline ShouldMipLevelsBeForcedResident{};

// ForceHighResTextures keeps every mip of every texture resident. The game is 32-bit (4 GB address space under
// WoW64), and with DXVK keeping its own copies of managed textures, a map that loads a lot of art at once (the
// stretch before the Vale of Tears) can exhaust it: UE3's appError "Ran out of virtual memory". A watcher thread
// samples free address space; while it is low, textures fall back to normal streaming so unused mips can go, and
// full resolution comes back once there is room again. It runs on its own thread because blocking level loads
// (DisableBackgroundLevelStreaming) allocate textures while the game thread is busy.
static std::atomic<bool> g_forceResident{ true };
static constexpr unsigned long long kLowMB = 900;   // free address space that releases forced mips
static constexpr unsigned long long kBackMB = 1400;// free address space that restores them

static unsigned long long FreeAddressSpaceMB()
{
	MEMORYSTATUSEX ms{ sizeof(ms) };
	return GlobalMemoryStatusEx(&ms) ? (ms.ullAvailVirtual >> 20) : ~0ull;
}

static DWORD WINAPI AddressSpaceWatch(LPVOID)
{
	for (;;)
	{
		const unsigned long long freeMB = FreeAddressSpaceMB();
		if (g_forceResident.load(std::memory_order_relaxed))
		{
			if (freeMB < kLowMB) g_forceResident.store(false, std::memory_order_relaxed);
		}
		else if (freeMB > kBackMB)
		{
			g_forceResident.store(true, std::memory_order_relaxed);
		}
		Sleep(100);
	}
}

static bool __fastcall ShouldMipLevelsBeForcedResident_Hook(int thisp, int)
{
	if (g_forceResident.load(std::memory_order_relaxed)) return true;
	return ShouldMipLevelsBeForcedResident.unsafe_thiscall<bool>(thisp);
}

static int __stdcall GetWantedMips_Hook(int a1, int a2, int a3, int a4)
{
	// Skip the timer
	return a4;
}

void ApplyImprovedTextureStreaming()
{
	if (ForceHighResTextures)
	{
		ShouldMipLevelsBeForcedResident = HookHelper::CreateHook((void*)GetAddress(Addr::ShouldMipLevelsBeForcedResident), &ShouldMipLevelsBeForcedResident_Hook);
		if (HANDLE t = CreateThread(nullptr, 0, &AddressSpaceWatch, nullptr, 0, nullptr)) CloseHandle(t);
	}
	else if (ImprovedTextureStreaming)
	{
		// This is never called when 'ShouldMipLevelsBeForcedResident' is forced to true
		GetWantedMips = HookHelper::CreateHook((void*)GetAddress(Addr::GetWantedMips), &GetWantedMips_Hook);
	}
}
