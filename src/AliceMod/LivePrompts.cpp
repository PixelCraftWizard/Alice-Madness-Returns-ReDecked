// Live button prompts: Xbox 360, PS3 and Steam Deck icons switch at once, in game, without a restart.
//
// The game keeps the Xbox and PS3 icons in separate textures and picks between them per frame, but the Steam Deck set
// is drawn in the Xbox textures. Swapping those when the game loads (the old way) fixed the set for the whole session.
// Now the game loads its own textures, and this rewrites their pixels on the GPU:
//   - Win32/ReDecked/prompts.pak (tools/SteamDeckPrompts/livepack.py, built from the player's game files) holds,
//     per prompt texture, a hash of each original mip level and the pixels for each icon set.
//   - IDirect3DTexture9::LockRect/UnlockRect are hooked. When a DXT5 level of a known size is written, its pixels are
//     hashed at unlock; a match ties that D3D texture to the entry (one reference held, managed pool only, so a device
//     reset is never blocked). Every later upload of a tied texture is rewritten in place before it reaches the GPU.
//   - Before each Present, every tied texture showing another set than the one wanted is rewritten (render thread).
// Two things are not pixels:
//   - The PS3 look-at hint says L2 (swfpatch.py); the Deck set shows it in place of the Xbox one (LT) by pointing the
//     HUD's _root.hit_arr_xbox.POIICON at icon_ps3_poi.
//   - The Controls page drawing (configuration movie) has Deck callout lines: its GFxMovieInfo RawData is swapped in
//     place, so the page shows the new drawing the next time it opens.
#include "Common.hpp"
#include "AliceMod.hpp"

#include <d3d9.h>

