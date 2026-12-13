#include "../third_party/json.hpp"
#include <fstream>
#pragma once
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <objbase.h>
#include <dwmapi.h>
#include <bcrypt.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include "../third_party/WebView2.h"
#include "config.hpp"
#include "console_hub.hpp"
#include "http_server.hpp"

#include <atomic>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>

namespace tsb {

namespace win_gui {

inline constexpr UINT WM_TRAYICON     = WM_APP + 1;
inline constexpr UINT WM_TSB_NAVIGATE = WM_APP + 2;
inline constexpr UINT WM_TSB_POST_MSG = WM_APP + 3;
inline constexpr UINT WM_TSB_WEBRES_DONE = WM_APP + 4;
inline constexpr const wchar_t* kVirtualOriginW = L"https://tsb.app.internal";
inline constexpr const char* kVirtualOriginA = "https://tsb.app.internal";
inline constexpr UINT ID_SHOW_WINDOW  = 1002;
inline constexpr UINT ID_EXIT_APP     = 1003;

inline constexpr DWORD kDwmwaCaptionColor    = 35;
inline constexpr DWORD kDwmwaTextColor       = 36;
inline constexpr DWORD kColorTitleBarNavy    = 0x00743A0E; // #0E3A74 (BGR)
inline constexpr DWORD kColorTitleTextPink   = 0x008043FF; // #FF4380 (BGR)

inline constexpr const wchar_t* kLoadingHtml =
    L"<!DOCTYPE html>"
    L"<html><head><style>"
    L"*{margin:0;padding:0;box-sizing:border-box}"
    L"body{background:#1a1a2e;color:#eaeaea;font-family:'Segoe UI',sans-serif;"
    L"display:flex;align-items:center;justify-content:center;height:100vh}"
    L".wrap{text-align:center}"
    L"h1{font-size:1.8rem;margin-bottom:1rem;color:#e94560}"
    L".spinner{width:48px;height:48px;margin:1.5rem auto;border:4px solid #2a2a4a;"
    L"border-top:4px solid #e94560;border-radius:50%;animation:spin 0.8s linear infinite}"
    L"@keyframes spin{to{transform:rotate(360deg)}}"
    L"p{color:#a0a0a0;font-size:0.95rem}"
    L"</style></head><body>"
    L"<div class=\"wrap\">"
    L"<h1>TeleStream Bot</h1>"
    L"<div class=\"spinner\"></div>"
    L"<p>Starting server&#8230;</p>"
    L"</div></body></html>";

struct GuiState {
    HWND hwnd = nullptr;
    HICON hIcon = nullptr;
    NOTIFYICONDATAW nid{};
    bool tray_added = false;
    int port = 8080;
    ConsoleHub* hub = nullptr;
    HttpServer* server = nullptr;
    std::string ipc_token;
    ICoreWebView2Environment* env = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    bool webview_ready = false;
    bool server_ready = false;
    bool fallback_launched = false;
    std::atomic<bool> quitting{false};
};

inline GuiState g_gui;

inline std::string generate_ipc_csprng_token() {
    unsigned char buf[32]{};
    if (BCryptGenRandom(nullptr, buf, sizeof(buf), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        // Fallback high-resolution entropy if BCrypt fails
        auto t = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        for (size_t i = 0; i < sizeof(buf); ++i) {
            buf[i] = static_cast<unsigned char>((t >> ((i % 8) * 8)) ^ (i * 131 + 17));
        }
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (unsigned char b : buf) {
        out.push_back(kHex[(b >> 4) & 0x0F]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

inline bool constant_time_equals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

inline void post_json_to_webview_async(const std::string& json_payload) {
    if (g_gui.quitting.load(std::memory_order_relaxed) || !g_gui.hwnd) return;
    auto* heap_str = new std::string(json_payload);
    if (!PostMessageW(g_gui.hwnd, WM_TSB_POST_MSG, 0, reinterpret_cast<LPARAM>(heap_str))) {
        delete heap_str;
    }
}

inline std::string build_native_ipc_shim_js(const std::string& token) {
    return std::string(R"TSB_IPC(
(function() {
  if (window.__TSB_NATIVE_IPC__) return;
  window.__TSB_NATIVE_IPC__ = true;
  const __IPC_TOKEN = ")TSB_IPC") + token + std::string(R"TSB_IPC(";
  const __origFetch = window.fetch ? window.fetch.bind(window) : null;
  const __origWS = window.WebSocket;
  const __pending = new Map();
  const __wsSockets = new Set();
  let __reqSeq = 1;

  if (window.chrome && window.chrome.webview) {
    window.chrome.webview.addEventListener('message', function(ev) {
      let msg = ev.data;
      if (typeof msg === 'string') {
        try { msg = JSON.parse(msg); } catch (_) { return; }
      }
      if (!msg || typeof msg !== 'object') return;
      if (msg.type === 'tsb_ipc_res' && __pending.has(msg.id)) {
        const entry = __pending.get(msg.id);
        __pending.delete(msg.id);
        const hdrs = new Headers({ 'Content-Type': msg.contentType || 'application/json; charset=utf-8' });
        entry.resolve(new Response(msg.body || '', { status: msg.status || 200, headers: hdrs }));
      } else if (msg.type === 'tsb_ipc_ws') {
        const payloadStr = (typeof msg.payload === 'string') ? msg.payload : JSON.stringify(msg.payload);
        __wsSockets.forEach(function(sock) {
          if (sock.readyState === 1) {
            const evObj = { data: payloadStr };
            if (typeof sock.onmessage === 'function') {
              try { sock.onmessage(evObj); } catch (_) {}
            }
            sock._listeners.message.forEach(function(fn) { try { fn(evObj); } catch (_) {} });
          }
        });
      }
    });
  }

  window.fetch = function(input, init) {
    const urlStr = (typeof input === 'string') ? input : (input && input.url ? input.url : String(input || ''));
    const isLocalPath = urlStr.startsWith('/') || urlStr.startsWith('https://tsb.app.internal') || urlStr.startsWith('http://127.0.0.1:') || urlStr.startsWith('http://localhost:');
    if (!isLocalPath || !window.chrome || !window.chrome.webview) {
      return __origFetch ? __origFetch(input, init) : Promise.reject(new Error('fetch unavailable'));
    }
    let target = urlStr;
    if (!target.startsWith('/')) {
      try {
        const u = new URL(urlStr);
        target = u.pathname + u.search;
      } catch (_) {}
    }
    const method = (init && init.method ? String(init.method) : 'GET').toUpperCase();
    let contentType = 'application/json';
    if (init && init.headers) {
      if (init.headers instanceof Headers) {
        contentType = init.headers.get('Content-Type') || contentType;
      } else if (typeof init.headers === 'object') {
        contentType = init.headers['Content-Type'] || init.headers['content-type'] || contentType;
      }
    }
    const sendIpc = function(bodyStr) {
      return new Promise(function(resolve, reject) {
        const id = __reqSeq++;
        __pending.set(id, { resolve, reject });
        try {
          window.chrome.webview.postMessage(JSON.stringify({
            type: 'tsb_ipc_req',
            id: id,
            token: __IPC_TOKEN,
            method: method,
            target: target,
            body: bodyStr,
            contentType: contentType
          }));
        } catch (err) {
          __pending.delete(id);
          reject(err);
        }
      });
    };
    const rawBody = init && init.body !== undefined ? init.body : '';
    if (typeof rawBody === 'string') return sendIpc(rawBody);
    if (rawBody && typeof rawBody.text === 'function') {
      return rawBody.text().then(sendIpc);
    }
    return sendIpc(rawBody ? String(rawBody) : '');
  };

  window.WebSocket = function(url, protocols) {
    const u = String(url || '');
    if (u.indexOf('/ws') === -1 || !window.chrome || !window.chrome.webview) {
      return new __origWS(url, protocols);
    }
    const sock = {
      url: u,
      readyState: 0,
      CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: 3,
      onopen: null, onmessage: null, onclose: null, onerror: null,
      _listeners: { open: [], message: [], close: [], error: [] },
      addEventListener: function(t, fn) { if (this._listeners[t]) this._listeners[t].push(fn); },
      removeEventListener: function(t, fn) { if (this._listeners[t]) this._listeners[t] = this._listeners[t].filter(x => x !== fn); },
      send: function() {},
      close: function() {
        this.readyState = 3;
        __wsSockets.delete(this);
        if (typeof this.onclose === 'function') try { this.onclose({}); } catch (_) {}
      }
    };
    __wsSockets.add(sock);
    setTimeout(function() {
      sock.readyState = 1;
      if (typeof sock.onopen === 'function') try { sock.onopen({}); } catch (_) {}
      sock._listeners.open.forEach(function(fn) { try { fn({}); } catch (_) {} });
    }, 10);
    return sock;
  };
  window.WebSocket.CONNECTING = 0;
  window.WebSocket.OPEN = 1;
  window.WebSocket.CLOSING = 2;
  window.WebSocket.CLOSED = 3;
})();
)TSB_IPC");
}

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline std::wstring get_exe_dir_w() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    std::wstring full(buf, len);
    auto pos = full.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : full.substr(0, pos);
}

inline void apply_titlebar_colors(HWND hwnd) {
    if (!hwnd) return;
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm) return;
    using DwmSetWindowAttributeFn = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(hDwm, "DwmSetWindowAttribute"));
    if (fn) {
        DWORD caption = kColorTitleBarNavy;
        DWORD text = kColorTitleTextPink;
        fn(hwnd, kDwmwaCaptionColor, &caption, sizeof(caption));
        fn(hwnd, kDwmwaTextColor, &text, sizeof(text));
    }
    FreeLibrary(hDwm);
}

inline void open_in_browser(const std::wstring& url) {
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

inline void launch_fallback_browser(int port, ConsoleHub* hub) {
    if (g_gui.fallback_launched) return;
    g_gui.fallback_launched = true;
    std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/ui";
    std::wstring args = L"--app=" + url + L" --window-size=1280,820";
    if (hub) hub->log("WARN", "WebView2 unavailable — launching fallback desktop app window via Edge/Browser.");
    HINSTANCE h = ShellExecuteW(nullptr, L"open", L"msedge.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(h) <= 32) {
        open_in_browser(url);
    }
}

inline void show_main_window() {
    if (!g_gui.hwnd) return;
    const bool was_hidden = !IsWindowVisible(g_gui.hwnd);
    const bool was_minimized = (IsIconic(g_gui.hwnd) != FALSE);
    if (was_hidden || was_minimized) {
        // Restore cleanly even when minimized to taskbar (IsIconic=TRUE, IsWindowVisible=TRUE)
        ShowWindow(g_gui.hwnd, SW_RESTORE);
    } else {
        ShowWindow(g_gui.hwnd, SW_SHOW);
    }
    // Reliably bring to foreground across Windows focus-stealing restrictions
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD cur_tid = GetCurrentThreadId();
    bool attached = false;
    if (fg_tid != 0 && fg_tid != cur_tid) {
        attached = (AttachThreadInput(fg_tid, cur_tid, TRUE) != FALSE);
    }
    BringWindowToTop(g_gui.hwnd);
    SetForegroundWindow(g_gui.hwnd);
    SetActiveWindow(g_gui.hwnd);
    if (attached) {
        AttachThreadInput(fg_tid, cur_tid, FALSE);
    }
    apply_titlebar_colors(g_gui.hwnd);
    if (g_gui.controller) {
        RECT bounds{};
        GetClientRect(g_gui.hwnd, &bounds);
        g_gui.controller->put_Bounds(bounds);
        g_gui.controller->put_IsVisible(TRUE);
    }
    if (g_gui.hub) {
        g_gui.hub->io_trace("GUI", "tray_restore", "main_window", 0,
                            {{"was_hidden", was_hidden}, {"was_minimized", was_minimized}});
    }
}

inline void show_tray_menu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;
    AppendMenuW(hMenu, MF_STRING, ID_SHOW_WINDOW, L"Show TeleStream Bot");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_EXIT_APP, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_BOTTOMALIGN | TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);
}

inline void navigate_if_ready() {
    if (g_gui.webview_ready && g_gui.webview && g_gui.server) {
        // Issue #16: Navigate to virtual in-process Secure Context origin (0 TCP ports, 0 DNS lookups)
        // so /static/styles.css, /static/app.js, localStorage, and media routes resolve cleanly.
        g_gui.webview->Navigate(L"https://tsb.app.internal/ui");
    }
}


// Convert UTF-16 std::wstring -> UTF-8 std::string
static inline std::string wstr_to_utf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (sz <= 0) return {};
    std::string out(static_cast<size_t>(sz), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), sz, nullptr, nullptr);
    return out;
}

static inline std::wstring utf8_to_wstr(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (sz <= 0) return {};
    std::wstring out(static_cast<size_t>(sz), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), sz);
    return out;
}

