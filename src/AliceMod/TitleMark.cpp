// ReDecked wordmark on the title screen and main menu.
//
// The title menu is a Scaleform movie, and Scaleform draws after the engine's canvas (where the rest of the mod
// draws), so a canvas wordmark ended up underneath the title movie. This draws it onto the finished frame instead,
// just before IDirect3DDevice9::Present, above everything: Win32/ReDecked/wordmark.png (white "ReDecked" in the title
// font, 512x128) in cream over a soft shadow, bottom right. The game thread decides when (SetTitleMark); the render
// thread draws. Every bit of device state touched is captured in a state block and put back.
#include "Common.hpp"
#include "AliceMod.hpp"

#include <d3d9.h>
#include <wincodec.h>

#include <atomic>
#include <string>
#include <vector>

namespace AliceMod
{
	namespace
	{
		safetyhook::InlineHook g_d3dCreate, g_createDevice, g_present;
		std::atomic<bool> g_show{ false };
		std::atomic<float> g_cx{ 0.5f }, g_cy{ 0.62f }, g_width{ 0.42f }; // plate centre and width, fractions of the screen
		double g_shownAt = 0.0;
		IDirect3DTexture9* g_tex = nullptr;
		bool g_texTried = false;
		UINT g_texW = 0, g_texH = 0;

		struct Vtx { float x, y, z, rhw; DWORD color; float u, v; };
		constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

		bool LoadPixels(std::vector<uint8_t>& px, UINT& w, UINT& h)
		{
			const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			(void)com;
			IWICImagingFactory* f = nullptr;
			if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
			const std::string narrow = SystemHelper::GetModulePath() + "\\ReDecked\\plate.png";
			wchar_t path[MAX_PATH];
			if (!MultiByteToWideChar(CP_UTF8, 0, narrow.c_str(), -1, path, MAX_PATH)) { f->Release(); return false; }
			IWICBitmapDecoder* dec = nullptr;
			IWICBitmapFrameDecode* frame = nullptr;
			IWICFormatConverter* conv = nullptr;
			bool ok = false;
			if (SUCCEEDED(f->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
				SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
				SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
				SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0)
			{
				px.resize((size_t)w * h * 4);
				ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()));
			}
			if (conv) conv->Release();
			if (frame) frame->Release();
			if (dec) dec->Release();
			f->Release();
			return ok;
		}

