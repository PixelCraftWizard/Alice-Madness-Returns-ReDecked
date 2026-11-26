// AliceMod stutter probe: finds out what the game is doing when a frame or the loading movie stalls.
//
// Heartbeats: the game thread (engine tick), the render thread (after each Present) and Bink movie frames.
// A watchdog thread checks them every 5 ms. When the game thread is stuck in one frame for over 50 ms, or the render
// thread has not presented for over 100 ms (a frozen loading screen), it is a stall: until it ends, the watchdog
// samples both threads every 10 ms (instruction pointer + the return addresses found on the stack, as module+offset),
// and it measures how much CPU every thread in the process used meanwhile (by thread name: DXVK names its threads,
// so shader compiling shows as dxvk-shader-*, the D3D9 command stream as dxvk-cs).
// Each stall is one [stall] block in AliceMod.log. Nothing is allocated while a thread is suspended.
#include "Common.hpp"
#include "AliceMod.hpp"

#include <tlhelp32.h>
#include <winternl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace AliceMod::Probe
{
	namespace
	{
		double Now()
		{
			using namespace std::chrono;
			return duration<double>(steady_clock::now().time_since_epoch()).count();
		}

		struct Beat
		{
			std::atomic<DWORD> tid{ 0 };
			std::atomic<double> at{ 0.0 };
			HANDLE h = nullptr;
		};
		Beat g_game, g_render;
		std::atomic<double> g_movieAt{ 0.0 };
		std::atomic<bool> g_running{ false };
		std::atomic<int> g_episodes{ 0 };
		// Short hitches (between Presents), summed per second by the watchdog: [dip] lines
		std::atomic<int> g_frames{ 0 }, g_hitches{ 0 };
		std::atomic<double> g_worst{ 0.0 };
		std::atomic<int> g_dipLines{ 0 };
		constexpr double kHitch = 0.025;   // a frame over 25 ms (more than two 90 Hz refreshes)
		constexpr int kMaxDipLines = 3000;
		constexpr int kMaxEpisodes = 600;

		// ---- Modules: executable ranges, for telling return addresses from data -----------------------------------

		struct Module { uintptr_t base, lo, hi; std::string name; };
		std::vector<Module> g_mods; // rebuilt by the watchdog only, never while a thread is suspended

		void RefreshModules()
		{
			std::vector<Module> mods;
			HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
			if (snap == INVALID_HANDLE_VALUE) return;
			MODULEENTRY32W me{ sizeof(me) };
			for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
			{
				const uintptr_t base = (uintptr_t)me.modBaseAddr;
				auto* dos = (IMAGE_DOS_HEADER*)base;
				if (dos->e_magic != IMAGE_DOS_SIGNATURE) continue;
				auto* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
				if (nt->Signature != IMAGE_NT_SIGNATURE) continue;
				char name[MAX_PATH];
				WideCharToMultiByte(CP_UTF8, 0, me.szModule, -1, name, sizeof(name), nullptr, nullptr);
				auto* sec = IMAGE_FIRST_SECTION(nt);
				for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
					if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)
						mods.push_back({ base, base + sec->VirtualAddress, base + sec->VirtualAddress + sec->Misc.VirtualSize, name });
			}
			CloseHandle(snap);
			std::sort(mods.begin(), mods.end(), [](const Module& a, const Module& b) { return a.lo < b.lo; });
			g_mods.swap(mods);
		}

		const Module* FindModule(uintptr_t a)
		{
			auto it = std::upper_bound(g_mods.begin(), g_mods.end(), a, [](uintptr_t v, const Module& m) { return v < m.lo; });
			if (it == g_mods.begin()) return nullptr;
			--it;
			return a < it->hi ? &*it : nullptr;
		}

		// A return address: in code, right after a call instruction.
		bool LooksLikeReturn(uintptr_t v)
		{
			const Module* m = FindModule(v);
			if (!m || v < m->lo + 6) return false;
			const uint8_t* p = (const uint8_t*)v;
			if (p[-5] == 0xE8) return true;                                       // call rel32
			if (p[-2] == 0xFF && ((p[-1] >> 3) & 7) == 2) return true;            // call reg / [reg]
			if (p[-3] == 0xFF && ((p[-2] >> 3) & 7) == 2) return true;            // call [reg+disp8]
			if (p[-6] == 0xFF && ((p[-5] >> 3) & 7) == 2) return true;            // call [disp32] / [reg+disp32]
			if (p[-7] == 0xFF && ((p[-6] >> 3) & 7) == 2) return true;            // call [reg*s+disp32] (SIB)
			return false;
		}

		std::string Where(uintptr_t a)
		{
			const Module* m = FindModule(a);
			char buf[96];
			if (m) snprintf(buf, sizeof(buf), "%s+%X", m->name.c_str(), (unsigned)(a - m->base));
			else snprintf(buf, sizeof(buf), "%08X", (unsigned)a);
			return buf;
		}

		// ---- Sampling ----------------------------------------------------------------------------------------------

		constexpr int kFrames = 6;
		struct Sample { uintptr_t eip = 0; uintptr_t ret[kFrames] = {}; int n = 0; };

		bool Capture(HANDLE h, Sample& s)
		{
			static DWORD stack[2048]; // watchdog thread only
			if (!h || SuspendThread(h) == (DWORD)-1) return false;
			CONTEXT c{};
			c.ContextFlags = CONTEXT_CONTROL;
			size_t words = 0;
			const bool ok = GetThreadContext(h, &c) != 0;
			if (ok)
			{
				MEMORY_BASIC_INFORMATION mbi{};
				if (VirtualQuery((void*)c.Esp, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD))
				{
					const uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
					const size_t bytes = std::min<size_t>(sizeof(stack), end - c.Esp);
					memcpy(stack, (void*)c.Esp, bytes);
					words = bytes / 4;
				}
			}
			ResumeThread(h);
			if (!ok) return false;
			s.eip = c.Eip;
			s.n = 0;
			for (size_t i = 0; i < words && s.n < kFrames; i++)
				if (LooksLikeReturn(stack[i])) s.ret[s.n++] = stack[i];
			return true;
		}

		std::string Signature(const Sample& s)
		{
			std::string out = Where(s.eip);
			for (int i = 0; i < s.n; i++) { out += " < "; out += Where(s.ret[i]); }
			return out;
		}

		// ---- CPU per thread over a stall ---------------------------------------------------------------------------

		struct ThreadCpu { std::string name; double cpu; };
		using CpuMap = std::map<DWORD, std::pair<std::string, uint64_t>>;

		std::string ThreadName(HANDLE h, DWORD tid)
		{
			using GetDesc = HRESULT(WINAPI*)(HANDLE, PWSTR*);
			static GetDesc getDesc = (GetDesc)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription");
			std::string name;
			PWSTR desc = nullptr;
			if (getDesc && SUCCEEDED(getDesc(h, &desc)) && desc)
			{
				char buf[128];
				WideCharToMultiByte(CP_UTF8, 0, desc, -1, buf, sizeof(buf), nullptr, nullptr);
				name = buf;
				LocalFree(desc);
			}
			if (tid == g_game.tid.load()) name = name.empty() ? "GAME" : "GAME " + name;
			else if (tid == g_render.tid.load()) name = name.empty() ? "RENDER" : "RENDER " + name;
			if (name.empty())
			{
				using QueryInfo = LONG(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
				static QueryInfo q = (QueryInfo)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
				PVOID start = nullptr;
				if (q && q(h, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof(start), nullptr) == 0 && start)
					name = "start " + Where((uintptr_t)start);
			}
			char id[16];
			snprintf(id, sizeof(id), "#%lu", tid);
			return name.empty() ? id : name + " " + id;
		}

		CpuMap CpuSnapshot()
		{
			CpuMap m;
			HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			if (snap == INVALID_HANDLE_VALUE) return m;
			THREADENTRY32 te{ sizeof(te) };
			const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
			for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
			{
				if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
				HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
				if (!h) continue;
				FILETIME c, e, k, u;
				if (GetThreadTimes(h, &c, &e, &k, &u))
				{
					const uint64_t t = ((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime);
					m[te.th32ThreadID] = { ThreadName(h, te.th32ThreadID), t };
				}
				CloseHandle(h);
			}
			CloseHandle(snap);
			return m;
		}

		// ---- Episodes ----------------------------------------------------------------------------------------------

		struct Episode
		{
			double start = 0, gameFrom = 0, renderFrom = 0;
			bool movie = false;
			int samples = 0;
			std::map<std::string, int> game, render;
			CpuMap cpu0;
		};

		void Top(const std::map<std::string, int>& m, int total, const char* who, int count)
		{
			std::vector<std::pair<int, std::string>> v;
			for (auto& [k, n] : m) v.push_back({ n, k });
			std::sort(v.rbegin(), v.rend());
			for (int i = 0; i < (int)v.size() && i < count; i++)
				LogF("[stall]   %s %3d%%: %s", who, total ? v[i].first * 100 / total : 0, v[i].second.c_str());
		}

		void Report(Episode& e, double end)
		{
			const double gameStall = e.gameFrom > 0 ? end - e.gameFrom : 0;
			const double renderStall = e.renderFrom > 0 ? end - e.renderFrom : 0;
			LogF("[stall] %.0f ms: game frame %.0f ms, no Present %.0f ms%s, %d samples", (end - e.start) * 1000,
				gameStall * 1000, renderStall * 1000, e.movie ? ", movie on screen" : "", e.samples);
			Top(e.game, e.samples, "game  ", 4);
			Top(e.render, e.samples, "render", 3);

			CpuMap cpu1 = CpuSnapshot();
			std::vector<ThreadCpu> busy;
			for (auto& [tid, v] : cpu1)
			{
				auto it = e.cpu0.find(tid);
				const uint64_t before = it != e.cpu0.end() ? it->second.second : 0;
				const double ms = (v.second - before) / 10000.0;
				if (ms >= 5.0) busy.push_back({ v.first, ms });
			}
			std::sort(busy.begin(), busy.end(), [](const ThreadCpu& a, const ThreadCpu& b) { return a.cpu > b.cpu; });
			std::string line;
			for (size_t i = 0; i < busy.size() && i < 8; i++)
			{
				char buf[200];
				snprintf(buf, sizeof(buf), "%s%s %.0f ms", i ? ", " : "", busy[i].name.c_str(), busy[i].cpu);
				line += buf;
			}
			LogF("[stall]   cpu: %s", line.empty() ? "(nothing busy)" : line.c_str());
		}

		void Watchdog()
		{
			RefreshModules();
			double nextRefresh = Now() + 5.0;
			bool inEp = false;
			Episode ep;
			double nextSample = 0, nextDip = Now() + 1.0;
			while (g_running.load())
			{
				Sleep(5);
				const double now = Now();
				const double gameAt = g_game.at.load(), renderAt = g_render.at.load();
				if (!gameAt || !renderAt) continue;
				const bool gameStuck = now - gameAt > 0.050;
				const bool renderStuck = now - renderAt > 0.100;
				const bool stalled = gameStuck || renderStuck;

				if (now >= nextDip)
				{
					nextDip = now + 1.0;
					const int frames = g_frames.exchange(0), hitches = g_hitches.exchange(0);
					const double worst = g_worst.exchange(0.0);
					if (hitches > 0 && !inEp && g_dipLines.fetch_add(1) < kMaxDipLines)
						LogF("[dip] %d frames, %d over 25 ms, worst %.0f ms%s", frames, hitches, worst * 1000,
							now - g_movieAt.load() < 1.0 ? ", movie on screen" : "");
				}

				if (!inEp)
				{
					if (now >= nextRefresh) { RefreshModules(); nextRefresh = now + 5.0; }
					if (!stalled || g_episodes.load() >= kMaxEpisodes) continue;
					inEp = true;
					ep = Episode{};
					ep.start = std::min(gameStuck ? gameAt : now, renderStuck ? renderAt : now);
					ep.cpu0 = CpuSnapshot();
					nextSample = 0;
				}
				if (gameStuck && !ep.gameFrom) ep.gameFrom = gameAt;
				if (renderStuck && !ep.renderFrom) ep.renderFrom = renderAt;
				if (now - g_movieAt.load() < 1.0) ep.movie = true;

				if (!stalled)
				{
					inEp = false;
					g_episodes++;
					Report(ep, now);
					if (g_episodes.load() == kMaxEpisodes) LogF("[stall] %d stalls logged, the probe stops here", kMaxEpisodes);
					continue;
				}
				if (now < nextSample) continue;
				nextSample = now + 0.010;
				Sample gs, rs;
				const bool g = Capture(g_game.h, gs);
				const bool r = Capture(g_render.h, rs);
				ep.samples++;
				if (g) ep.game[Signature(gs)]++;
				if (r) ep.render[Signature(rs)]++;
			}
		}

		void BeatNow(Beat& b)
		{
			const DWORD tid = GetCurrentThreadId();
			if (b.tid.load() != tid)
			{
				HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
				if (!h) return;
				b.h = h; // the old handle leaks on a thread change: rare and harmless
				b.tid = tid;
			}
			b.at = Now();
		}
	}

	void Start()
	{
		if (g_running.exchange(true)) return;
		LogF("[stall] stutter probe on: logs game frames over 50 ms, render gaps over 100 ms, and [dip] seconds with frames over 25 ms");
		std::thread(Watchdog).detach();
	}

	void GameFrame() { if (g_running.load()) BeatNow(g_game); }
	std::atomic<bool> g_presented{ false };
	bool Presented() { return g_presented.load(); }

	void RenderFrame()
	{
		g_presented = true;
		if (!g_running.load()) return;
		const double prev = g_render.at.load();
		BeatNow(g_render);
		if (!prev) return;
		const double dt = g_render.at.load() - prev;
		g_frames++;
		if (dt > kHitch)
		{
			g_hitches++;
			if (dt > g_worst.load()) g_worst = dt;
		}
	}
	void MovieFrame() { g_movieAt = Now(); }
}