// Native Win32 multi-file picker returning exact disk paths (0 bytes staged!)
inline std::vector<std::string> open_native_file_dialog() {
    std::vector<std::string> out;
    std::vector<wchar_t> buf(65536, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_gui.hwnd;
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0Videos & Media\0*.mp4;*.mkv;*.mov;*.webm;*.avi;*.jpg;*.jpeg;*.png;*.webp;*.gif;*.mp3;*.flac\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return out;
    const wchar_t* p = buf.data();
    std::wstring dir(p);
    p += dir.size() + 1;
    if (*p == L'\0') {
        out.push_back(wstr_to_utf8(dir));
    } else {
        while (*p != L'\0') {
            std::wstring fn(p);
            std::wstring full = dir;
            if (!full.empty() && full.back() != L'\\' && full.back() != L'/') full += L'\\';
            full += fn;
            out.push_back(wstr_to_utf8(full));
            p += fn.size() + 1;
        }
    }
    return out;
}

// WebView2 WebMessageReceived handler: extracts real Windows paths from ICoreWebView2File objects on drag-and-drop!
class WebMessageReceivedHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2WebMessageReceivedEventHandler)) {
            *ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        if (!sender || !args) return S_OK;
        // Issue #13: Handle authenticated in-process native IPC requests (0 TCP ports)
        LPWSTR wmsg = nullptr;
        if (SUCCEEDED(args->TryGetWebMessageAsString(&wmsg)) && wmsg) {
            std::string raw = wstr_to_utf8(std::wstring(wmsg));
            CoTaskMemFree(wmsg);
            if (!raw.empty() && raw[0] == '{') {
                try {
                    json j = json::parse(raw);
                    if (j.value("type", "") == "tsb_ipc_req") {
                        int64_t req_id = j.value("id", int64_t{0});
                        std::string tok = j.value("token", "");
                        if (!constant_time_equals(tok, g_gui.ipc_token) || !g_gui.server) {
                            json err_res = {
                                {"type", "tsb_ipc_res"},
                                {"id", req_id},
                                {"status", 403},
                                {"contentType", "application/json; charset=utf-8"},
                                {"body", "{\"ok\":false,\"error\":\"Invalid native IPC token\"}"}
                            };
                            post_json_to_webview_async(err_res.dump());
                            return S_OK;
                        }
                        std::string method = j.value("method", "GET");
                        std::string target = j.value("target", "/");
                        std::string body = j.value("body", "");
                        std::string ctype = j.value("contentType", "application/json");
                        HttpServer* srv = g_gui.server;
                        std::thread([srv, req_id, method, target, body, ctype]() {
                            IpcResponse r = srv->dispatch_ipc_request(method, target, body, ctype);
                            json res = {
                                {"type", "tsb_ipc_res"},
                                {"id", req_id},
                                {"status", r.status},
                                {"contentType", r.content_type},
                                {"body", r.body}
                            };
                            post_json_to_webview_async(res.dump());
                        }).detach();
                        return S_OK;
                    }
                } catch (...) {}
            }
        }
        ICoreWebView2WebMessageReceivedEventArgs2* args2 = nullptr;
        if (SUCCEEDED(args->QueryInterface(IID_ICoreWebView2WebMessageReceivedEventArgs2, reinterpret_cast<void**>(&args2))) && args2) {
            ICoreWebView2ObjectCollectionView* objs = nullptr;
            if (SUCCEEDED(args2->get_AdditionalObjects(&objs)) && objs) {
                UINT32 count = 0;
                if (SUCCEEDED(objs->get_Count(&count)) && count > 0) {
                    json arr = json::array();
                    for (UINT32 i = 0; i < count; ++i) {
                        IUnknown* unk = nullptr;
                        if (SUCCEEDED(objs->GetValueAtIndex(i, &unk)) && unk) {
                            ICoreWebView2File* wvFile = nullptr;
                            if (SUCCEEDED(unk->QueryInterface(IID_ICoreWebView2File, reinterpret_cast<void**>(&wvFile))) && wvFile) {
                                LPWSTR wpath = nullptr;
                                if (SUCCEEDED(wvFile->get_Path(&wpath)) && wpath) {
                                    std::string u8 = wstr_to_utf8(std::wstring(wpath));
                                    CoTaskMemFree(wpath);
                                    if (!u8.empty()) {
                                        std::error_code ec;
                                        std::filesystem::path fp = utf8_to_fs_path(u8);
                                        int64_t fsz = 0;
                                        if (std::filesystem::is_regular_file(fp, ec)) fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                                        arr.push_back({{"path", u8}, {"name", fs_path_to_utf8(fp.filename())}, {"size", fsz}});
                                    }
                                }
                                wvFile->Release();
                            }
                            unk->Release();
                        }
                    }
                    if (!arr.empty()) {
                        if (g_gui.hub) g_gui.hub->log("INFO", "WebView2 zero-copy native drop: " + std::to_string(arr.size()) + " file(s) resolved directly from disk.");
                        std::string js = "window.__tsbOnNativeDroppedPaths && window.__tsbOnNativeDroppedPaths(" + arr.dump() + ");";
                        std::wstring wjs = utf8_to_wstr(js);
                        sender->ExecuteScript(wjs.c_str(), nullptr);
                    } else {
                        if (g_gui.hub) g_gui.hub->log("WARN", "WebView2 drop message had 0 resolvable ICoreWebView2File paths; invoking browser fallback.");
                        sender->ExecuteScript(L"window.__tsbOnNativeDropFallback && window.__tsbOnNativeDropFallback();", nullptr);
                    }
                }
                objs->Release();
            }
            args2->Release();
        }
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
};