		bool EnsureTexture(IDirect3DDevice9* dev)
		{
			if (g_tex) return true;
			if (g_texTried) return false;
			g_texTried = true;
			std::vector<uint8_t> px;
			UINT w = 0, h = 0;
			if (!LoadPixels(px, w, h)) return false;
			if (FAILED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex, nullptr))) { g_tex = nullptr; return false; }
			D3DLOCKED_RECT lr{};
			if (FAILED(g_tex->LockRect(0, &lr, nullptr, 0))) { g_tex->Release(); g_tex = nullptr; return false; }
			for (UINT y = 0; y < h; y++) memcpy((uint8_t*)lr.pBits + y * lr.Pitch, px.data() + (size_t)y * w * 4, (size_t)w * 4);
			g_tex->UnlockRect(0);
			g_texW = w; g_texH = h;
			return true;
		}

		void Quad(IDirect3DDevice9* dev, float x, float y, float w, float h, DWORD color)
		{
			x -= 0.5f; y -= 0.5f;
			const Vtx v[4] = {
				{ x,     y,     0.0f, 1.0f, color, 0.0f, 0.0f },
				{ x + w, y,     0.0f, 1.0f, color, 1.0f, 0.0f },
				{ x,     y + h, 0.0f, 1.0f, color, 0.0f, 1.0f },
				{ x + w, y + h, 0.0f, 1.0f, color, 1.0f, 1.0f },
			};
			dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vtx));
		}

		void DrawMark(IDirect3DDevice9* dev)
		{
			if (!EnsureTexture(dev)) return;
			IDirect3DSurface9* bb = nullptr;
			if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
			D3DSURFACE_DESC bd{};
			bb->GetDesc(&bd);

			IDirect3DStateBlock9* sb = nullptr;
			if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb))) { bb->Release(); return; }
			IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
			dev->GetRenderTarget(0, &rt);
			dev->GetDepthStencilSurface(&ds);
			IDirect3DVertexBuffer9* vb = nullptr; UINT vbOff = 0, vbStride = 0;
			dev->GetStreamSource(0, &vb, &vbOff, &vbStride);

			if (SUCCEEDED(dev->BeginScene()))
			{
				dev->SetRenderTarget(0, bb);
				dev->SetDepthStencilSurface(nullptr);
				const D3DVIEWPORT9 vp{ 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
				dev->SetViewport(&vp);
				dev->SetVertexShader(nullptr);
				dev->SetPixelShader(nullptr);
				dev->SetFVF(kFVF);
				dev->SetRenderState(D3DRS_ZENABLE, FALSE);
				dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
				dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
				dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
				dev->SetRenderState(D3DRS_LIGHTING, FALSE);
				dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
				dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
				dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
				dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
				dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
				dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
				dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
				dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
				dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
				dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
				dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
				dev->SetTexture(0, g_tex);
				for (DWORD s = 1; s < 8; s++) dev->SetTexture(s, nullptr);
				dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
				dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
				dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
				dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
				dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
				dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
				dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
				dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
				dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
				dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
				dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
				dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
				dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
				dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
				dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
				dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

				// The plate: centred where the ini puts it, fading in over 0.4 s
				const float W = (float)bd.Width, H = (float)bd.Height;
				const float w = W * g_width.load(), h = w * g_texH / g_texW;
				const float x = W * g_cx.load() - w * 0.5f, y = H * g_cy.load() - h * 0.5f;
				LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
				const double now = (double)c.QuadPart / f.QuadPart;
				if (g_shownAt == 0.0) g_shownAt = now;
				const float a = (float)std::min(1.0, (now - g_shownAt) / 0.4);
				Quad(dev, x, y, w, h, D3DCOLOR_ARGB((int)(255 * a), 255, 255, 255));
				dev->EndScene();
			}

			sb->Apply();
			sb->Release();
			dev->SetRenderTarget(0, rt);
			dev->SetDepthStencilSurface(ds);
			dev->SetStreamSource(0, vb, vbOff, vbStride);
			if (vb) vb->Release();
			if (rt) rt->Release();
			if (ds) ds->Release();
			bb->Release();
		}

		HRESULT __stdcall Present_Hook(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* rg)
		{
			LivePromptsPresent();
			if (!g_show.load()) g_shownAt = 0.0;
			else if (dev->TestCooperativeLevel() == D3D_OK) DrawMark(dev);
			return g_present.stdcall<HRESULT>(dev, a, b, w, rg);
		}

		HRESULT __stdcall CreateDevice_Hook(IDirect3D9* d3d, UINT ad, D3DDEVTYPE type, HWND w, DWORD flags,
			D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out)
		{
			const HRESULT hr = g_createDevice.stdcall<HRESULT>(d3d, ad, type, w, flags, pp, out);
			if (SUCCEEDED(hr) && out && *out) LivePromptsDevice(*out);
			if (SUCCEEDED(hr) && out && *out && !g_present)
				g_present = safetyhook::create_inline((*(void***)*out)[17], (void*)&Present_Hook);
			return hr;
		}

		IDirect3D9* __stdcall D3DCreate_Hook(UINT sdk)
		{
			IDirect3D9* d3d = g_d3dCreate.stdcall<IDirect3D9*>(sdk);
			if (d3d && !g_createDevice)
				g_createDevice = safetyhook::create_inline((*(void***)d3d)[16], (void*)&CreateDevice_Hook);
			return d3d;
		}
	}

	void InstallTitleMark()
	{
		g_d3dCreate = HookHelper::CreateHookAPI(L"d3d9.dll", "Direct3DCreate9", (void*)&D3DCreate_Hook);
	}

	void SetTitleMark(bool show) { g_show = show; }

	void SetTitlePlate(float cx, float cy, float width) { g_cx = cx; g_cy = cy; g_width = width; }
}
