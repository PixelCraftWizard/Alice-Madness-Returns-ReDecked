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
// Total free space alone was not enough (2026-11-27: it still crashed at Chapter1_W1_VoT_09, a memcpy from a null
// texture lock): a 32-bit address space fragments, so a big texture can fail with hundreds of MB free in small holes,
// and releasing mips only late makes the game reallocate textures exactly when there is no room left to copy them.
// So the watcher also tracks the largest free block and releases much earlier.
static std::atomic<bool> g_forceResident{ true };
static constexpr unsigned long long kLowMB = 1200;      // free address space that releases forced mips
static constexpr unsigned long long kLowBlockMB = 256;  // ...or largest free block below this
static constexpr unsigned long long kBackMB = 1700;     // free address space that restores them
static constexpr unsigned long long kBackBlockMB = 512; // ...and largest free block above this

static void FreeAddressSpaceMB(unsigned long long& totalMB, unsigned long long& largestMB)
{
	unsigned long long total = 0, largest = 0;
	MEMORY_BASIC_INFORMATION mbi;
	for (uintptr_t a = 0x10000; VirtualQuery((LPCVOID)a, &mbi, sizeof(mbi)) == sizeof(mbi);)
	{
		const uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
		if (mbi.State == MEM_FREE)
		{
			total += mbi.RegionSize;
			if (mbi.RegionSize > largest) largest = mbi.RegionSize;
		}
		if (next <= a) break;
		a = next;
	}
	totalMB = total >> 20;
	largestMB = largest >> 20;
}

// Second layer: emergency reserve. Two contiguous 128 MB blocks of address space are reserved (not committed, so no
// RAM) at startup while the space is still unfragmented. When room runs low they are handed back one at a time, so the
// allocation in flight and the texture reallocations that follow have contiguous space to land in. They are taken
// again once there is plenty of room.
static constexpr int kBallastCount = 2;
static constexpr SIZE_T kBallastSize = 128u << 20;
static void* g_ballast[kBallastCount]{};

static void ReserveBallast()
{
	for (void*& b : g_ballast)
		if (!b) b = VirtualAlloc(nullptr, kBallastSize, MEM_RESERVE, PAGE_NOACCESS);
}

static bool ReleaseOneBallast()
{
	for (void*& b : g_ballast)
		if (b) { VirtualFree(b, 0, MEM_RELEASE); b = nullptr; return true; }
	return false;
}

static bool BallastFull()
{
	for (void* b : g_ballast) if (!b) return false;
	return true;
}

static DWORD WINAPI AddressSpaceWatch(LPVOID)
{
	for (;;)
	{
		unsigned long long freeMB, blockMB;
		FreeAddressSpaceMB(freeMB, blockMB);
		const bool low = freeMB < kLowMB || blockMB < kLowBlockMB;
		if (g_forceResident.load(std::memory_order_relaxed))
		{
			if (low) g_forceResident.store(false, std::memory_order_relaxed);
		}
		else if (freeMB > kBackMB && blockMB > kBackBlockMB)
		{
			g_forceResident.store(true, std::memory_order_relaxed);
		}

		// Very low even after textures fell back: give a reserve block back (one per tick, so the game sees the room
		// before the next one goes)
		if (freeMB < kLowMB / 2 || blockMB < kLowBlockMB / 2) ReleaseOneBallast();
		else if (!BallastFull() && freeMB > kBackMB + 256 && blockMB > kBackBlockMB + 256) ReserveBallast();

		Sleep(low ? 25 : 100);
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
		ReserveBallast();
		if (HANDLE t = CreateThread(nullptr, 0, &AddressSpaceWatch, nullptr, 0, nullptr)) CloseHandle(t);
	}
	else if (ImprovedTextureStreaming)
	{
		// This is never called when 'ShouldMipLevelsBeForcedResident' is forced to true
		GetWantedMips = HookHelper::CreateHook((void*)GetAddress(Addr::GetWantedMips), &GetWantedMips_Hook);
	}
}