inline const wchar_t* http_status_reason_w(int status) {
    switch (status) {
        case 200: return L"OK";
        case 201: return L"Created";
        case 204: return L"No Content";
        case 206: return L"Partial Content";
        case 304: return L"Not Modified";
        case 400: return L"Bad Request";
        case 403: return L"Forbidden";
        case 404: return L"Not Found";
        case 416: return L"Range Not Satisfiable";
        default: return (status >= 200 && status < 300) ? L"OK" : L"Error";
    }
}

inline IStream* create_memory_istream(const std::string& data) {
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, data.empty() ? 1 : data.size());
    if (!hMem) return nullptr;
    if (!data.empty()) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            std::memcpy(ptr, data.data(), data.size());
            GlobalUnlock(hMem);
        }
    }
    IStream* stm = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &stm))) {
        GlobalFree(hMem);
        return nullptr;
    }
    if (data.empty()) {
        ULARGE_INTEGER zero{};
        stm->SetSize(zero);
    }
    return stm;
}

inline void complete_web_resource_response(ICoreWebView2WebResourceRequestedEventArgs* args,
                                           const IpcResponse& r) {
    if (!args || !g_gui.env) return;
    std::string hdrs = "Content-Type: " + (r.content_type.empty() ? std::string("application/octet-stream") : r.content_type);
    if (!r.content_range.empty()) hdrs += "\r\nContent-Range: " + r.content_range;
    if (!r.accept_ranges.empty()) hdrs += "\r\nAccept-Ranges: " + r.accept_ranges;
    if (!r.cache_control.empty()) hdrs += "\r\nCache-Control: " + r.cache_control;
    else hdrs += "\r\nCache-Control: no-store";

    IStream* stm = create_memory_istream(r.body);
    std::wstring whdrs = utf8_to_wide(hdrs);
    ICoreWebView2WebResourceResponse* resp = nullptr;
    if (SUCCEEDED(g_gui.env->CreateWebResourceResponse(stm, r.status, http_status_reason_w(r.status), whdrs.c_str(), &resp)) && resp) {
        args->put_Response(resp);
        resp->Release();
    }
    if (stm) stm->Release();
}