#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace AliceMod
{
	namespace
	{
		enum Set { XBOX = 0, PS3 = 1, DECK = 2 };

		struct Entry
		{
			std::string name;
			uint32_t w = 0, h = 0, levels = 0;
			uint8_t use[3] = {};                               // variant shown for Xbox, PS3, Deck (0 = the game's)
			std::vector<uint64_t> hash;                        // per level, of the game's own pixels
			std::vector<std::vector<std::vector<uint8_t>>> px; // [variant][level]
		};
		struct Movie { std::string name; uint32_t origLen = 0; uint64_t origHash = 0; std::vector<uint8_t> deck; };
		struct Tied { IDirect3DTexture9* tex; int entry; int offset; int shown; }; // texture level l = pack level l + offset
		struct Pending { IDirect3DTexture9* tex; UINT level; uint8_t* bits; INT pitch; UINT w, h; };

		std::vector<Entry> g_entries;
		std::vector<Movie> g_movies;
		std::vector<std::pair<UINT, UINT>> g_sizes; // every level size in the pack
		std::vector<Tied> g_tied;
		std::vector<Pending> g_pending;
		std::mutex g_mx;
		std::atomic<int> g_want{ XBOX };
		thread_local bool t_inside = false;
		safetyhook::InlineHook g_lockHook, g_unlockHook;

		uint32_t Dim(uint32_t v, int level) { return std::max<uint32_t>(v >> level, 1); }
		uint32_t RowBytes(uint32_t w) { return std::max<uint32_t>((w + 3) / 4, 1) * 16; }
		uint32_t Rows(uint32_t h) { return std::max<uint32_t>((h + 3) / 4, 1); }

		uint64_t Fnv(uint64_t h, const uint8_t* p, size_t n)
		{
			for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
			return h;
		}

		void Load()
		{
			const std::string path = SystemHelper::GetModulePath() + "\\ReDecked\\prompts.pak";
			std::ifstream f(path, std::ios::binary);
			if (!f) { LogF("[prompts] no ReDecked\\prompts.pak: icons are the game's own"); return; }
			std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			size_t q = 0;
			auto need = [&](size_t n) { if (q + n > d.size()) throw 0; };
			auto u8 = [&]() { need(1); return d[q++]; };
			auto u32 = [&]() { need(4); uint32_t v; memcpy(&v, &d[q], 4); q += 4; return v; };
			auto u64 = [&]() { need(8); uint64_t v; memcpy(&v, &d[q], 8); q += 8; return v; };
			auto str = [&]() { const uint8_t n = u8(); need(n); std::string s((const char*)&d[q], n); q += n; return s; };
			try
			{
				need(4);
				if (memcmp(d.data(), "RDP1", 4) != 0) throw 0;
				q = 4;
				const uint32_t nt = u32(), nm = u32();
				for (uint32_t i = 0; i < nt; i++)
				{
					Entry e;
					e.name = str();
					e.w = u32(); e.h = u32(); e.levels = u32();
					const uint32_t nv = u32();
					for (int s = 0; s < 3; s++) e.use[s] = u8();
					for (uint32_t l = 0; l < e.levels; l++) e.hash.push_back(u64());
					e.px.resize(nv);
					for (uint32_t v = 0; v < nv; v++)
						for (uint32_t l = 0; l < e.levels; l++)
						{
							const size_t n = (size_t)RowBytes(Dim(e.w, l)) * Rows(Dim(e.h, l));
							need(n);
							e.px[v].emplace_back(d.begin() + q, d.begin() + q + n);
							q += n;
						}
					for (int s = 0; s < 3; s++) if (e.use[s] >= nv) throw 0;
					for (uint32_t l = 0; l < e.levels; l++)
					{
						const std::pair<UINT, UINT> sz{ Dim(e.w, l), Dim(e.h, l) };
						if (std::find(g_sizes.begin(), g_sizes.end(), sz) == g_sizes.end()) g_sizes.push_back(sz);
					}
					g_entries.push_back(std::move(e));
				}
				for (uint32_t i = 0; i < nm; i++)
				{
					Movie m;
					m.name = str();
					m.origLen = u32(); m.origHash = u64();
					const uint32_t n = u32();
					need(n);
					m.deck.assign(d.begin() + q, d.begin() + q + n);
					q += n;
					g_movies.push_back(std::move(m));
				}
			}
			catch (...)
			{
				g_entries.clear(); g_movies.clear(); g_sizes.clear();
				LogF("[prompts] ReDecked\\prompts.pak is damaged: icons are the game's own");
				return;
			}
			LogF("[prompts] %zu prompt textures, %zu movies ready for live switching", g_entries.size(), g_movies.size());
		}

		// Copies one level's pixels into a locked level.
		void Put(uint8_t* bits, INT pitch, const std::vector<uint8_t>& px, uint32_t w, uint32_t h)
		{
			const uint32_t rb = RowBytes(w), rows = Rows(h);
			for (uint32_t r = 0; r < rows; r++) memcpy(bits + (size_t)r * pitch, px.data() + (size_t)r * rb, rb);
		}

		// Writes every level of a tied texture with variant v (render thread; g_mx held).
		void Show(Tied& t, int v)
		{
			const Entry& e = g_entries[t.entry];
			const DWORD n = t.tex->GetLevelCount();
			t_inside = true;
			for (DWORD l = 0; l < n; l++)
			{
				const int L = (int)l + t.offset;
				if (L < 0 || L >= (int)e.levels) continue;
				D3DSURFACE_DESC desc;
				if (FAILED(t.tex->GetLevelDesc(l, &desc)) || desc.Width != Dim(e.w, L) || desc.Height != Dim(e.h, L)) continue;
				D3DLOCKED_RECT lr;
				if (FAILED(t.tex->LockRect(l, &lr, nullptr, 0))) continue;
				Put((uint8_t*)lr.pBits, lr.Pitch, e.px[v][L], desc.Width, desc.Height);
				t.tex->UnlockRect(l);
			}
			t_inside = false;
			t.shown = v;
		}

		HRESULT __stdcall LockRect_Hook(IDirect3DTexture9* tex, UINT level, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags)
		{
			const HRESULT hr = g_lockHook.stdcall<HRESULT>(tex, level, lr, rect, flags);
			if (FAILED(hr) || t_inside || rect || (flags & D3DLOCK_READONLY) || !lr || !lr->pBits || g_entries.empty()) return hr;
			D3DSURFACE_DESC desc;
			if (FAILED(tex->GetLevelDesc(level, &desc)) || desc.Format != D3DFMT_DXT5) return hr;
			if (std::find(g_sizes.begin(), g_sizes.end(), std::pair<UINT, UINT>{ desc.Width, desc.Height }) == g_sizes.end()) return hr;
			if (desc.Pool != D3DPOOL_MANAGED)
			{
				static std::atomic<int> s_told{ 0 };
				if (s_told.fetch_add(1) < 3) LogF("[prompts] %ux%u DXT5 texture in pool %d: not rewritten", desc.Width, desc.Height, (int)desc.Pool);
				return hr;
			}
			std::lock_guard<std::mutex> lock(g_mx);
			g_pending.push_back({ tex, level, (uint8_t*)lr->pBits, lr->Pitch, desc.Width, desc.Height });
			return hr;
		}

		HRESULT __stdcall UnlockRect_Hook(IDirect3DTexture9* tex, UINT level)
		{
			int tiedNow = -1;
			if (!t_inside)
			{
				std::lock_guard<std::mutex> lock(g_mx);
				for (size_t i = 0; i < g_pending.size(); i++)
				{
					if (g_pending[i].tex != tex || g_pending[i].level != level) continue;
					const Pending p = g_pending[i];
					g_pending.erase(g_pending.begin() + i);
					const int want = g_want.load();
					// an upload to a texture already tied: give it the wanted set's pixels
					bool known = false;
					for (Tied& t : g_tied)
					{
						if (t.tex != tex) continue;
						known = true;
						const Entry& e = g_entries[t.entry];
						const int L = (int)level + t.offset;
						if (L >= 0 && L < (int)e.levels && p.w == Dim(e.w, L) && p.h == Dim(e.h, L))
							Put(p.bits, p.pitch, e.px[e.use[want]][L], p.w, p.h);
						break;
					}
					if (known) break;
					// a new texture: is it one of the prompts?
					uint64_t h = 0xcbf29ce484222325ull;
					const uint32_t rb = RowBytes(p.w), rows = Rows(p.h);
					for (uint32_t r = 0; r < rows; r++) h = Fnv(h, p.bits + (size_t)r * p.pitch, rb);
					for (int ei = 0; ei < (int)g_entries.size() && tiedNow < 0; ei++)
					{
						const Entry& e = g_entries[ei];
						for (uint32_t L = 0; L < e.levels; L++)
						{
							if (e.hash[L] != h || p.w != Dim(e.w, L) || p.h != Dim(e.h, L)) continue;
							tex->AddRef();
							g_tied.push_back({ tex, ei, (int)L - (int)level, 0 });
							tiedNow = (int)g_tied.size() - 1;
							Put(p.bits, p.pitch, e.px[e.use[want]][L], p.w, p.h);
							// keep the newest few copies of each entry; the oldest are let go
							int copies = 0;
							for (const Tied& t : g_tied) copies += t.entry == ei;
							if (copies > 4)
								for (size_t k = 0; k < g_tied.size(); k++)
									if (g_tied[k].entry == ei) { g_tied[k].tex->Release(); g_tied.erase(g_tied.begin() + k); tiedNow--; break; }
							LogF("[prompts] %s found on the GPU (level %u)", e.name.c_str(), level);
							break;
						}
					}
					break;
				}
			}
			const HRESULT hr = g_unlockHook.stdcall<HRESULT>(tex, level);
			if (tiedNow >= 0)
			{
				std::lock_guard<std::mutex> lock(g_mx);
				if (tiedNow < (int)g_tied.size()) Show(g_tied[tiedNow], g_entries[g_tied[tiedNow].entry].use[g_want.load()]);
			}
			return hr;
		}

		// ---- game thread ----------------------------------------------------------------------------------------
		bool Alive(UObject* o)
		{
			if (!o) return false;
			auto* objs = UObject::GObjObjects();
			const int32_t i = o->ObjectInternalInteger;
			return objs && i >= 0 && i < (int32_t)objs->size() && objs->at(i) == o;
		}

		int WantedSet()
		{
			if (UsePS3ControllerIcons == 3) return DECK;
			if (UsePS3ControllerIcons == 2) return PS3;
			if (UsePS3ControllerIcons == 1) return XBOX;
			return ControllerHelper::GetGamepadStyle() == ControllerHelper::GamepadStyle::PlayStation ? PS3 : XBOX;
		}

		// The HUD builds its button hints from _root.hit_arr_<platform>[keyword]; the Deck shows the PS3 look-at hint.
		void SyncLookHint(int set, double now)
		{
			static UGFxMovie* s_hud = nullptr;
			static uintptr_t s_movie = 0;
			static bool s_deckWritten = false;
			static double s_next = 0.0, s_find = 0.0;
			if (now < s_next) return;
			s_next = now + 0.5;
			if (!Alive((UObject*)s_hud) || !s_hud->pMovie.Dummy) s_hud = nullptr;
			if (s_hud && s_hud->pMovie.Dummy != s_movie) { s_movie = s_hud->pMovie.Dummy; s_deckWritten = false; }
			if (set != DECK && !s_deckWritten) return; // the movie's own value is already right
			if (!s_hud)
			{
				if (now < s_find) return;
				s_find = now + 2.0;
				s_hud = reinterpret_cast<UGFxMovie*>(UObject::FindFirstOf<UAliceGFxMovie_HUD>());
				if (!s_hud || !s_hud->pMovie.Dummy) { s_hud = nullptr; return; }
				s_movie = s_hud->pMovie.Dummy; s_deckWritten = false;
			}
			static UFunction* setString = UFunction::FindFunction("Function GFxUI.GFxMovie.SetVariableString");
			if (!setString) return;
			struct { FString Path; FString S; } p;
			p.Path = FString(L"_root.hit_arr_xbox.POIICON");
			p.S = FString(set == DECK ? L"icon_ps3_poi" : L"icon_xbox_poi");
			s_hud->ProcessEvent(setString, &p, nullptr);
			s_deckWritten = set == DECK;
		}

		// The Controls page movie: the Deck drawing has its own callout lines. Swapped in its RawData, in place (the
		// Deck movie is the smaller one, so the game's buffer is kept).
		void SyncMovies(int set)
		{
			static int s_shown = 0; // 0 the game's, 1 Deck
			static bool s_off = false;
			static UGFxMovieInfo* s_info = nullptr;
			static std::vector<uint8_t> s_orig;
			const int want = set == DECK ? 1 : 0;
			if (want == s_shown || s_off || g_movies.empty()) return;
			const Movie& m = g_movies[0];
			if (!Alive((UObject*)s_info))
			{
				s_info = nullptr;
				auto* objs = UObject::GObjObjects();
				for (int32_t i = 0; objs && i < (int32_t)objs->size() && !s_info; i++)
				{
					UObject* o = objs->at(i);
					if (o && o->IsA<UGFxMovieInfo>() && !o->IsDefaultObject() && o->GetName() == m.name && o->Outer && o->Outer->GetName() == m.name)
						s_info = reinterpret_cast<UGFxMovieInfo*>(o);
				}
				if (!s_info) return; // not loaded yet: try again next frame
			}
			struct Bytes { uint8_t* ArrayData; int32_t ArrayCount, ArrayMax; }; // TArray<BYTE>'s layout, fields public
			auto& raw = *reinterpret_cast<Bytes*>(&s_info->RawData);
			if (s_orig.empty())
			{
				if ((uint32_t)raw.ArrayCount != m.origLen || Fnv(0xcbf29ce484222325ull, raw.ArrayData, raw.ArrayCount) != m.origHash
					|| raw.ArrayMax < (int32_t)m.deck.size())
				{
					s_off = true;
					LogF("[prompts] the %s movie is not the one the pack was built from: its drawing stays as it is", m.name.c_str());
					return;
				}
				s_orig.assign(raw.ArrayData, raw.ArrayData + raw.ArrayCount);
			}
			const std::vector<uint8_t>& src = want ? m.deck : s_orig;
			memcpy(raw.ArrayData, src.data(), src.size());
			raw.ArrayCount = (int32_t)src.size();
			s_shown = want;
			LogF("[prompts] %s movie: %s drawing (shows when the page next opens)", m.name.c_str(), want ? "Steam Deck" : "the game's");
		}
	}

	void LivePromptsLoad()
	{
		Load();
		g_want = WantedSet();
	}

	void LivePromptsDevice(void* device)
	{
		if (g_entries.empty() || g_lockHook) return;
		auto* dev = static_cast<IDirect3DDevice9*>(device);
		IDirect3DTexture9* probe = nullptr;
		if (FAILED(dev->CreateTexture(4, 4, 1, 0, D3DFMT_DXT5, D3DPOOL_MANAGED, &probe, nullptr)) || !probe)
		{
			LogF("[prompts] no probe texture: live switching off");
			return;
		}
		void** vt = *reinterpret_cast<void***>(probe);
		g_lockHook = safetyhook::create_inline(vt[19], (void*)&LockRect_Hook);
		g_unlockHook = safetyhook::create_inline(vt[20], (void*)&UnlockRect_Hook);
		probe->Release();
		LogF("[prompts] texture upload hooks %s", g_lockHook && g_unlockHook ? "on" : "FAILED");
	}

	void LivePromptsPresent()
	{
		if (g_tied.empty()) return;
		const int want = g_want.load();
		std::lock_guard<std::mutex> lock(g_mx);
		for (Tied& t : g_tied)
		{
			const int v = g_entries[t.entry].use[want];
			if (t.shown != v) Show(t, v);
		}
	}

	void LivePromptsTick(double now)
	{
		const int set = WantedSet();
		if (g_want.exchange(set) != set) LogF("[prompts] icon set now %s", set == DECK ? "Steam Deck" : set == PS3 ? "PS3" : "Xbox 360");
		SyncLookHint(set, now);
		SyncMovies(set);
	}
}
