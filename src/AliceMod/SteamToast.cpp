// AliceMod: the "Steam" popup style. Shows an unlock as Steam's own achievement toast (Game Mode / Big Picture): the
// mod asks the Steam client to show it, so it looks, sounds and stacks exactly like a real Steam unlock.
//
// How: the Steam client's UI runs in CEF, and SteamOS keeps its remote debugging port open on 127.0.0.1:8080 (the
// port Decky Loader uses). The UI's NotificationStore takes the same message Steam gets for a real unlock,
// CClientNotificationAchievement (type 5): achievement id, app id, name, description, image URL, achieved, unlock
// time. We send one with Runtime.evaluate over the DevTools websocket. Nothing is unlocked on Steam's servers and
// nothing reaches the user's profile: it is only the toast. Wine's loopback is the host's, so this works from Proton.
// If the port is closed (desktop Steam without CEF debugging), Show() returns false and the mod draws its own popup.

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdint>

#pragma comment(lib, "ws2_32.lib")

namespace AliceMod
{
	void LogF(const char* fmt, ...);

	namespace SteamToast
	{
		namespace
		{
			std::string Utf8(const std::wstring& w)
			{
				if (w.empty()) return {};
				const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
				std::string s(n, '\0');
				WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
				return s;
			}

			std::string Json(const std::string& s) // a JSON (and so JavaScript) string literal
			{
				std::string o = "\"";
				for (unsigned char c : s)
				{
					switch (c)
					{
					case '"': o += "\\\""; break;
					case '\\': o += "\\\\"; break;
					case '\n': o += "\\n"; break;
					case '\r': o += "\\r"; break;
					case '\t': o += "\\t"; break;
					default:
						if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
						else o += (char)c;
					}
				}
				return o + "\"";
			}

			std::string Base64(const std::vector<unsigned char>& d)
			{
				static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
				std::string o;
				o.reserve((d.size() + 2) / 3 * 4);
				for (size_t i = 0; i < d.size(); i += 3)
				{
					const uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < d.size() ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
					o += t[v >> 18 & 63]; o += t[v >> 12 & 63];
					o += i + 1 < d.size() ? t[v >> 6 & 63] : '=';
					o += i + 2 < d.size() ? t[v & 63] : '=';
				}
				return o;
			}

			std::vector<unsigned char> ReadFile(const std::wstring& path)
			{
				std::vector<unsigned char> d;
				FILE* f = _wfopen(path.c_str(), L"rb");
				if (!f) return d;
				fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
				if (n > 0 && n < 4 * 1024 * 1024) { d.resize(n); if (fread(d.data(), 1, n, f) != (size_t)n) d.clear(); }
				fclose(f);
				return d;
			}

			struct Sock
			{
				SOCKET s = INVALID_SOCKET;
				~Sock() { if (s != INVALID_SOCKET) closesocket(s); }
				bool Open(int port)
				{
					s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
					if (s == INVALID_SOCKET) return false;
					DWORD tmo = 1500;
					setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
					setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof(tmo));
					sockaddr_in a{};
					a.sin_family = AF_INET;
					a.sin_port = htons((u_short)port);
					a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
					return connect(s, (sockaddr*)&a, sizeof(a)) == 0;
				}
				bool Send(const std::string& d)
				{
					size_t off = 0;
					while (off < d.size())
					{
						const int n = send(s, d.data() + off, (int)std::min<size_t>(d.size() - off, 65536), 0);
						if (n <= 0) return false;
						off += n;
					}
					return true;
				}
				std::string Recv(size_t want = 0) // until `want` bytes, or the peer closes / times out
				{
					std::string o;
					char b[8192];
					for (;;)
					{
						const int n = recv(s, b, sizeof(b), 0);
						if (n <= 0) break;
						o.append(b, n);
						if (want && o.size() >= want) break;
					}
					return o;
				}
			};