struct WebResAsyncPayload {
    ICoreWebView2WebResourceRequestedEventArgs* args = nullptr;
    ICoreWebView2Deferral* deferral = nullptr;
    IpcResponse response;
};

// Issue #16: In-process virtual origin handler for https://tsb.app.internal/* (0 TCP ports, 0 DNS lookups)
class WebResourceRequestedHandler final : public ICoreWebView2WebResourceRequestedEventHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2WebResourceRequestedEventHandler)) {
            *ppv = static_cast<ICoreWebView2WebResourceRequestedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) override {
        if (!args || !g_gui.server || !g_gui.env) return S_OK;
        ICoreWebView2WebResourceRequest* req = nullptr;
        if (FAILED(args->get_Request(&req)) || !req) return S_OK;

        LPWSTR wuri = nullptr;
        LPWSTR wmethod = nullptr;
        std::string uri_s, method_s = "GET", range_s;
        if (SUCCEEDED(req->get_Uri(&wuri)) && wuri) {
            uri_s = wstr_to_utf8(std::wstring(wuri));
            CoTaskMemFree(wuri);
        }
        if (SUCCEEDED(req->get_Method(&wmethod)) && wmethod) {
            method_s = wstr_to_utf8(std::wstring(wmethod));
            CoTaskMemFree(wmethod);
        }
        ICoreWebView2HttpRequestHeaders* req_hdrs = nullptr;
        if (SUCCEEDED(req->get_Headers(&req_hdrs)) && req_hdrs) {
            LPWSTR wrange = nullptr;
            if (SUCCEEDED(req_hdrs->GetHeader(L"Range", &wrange)) && wrange) {
                range_s = wstr_to_utf8(std::wstring(wrange));
                CoTaskMemFree(wrange);
            }
            req_hdrs->Release();
        }
        req->Release();

        const std::string prefix(kVirtualOriginA);
        if (uri_s.rfind(prefix, 0) != 0) return S_OK;
        std::string target = uri_s.substr(prefix.size());
        if (target.empty()) target = "/ui";

        // Fast-path purely in-memory static UI assets directly on UI thread (<0.5ms)
        const bool is_fast_static = (target == "/ui" || target == "/" || target == "/favicon.ico" ||
                                     target.rfind("/static/", 0) == 0);
        if (is_fast_static) {
            IpcResponse r = g_gui.server->dispatch_ipc_request(method_s, target, "", "", range_s);
            complete_web_resource_response(args, r);
            return S_OK;
        }

        // Offload dynamic/media/thumbnail requests via WebView2 Deferral so UI thread never blocks
        ICoreWebView2Deferral* deferral = nullptr;
        if (FAILED(args->GetDeferral(&deferral)) || !deferral) {
            IpcResponse r = g_gui.server->dispatch_ipc_request(method_s, target, "", "", range_s);
            complete_web_resource_response(args, r);
            return S_OK;
        }
        args->AddRef();
        HttpServer* srv = g_gui.server;
        HWND hwnd = g_gui.hwnd;
        std::thread([srv, hwnd, args, deferral, method_s, target, range_s]() {
            auto* payload = new WebResAsyncPayload();
            payload->args = args;
            payload->deferral = deferral;
            payload->response = srv->dispatch_ipc_request(method_s, target, "", "", range_s);
            if (!hwnd || !PostMessageW(hwnd, WM_TSB_WEBRES_DONE, 0, reinterpret_cast<LPARAM>(payload))) {
                payload->deferral->Complete();
                payload->deferral->Release();
                payload->args->Release();
                delete payload;
            }
        }).detach();
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
};

