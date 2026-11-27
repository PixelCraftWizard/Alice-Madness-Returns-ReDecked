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
#include <d3d9.h>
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
		Beat g_game, g_render, g_movie;
		HANDLE g_mainH = nullptr; // the process main thread: the game thread before the engine loop runs
		std::atomic<int> g_movieFrames{ 0 };
		std::atomic<double> g_movieWorst{ 0.0 };
		std::atomic<double> g_movieAt{ 0.0 };
		std::atomic<bool> g_running{ false };
		std::atomic<bool> g_presented{ false };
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

		constexpr int kFrames = 10;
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

		// ---- Loading-movie freezes ---------------------------------------------------------------------------------
		// Works from the first movie frame on, before the engine loop runs (the startup Cheshire Cat movie), where the
		// game/render heartbeats above do not exist yet. A gap over 150 ms between Bink frames starts sampling the
		// movie thread and the main (or game) thread; it is logged when frames resume, and dropped when none come
		// for 3 s (the movie ended rather than froze).
		struct MovieEp
		{
			bool on = false;
			double from = 0;
			int samples = 0;
			double nextSample = 0;
			std::map<std::string, int> game, movie;
			CpuMap cpu0;
		} g_mep;

		void MovieWatch(double now)
		{
			const double at = g_movie.at.load();
			if (!at) return;
			MovieEp& e = g_mep;
			if (!e.on)
			{
				const double gap = now - at;
				if (gap > 0.150 && gap < 0.5 && g_episodes.load() < kMaxEpisodes)
				{
					e = MovieEp{};
					e.on = true;
					e.from = at;
					e.cpu0 = CpuSnapshot();
				}
				return;
			}
			if (at > e.from) // frames came back: it was a freeze
			{
				e.on = false;
				g_episodes++;
				LogF("[movie] frozen %.0f ms between Bink frames (game loop %s), %d samples", (at - e.from) * 1000,
					g_game.at.load() ? "running" : "not started yet", e.samples);
				Top(e.game, e.samples, "main  ", 5);
				Top(e.movie, e.samples, "movie ", 4);
				CpuMap cpu1 = CpuSnapshot();
				std::vector<ThreadCpu> busy;
				for (auto& [tid, v] : cpu1)
				{
					auto it = e.cpu0.find(tid);
					const double ms = (v.second - (it != e.cpu0.end() ? it->second.second : 0)) / 10000.0;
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
				LogF("[movie]   cpu: %s", line.empty() ? "(nothing busy)" : line.c_str());
				return;
			}
			if (now - at > 3.0) { e.on = false; return; } // the movie ended
			if (now < e.nextSample) return;
			e.nextSample = now + 0.010;
			Sample gs, ms;
			HANDLE gh = g_game.h ? g_game.h : g_mainH;
			const bool g = gh && gh != g_movie.h && Capture(gh, gs);
			const bool m = Capture(g_movie.h, ms);
			e.samples++;
			if (g) e.game[Signature(gs)]++;
			if (m) e.movie[Signature(ms)]++;
		}

		// The exe is SteamStub-encrypted on disk, so stall addresses can't be read from the file. Once per install,
		// the decrypted code (as it is in memory) is written next to the log for offline disassembly.
		void DumpExeCode()
		{
			wchar_t path[MAX_PATH];
			HMODULE self = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCWSTR)&DumpExeCode, &self);
			if (!GetModuleFileNameW(self, path, MAX_PATH)) return;
			wchar_t* slash = wcsrchr(path, L'\\');
			if (!slash) return;
			wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"AliceMod-exe-memory.bin");
			if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;
			const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
			auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
			const DWORD size = nt->OptionalHeader.SizeOfImage;
			HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (f == INVALID_HANDLE_VALUE) return;
			// page by page: skip anything not readable
			static uint8_t zero[4096];
			for (DWORD off = 0; off < size; off += 4096)
			{
				MEMORY_BASIC_INFORMATION mbi{};
				const bool ok = VirtualQuery((void*)(base + off), &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
					!(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
				DWORD w = 0;
				WriteFile(f, ok ? (void*)(base + off) : zero, 4096, &w, nullptr);
			}
			CloseHandle(f);
			LogF("[stall] wrote the in-memory exe image (%u bytes, base %08X) to AliceMod-exe-memory.bin", (unsigned)size, (unsigned)base);
		}

		// ---- Launch profile -------------------------------------------------------------------------------------
		// From the DLL's start to the first Present the main thread is sampled every 10 ms: where the ~16 s before
		// the first picture go. Logged once as [boot] lines: the top stacks, and the exe return addresses that are on
		// the stack most often (inclusive time per calling function), plus CPU per thread.
		struct Boot
		{
			bool on = true;
			double from = 0, next = 0;
			int samples = 0;
			std::map<std::string, int> stacks;
			std::map<uintptr_t, int> incl;
			CpuMap cpu0;
			// the engine's worker threads, by start address: the async loader (exe+FFF80) and the pool (exe+FFD50)
			struct Worker { HANDLE h; std::string label; std::map<std::string, int> stacks; int samples = 0; };
			std::map<DWORD, Worker> workers;
			double nextScan = 0;
		} g_boot;

		void BootScanWorkers()
		{
			using QueryInfo = LONG(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
			static QueryInfo q = (QueryInfo)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
			const uintptr_t exe = (uintptr_t)GetModuleHandleW(nullptr);
			HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			if (snap == INVALID_HANDLE_VALUE) return;
			THREADENTRY32 te{ sizeof(te) };
			for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
			{
				if (te.th32OwnerProcessID != GetCurrentProcessId() || g_boot.workers.count(te.th32ThreadID)) continue;
				HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
				if (!h) continue;
				PVOID start = nullptr;
				const char* label = nullptr;
				if (q && q(h, 9, &start, sizeof(start), nullptr) == 0)
				{
					if ((uintptr_t)start == exe + 0xFFF80) label = "loader";
					else if ((uintptr_t)start == exe + 0xFFD50) label = "pool";
				}
				if (!label) { CloseHandle(h); continue; }
				char buf[32]; snprintf(buf, sizeof(buf), "%s#%lu", label, te.th32ThreadID);
				g_boot.workers[te.th32ThreadID] = { h, buf };
			}
			CloseHandle(snap);
		}

		void BootWatch(double now)
		{
			Boot& b = g_boot;
			if (!b.on) return;
			if (g_presented.load() || now - b.from > 60.0)
			{
				b.on = false;
				LogF("[boot] %.1f s from AliceMod start to the first frame, %d main-thread samples", now - b.from, b.samples);
				Top(b.stacks, b.samples, "boot  ", 12);
				std::vector<std::pair<int, uintptr_t>> v;
				for (auto& [a, n] : b.incl) v.push_back({ n, a });
				std::sort(v.rbegin(), v.rend());
				std::string line;
				for (size_t i = 0; i < v.size() && i < 24; i++)
				{
					char buf[96];
					snprintf(buf, sizeof(buf), "%s%s %d%%", i ? ", " : "", Where(v[i].second).c_str(), b.samples ? v[i].first * 100 / b.samples : 0);
					line += buf;
				}
				LogF("[boot]   on the stack: %s", line.c_str());
				CpuMap cpu1 = CpuSnapshot();
				std::vector<ThreadCpu> busy;
				for (auto& [tid, v2] : cpu1)
				{
					auto it = b.cpu0.find(tid);
					const double ms = (v2.second - (it != b.cpu0.end() ? it->second.second : 0)) / 10000.0;
					if (ms >= 20.0) busy.push_back({ v2.first, ms });
				}
				std::sort(busy.begin(), busy.end(), [](const ThreadCpu& x, const ThreadCpu& y) { return x.cpu > y.cpu; });
				std::string cl;
				for (size_t i = 0; i < busy.size() && i < 10; i++)
				{
					char buf[200];
					snprintf(buf, sizeof(buf), "%s%s %.0f ms", i ? ", " : "", busy[i].name.c_str(), busy[i].cpu);
					cl += buf;
				}
				LogF("[boot]   cpu: %s", cl.c_str());
				for (auto& [tid, w] : b.workers)
				{
					if (w.samples < 20) continue;
					int busy = 0;
					for (auto& [sig, n] : w.stacks) if (sig.rfind("ntdll.dll", 0) != 0) busy += n; // leaf outside ntdll = running
					LogF("[boot] worker %s: %d samples, %d%% with the leaf outside ntdll (running)", w.label.c_str(), w.samples, busy * 100 / w.samples);
					std::vector<std::pair<int, std::string>> v2;
					for (auto& [k, n] : w.stacks) v2.push_back({ n, k });
					std::sort(v2.rbegin(), v2.rend());
					for (int i = 0; i < (int)v2.size() && i < 5; i++)
						LogF("[boot]   %s %3d%%: %s", w.label.c_str(), v2[i].first * 100 / w.samples, v2[i].second.c_str());
				}
				for (auto& [tid, w] : b.workers) CloseHandle(w.h);
				b.workers.clear();
				b.stacks.clear(); b.incl.clear();
				return;
			}
			if (now >= b.nextScan) { b.nextScan = now + 0.5; BootScanWorkers(); }
			if (now < b.next || !g_mainH) return;
			b.next = now + 0.010;
			for (auto& [tid, w] : b.workers)
			{
				Sample ws;
				if (!Capture(w.h, ws)) continue;
				ws.n = std::min(ws.n, 6);
				w.stacks[Signature(ws)]++;
				w.samples++;
			}
			Sample smp;
			if (!Capture(g_mainH, smp)) return;
			b.samples++;
			// the leaf and 7 callers keep the signatures few enough to add up
			Sample cut = smp; cut.n = std::min(cut.n, 7);
			b.stacks[Signature(cut)]++;
			std::vector<uintptr_t> seen;
			const uintptr_t exe = (uintptr_t)GetModuleHandleW(nullptr);
			for (int i = 0; i < smp.n; i++)
			{
				const uintptr_t a = smp.ret[i];
				if (a < exe || a >= exe + 0x2000000) continue;
				if (std::find(seen.begin(), seen.end(), a) != seen.end()) continue;
				seen.push_back(a);
				b.incl[a]++;
			}
		}

		void Watchdog()
		{
			g_boot.from = Now();
			g_boot.cpu0 = CpuSnapshot();
			RefreshModules();
			double nextRefresh = Now() + 5.0;
			bool dumped = false;
			const double dumpAt = Now() + 20.0;
			bool inEp = false;
			Episode ep;
			double nextSample = 0, nextDip = Now() + 1.0;
			while (g_running.load())
			{
				Sleep(5);
				const double now = Now();
				MovieWatch(now);
				BootWatch(now);
				if (now >= nextRefresh && g_boot.on) { RefreshModules(); nextRefresh = now + 2.0; }
				if (!dumped && now - dumpAt > 0) { dumped = true; DumpExeCode(); }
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
					const int mf = g_movieFrames.exchange(0);
					const double mw = g_movieWorst.exchange(0.0);
					char movie[64] = "";
					if (now - g_movieAt.load() < 1.0) snprintf(movie, sizeof(movie), ", movie on screen (%d Bink frames, worst gap %.0f ms)", mf, mw * 1000);
					{
						// [fps] every 10 s of play: average and worst frame, for the frame cap and render scale
						static int s_frames = 0, s_secs = 0;
						static double s_worst = 0.0;
						s_frames += frames; s_secs++;
						if (worst > s_worst) s_worst = worst;
						if (s_secs >= 10)
						{
							if (s_frames > 0 && now - g_movieAt.load() > 10.0)
								LogF("[fps] %.1f fps over 10 s, %s", s_frames / 10.0, s_worst > 0 ? (std::string("worst frame ") + std::to_string((int)(s_worst * 1000)) + " ms").c_str() : "no frame over 25 ms");
							s_frames = 0; s_secs = 0; s_worst = 0.0;
						}
					}
					if (hitches > 0 && !inEp && g_dipLines.fetch_add(1) < kMaxDipLines)
						LogF("[dip] %d frames, %d over 25 ms, worst %.0f ms%s", frames, hitches, worst * 1000, movie);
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
		{
			// the main thread: the process's oldest thread
			HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			THREADENTRY32 te{ sizeof(te) };
			uint64_t oldest = ~0ull;
			DWORD mainTid = 0;
			if (snap != INVALID_HANDLE_VALUE)
			{
				for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
				{
					if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
					HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
					FILETIME c, e, k, u;
					if (h && GetThreadTimes(h, &c, &e, &k, &u))
					{
						const uint64_t t = (uint64_t)c.dwHighDateTime << 32 | c.dwLowDateTime;
						if (t < oldest) { oldest = t; mainTid = te.th32ThreadID; }
					}
					if (h) CloseHandle(h);
				}
				CloseHandle(snap);
			}
			if (mainTid) g_mainH = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, mainTid);
		}
		LogF("[stall] stutter probe on: logs game frames over 50 ms, render gaps over 100 ms, and [dip] seconds with frames over 25 ms");
		std::thread(Watchdog).detach();
	}

	void GameFrame() { if (g_running.load()) BeatNow(g_game); }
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
	void MovieFrame()
	{
		const double prev = g_movie.at.load();
		g_movieAt = Now();
		if (!g_running.load()) return;
		BeatNow(g_movie);
		if (prev > 0)
		{
			const double dt = g_movie.at.load() - prev;
			if (dt < 3.0 && dt > g_movieWorst.load()) g_movieWorst = dt;
		}
		g_movieFrames++;
	}
}

// ---- Launch frames ----------------------------------------------------------------------------------------------
// The white flash right before the first logo: is it a frame the game presents? For the first 10 s after the first
// Present, every presented frame is shrunk to 64x40 (StretchRect into a temporary render target, released at once so a
// device Reset is never blocked), read back, and logged as "[frames]" lines: average colour and % of near-white
// pixels, plus how many Bink frames had been drawn. Hooks Direct3DCreate9 -> CreateDevice -> Present and the
// swap chain's Present.
namespace AliceMod::Probe
{
	namespace
	{
		safetyhook::InlineHook g_d3dCreate, g_createDevice, g_devPresent, g_scPresent;
		std::atomic<int> g_fpN{ 0 };
		std::atomic<bool> g_fpDone{ false };
		double g_fpT0 = 0.0;
		IDirect3DSurface9* g_fpSys = nullptr;
		D3DFORMAT g_fpFmt = D3DFMT_UNKNOWN;
		int g_fpLastBright = -1;

		void SampleFrame(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const char* via)
		{
			if (g_fpDone.load() || !dev || !bb) return;
			const int n = g_fpN++;
			if (n == 0) g_fpT0 = Now();
			const double t = Now() - g_fpT0;
			if (t > 10.0 || n >= 600)
			{
				g_fpDone = true;
				if (g_fpSys) { g_fpSys->Release(); g_fpSys = nullptr; }
				LogF("[frames] done after %d frames, %.1f s", n, t);
				return;
			}
			D3DSURFACE_DESC d{};
			bb->GetDesc(&d);
			if (d.Format != D3DFMT_X8R8G8B8 && d.Format != D3DFMT_A8R8G8B8)
			{
				if (n < 3) LogF("[frames] #%d back buffer format %d: not sampled", n, (int)d.Format);
				return;
			}
			if (!g_fpSys || g_fpFmt != d.Format)
			{
				if (g_fpSys) g_fpSys->Release();
				g_fpSys = nullptr;
				g_fpFmt = d.Format;
				if (FAILED(dev->CreateOffscreenPlainSurface(64, 40, d.Format, D3DPOOL_SYSTEMMEM, &g_fpSys, nullptr))) return;
			}
			IDirect3DSurface9* rt = nullptr;
			if (FAILED(dev->CreateRenderTarget(64, 40, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr))) return;
			bool ok = SUCCEEDED(dev->StretchRect(bb, nullptr, rt, nullptr, D3DTEXF_LINEAR)) &&
				SUCCEEDED(dev->GetRenderTargetData(rt, g_fpSys));
			rt->Release();
			if (!ok) { if (n < 3) LogF("[frames] #%d read back failed", n); return; }
			D3DLOCKED_RECT lr{};
			if (FAILED(g_fpSys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return;
			uint64_t r = 0, g = 0, b = 0; int white = 0;
			for (int y = 0; y < 40; y++)
			{
				const uint8_t* row = (const uint8_t*)lr.pBits + y * lr.Pitch;
				for (int x = 0; x < 64; x++)
				{
					const uint8_t B = row[x * 4], G = row[x * 4 + 1], R = row[x * 4 + 2];
					r += R; g += G; b += B;
					if (R > 200 && G > 200 && B > 200) white++;
				}
			}
			g_fpSys->UnlockRect();
			const int px = 64 * 40, bright = (int)((r + g + b) / (3 * px));
			const double wpct = 100.0 * white / px;
			// every frame of the first 30, then only changes, bright frames and every 30th
			if (n < 30 || wpct >= 5.0 || std::abs(bright - g_fpLastBright) >= 12 || n % 30 == 0)
				LogF("[frames] #%d %.3f s (%s) %ux%u: avg %d,%d,%d, white %.0f%%, Bink frames %d%s", n, t, via, d.Width, d.Height,
					(int)(r / px), (int)(g / px), (int)(b / px), wpct, g_movieFrames.load(), wpct >= 50.0 ? "  <-- WHITE" : "");
			g_fpLastBright = bright;
		}

		HRESULT __stdcall DevPresent_Hook(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* rg)
		{
			if (!g_fpDone.load())
			{
				IDirect3DSurface9* bb = nullptr;
				if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) { SampleFrame(dev, bb, "device"); bb->Release(); }
			}
			return g_devPresent.stdcall<HRESULT>(dev, a, b, w, rg);
		}

		HRESULT __stdcall ScPresent_Hook(IDirect3DSwapChain9* sc, const RECT* a, const RECT* b, HWND w, const RGNDATA* rg, DWORD f)
		{
			if (!g_fpDone.load())
			{
				IDirect3DDevice9* dev = nullptr;
				IDirect3DSurface9* bb = nullptr;
				if (SUCCEEDED(sc->GetDevice(&dev)))
				{
					if (SUCCEEDED(sc->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb))) { SampleFrame(dev, bb, "swap chain"); bb->Release(); }
					dev->Release();
				}
			}
			return g_scPresent.stdcall<HRESULT>(sc, a, b, w, rg, f);
		}

		HRESULT __stdcall CreateDevice_Hook(IDirect3D9* d3d, UINT ad, D3DDEVTYPE type, HWND w, DWORD flags,
			D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out)
		{
			const HRESULT hr = g_createDevice.stdcall<HRESULT>(d3d, ad, type, w, flags, pp, out);
			LogF("[frames] CreateDevice %s: %ux%u windowed %d, swap effect %d, MSAA %d", SUCCEEDED(hr) ? "ok" : "failed",
				pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, pp ? pp->Windowed : -1,
				pp ? (int)pp->SwapEffect : -1, pp ? (int)pp->MultiSampleType : -1);
			if (SUCCEEDED(hr) && out && *out && !g_devPresent)
			{
				void** vt = *(void***)*out;
				g_devPresent = safetyhook::create_inline(vt[17], (void*)&DevPresent_Hook);
				IDirect3DSwapChain9* sc = nullptr;
				if (SUCCEEDED((*out)->GetSwapChain(0, &sc)))
				{
					void** svt = *(void***)sc;
					if (svt[3] != vt[17]) g_scPresent = safetyhook::create_inline(svt[3], (void*)&ScPresent_Hook);
					sc->Release();
				}
			}
			return hr;
		}

		IDirect3D9* __stdcall D3DCreate_Hook(UINT sdk)
		{
			IDirect3D9* d3d = g_d3dCreate.stdcall<IDirect3D9*>(sdk);
			if (d3d && !g_createDevice)
			{
				void** vt = *(void***)d3d;
				g_createDevice = safetyhook::create_inline(vt[16], (void*)&CreateDevice_Hook);
			}
			return d3d;
		}
	}

	void WatchLaunchFrames()
	{
		g_d3dCreate = HookHelper::CreateHookAPI(L"d3d9.dll", "Direct3DCreate9", (void*)&D3DCreate_Hook);
		LogF("[frames] launch frame check %s", g_d3dCreate ? "on" : "NOT hooked");
	}
}
