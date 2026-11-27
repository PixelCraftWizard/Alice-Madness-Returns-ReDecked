    // ---- AliceMod: popup art painted on the CPU ----------------------------------------------------------------
    // The shape-built popups (rectangles, a 64 px disc texture, 10-strip gradients, the game's own font, 128 px trophy
    // art minified by the GPU without mips) looked rough. Each popup is now painted once, at its exact on-screen pixel
    // size: analytic anti-aliased shapes, smooth gradients, the trophy art resampled by WIC to its exact size, text
    // drawn by GDI in Open Sans (Achievements/fonts, closest open match to the consoles' Segoe / Convection / SST).
    // The result is uploaded as engine textures and drawn 1:1, split into layers where the popup animates.
    namespace Art
    {
        struct Col { float r, g, b, a; };
        inline Col C(int r, int g, int b, float a = 1.0f) { return { r / 255.0f, g / 255.0f, b / 255.0f, a }; }
        inline Col Lerp(const Col& a, const Col& b, float k)
        {
            k = std::clamp(k, 0.0f, 1.0f);
            return { a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k };
        }
        inline Col A(Col c, float a) { c.a *= a; return c; }

        struct Img
        {
            int w = 0, h = 0;
            std::vector<float> p; // premultiplied RGBA, sRGB-encoded, 0..1
            Img(int W, int H) : w(std::max(W, 1)), h(std::max(H, 1)), p((size_t)std::max(W, 1) * std::max(H, 1) * 4, 0.0f) {}
        };

        inline void Blend(Img& im, int x, int y, const Col& c, float cov)
        {
            if (x < 0 || y < 0 || x >= im.w || y >= im.h) return;
            const float a = std::clamp(c.a * cov, 0.0f, 1.0f);
            if (a <= 0.0f) return;
            float* q = &im.p[((size_t)y * im.w + x) * 4];
            q[0] = c.r * a + q[0] * (1.0f - a);
            q[1] = c.g * a + q[1] * (1.0f - a);
            q[2] = c.b * a + q[2] * (1.0f - a);
            q[3] = a + q[3] * (1.0f - a);
        }

        // Signed distances in pixels, negative inside
        inline float Len(float x, float y) { return sqrtf(x * x + y * y); }
        inline float SdCircle(float px, float py, float cx, float cy, float r) { return Len(px - cx, py - cy) - r; }
        inline float SdRound(float px, float py, float x, float y, float w, float h, float r)
        {
            r = std::min(r, std::min(w, h) * 0.5f);
            const float qx = fabsf(px - (x + w * 0.5f)) - (w * 0.5f - r);
            const float qy = fabsf(py - (y + h * 0.5f)) - (h * 0.5f - r);
            return Len(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
        }
        // A segment whose half-width runs from ra to rb
        inline float SdTaper(float px, float py, float ax, float ay, float bx, float by, float ra, float rb)
        {
            const float dx = bx - ax, dy = by - ay;
            const float t = std::clamp(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy + 1e-6f), 0.0f, 1.0f);
            return Len(px - ax - dx * t, py - ay - dy * t) - (ra + (rb - ra) * t);
        }
        inline float SdEllipse(float px, float py, float cx, float cy, float rx, float ry)
        {
            return (Len((px - cx) / rx, (py - cy) / ry) - 1.0f) * std::min(rx, ry);
        }

        // Anti-aliased fill over the bounding box; color(x, y) gives the paint
        template <class S, class F>
        inline void Fill(Img& im, float x0, float y0, float x1, float y1, S sdf, F color)
        {
            const int ix0 = std::max(0, (int)floorf(x0) - 1), iy0 = std::max(0, (int)floorf(y0) - 1);
            const int ix1 = std::min(im.w, (int)ceilf(x1) + 1), iy1 = std::min(im.h, (int)ceilf(y1) + 1);
            for (int y = iy0; y < iy1; y++)
                for (int x = ix0; x < ix1; x++)
                {
                    const float px = x + 0.5f, py = y + 0.5f;
                    const float cov = std::clamp(0.5f - sdf(px, py), 0.0f, 1.0f);
                    if (cov <= 0.0f) continue;
                    if constexpr (std::is_same_v<std::decay_t<F>, Col>) Blend(im, x, y, color, cov);
                    else Blend(im, x, y, color(px, py), cov);
                }
        }
        // Soft drop shadow: falls off over `soft` pixels outside the shape
        template <class S>
        inline void Shadow(Img& im, float x0, float y0, float x1, float y1, float soft, S sdf, const Col& c)
        {
            const int ix0 = std::max(0, (int)floorf(x0 - soft) - 1), iy0 = std::max(0, (int)floorf(y0 - soft) - 1);
            const int ix1 = std::min(im.w, (int)ceilf(x1 + soft) + 1), iy1 = std::min(im.h, (int)ceilf(y1 + soft) + 1);
            for (int y = iy0; y < iy1; y++)
                for (int x = ix0; x < ix1; x++)
                {
                    float k = std::clamp(1.0f - (sdf(x + 0.5f, y + 0.5f) + soft * 0.35f) / soft, 0.0f, 1.0f);
                    k = k * k * (3.0f - 2.0f * k);
                    if (k > 0.0f) Blend(im, x, y, c, k);
                }
        }

        // ---- Text (GDI, grayscale anti-aliasing) ---------------------------------------------------------------

        inline const wchar_t* Face()
        {
            static const wchar_t* face = nullptr;
            if (face) return face;
            face = L"Tahoma"; // in every Wine/Proton prefix
            const std::wstring dir = std::filesystem::path(SystemHelper::GetModulePath()).wstring() + L"\\Achievements\\fonts\\";
            int added = 0;
            for (const wchar_t* f : { L"OpenSans-Regular.ttf", L"OpenSans-Bold.ttf" })
                added += AddFontResourceExW((dir + f).c_str(), FR_PRIVATE, nullptr) > 0;
            if (added) face = L"Open Sans";
            return face;
        }

        inline HDC Dc()
        {
            static HDC dc = CreateCompatibleDC(nullptr);
            return dc;
        }

        inline HFONT Font(int px, bool bold)
        {
            static std::vector<std::pair<int, HFONT>> cache;
            const int key = px * 2 + (bold ? 1 : 0);
            for (auto& [k, f] : cache) if (k == key) return f;
            HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, Face());
            cache.push_back({ key, f });
            return f;
        }

        struct Metrics { int w = 0, h = 0, ascent = 0; };
        inline Metrics Measure(const std::wstring& t, int px, bool bold)
        {
            Metrics m;
            HDC dc = Dc();
            SelectObject(dc, Font(px, bold));
            TEXTMETRICW tm{};
            GetTextMetricsW(dc, &tm);
            SIZE sz{};
            if (!t.empty()) GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
            m.w = sz.cx;
            m.h = tm.tmHeight;
            m.ascent = tm.tmAscent;
            return m;
        }

        // Draws with the text cell's top-left at (x, y)
        inline void Text(Img& im, const std::wstring& t, float x, float y, int px, bool bold, const Col& c)
        {
            if (t.empty() || px < 4) return;
            const Metrics m = Measure(t, px, bold);
            const int pad = px / 2 + 2, W = m.w + pad * 2, H = m.h + pad * 2;
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = W;
            bi.bmiHeader.biHeight = -H;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            HDC dc = Dc();
            HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!bm || !bits) { if (bm) DeleteObject(bm); return; }
            HGDIOBJ old = SelectObject(dc, bm);
            memset(bits, 0, (size_t)W * H * 4);
            SelectObject(dc, Font(px, bold));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            TextOutW(dc, pad, pad, t.c_str(), (int)t.size());
            GdiFlush();
            const uint8_t* src = (const uint8_t*)bits;
            const int ox = (int)lroundf(x) - pad, oy = (int)lroundf(y) - pad;
            for (int yy = 0; yy < H; yy++)
                for (int xx = 0; xx < W; xx++)
                {
                    const uint8_t* s = src + ((size_t)yy * W + xx) * 4;
                    const float cov = std::max(s[0], std::max(s[1], s[2])) / 255.0f;
                    if (cov > 0.0f) Blend(im, ox + xx, oy + yy, c, cov);
                }
            SelectObject(dc, old);
            DeleteObject(bm);
        }

        // One line that fits maxW: shrinks to 85 % first, then cuts with "..."
        inline std::wstring Fit(const std::wstring& t, float maxW, int& px, bool bold)
        {
            if (Measure(t, px, bold).w <= maxW) return t;
            const int shrunkPx = std::max(6, (int)lroundf(px * 0.85f));
            if (Measure(t, shrunkPx, bold).w <= maxW) { px = shrunkPx; return t; }
            px = shrunkPx;
            std::wstring cut = t;
            while (!cut.empty() && Measure(cut + L"...", px, bold).w > maxW) cut.pop_back();
            while (!cut.empty() && cut.back() == L' ') cut.pop_back();
            return cut + L"...";
        }

        // ---- Pieces --------------------------------------------------------------------------------------------

        // The trophy art at exactly size x size, corners rounded by radius
        inline void Icon(Img& im, int id, float x, float y, int size, float radius)
        {
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            const std::string path = SystemHelper::GetModulePath() + "\\achievements\\img\\" + std::to_string(id) + ".png";
            const bool ok = id >= 0 && DecodePngToBgra(path.c_str(), size, px, w, h) && w == size && h == size;
            for (int yy = 0; yy < size; yy++)
                for (int xx = 0; xx < size; xx++)
                {
                    const float cov = radius > 0.0f ? std::clamp(0.5f - SdRound(xx + 0.5f, yy + 0.5f, 0, 0, (float)size, (float)size, radius), 0.0f, 1.0f) : 1.0f;
                    if (cov <= 0.0f) continue;
                    Col c = C(70, 70, 74);
                    if (ok)
                    {
                        const uint8_t* s = &px[((size_t)yy * size + xx) * 4];
                        c = { s[2] / 255.0f, s[1] / 255.0f, s[0] / 255.0f, s[3] / 255.0f };
                    }
                    Blend(im, (int)x + xx, (int)y + yy, c, cov);
                }
        }

        // A PlayStation trophy cup in its grade colours, in a sz x sz box
        inline void Cup(Img& im, float x, float y, float sz, int grade)
        {
            static const int lit[4][3] = { { 236, 170, 120 }, { 240, 242, 246 }, { 255, 224, 120 }, { 226, 238, 255 } };
            static const int mid[4][3] = { { 190, 112, 62 }, { 184, 188, 198 }, { 222, 168, 40 }, { 160, 184, 222 } };
            static const int dark[4][3] = { { 120, 62, 28 }, { 112, 118, 130 }, { 150, 100, 12 }, { 96, 118, 160 } };
            grade = std::clamp(grade, 0, 3);
            const Col L = C(lit[grade][0], lit[grade][1], lit[grade][2]);
            const Col M = C(mid[grade][0], mid[grade][1], mid[grade][2]);
            const Col D = C(dark[grade][0], dark[grade][1], dark[grade][2]);
            const float u = sz / 16.0f;
            auto shade = [&](float px, float) {
                const float k = (px - x) / sz; // lit on the left, dark on the right
                return k < 0.45f ? Lerp(L, M, k / 0.45f) : Lerp(M, D, (k - 0.45f) / 0.55f);
            };
            // handles: rings on both sides of the bowl
            auto handles = [&](float px, float py) {
                const float l = fabsf(SdCircle(px, py, x + 3.6f * u, y + 4.6f * u, 2.3f * u)) - 0.9f * u;
                const float r = fabsf(SdCircle(px, py, x + 12.4f * u, y + 4.6f * u, 2.3f * u)) - 0.9f * u;
                return std::min(std::max(l, px - (x + 4.6f * u)), std::max(r, (x + 11.4f * u) - px));
            };
            Fill(im, x, y, x + sz, y + sz, handles, shade);
            // bowl: flat top, round bottom
            auto bowl = [&](float px, float py) {
                const float round = SdRound(px, py, x + 3.6f * u, y + 0.8f * u, 8.8f * u, 9.4f * u, 4.4f * u);
                const float top = SdRound(px, py, x + 3.6f * u, y + 0.8f * u, 8.8f * u, 4.0f * u, 0.4f * u);
                return std::min(round, top);
            };
            Fill(im, x, y, x + sz, y + sz, bowl, shade);
            // rim and glint
            Fill(im, x, y, x + sz, y + 2 * u, [&](float px, float py) { return SdRound(px, py, x + 3.0f * u, y + 0.4f * u, 10.0f * u, 1.3f * u, 0.6f * u); },
                [&](float px, float py) { return Lerp(L, M, (px - x) / sz); });
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { return SdRound(px, py, x + 5.0f * u, y + 2.4f * u, 1.1f * u, 4.6f * u, 0.55f * u); },
                C(255, 255, 255, 0.55f));
            // stem, collar, base
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { return SdRound(px, py, x + 7.1f * u, y + 9.8f * u, 1.8f * u, 2.4f * u, 0.3f * u); }, shade);
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { return SdRound(px, py, x + 5.6f * u, y + 11.8f * u, 4.8f * u, 1.3f * u, 0.5f * u); }, shade);
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { return SdRound(px, py, x + 4.0f * u, y + 13.0f * u, 8.0f * u, 2.6f * u, 0.7f * u); }, shade);
        }

        // The Xbox 360 notification jewel in a box of diameter E at (x, y)
        inline void Jewel(Img& im, float x, float y, float E)
        {
            const float R = E * 0.5f, cx = x + R, cy = y + R;
            Shadow(im, x, y, x + E, y + E, 2.5f, [&](float px, float py) { return SdCircle(px, py, cx, cy + 1.2f, R - 0.5f); }, C(0, 0, 0, 0.7f));
            // silver bezel, lit from the top
            Fill(im, x, y, x + E, y + E, [&](float px, float py) { return SdCircle(px, py, cx, cy, R); },
                [&](float, float py) { return Lerp(C(250, 251, 252), C(132, 138, 146), (py - y) / E); });
            Fill(im, x, y, x + E, y + E, [&](float px, float py) { return SdCircle(px, py, cx, cy, R * 0.86f); },
                [&](float, float py) { return Lerp(C(64, 70, 74), C(196, 200, 206), (py - y) / E); });
            // the green orb: radial light from the upper left
            Fill(im, x, y, x + E, y + E, [&](float px, float py) { return SdCircle(px, py, cx, cy, R * 0.80f); },
                [&](float px, float py) {
                    const float k = Len(px - (cx - R * 0.28f), py - (cy - R * 0.32f)) / (R * 1.25f);
                    return k < 0.5f ? Lerp(C(176, 240, 96), C(74, 182, 44), k / 0.5f) : Lerp(C(74, 182, 44), C(10, 84, 12), (k - 0.5f) / 0.5f);
                });
            // the X: two strokes, wide in the middle and pointed at the ends, dark edge then silver
            const float a = R * 0.44f;
            auto xs = [&](float px, float py, float grow) {
                auto stroke = [&](float sx, float sy) {
                    const float h1 = SdTaper(px, py, cx, cy, cx + sx * a, cy + sy * a, R * 0.13f + grow, R * 0.035f + grow);
                    const float h2 = SdTaper(px, py, cx, cy, cx - sx * a, cy - sy * a, R * 0.13f + grow, R * 0.035f + grow);
                    return std::min(h1, h2);
                };
                return std::min(stroke(1, 1), stroke(1, -1));
            };
            Fill(im, x, y, x + E, y + E, [&](float px, float py) { return xs(px, py, R * 0.045f); }, C(16, 74, 14, 0.85f));
            Fill(im, x, y, x + E, y + E, [&](float px, float py) { return xs(px, py, 0.0f); },
                [&](float, float py) { return Lerp(C(255, 255, 255), C(196, 204, 198), (py - (cy - a)) / (2 * a)); });
            // glass gloss over the top of the orb
            Fill(im, x, y, x + E, y + E,
                [&](float px, float py) { return std::max(SdEllipse(px, py, cx, cy - R * 0.40f, R * 0.56f, R * 0.34f), SdCircle(px, py, cx, cy, R * 0.80f)); },
                [&](float, float py) { return C(255, 255, 255, 0.5f * std::clamp(1.0f - (py - (cy - R * 0.74f)) / (R * 0.62f), 0.0f, 1.0f)); });
        }

        // The Xbox One / Series achievement glyph: an outlined trophy, white, in an S x S box
        inline void XboxCup(Img& im, float x, float y, float S, const Col& c)
        {
            const float t = std::max(1.2f, S * 0.075f) * 0.5f;
            auto bowl = [&](float px, float py) {
                return std::min(SdRound(px, py, x + 0.25f * S, y + 0.10f * S, 0.50f * S, 0.52f * S, 0.25f * S),
                                SdRound(px, py, x + 0.25f * S, y + 0.10f * S, 0.50f * S, 0.22f * S, 0.02f * S));
            };
            Fill(im, x, y, x + S, y + S, [&](float px, float py) { return fabsf(bowl(px, py)) - t; }, c);
            auto handle = [&](float px, float py, float hx, bool left) {
                const float ring = fabsf(SdCircle(px, py, hx, y + 0.27f * S, 0.115f * S)) - t;
                return std::max(ring, left ? px - (x + 0.25f * S) : (x + 0.75f * S) - px);
            };
            Fill(im, x, y, x + S, y + S, [&](float px, float py) { return std::min(handle(px, py, x + 0.25f * S, true), handle(px, py, x + 0.75f * S, false)); }, c);
            Fill(im, x, y, x + S, y + S, [&](float px, float py) { return SdRound(px, py, x + 0.5f * S - t, y + 0.62f * S, 2 * t, 0.17f * S, 0.0f); }, c);
            Fill(im, x, y, x + S, y + S, [&](float px, float py) { return fabsf(SdRound(px, py, x + 0.31f * S, y + 0.79f * S, 0.38f * S, 0.11f * S, 0.02f * S)) - t; }, c);
        }

        // ---- Upload --------------------------------------------------------------------------------------------

        struct Layer { Texture t; int w = 0, h = 0; };

        inline Layer Upload(const Img& im)
        {
            Layer l;
            int W = 1, H = 1;
            while (W < im.w) W <<= 1;
            while (H < im.h) H <<= 1;
            if (W > 2048 || H > 2048) return l;
            std::vector<uint8_t> bgra((size_t)W * H * 4, 0);
            for (int y = 0; y < im.h; y++)
                for (int x = 0; x < im.w; x++)
                {
                    const float* q = &im.p[((size_t)y * im.w + x) * 4];
                    if (q[3] <= 0.0f) continue;
                    uint8_t* o = &bgra[((size_t)y * W + x) * 4];
                    auto u8 = [](float v) { return (uint8_t)std::clamp((int)lroundf(v * 255.0f), 0, 255); };
                    o[0] = u8(q[2] / q[3]);
                    o[1] = u8(q[1] / q[3]);
                    o[2] = u8(q[0] / q[3]);
                    o[3] = u8(q[3]);
                }
            l.t.tex = CreateEngineTexture(bgra, W, H, true, true);
            if (l.t.tex) { l.t.w = W; l.t.h = H; l.w = im.w; l.h = im.h; }
            return l;
        }

        inline void Release(Layer& l)
        {
            if (l.t.tex) l.t.tex->ObjectFlags &= ~RF_RootSet; // the next garbage collection frees it
            l = Layer{};
        }

        // ---- Popups --------------------------------------------------------------------------------------------

        struct Popup
        {
            int style = -1, id = -1;
            float s = 0.0f;
            std::wstring name;
            int w = 0, h = 0, m = 0; // card size, and the shadow margin around it in every layer
            int textX = 0;           // Xbox: where the text layer starts, from the card's left edge
            Layer bg, emblem, text;
            bool ok = false;
        };

        inline std::vector<Popup> g_popups;

        inline std::wstring XboxScoreLine(int id, const std::wstring& name, bool series)
        {
            const int gs = GamerscoreOf(id);
            if (gs <= 0) return name;
            return series ? std::to_wstring(gs) + L"  " + name : std::to_wstring(gs) + L"G - " + name;
        }

        inline void BuildXbox(Popup& p, bool series)
        {
            const float s = p.s;
            const int px1 = (int)lroundf((series ? 15.0f : 16.0f) * s), px2 = (int)lroundf(19.0f * s);
            p.h = (int)lroundf((series ? 72.0f : 66.0f) * s);
            const float r = p.h * 0.5f;
            p.m = (int)lroundf(10.0f * s);
            p.textX = (int)lroundf(p.h + (series ? 4.0f : 6.0f) * s);
            const std::wstring head = L"Achievement unlocked";
            const int gs = GamerscoreOf(p.id);
            const float gIcon = series && gs > 0 ? px2 * 1.05f : 0.0f; // the circled G before the score
            const std::wstring line = XboxScoreLine(p.id, p.name, series);
            const float want = std::max((float)Measure(head, px1, false).w, Measure(line, px2, false).w + gIcon + (gIcon > 0 ? 5 * s : 0));
            p.w = (int)std::clamp(p.textX + want + r * 0.75f, (series ? 340.0f : 320.0f) * s, (series ? 640.0f : 620.0f) * s);
            const float m = (float)p.m, W = (float)p.w, H = (float)p.h;

            // background pill (with its shadow) at (m, m)
            Img bg(p.w + 2 * p.m, p.h + 2 * p.m);
            Shadow(bg, m, m + 3 * s, m + W, m + H + 3 * s, 7 * s, [&](float px, float py) { return SdRound(px, py, m, m + 3 * s, W, H, r); }, C(0, 0, 0, 0.55f));
            if (!series)
            {
                Fill(bg, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, r); },
                    [&](float, float py) { return Lerp(C(160, 162, 166, 0.97f), C(58, 60, 64, 0.97f), (py - m) / H); });
                const float i = 2.0f * s;
                Fill(bg, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m + i, m + i, W - 2 * i, H - 2 * i, r - i); },
                    [&](float, float py) {
                        const float k = (py - m) / H;
                        return k < 0.5f ? Lerp(C(92, 94, 98, 0.97f), C(34, 35, 38, 0.97f), k / 0.5f) : Lerp(C(34, 35, 38, 0.97f), C(12, 12, 14, 0.97f), (k - 0.5f) / 0.5f);
                    });
                // gloss on the upper half
                Fill(bg, m, m, m + W, m + H * 0.5f,
                    [&](float px, float py) { return std::max(SdRound(px, py, m + i, m + i, W - 2 * i, H - 2 * i, r - i), py - (m + H * 0.48f)); },
                    [&](float, float py) { return C(255, 255, 255, 0.13f - 0.10f * (py - m) / (H * 0.5f)); });
            }
            else
            {
                Fill(bg, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, r); }, C(32, 32, 32, 0.97f));
                Fill(bg, m, m, m + W, m + H, [&](float px, float py) { return fabsf(SdRound(px, py, m, m, W, H, r)) - 0.5f; }, C(255, 255, 255, 0.07f));
            }
            p.bg = Upload(bg);

            // emblem: drawn scaled by the pop animation
            const int E = p.h;
            Img em(E + 2 * p.m, E + 2 * p.m);
            if (!series)
                Jewel(em, m + 4 * s, m + 4 * s, E - 8 * s);
            else
            {
                Fill(em, m, m, m + E, m + E, [&](float px, float py) { return SdCircle(px, py, m + E * 0.5f, m + E * 0.5f, E * 0.5f); },
                    [&](float, float py) { return Lerp(C(24, 140, 24), C(14, 112, 14), (py - m) / E); });
                const float S = E * 0.50f;
                XboxCup(em, m + (E - S) * 0.5f, m + (E - S) * 0.5f, S, C(255, 255, 255));
            }
            p.emblem = Upload(em);

            // text, from textX to the right end
            const int tw = std::max(1, p.w - p.textX);
            Img tx(tw, p.h);
            int n1 = px1, n2 = px2;
            const float maxW = tw - r * 0.6f - gIcon - (gIcon > 0 ? 5 * s : 0);
            const std::wstring fitted = Fit(line, maxW, n2, false);
            const Metrics a = Measure(head, n1, false), b = Measure(fitted, n2, false);
            const float gap = -0.12f * n2;
            const float top = floorf((H - (a.h + b.h + gap)) * 0.5f);
            Text(tx, head, 0, top, n1, false, series ? C(204, 204, 204) : C(218, 218, 218));
            float lx = 0.0f;
            const float ly = top + a.h + gap;
            if (gIcon > 0)
            {
                // Series gamerscore glyph: a ring with a G
                const float gr = gIcon * 0.5f, gcx = gr, gcy = ly + b.ascent - n2 * 0.36f;
                Fill(tx, 0, gcy - gr, gIcon, gcy + gr, [&](float px, float py) { return fabsf(SdCircle(px, py, gcx, gcy, gr - 1.0f)) - std::max(0.7f, s * 0.9f); }, C(255, 255, 255));
                const int gp = std::max(6, (int)lroundf(gIcon * 0.62f));
                const Metrics gm = Measure(L"G", gp, true);
                Text(tx, L"G", gcx - gm.w * 0.5f, gcy - gm.h * 0.5f, gp, true, C(255, 255, 255));
                lx = gIcon + 5 * s;
            }
            Text(tx, fitted, lx, ly, n2, false, C(255, 255, 255));
            p.text = Upload(tx);
            p.ok = p.bg.t.tex && p.emblem.t.tex && p.text.t.tex;
        }

        inline void BuildPlayStation(Popup& p)
        {
            const float s = p.s;
            const int grade = GradeOf(p.id);
            p.m = (int)lroundf(10.0f * s);
            const float m = (float)p.m;
            switch (p.style)
            {
                case 3: p.w = (int)lroundf(330 * s); p.h = (int)lroundf(62 * s); break;
                case 4: p.w = (int)lroundf(400 * s); p.h = (int)lroundf(74 * s); break;
                default: p.w = (int)lroundf(400 * s); p.h = (int)lroundf(80 * s); break;
            }
            const float W = (float)p.w, H = (float)p.h;
            Img im(p.w + 2 * p.m, p.h + 2 * p.m);
            const std::wstring gname = GradeName(grade);

            if (p.style == 3) // PS3 XMB: see-through black box, thin light edge
            {
                const float rr = 5 * s;
                Shadow(im, m, m + 2 * s, m + W, m + H + 2 * s, 6 * s, [&](float px, float py) { return SdRound(px, py, m, m + 2 * s, W, H, rr); }, C(0, 0, 0, 0.35f));
                Fill(im, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, rr); },
                    [&](float, float py) { return Lerp(C(44, 44, 48, 0.86f), C(6, 6, 8, 0.86f), (py - m) / H); });
                Fill(im, m, m, m + W, m + H, [&](float px, float py) { return fabsf(SdRound(px, py, m + 0.5f, m + 0.5f, W - 1, H - 1, rr)) - 0.5f; }, C(170, 170, 176, 0.55f));
                const int is = (int)lroundf(48 * s);
                const float ix = m + 7 * s, iy = floorf(m + (H - is) * 0.5f);
                Icon(im, p.id, ix, iy, is, 0.0f);
                const float tx = ix + is + 10 * s;
                int hp = (int)lroundf(14 * s), np = (int)lroundf(15 * s);
                const float cup = 16 * s;
                const std::wstring name = Fit(p.name, m + W - 10 * s - (tx + cup + 6 * s), np, false);
                const Metrics a = Measure(L"You have earned a trophy.", hp, false), b = Measure(name, np, false);
                const float top = floorf(m + (H - (a.h + b.h)) * 0.5f);
                Text(im, L"You have earned a trophy.", tx, top, hp, false, C(232, 232, 232));
                Cup(im, tx, top + a.h + (b.h - cup) * 0.5f, cup, grade);
                Text(im, name, tx + cup + 6 * s, top + a.h, np, false, C(255, 255, 255));
            }
            else if (p.style == 4) // PS4: charcoal box, square corners
            {
                Shadow(im, m, m + 3 * s, m + W, m + H + 3 * s, 8 * s, [&](float px, float py) { return SdRound(px, py, m, m + 3 * s, W, H, 1.0f); }, C(0, 0, 0, 0.5f));
                Fill(im, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, 1.0f); },
                    [&](float, float py) { return Lerp(C(54, 56, 62, 0.96f), C(28, 29, 33, 0.96f), (py - m) / H); });
                Fill(im, m, m, m + W, m + 1.5f * s, [&](float px, float py) { return SdRound(px, py, m, m, W, std::max(1.0f, s), 0.0f); }, C(120, 122, 130, 0.8f));
                const int is = (int)lroundf(58 * s);
                const float ix = m + 8 * s, iy = floorf(m + (H - is) * 0.5f);
                Icon(im, p.id, ix, iy, is, 0.0f);
                const float tx = ix + is + 14 * s;
                int np = (int)lroundf(18 * s), sp = (int)lroundf(15 * s);
                const float cup = 18 * s;
                const std::wstring name = Fit(p.name, m + W - 12 * s - (tx + cup + 7 * s), np, false);
                const Metrics a = Measure(name, np, false), b = Measure(L"You've earned a trophy.", sp, false);
                const float top = floorf(m + (H - (a.h + b.h + 2 * s)) * 0.5f);
                Cup(im, tx, top + (a.h - cup) * 0.5f, cup, grade);
                Text(im, name, tx + cup + 7 * s, top, np, false, C(255, 255, 255));
                Text(im, L"You've earned a trophy.", tx, top + a.h + 2 * s, sp, false, C(178, 182, 192));
            }
            else // PS5: rounded slate card, rounded trophy art
            {
                const float rr = 16 * s;
                Shadow(im, m, m + 4 * s, m + W, m + H + 4 * s, 9 * s, [&](float px, float py) { return SdRound(px, py, m, m + 4 * s, W, H, rr); }, C(0, 0, 0, 0.55f));
                Fill(im, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, rr); }, C(40, 41, 46, 0.97f));
                Fill(im, m, m, m + W, m + H, [&](float px, float py) { return fabsf(SdRound(px, py, m, m, W, H, rr)) - 0.5f; }, C(255, 255, 255, 0.06f));
                const int is = (int)lroundf(56 * s);
                const float ix = m + 12 * s, iy = floorf(m + (H - is) * 0.5f);
                Icon(im, p.id, ix, iy, is, 8 * s);
                const float tx = ix + is + 16 * s;
                int np = (int)lroundf(18 * s), sp = (int)lroundf(14 * s);
                const float cup = 16 * s;
                const std::wstring name = Fit(p.name, m + W - 16 * s - tx, np, false);
                const std::wstring g = gname + L" trophy earned";
                const Metrics a = Measure(name, np, false), b = Measure(g, sp, false);
                const float top = floorf(m + (H - (a.h + b.h + 4 * s)) * 0.5f);
                Text(im, name, tx, top, np, false, C(255, 255, 255));
                Cup(im, tx, top + a.h + 4 * s + (b.h - cup) * 0.5f, cup, grade);
                Text(im, g, tx + cup + 6 * s, top + a.h + 4 * s, sp, false, C(192, 192, 200));
            }
            p.bg = Upload(im);
            p.ok = p.bg.t.tex != nullptr;
        }

        // Steam (Big Picture / Game Mode) achievement toast, after the Steam client's own template (steamui sp.css,
        // ShortTemplate + TwoLine): a square-cornered #0e141b card with a soft black shadow, the 40 px achievement
        // image flush left, a 13 px trophy glyph + the name (Motiva Sans 500, 11 px), the description in #b8bcbf
        // (12 px, up to two lines). Drawn 1.6x Steam's size so it matches the other popups.
        inline std::wstring Ellipsize(const std::wstring& t, float maxW, int px)
        {
            if (Measure(t, px, false).w <= maxW) return t;
            std::wstring cut = t;
            while (!cut.empty() && Measure(cut + L"…", px, false).w > maxW) cut.pop_back();
            while (!cut.empty() && cut.back() == L' ') cut.pop_back();
            return cut + L"…";
        }

        inline std::vector<std::wstring> WrapTwo(const std::wstring& t, float maxW, int px)
        {
            std::vector<std::wstring> words;
            std::wstring w;
            for (wchar_t ch : t) { if (ch == L' ') { if (!w.empty()) words.push_back(w); w.clear(); } else w += ch; }
            if (!w.empty()) words.push_back(w);
            std::vector<std::wstring> lines;
            std::wstring line;
            size_t i = 0;
            for (; i < words.size(); i++)
            {
                const std::wstring cand = line.empty() ? words[i] : line + L" " + words[i];
                if (line.empty() || Measure(cand, px, false).w <= maxW) line = cand;
                else break;
            }
            if (!line.empty()) lines.push_back(Ellipsize(line, maxW, px));
            std::wstring rest;
            for (; i < words.size(); i++) rest += (rest.empty() ? L"" : L" ") + words[i];
            if (!rest.empty()) lines.push_back(Ellipsize(rest, maxW, px));
            return lines;
        }

        inline void Trophy(Img& im, float x, float y, float sz, const Col& c)
        {
            const float k = sz / 13.0f, lw = std::max(0.8f, 1.1f * k);
            auto at = [&](float px, float py) { return std::make_pair((px - x) / k, (py - y) / k); };
            // cup bowl (filled), two handle rings, stem, base
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { auto [u, v] = at(px, py);
                return std::min(SdRound(u, v, 3.5f, 0.5f, 6.0f, 6.5f, 2.6f), SdRound(u, v, 3.5f, 0.5f, 6.0f, 3.0f, 0.3f)) * k; }, c);
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { auto [u, v] = at(px, py);
                return std::min(fabsf(SdCircle(u, v, 3.4f, 3.2f, 2.0f)), fabsf(SdCircle(u, v, 9.6f, 3.2f, 2.0f))) * k - lw * 0.5f; }, c);
            Fill(im, x, y, x + sz, y + sz, [&](float px, float py) { auto [u, v] = at(px, py);
                return std::min(SdRound(u, v, 5.8f, 6.5f, 1.4f, 3.2f, 0.2f), SdRound(u, v, 3.6f, 9.6f, 5.8f, 2.2f, 0.6f)) * k; }, c);
        }

        inline void BuildSteam(Popup& p)
        {
            const float s = p.s, u = 1.6f * s;
            p.m = (int)lroundf(16 * s);
            const float m = (float)p.m;
            const float logo = floorf(40 * u), cx = logo + 12 * u, glyph = 13 * u;
            p.w = (int)lroundf(300 * u);
            const float W = (float)p.w, textW = W - cx - 10 * u;
            const int tp = std::max(8, (int)lroundf(11.5f * u)), bp = std::max(8, (int)lroundf(12 * u));
            const std::wstring desc = DescOf((size_t)std::max(p.id, 0));
            const std::vector<std::wstring> lines = WrapTwo(desc, textW, bp);
            const float headH = 14 * u, lineH = 16 * u;
            p.h = (int)lroundf(lines.size() >= 2 ? 60 * u : 44 * u);
            const float H = (float)p.h;
            Img im(p.w + 2 * p.m, p.h + 2 * p.m);
            Shadow(im, m, m, m + W, m + H, 14 * s, [&](float px, float py) { return SdRound(px, py, m, m, W, H, 0.5f); }, C(0, 0, 0, 0.5f));
            Fill(im, m, m, m + W, m + H, [&](float px, float py) { return SdRound(px, py, m, m, W, H, 0.5f); }, C(14, 20, 27));
            Icon(im, p.id, m, floorf(m + (H - logo) * 0.5f), (int)logo, 0.0f);
            const float block = headH + lines.size() * lineH;
            const float top = floorf(m + (H - block) * 0.5f);
            const float tx = m + cx;
            Trophy(im, tx, top + (headH - glyph) * 0.5f, glyph, C(255, 255, 255));
            int np = tp;
            const std::wstring name = Ellipsize(p.name, textW - glyph - 8 * u, np);
            const Metrics nm = Measure(name, np, false);
            Text(im, name, tx + glyph + 8 * u, top + (headH - nm.h) * 0.5f, np, false, C(255, 255, 255));
            for (size_t i = 0; i < lines.size(); i++)
            {
                const Metrics lm = Measure(lines[i], bp, false);
                Text(im, lines[i], tx, top + headH + i * lineH + (lineH - lm.h) * 0.5f, bp, false, C(184, 188, 191));
            }
            p.bg = Upload(im);
            p.ok = p.bg.t.tex != nullptr;
        }

        inline const Popup* Get(float s, int style, int id, const std::wstring& name)
        {
            for (Popup& p : g_popups)
                if (p.style == style && p.id == id && p.s == s && p.name == name) return p.ok ? &p : nullptr;
            if (g_popups.size() >= 8) // style previews in the menu make new ones: let the oldest go
            {
                Release(g_popups.front().bg); Release(g_popups.front().emblem); Release(g_popups.front().text);
                g_popups.erase(g_popups.begin());
            }
            Popup p;
            p.style = style; p.id = id; p.s = s; p.name = name;
            const ULONGLONG t0 = GetTickCount64();
            if (style == 6) BuildSteam(p);
            else if (style == 1 || style == 2) BuildXbox(p, style == 2);
            else BuildPlayStation(p);
            AliceMod::LogF("[popup] style %d art for #%d painted in %llu ms%s", style, id, GetTickCount64() - t0, p.ok ? "" : " (texture upload failed, shapes used)");
            g_popups.push_back(std::move(p));
            return g_popups.back().ok ? &g_popups.back() : nullptr;
        }

        inline void DrawLayer(DrawCtx& d, const Layer& l, float x, float y, float alpha, int u0 = 0, int u1 = -1)
        {
            if (!l.t.tex || alpha <= 0.0f) return;
            if (u1 < 0) u1 = l.w;
            if (u1 <= u0) return;
            DrawTex(d, l.t, x, y, (float)(u1 - u0), (float)l.h, (float)u0, 0.0f, (float)(u1 - u0), (float)l.h, WithAlpha(kWhite, alpha));
        }

        inline void DrawLayerScaled(DrawCtx& d, const Layer& l, float cx, float cy, float scale, float alpha)
        {
            if (!l.t.tex || alpha <= 0.0f || scale <= 0.01f) return;
            const float w = l.w * scale, h = l.h * scale;
            DrawTex(d, l.t, floorf(cx - w * 0.5f), floorf(cy - h * 0.5f), w, h, 0.0f, 0.0f, (float)l.w, (float)l.h, WithAlpha(kWhite, alpha));
        }

        // Draws a painted popup with its card's top-left at (x, y); t = ms since it appeared
        inline void Draw(DrawCtx& d, const Popup& p, float x, float y, float alpha, float t)
        {
            const float m = (float)p.m;
            if (p.style == 1 || p.style == 2)
            {
                const bool series = p.style == 2;
                const float r = p.h * 0.5f;
                const float grow = EaseOut((t - (series ? 450.0f : 200.0f)) / (series ? 350.0f : 300.0f));
                const int pw = (int)floorf(p.h + (p.w - p.h) * grow);
                if (!series || grow > 0.0f)
                {
                    // the pill grows to the right: its left part up to the right cap, then the cap moved along
                    const int cut = p.m + pw - (int)r;
                    DrawLayer(d, p.bg, x - m, y - m, alpha, 0, cut);
                    DrawLayer(d, p.bg, x - m + cut, y - m, alpha, p.m + p.w - (int)r, p.bg.w);
                }
                float pop = std::clamp(t / (series ? 260.0f : 200.0f), 0.0f, 1.0f);
                pop = pop < 1.0f ? (series ? sinf(pop * 1.9f) * 1.06f : 0.6f + 0.55f * sinf(pop * 2.0f)) : 1.0f;
                float scale = std::min(pop, series ? 1.06f : 1.08f);
                if (series && grow > 0.0f) scale *= (r - 6.0f * p.s * grow) / r; // the circle settles inside the pill
                DrawLayerScaled(d, p.emblem, x + r, y + r, scale, alpha);
                const float ta = alpha * std::clamp((t - (series ? 700.0f : 420.0f)) / (series ? 200.0f : 180.0f), 0.0f, 1.0f);
                DrawLayer(d, p.text, x + p.textX, y, ta);
                return;
            }
            DrawLayer(d, p.bg, x - m, y - m, alpha);
        }
    }