class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit ControllerCompletedHandler(HWND hwnd) : hwnd_(hwnd) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (FAILED(result) || !controller) {
            if (g_gui.hub) g_gui.hub->log("WARN", "WebView2 controller creation failed (HRESULT=" + std::to_string(result) + ").");
            ShowWindow(hwnd_, SW_HIDE);
            launch_fallback_browser(g_gui.port, g_gui.hub);
            return S_OK;
        }
        g_gui.controller = controller;
        g_gui.controller->AddRef();

        ICoreWebView2* wv = nullptr;
        if (SUCCEEDED(controller->get_CoreWebView2(&wv)) && wv) {
            g_gui.webview = wv;
            g_gui.webview_ready = true;
            // Disable native Edge/Chromium default right-click menu (Back/Refresh/Save as/Print/Inspect)
            // while keeping DOM contextmenu events 100% registrable for custom app menus.
            ICoreWebView2Settings* settings = nullptr;
            if (SUCCEEDED(wv->get_Settings(&settings)) && settings) {
                settings->put_AreDefaultContextMenusEnabled(FALSE);
                settings->put_AreDevToolsEnabled(FALSE);
                settings->put_IsStatusBarEnabled(FALSE);
                settings->Release();
            }
            EventRegistrationToken res_tok{};
            wv->AddWebResourceRequestedFilter(L"https://tsb.app.internal/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
            wv->add_WebResourceRequested(new WebResourceRequestedHandler(), &res_tok);
            EventRegistrationToken msg_tok{};
            wv->add_WebMessageReceived(new WebMessageReceivedHandler(), &msg_tok);
            std::wstring shim_w = utf8_to_wide(build_native_ipc_shim_js(g_gui.ipc_token));
            wv->AddScriptToExecuteOnDocumentCreated(shim_w.c_str(), nullptr);
            RECT bounds{};
            GetClientRect(hwnd_, &bounds);
            controller->put_Bounds(bounds);
            controller->put_IsVisible(TRUE);

            g_gui.server_ready = true;
            navigate_if_ready();
            if (g_gui.hub) {
                const bool srv_on = g_gui.cfg && g_gui.cfg->get_runtime().local_server_enabled;
                if (srv_on) {
                    g_gui.hub->log("INFO", "Native Win32 WebView2 Control Room initialized via in-process IPC (Streaming-Only Loopback Server active on 127.0.0.1:" + std::to_string(g_gui.cfg->port) + ").");
                } else {
                    g_gui.hub->log("INFO", "Native Win32 WebView2 Control Room initialized via in-process IPC (0 open TCP ports).");
                }
            }
        }
        return S_OK;
    }