			// The DevTools websocket path of the Steam UI's shared JS context, from http://127.0.0.1:8080/json
			std::string FindContext(std::string& err)
			{
				Sock k;
				if (!k.Open(8080)) { err = "port 8080 closed (Steam's CEF debugging is off)"; return {}; }
				k.Send("GET /json HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nConnection: close\r\n\r\n");
				const std::string r = k.Recv();
				const size_t t = r.find("\"SharedJSContext\"");
				if (t == std::string::npos) { err = "no SharedJSContext in /json"; return {}; }
				const size_t o0 = r.rfind('{', t), o1 = r.find('}', t);
				const std::string obj = r.substr(o0, o1 - o0);
				const size_t u = obj.find("ws://127.0.0.1:8080");
				if (u == std::string::npos) { err = "no websocket URL for SharedJSContext"; return {}; }
				const size_t p = u + strlen("ws://127.0.0.1:8080");
				return obj.substr(p, obj.find('"', p) - p);
			}

			std::string Frame(const std::string& payload) // a masked text frame (client to server)
			{
				std::string f;
				f += (char)0x81;
				const size_t n = payload.size();
				if (n < 126) f += (char)(0x80 | n);
				else if (n < 65536) { f += (char)(0x80 | 126); f += (char)(n >> 8); f += (char)(n & 255); }
				else { f += (char)(0x80 | 127); for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i) & 255); }
				const unsigned char mask[4] = { 0x5a, 0x1c, 0xe3, 0x77 };
				f.append((const char*)mask, 4);
				for (size_t i = 0; i < n; i++) f += (char)(payload[i] ^ mask[i & 3]);
				return f;
			}
		}

		bool Show(const std::string& achId, const std::wstring& name, const std::wstring& desc, const std::wstring& iconPath)
		{
			static bool s_wsa = [] { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }();
			if (!s_wsa) { LogF("[steam] winsock unavailable: drawing the popup"); return false; }

			std::string err;
			const std::string path = FindContext(err);
			if (path.empty()) { LogF("[steam] %s: drawing the popup", err.c_str()); return false; }

			const std::vector<unsigned char> png = ReadFile(iconPath);
			const std::string image = png.empty() ? "" : "data:image/png;base64," + Base64(png);

			// CClientNotificationAchievement, encoded field by field (1 id, 2 appid, 3 name, 4 description,
			// 5 image_url, 6 achieved, 7 rtime_unlocked), then handed to the store as notification type 5.
			const std::string js =
				"(() => { const ns = window.NotificationStore; if (!ns || !ns.OnNotification) throw new Error('no NotificationStore');"
				" const enc = new TextEncoder(), out = [];"
				" const v = x => { x = x >>> 0; while (x > 127) { out.push((x & 127) | 128); x >>>= 7; } out.push(x); };"
				" const s = (n, t) => { const b = enc.encode(t); v(n << 3 | 2); v(b.length); for (const c of b) out.push(c); };"
				" const u = (n, x) => { v(n << 3); v(x); };"
				" s(1, " + Json(achId) + "); u(2, 19680); s(3, " + Json(Utf8(name)) + "); s(4, " + Json(Utf8(desc)) + ");"
				" s(5, " + Json(image) + "); u(6, 1); u(7, Math.floor(Date.now() / 1000));"
				" ns.OnNotification(ns.m_nNextTestNotificationID++, 5, new Uint8Array(out)); return 'shown'; })()";
			const std::string msg = "{\"id\":1,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":" + Json(js) +
				",\"returnByValue\":true}}";

			Sock k;
			if (!k.Open(8080)) { LogF("[steam] reconnect failed: drawing the popup"); return false; }
			k.Send("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				"Sec-WebSocket-Key: QWxpY2VSZURlY2tlZDE5Ng==\r\nSec-WebSocket-Version: 13\r\n\r\n");
			std::string hs;
			char c;
			while (hs.find("\r\n\r\n") == std::string::npos && recv(k.s, &c, 1, 0) == 1) hs += c;
			if (hs.find(" 101 ") == std::string::npos) { LogF("[steam] websocket refused: drawing the popup"); return false; }
			if (!k.Send(Frame(msg))) { LogF("[steam] send failed: drawing the popup"); return false; }
			std::string reply;
			char b[4096];
			while (reply.find("\"id\":1") == std::string::npos || reply.find("}}") == std::string::npos)
			{
				const int n = recv(k.s, b, sizeof(b), 0);
				if (n <= 0) break;
				reply.append(b, n);
			}
			const bool ok = reply.find("\"shown\"") != std::string::npos;
			if (!ok) LogF("[steam] Steam did not show it (%s): drawing the popup", reply.empty() ? "no reply" : reply.substr(0, 160).c_str());
			return ok;
		}
	}
}