private:
    HWND hwnd_;
    std::atomic<ULONG> ref_{1};
};

class EnvironmentCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    explicit EnvironmentCompletedHandler(HWND hwnd) : hwnd_(hwnd) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (FAILED(result) || !env) {
            if (g_gui.hub) g_gui.hub->log("WARN", "WebView2 environment creation failed (HRESULT=" + std::to_string(result) + ").");
            ShowWindow(hwnd_, SW_HIDE);
            launch_fallback_browser(g_gui.port, g_gui.hub);
            return S_OK;
        }
        if (g_gui.env) g_gui.env->Release();
        g_gui.env = env;
        g_gui.env->AddRef();
        auto* handler = new ControllerCompletedHandler(hwnd_);
        env->CreateCoreWebView2Controller(hwnd_, handler);
        handler->Release();
        return S_OK;
    }

private:
    HWND hwnd_;
    std::atomic<ULONG> ref_{1};
};


inline void save_win32_window_state(HWND hwnd) {
    if (!hwnd) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(WINDOWPLACEMENT);
    if (!GetWindowPlacement(hwnd, &wp)) return;
    bool maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
    RECT rc = wp.rcNormalPosition;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 400 || h < 300) return;
    try {
        nlohmann::json root = nlohmann::json::object();
        {
            std::ifstream ifs("telestreambot.settings.json");
            if (ifs.is_open()) { try { ifs >> root; } catch (...) { root = nlohmann::json::object(); } }
        }
        if (!root.is_object()) root = nlohmann::json::object();
        if (!root.contains("ui_state") || !root["ui_state"].is_object()) root["ui_state"] = nlohmann::json::object();
        root["ui_state"]["win_x"] = static_cast<int>(rc.left);
        root["ui_state"]["win_y"] = static_cast<int>(rc.top);
        root["ui_state"]["win_w"] = w;
        root["ui_state"]["win_h"] = h;
        root["ui_state"]["win_maximized"] = maximized;
        std::ofstream ofs("telestreambot.settings.json", std::ios::trunc);
        if (ofs.is_open()) { ofs << root.dump(2); ofs.flush(); }
    } catch (...) {}
}

inline void load_win32_window_state(int& x, int& y, int& w, int& h, bool& maximized) {
    try {
        std::ifstream ifs("telestreambot.settings.json");
        if (!ifs.is_open()) return;
        nlohmann::json root;
        ifs >> root;
        if (!root.is_object() || !root.contains("ui_state") || !root["ui_state"].is_object()) return;
        const auto& ui = root["ui_state"];
        int lw = ui.value("win_w", 0);
        int lh = ui.value("win_h", 0);
        int lx = ui.value("win_x", -1);
        int ly = ui.value("win_y", -1);
        if (lw >= 640 && lw <= 7680) w = lw;
        if (lh >= 480 && lh <= 4320) h = lh;
        int sw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int sh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (lx >= -100 && lx < sw - 120) x = lx;
        if (ly >= -100 && ly < sh - 120) y = ly;
        maximized = ui.value("win_maximized", false);
    } catch (...) {}
}

inline LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_EXITSIZEMOVE:
        save_win32_window_state(hwnd);
        return 0;

    case WM_SIZE:
        if (g_gui.controller) {
            RECT bounds{};
            GetClientRect(hwnd, &bounds);
            g_gui.controller->put_Bounds(bounds);
        }
        if (wParam == SIZE_MAXIMIZED || wParam == SIZE_RESTORED) {
            save_win32_window_state(hwnd);
        }
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (mmi) {
            mmi->ptMinTrackSize.x = 760;
            mmi->ptMinTrackSize.y = 540;
        }
        return 0;
    }

    case WM_CLOSE:
        save_win32_window_state(hwnd);
        // Hide to system tray instead of closing (exact Go TSB parity)
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_TSB_NAVIGATE:
        g_gui.server_ready = true;
        navigate_if_ready();
        return 0;

    case WM_TSB_POST_MSG: {
        auto* heap_str = reinterpret_cast<std::string*>(lParam);
        if (heap_str) {
            if (g_gui.webview && !g_gui.quitting.load(std::memory_order_relaxed)) {
                std::wstring wjson = utf8_to_wide(*heap_str);
                g_gui.webview->PostWebMessageAsJson(wjson.c_str());
            }
            delete heap_str;
        }
        return 0;
    }

    case WM_TSB_WEBRES_DONE: {
        auto* payload = reinterpret_cast<WebResAsyncPayload*>(lParam);
        if (payload) {
            if (!g_gui.quitting.load(std::memory_order_relaxed)) {
                complete_web_resource_response(payload->args, payload->response);
            }
            if (payload->deferral) {
                payload->deferral->Complete();
                payload->deferral->Release();
            }
            if (payload->args) payload->args->Release();
            delete payload;
        }
        return 0;
    }

    case WM_TRAYICON:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            if (g_gui.fallback_launched) {
                open_in_browser(L"http://127.0.0.1:" + std::to_wstring(g_gui.port) + L"/ui");
            } else {
                show_main_window();
            }
            break;
        case WM_RBUTTONUP:
            show_tray_menu(hwnd);
            break;
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ID_SHOW_WINDOW:
            if (g_gui.fallback_launched) {
                open_in_browser(L"http://127.0.0.1:" + std::to_wstring(g_gui.port) + L"/ui");
            } else {
                show_main_window();
            }
            break;
        case ID_EXIT_APP:
            g_gui.quitting.store(true);
            DestroyWindow(hwnd);
            break;
        }
        return 0;

    case WM_DESTROY:
        if (g_gui.tray_added) {
            Shell_NotifyIconW(NIM_DELETE, &g_gui.nid);
            g_gui.tray_added = false;
        }
        if (g_gui.webview) {
            g_gui.webview->Release();
            g_gui.webview = nullptr;
        }
        if (g_gui.controller) {
            g_gui.controller->Close();
            g_gui.controller->Release();
            g_gui.controller = nullptr;
        }
        if (g_gui.env) {
            g_gui.env->Release();
            g_gui.env = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

inline bool probe_local_http(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    closesocket(s);
    return ok;
}

inline bool init_webview2(HWND hwnd, ConsoleHub& hub) {
    namespace fs = std::filesystem;
    std::wstring exe_dir = get_exe_dir_w();
    std::wstring loader_path = exe_dir + L"\\WebView2Loader.dll";

    HMODULE hLoader = LoadLibraryW(loader_path.c_str());
    if (!hLoader) {
        hLoader = LoadLibraryW(L"WebView2Loader.dll");
    }
    if (!hLoader) {
        hub.log("WARN", "WebView2Loader.dll not found next to tsb.exe; falling back to Edge/Browser app window.");
        return false;
    }

    using CreateEnvFn = HRESULT (STDAPICALLTYPE*)(
        PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    auto create_env = reinterpret_cast<CreateEnvFn>(
        GetProcAddress(hLoader, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!create_env) {
        hub.log("WARN", "CreateCoreWebView2EnvironmentWithOptions export missing in WebView2Loader.dll.");
        return false;
    }

    // Prepare fresh WebView2 session profile directory (same as Go TSB prepareWebViewDataPath)
    std::error_code ec;
    fs::path session_dir = fs::path(exe_dir) / "cache" / "webview2" / "session";
    fs::remove_all(session_dir, ec);
    fs::create_directories(session_dir, ec);

    auto* handler = new EnvironmentCompletedHandler(hwnd);
    HRESULT hr = create_env(nullptr, session_dir.wstring().c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) {
        hub.log("WARN", "CreateCoreWebView2EnvironmentWithOptions failed (HRESULT=" + std::to_string(hr) + ").");
        return false;
    }
    return true;
}

inline void run_windows_gui(const AppConfig& cfg, ConsoleHub& hub, HttpServer& server) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    g_gui.port = cfg.port;
    g_gui.hub = &hub;
    g_gui.server = &server;
    g_gui.ipc_token = generate_ipc_csprng_token();
    server.set_ipc_broadcast_cb([](const std::string& payload) {
        json msg = {{"type", "tsb_ipc_ws"}, {"payload", payload}};
        post_json_to_webview_async(msg.dump());
    });

    // Load embedded original TSB icon ("APP" string resource or numeric ID 1)
    HICON hIcon = static_cast<HICON>(LoadImageW(hInst, L"APP", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
    if (!hIcon) hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
    if (!hIcon) hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    g_gui.hIcon = hIcon;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hIcon = hIcon;
    wc.hIconSm = hIcon;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = CreateSolidBrush(RGB(0x1a, 0x1a, 0x2e));
    wc.lpszClassName = L"TeleStreamBotWindowClass";
    RegisterClassExW(&wc);

    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int width = 1280, height = 820;
    int x = std::max(0, (screen_w - width) / 2);
    int y = std::max(0, (screen_h - height) / 2);
    bool start_maximized = true;
    try {
        auto ui_st = cfg.get_runtime().ui_state;
        if (ui_st.is_object()) {
            if (ui_st.contains("win_w") && ui_st["win_w"].is_number_integer()) {
                int w = ui_st["win_w"].get<int>();
                if (w >= 760 && w <= screen_w) width = w;
            }
            if (ui_st.contains("win_h") && ui_st["win_h"].is_number_integer()) {
                int h = ui_st["win_h"].get<int>();
                if (h >= 540 && h <= screen_h) height = h;
            }
            if (ui_st.contains("win_x") && ui_st["win_x"].is_number_integer()) {
                int sx = ui_st["win_x"].get<int>();
                if (sx >= -40 && sx < screen_w - 200) x = sx;
            }
            if (ui_st.contains("win_y") && ui_st["win_y"].is_number_integer()) {
                int sy = ui_st["win_y"].get<int>();
                if (sy >= -20 && sy < screen_h - 120) y = sy;
            }
            if (ui_st.contains("win_maximized") && ui_st["win_maximized"].is_boolean()) {
                start_maximized = ui_st["win_maximized"].get<bool>();
            }
        }
    } catch (...) {}

    HWND hwnd = CreateWindowExW(
        0,
        L"TeleStreamBotWindowClass",
        L"TeleStream Bot",
        WS_OVERLAPPEDWINDOW,
        x, y, width, height,
        nullptr, nullptr, hInst, nullptr);
    g_gui.hwnd = hwnd;

    apply_titlebar_colors(hwnd);
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));

    // Setup Windows System Tray icon
    g_gui.nid = {};
    g_gui.nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_gui.nid.hWnd = hwnd;
    g_gui.nid.uID = 1;
    g_gui.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_gui.nid.uCallbackMessage = WM_TRAYICON;
    g_gui.nid.hIcon = hIcon;
    lstrcpynW(g_gui.nid.szTip, L"TeleStream Bot", static_cast<int>(std::size(g_gui.nid.szTip)));
    if (Shell_NotifyIconW(NIM_ADD, &g_gui.nid)) {
        g_gui.tray_added = true;
    }

    // Initialize WebView2; if unavailable, hide empty frame and launch Edge app-mode window
    if (init_webview2(hwnd, hub)) {
        ShowWindow(hwnd, start_maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
        UpdateWindow(hwnd);
    } else {
        ShowWindow(hwnd, SW_HIDE);
        launch_fallback_browser(cfg.port, &hub);
    }

    // Issue #13: No HTTP server readiness probe needed — UI runs in-process over authenticated IPC.

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
}

} // namespace win_gui

inline std::vector<std::string> open_native_file_dialog() {
    return win_gui::open_native_file_dialog();
}

inline void run_windows_gui(const AppConfig& cfg, ConsoleHub& hub, HttpServer& server) {
    win_gui::run_windows_gui(cfg, hub, server);
}

} // namespace tsb

#endif // _WIN32
