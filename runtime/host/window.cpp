// SF3-PC-Origin - the window: the picture through Direct3D 11, the player's menu, and the pace.
//
// The window has its own thread. The game runs on the program's first thread and leaves each picture here;
// the window shows the newest one at the display's pace, so neither waits for the other. While the menu is
// open the game waits in host_pace.
#include "saturn.h"
#include "host.h"
#include "config.h"
#include "input.h"
#include "keys_page.h"
#include "sf3.h"
#include "text.h"
#include "tune.h"
#include "tune_menu.h"
#include "ui.h"
#include "party_window.h"
#include <windows.h>
#include <windowsx.h>
#ifdef SF3_NATIVE
#include "../native/imported.h"
#include <filesystem>
#endif
#include <shobjidl.h>
#include <shellapi.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "renderer.h"
#include "screen_filter.h"
#include "slang_adapter.h"
#include "slang_profile.h"
#include <cmath>
#include <filesystem>
#include <optional>
using Microsoft::WRL::ComPtr;


static HWND g_wnd;
static std::atomic<bool> g_quit, g_menu_open, g_bar_open, g_ready, g_failed;
#ifdef SF3_NATIVE
static std::atomic<int> g_pending_title{-1};
#endif
static std::atomic<bool> g_grab;                // F12: the window as it is, to a file
static std::mutex g_lock;                       // the newest picture
static Frame g_new;
static VideoState g_new_state;                 // ... or what it is made from, for our renderer
static std::atomic<int> g_made;                 // fields the game has completed
static bool g_own = true;                       // SF3_SOFT=1 in the environment: the emulation's own picture
static bool g_have_new;
static HANDLE g_frame_event;
static std::atomic<bool> g_host_finish;
static std::thread g_window_thread;
static std::atomic<uint32_t> g_mask;            // buttons still held from the menu do not reach the game

// ---- Direct3D -------------------------------------------------------------------------------------
static ComPtr<ID3D11Device> g_dev;
static ComPtr<ID3D11DeviceContext> g_ctx;
static ComPtr<IDXGISwapChain2> g_swap;
static ScreenFilter g_screen;
static SlangAdapter g_slang;
static SlangProfile g_slang_profile;
static std::filesystem::path g_slang_root;
static uint64_t g_slang_committed = 0;
static LARGE_INTEGER g_request_start{};
static uint64_t g_request_generation;
static std::wstring screen_status();
static void request_shader() {
    auto before=g_slang.status().generation;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    g_slang.request(true,g_slang_profile.values);
    auto generation=g_slang.status().generation;
    if(generation!=before) { g_request_start=start; g_request_generation=generation; }
}
static bool g_slang_open, g_slang_unavailable_requested;
static uint64_t g_slang_edit_generation;
static std::map<std::string,float> g_slang_before;
static std::vector<SlangParam> g_slang_edit;
static std::filesystem::path slang_root() {
    wchar_t path[32768]; DWORD n=GetModuleFileNameW(nullptr,path,(DWORD)std::size(path));
    return n && n<std::size(path) ? std::filesystem::path(std::wstring(path,n)).parent_path() : std::filesystem::path{};
}
static SlangStatus slang_status() {
    if(!g_slang_open && g_slang_unavailable_requested) {
        SlangStatus s; s.requested=true;s.phase=SlangPhase::Failed;return s;
    }
    return g_slang.status();
}
static const char* slang_phase(SlangPhase p) {
    switch(p) { case SlangPhase::Original:return "Original"; case SlangPhase::Loading:return "Loading";
      case SlangPhase::Compiling:return "Compiling"; case SlangPhase::Ready:return "Ready";
      case SlangPhase::Active:return "Active"; case SlangPhase::Failed:return "Failed"; } return "Unknown";
}
// One bounded coalescing writer; disk flush/rename never runs on the render owner.
static struct ProfileWriter {
    struct Job { uint64_t sequence; SlangProfile profile; };
    std::mutex mu; std::condition_variable cv; std::thread worker;
    std::optional<Job> queued; std::filesystem::path root;
    bool stop=false, result_ok=false; uint64_t issued=0, completed=0, observed=0;
    void start(const std::filesystem::path& path) {
        root=path; if(root.empty()) return;
        try { worker=std::thread([this] {
            for(;;) {
                std::optional<Job> job;
                {std::unique_lock lock(mu); cv.wait(lock,[&]{return stop||queued.has_value();});
                 if(!queued && stop) return; job=std::move(queued); queued.reset();}
                bool ok=false; try { ok=slang_profile_save(root,job->profile); } catch(...) {}
                {std::lock_guard lock(mu); completed=job->sequence; result_ok=ok;}
                std::fprintf(stderr,"slang-profile: action=write sequence=%llu ok=%d\n",(unsigned long long)job->sequence,ok);
            }
        }); } catch(...) {}
    }
    uint64_t submit(const SlangProfile& p) {
        if(!worker.joinable()) return 0;
        uint64_t sequence;
        {std::lock_guard lock(mu);if(stop)return 0;sequence=++issued;queued=Job{sequence,p};} cv.notify_one();return sequence;
    }
    bool failed() {
        std::lock_guard lock(mu); if(observed==completed) return false;
        observed=completed;return completed==issued && !result_ok;
    }
    void finish() {
        if(!worker.joinable()) return;
        {std::lock_guard lock(mu);stop=true;} cv.notify_one();worker.join();
    }
} g_profile_writer;
static uint64_t save_shader_profile() { return g_profile_writer.submit(g_slang_profile); }
struct PendingShaderApply { uint64_t generation,revision; std::vector<SlangParam> params; };
static uint64_t g_param_revision;
static std::optional<PendingShaderApply> g_pending_apply;
static void discard_pending_apply() {
    if(!g_pending_apply)return;
    std::fprintf(stderr,"slang-param: action=apply-discard generation=%llu ok=0\n",(unsigned long long)g_pending_apply->generation);g_pending_apply.reset();
}
static void apply_after_draw(const SlangStatus& st,bool external) {
    if(!g_pending_apply)return;
    if(!st.requested || !st.active || st.phase!=SlangPhase::Active || st.generation!=g_pending_apply->generation || g_param_revision!=g_pending_apply->revision) {discard_pending_apply();return;}
    if(!external)return;
    auto pending=std::move(*g_pending_apply);g_pending_apply.reset();
    for(const auto& p:pending.params) {g_slang_profile.values.erase(p.id);if(p.value!=p.initial)g_slang_profile.values.emplace(p.id,p.value);}
    const auto sequence=save_shader_profile();if(!sequence)osd(T(L"無法儲存 Shader 設定"));
    // The writer separately reports durable success/failure for this sequence.
    std::fprintf(stderr,"slang-param: action=apply generation=%llu ok=%d rendered=1 queued=%llu\n",(unsigned long long)pending.generation,sequence!=0,(unsigned long long)sequence);
}
static void slang_commit_active(const SlangStatus& st, bool external, int field) {
    if (!external || !st.requested || !st.active || st.phase!=SlangPhase::Active || st.generation==g_slang_committed) return;
    if(g_request_generation==st.generation) {
        LARGE_INTEGER now,freq;
        QueryPerformanceCounter(&now); QueryPerformanceFrequency(&freq);
        std::fprintf(stderr,"slang-first: generation=%llu request_to_present_ms=%.5f qpc=%lld request_qpc=%lld freq=%lld field=%d\n",
            (unsigned long long)st.generation, (now.QuadPart-g_request_start.QuadPart)*1000.0/freq.QuadPart, now.QuadPart,g_request_start.QuadPart,freq.QuadPart,field);
    }
    g_slang_committed=st.generation; g_slang_profile.enabled=true;
    for(const auto& p:st.params) { g_slang_profile.values.erase(p.id); if(p.value!=p.initial) g_slang_profile.values.emplace(p.id,p.value); }
    const auto sequence=save_shader_profile();
    std::fprintf(stderr,"slang-profile: action=active generation=%llu rendered=1 queued=%llu\n",(unsigned long long)st.generation,(unsigned long long)sequence);
    if(!sequence) { std::fprintf(stderr,"slang-profile: save failed\n"); osd(T(L"無法儲存 Shader 設定")); }
    else osd(screen_status());
}
static ScreenFilterResult g_screen_last;
static bool g_screen_seen;
static int g_rendered_scale, g_rendered_wide;   // settings of the actual composed source
static ComPtr<ID3D11Texture2D> g_tex;
static ComPtr<ID3D11ShaderResourceView> g_srv;
static Renderer g_renderer;
static ComPtr<ID2D1DeviceContext> g_d2d;
static ComPtr<IDWriteFactory> g_write;
static HANDLE g_latency;
static int g_tex_w, g_tex_h, g_win_w, g_win_h;
static UINT g_native_rows;                     // emulated visible rows, not render detail
static float g_across = 1;                       // how wide the picture is, of a 4:3 one
static std::string g_gpu_name;

#define HR(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { std::fprintf(stderr, "Direct3D: %s -> %08lX\n", #x, (unsigned long)hr_); return false; } } while (0)

static bool d3d_open() {
    const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HR(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx));
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> fac;
    HR(g_dev.As(&dx));
    HR(dx->GetAdapter(&ad));
    DXGI_ADAPTER_DESC d;
    ad->GetDesc(&d);
    char name[256];
    WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
    g_gpu_name = name;
    HR(ad->GetParent(IID_PPV_ARGS(&fac)));
    DXGI_SWAP_CHAIN_DESC1 s{};
    s.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    s.SampleDesc.Count = 1;
    s.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    s.BufferCount = 3;
    s.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    s.Scaling = DXGI_SCALING_NONE;
    s.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> one;
    HR(fac->CreateSwapChainForHwnd(g_dev.Get(), g_wnd, &s, nullptr, nullptr, &one));
    HR(one.As(&g_swap));
    fac->MakeWindowAssociation(g_wnd, DXGI_MWA_NO_ALT_ENTER);
    g_swap->SetMaximumFrameLatency(std::getenv("SF3_LATENCY") ? std::atoi(std::getenv("SF3_LATENCY")) : 2);   // one picture in hand: a light game leaves the GPU at its slowest clock
    g_latency = g_swap->GetFrameLatencyWaitableObject();
    if (!g_screen.open(g_dev.Get(), g_ctx.Get())) return false;
    if (!g_renderer.open(g_dev.Get(), g_ctx.Get())) return false;
    g_slang_root=slang_root();
    if(!g_slang_root.empty()) {
        g_slang_profile=slang_profile_load(g_slang_root); g_profile_writer.start(g_slang_root);
        g_slang_open=g_screen.external_available() && g_slang.open(g_dev.Get(),g_ctx.Get(),g_slang_root);
        if(g_slang_profile.enabled) { g_slang_unavailable_requested=!g_slang_open; request_shader(); }
    }
    ComPtr<ID2D1Factory1> f2;
    D2D1_FACTORY_OPTIONS fo{};
    HR(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)f2.GetAddressOf()));
    ComPtr<ID2D1Device> d2;
    HR(f2->CreateDevice(dx.Get(), &d2));
    HR(d2->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_d2d));
    HR(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)g_write.GetAddressOf()));
    return true;
}

static bool upload(const Frame& f) {
    if (f.w != g_tex_w || f.h != g_tex_h) {
        g_tex.Reset(); g_srv.Reset();
        D3D11_TEXTURE2D_DESC d{(UINT)f.w, (UINT)f.h, 1, 1, DXGI_FORMAT_B8G8R8X8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        HR(g_dev->CreateTexture2D(&d, nullptr, &g_tex));
        HR(g_dev->CreateShaderResourceView(g_tex.Get(), nullptr, &g_srv));
        g_tex_w = f.w; g_tex_h = f.h;
        g_across = 1;
    }
    g_ctx->UpdateSubresource(g_tex.Get(), 0, nullptr, f.px.data(), (UINT)f.w * 4, 0);
    g_native_rows = (UINT)f.h;
    return true;
}

// How long the GPU takes over a picture, read some pictures later so nothing waits for it.
static struct GpuClock {
    ComPtr<ID3D11Query> q[8][3];
    bool pending[8]{}, measuring=false, disabled=false;
    int at = 0;
    double worst = 0, all = 0;
    int n = 0;
    void begin() {
        if (disabled) return;
        if (!q[0][0]) for (auto& s : q) for (int i = 0; i < 3; ++i) { D3D11_QUERY_DESC d{i ? D3D11_QUERY_TIMESTAMP : D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; if (FAILED(g_dev->CreateQuery(&d, &s[i]))) { disabled=true; return; } }
        int i = at++ % 8;
        auto& s = q[i];
        if (pending[i]) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            UINT64 a=0,b=0;
            constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
            auto hd=g_ctx->GetData(s[0].Get(),&d,sizeof d,flags);
            auto ha=g_ctx->GetData(s[1].Get(),&a,sizeof a,flags);
            auto hb=g_ctx->GetData(s[2].Get(),&b,sizeof b,flags);
            if(FAILED(hd)||FAILED(ha)||FAILED(hb)) { disabled=true; return; }
            if(hd!=S_OK||ha!=S_OK||hb!=S_OK) return;
            if (!d.Disjoint && d.Frequency && b>=a) {
                double ms=(b-a)*1000.0/d.Frequency;
                worst=std::max(worst,ms); all+=ms; ++n;
            }
        }
        measuring=true; pending[i]=true;
        g_ctx->Begin(s[0].Get()); g_ctx->End(s[1].Get());
    }
    void end() {
        if (!measuring) return;
        auto& s=q[(at-1)%8];
        g_ctx->End(s[2].Get()); g_ctx->End(s[0].Get()); measuring=false;
    }
} g_clock;

// The picture made on the GPU, as fine as the window or the player's setting asks.
static bool render(VideoState& s, bool again = false) {     // again: the same picture with other settings
    if (s.width <= 0 || s.height <= 0) return true;
    RECT r;
    GetClientRect(g_wnd, &r);
    int h = std::min((int)r.bottom, g_conf.wide ? (int)r.right * 9 / 16 : (int)r.right * 3 / 4), scale = g_conf.detail;
    if (!scale) scale = (h + s.height - 1) / s.height;
    scale = std::clamp(scale, 1, 8);
    g_renderer.font = g_conf.font; g_renderer.bold = g_conf.bold;
    g_renderer.texture2d = g_conf.texture2d;
    static int was_scale, was_wide, was_water;
    if (again && (scale != was_scale || (g_conf.wide == was_wide && g_conf.water == was_water))) return true;   // finer shapes need the game to draw them again
    was_scale = scale; was_wide = g_conf.wide; was_water = g_conf.water;
    g_renderer.water = g_conf.water;
    g_renderer.texture = g_conf.texture;
    g_clock.begin();
    g_sf3_wide = g_conf.wide ? kWide16x9 : 0;
    int side = g_sf3_wide * s.width / 320;
    bool ok = g_renderer.draw(s, scale, side, side);
    g_clock.end();
    if (!ok) return false;
    g_srv = g_renderer.picture();
    g_tex.Reset();
    g_tex_w = g_renderer.w(); g_tex_h = g_renderer.h();
    g_across = (float)(s.width + 2 * side) / s.width;
    g_native_rows = (UINT)s.height;
    g_rendered_scale = scale; g_rendered_wide = g_conf.wide;
    return true;
}

static HMENU g_bar;                             // the menu bar; a full screen goes without it

// ---- the menu ----------------------------------------------------------------------------------------
enum Page { P_MAIN, P_KEYS, P_TUNE, P_UNIT, P_SHADER };
enum MainRow { M_BACK, M_QSAVE, M_QLOAD, M_SPEED_ON, M_SPEED, M_ENEMY, M_SMOOTH, M_VOLUME, M_FULL, M_LANG, M_FONT, M_WINDOW, M_WIDE, M_DETAIL, M_TEXTURE2D, M_TEXTURE, M_FILTER, M_SHADER_PARAMS, M_WATER, M_DEAD, M_TUNE, M_KEYS, M_QUIT, M_ROWS };
static Page g_page;
static int g_row;
static int page_rows() { return g_page == P_MAIN ? (int)M_ROWS : g_page == P_TUNE ? (int)T_ROWS : g_page == P_SHADER ? 3+(int)g_slang_edit.size() : (int)U_ROWS; }
static bool g_by_pad;                           // the menu is being used with a controller, which the party window has no use for
static std::wstring g_osd;
static ULONGLONG g_osd_until;
static std::wstring g_status;                   // the bottom line: the GPU, the pads

void osd(const std::wstring& s) { g_osd = s; g_osd_until = GetTickCount64() + 1500; }
static std::wstring detail_name(int n) { wchar_t s[64]; if (!n) return T(L"自動（配合視窗）"); swprintf(s, 64, n == 1 ? T(L"原始 1×") : L"%d×", n); return s; }
static std::wstring texture_name(int n) { return n == 2 ? T(L"智慧放大") : n ? T(L"平滑") : T(L"原版"); }
static std::wstring texture2d_name(int n) {
    switch (n) {
    case 1: return L"Scale2x";
    case 2: return L"MMPX";
    case 3: return L"EASU";
    case 4: return T(L"EASU＋弱 RCAS");
    case 5: return T(L"EASU＋中 RCAS");
    case 6: return T(L"EASU＋強 RCAS");
    default: return T(L"原版");
    }
}
static int screen_choice() { return slang_status().requested ? 3 : g_conf.screen_filter == 1 ? 2 : g_conf.filter; }
static void shader_edit_finish(bool apply);
static void screen_choose(int n) {
    if(n!=screen_choice()) discard_pending_apply();
    if(g_page==P_SHADER && n!=screen_choice()) { shader_edit_finish(false);g_page=P_MAIN;g_row=M_SHADER_PARAMS; }
    if (n==3) { g_slang_unavailable_requested=!g_slang_open; request_shader(); return; }
    if (n<0 || n>2) return;
    if(slang_status().requested || g_slang_profile.enabled) {
        g_slang.request(false); g_slang_unavailable_requested=false; g_slang_profile.enabled=false;
        if(!save_shader_profile()) { std::fprintf(stderr,"slang-profile: save failed\n"); osd(T(L"無法儲存 Shader 設定")); }
    }
    if (n == 0 || n == 1) { g_conf.filter = n; g_conf.screen_filter = 0; }
    else if (n == 2) g_conf.screen_filter = 1;      // keep the old scaler under CRT
}
static std::wstring screen_name(int n) {
    switch (n) {
    case 1: return T(L"關閉（柔化）");
    case 2: return T(L"CRT 掃描線");
    case 3: return L"CRT-Lottes";
    default: return T(L"關閉（清晰點陣）");
    }
}
// Selection is saved independently of the result of the last presented draw.
// The paused overlay can change detail before the renderer has a fresh game
// picture. Never advertise that future setting as already active.
static bool screen_waiting_for_picture() {
    if (!g_screen_seen || g_screen_last.requested != g_conf.screen_filter) return true;
    if (!g_own || !g_native_rows || !g_rendered_scale) return false;
    int h = std::min(g_win_h, g_conf.wide ? g_win_w * 9 / 16 : g_win_w * 3 / 4);
    int scale = g_conf.detail ? g_conf.detail : (h + (int)g_native_rows - 1) / (int)g_native_rows;
    return g_rendered_scale != std::clamp(scale, 1, 8) || g_rendered_wide != g_conf.wide;
}
static std::wstring screen_status() {
    std::wstring s = T(L"全畫面狀態：");
    auto st=slang_status();
    if(st.requested) {
        switch(st.phase) {
          case SlangPhase::Loading: return s+T(L"載入中，沿用原濾鏡");
          case SlangPhase::Compiling: return s+T(L"編譯中，沿用原濾鏡");
          case SlangPhase::Ready: return s+T(L"等待安全畫格，沿用原濾鏡");
          case SlangPhase::Active: return s+(g_slang_committed==st.generation && g_screen_last.external ? T(L"實際啟用") : T(L"等待新畫面（離開暫停選單）"));
          case SlangPhase::Failed: return s+T(L"套用失敗，保留原濾鏡");
          default: return s+T(L"載入中，沿用原濾鏡");
        }
    }
    if (g_conf.screen_filter != 1) return s + T(L"關閉新增後處理");
    if (screen_waiting_for_picture()) return s + T(L"等待新畫面（離開暫停選單）");
    const auto& a = g_screen_last;
    if (a.effective == a.requested) return s + T(L"實際啟用");
    if (a.reason == ScreenFilterResult::UnsupportedSize) {
        s += T(L"未啟用：尺寸不適用");
    } else s += T(L"未啟用：暫不可用");
    s += L" / "; s += a.legacy_smooth ? T(L"柔化") : T(L"清晰點陣");
    return s;
}
static std::wstring screen_status_size() {
    const auto& a = g_screen_last;
    if (!g_screen_seen || !a.source_w || !a.source_h || !a.target_w || !a.target_h) return {};
    wchar_t size[120];
    swprintf(size, std::size(size), L"%u×%u → %u×%u  (%.2f× / %.2f×)", a.source_w, a.source_h,
             a.target_w, a.target_h, double(a.target_w)/a.source_w, double(a.target_h)/a.source_h);
    return std::wstring(T(L"尺寸（裁切前）：")) + size;
}
static std::wstring times(int percent) { wchar_t s[32]; swprintf(s, 32, L"%d.%02d×", percent / 100, percent % 100); return s; }

static void window_size();
static bool g_reshape;                          // the picture's shape was changed in full screen
static void set_fullscreen(bool on) {
    static WINDOWPLACEMENT was{sizeof was};
    LONG style = GetWindowLongW(g_wnd, GWL_STYLE);
    if (on) {
        if (style & WS_OVERLAPPEDWINDOW) GetWindowPlacement(g_wnd, &was);
        MONITORINFO m{sizeof m};
        GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &m);
        SetWindowLongW(g_wnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetMenu(g_wnd, nullptr);
        SetWindowPos(g_wnd, HWND_TOP, m.rcMonitor.left, m.rcMonitor.top, m.rcMonitor.right - m.rcMonitor.left,
                     m.rcMonitor.bottom - m.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(g_wnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetMenu(g_wnd, g_bar);
        if (was.rcNormalPosition.right) SetWindowPlacement(g_wnd, &was);
        SetWindowPos(g_wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    g_conf.fullscreen = on;
    if (!on && g_reshape) { g_reshape = false; if (!IsZoomed(g_wnd)) window_size(); }
}
static int window_w(int n) { return g_conf.wide ? (240 * n * 16 + 8) / 9 : 320 * n; }
static void window_size() {
    if (g_conf.fullscreen) return;
    RECT r{0, 0, window_w(g_conf.window), 240 * g_conf.window};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(g_wnd));
    SetWindowPos(g_wnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

static void wide_toggle() {
    g_conf.wide ^= 1;
    if (g_conf.fullscreen) g_reshape = !g_reshape;
    else if (!IsZoomed(g_wnd)) window_size();
    osd(g_conf.wide ? T(L"畫面比例：16:9") : T(L"畫面比例：4:3（原版）"));
}

static std::wstring slang_wide(const std::string& str) {
    int n=MultiByteToWideChar(CP_UTF8,0,str.data(),(int)str.size(),nullptr,0);
    std::wstring w(n,L' '); if(n) MultiByteToWideChar(CP_UTF8,0,str.data(),(int)str.size(),w.data(),n); return w;
}
static bool shader_edit_ready(const SlangStatus& st) {
    return !g_pending_apply && st.requested && st.active && st.phase==SlangPhase::Active &&
           st.generation==g_slang_committed && g_screen_last.external && !st.params.empty() && st.params.size()<=32;
}
static bool shader_edit_live() { auto s=slang_status(); return s.requested && s.active && s.phase==SlangPhase::Active && s.generation==g_slang_edit_generation; }
static bool shader_edit_transaction(const std::map<std::string,float>& target,const char* action,bool cancelling) {
    if(!shader_edit_live()) return false;
    auto before=slang_status().params; bool success=true;
    for(const auto& p:before) {
        auto v=target.find(p.id); if(v==target.end()) continue;
        if(v->second==p.value) continue;
        bool ok=g_slang.set_param(g_slang_edit_generation,p.id,v->second,v->second==p.initial);
        std::fprintf(stderr,"slang-param: action=%s id=%s value=%.9g ok=%d generation=%llu\n",action,p.id.c_str(),v->second,ok,(unsigned long long)g_slang_edit_generation);
        if(!ok) { success=false;break; }
    }
    if(!success) {
        bool restored=true;
        for(const auto& p:before) if(!g_slang.set_param(g_slang_edit_generation,p.id,p.value,p.value==p.initial)) restored=false;
        if(!restored || cancelling) g_slang.unavailable("shader-parameter transaction rollback failed");
        osd(T(L"Shader 參數變更失敗"));
    }
    ++g_param_revision;
    if(shader_edit_live()) g_slang_edit=slang_status().params;
    return success;
}
static void shader_edit_finish(bool apply) {
    if(shader_edit_live()) {
        if(apply) {
            g_pending_apply=PendingShaderApply{g_slang_edit_generation,g_param_revision,slang_status().params};
            std::fprintf(stderr,"slang-param: action=apply-pending generation=%llu revision=%llu\n",(unsigned long long)g_slang_edit_generation,(unsigned long long)g_param_revision);
        } else {
            discard_pending_apply(); bool ok=shader_edit_transaction(g_slang_before,"revert",true);
            std::fprintf(stderr,"slang-param: action=cancel generation=%llu ok=%d\n",(unsigned long long)g_slang_edit_generation,ok);
        }
    }
    g_slang_edit.clear(); g_slang_before.clear(); g_slang_edit_generation=0;
}
static void shader_edit_open() {
    auto st=slang_status();
    if(!shader_edit_ready(st)) {
        osd(T(L"Shader 尚未啟用，無法調整參數")); return;
    }
    g_slang_edit_generation=st.generation; g_slang_edit=st.params; g_slang_before.clear();
    for(const auto& p:st.params) g_slang_before.emplace(p.id,p.value);
    g_page=P_SHADER; g_row=0;
    std::fprintf(stderr,"slang-param: action=open generation=%llu count=%zu\n",(unsigned long long)st.generation,st.params.size());
    for(const auto& p:st.params) std::fprintf(stderr,"slang-param: id=%s value=%.9g initial=%.9g min=%.9g max=%.9g step=%.9g\n",p.id.c_str(),p.value,p.initial,p.minimum,p.maximum,p.step);
}
static void shader_edit_change(SlangParam& p,float v,bool exact_default=false) {
    if(!shader_edit_live()) return;
    bool ok=g_slang.set_param(g_slang_edit_generation,p.id,v,exact_default);
    if(ok) { ++g_param_revision; for(const auto& current:slang_status().params) if(current.id==p.id) p.value=current.value; }
    std::fprintf(stderr,"slang-param: action=preview id=%s value=%.9g ok=%d generation=%llu\n",p.id.c_str(),p.value,ok,(unsigned long long)g_slang_edit_generation);
}
static std::wstring shader_edit_name(int row) {
    if(row==0) return T(L"套用並儲存"); if(row==1) return T(L"取消變更"); if(row==2) return T(L"重設參數");
    return slang_wide(g_slang_edit[row-3].description);
}
static std::wstring shader_edit_value(int row) {
    if(row<3) return {}; wchar_t s[64]; swprintf(s,64,L"%.5g",g_slang_edit[row-3].value); return s;
}
static void menu_set(bool open) {
    if (open == g_menu_open) return;
    if (open) { g_page = P_MAIN; g_row = 0; ++g_host_paused; }
    else { if(g_page==P_SHADER) { shader_edit_finish(false); g_page=P_MAIN; g_row=M_SHADER_PARAMS; } g_mask = 0xFFFFFFFFu; config_save(); --g_host_paused; }
    if (open) g_osd_until = 0;
    g_menu_open = open;
}
// The speeds the menus offer; one in between, out of settings.ini, moves to the next in the direction pressed
static const int kSpeeds[] = {100, 110, 120, 130, 140, 150, 175, 200, 250, 300}, kEnemySpeeds[] = {100, 150, 200, 300};
template <int N> static int speed_step(const int (&list)[N], int v, int d) {
    if (d > 0) { for (int s : list) if (s > v) return s; return list[N - 1]; }
    for (int i = N - 1; i >= 0; --i) if (list[i] < v) return list[i];
    return list[0];
}
static std::wstring enemy_name(int v) { return v == 100 ? T(L"關（原版）") : times(v); }
static void speed_toggle() {
    g_conf.speed_on = !g_conf.speed_on;
    if (g_conf.speed_on && g_conf.speed == 100) g_conf.speed = 150;
    osd(g_conf.speed_on ? T(L"倍速 ") + times(g_conf.speed) : T(L"原速"));
}

static void lang_set(int to) {
    if (!lang_there()) { osd(T(L"找不到 lang 資料夾裡的翻譯檔")); return; }
    g_sf3_lang = g_conf.lang = to;
    osd(to ? T(L"語言：繁體中文（下一句起）") : T(L"語言：日文（下一句起）"));
}
// Fonts with the letters of Traditional Chinese that come with Windows, or with Office
static const struct { const char* face; const wchar_t* name; } kFonts[] = {{"", L"點陣字（原版風格）"}, {"Microsoft JhengHei", L"微軟正黑體"}, {"MingLiU", L"細明體"}, {"DFKai-SB", L"標楷體"}};
static std::wstring font_name(const std::string& f) {
    for (auto& k : kFonts) if (f == k.face) return T(k.name);
    wchar_t w[64] = L"";
    MultiByteToWideChar(CP_UTF8, 0, f.c_str(), -1, w, 64);
    return w;
}
static void font_step(int d) {
    int n = (int)std::size(kFonts), i = 0;
    for (int k = 0; k < n; ++k) if (g_conf.font == kFonts[k].face) i = k;
    do i = (i + n + d) % n; while (i && !font_there(kFonts[i].face));
    g_conf.font = kFonts[i].face;
}
static void font_pick() {                       // any font of the computer
    LOGFONTW f{};
    f.lfCharSet = DEFAULT_CHARSET;
    MultiByteToWideChar(CP_UTF8, 0, g_conf.font.c_str(), -1, f.lfFaceName, LF_FACESIZE - 1);
    CHOOSEFONTW c{sizeof c, g_wnd};
    c.lpLogFont = &f;
    c.Flags = CF_SCREENFONTS | CF_NOVERTFONTS | CF_NOSIZESEL | CF_NOSTYLESEL | CF_NOSCRIPTSEL | CF_SCALABLEONLY | CF_INITTOLOGFONTSTRUCT;
    if (!ChooseFontW(&c)) return;
    char u[LF_FACESIZE * 4] = "";
    WideCharToMultiByte(CP_UTF8, 0, f.lfFaceName, -1, u, sizeof u, nullptr, nullptr);
    if (u[0]) g_conf.font = u;
}

// The quick save: the game's side does it at its next safe moment and says how it went.
static std::wstring quick_time(bool last) {     // when it was made; empty: there is none
    WIN32_FILE_ATTRIBUTE_DATA d;
    FILETIME l;
    SYSTEMTIME t;
    if (!GetFileAttributesExA(sf3_quick_file(last).c_str(), GetFileExInfoStandard, &d) || !FileTimeToLocalFileTime(&d.ftLastWriteTime, &l) || !FileTimeToSystemTime(&l, &t)) return L"";
    wchar_t s[64];
    swprintf(s, 64, L"%d/%d %02d:%02d:%02d", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return s;
}
static void quick_say() {
    const wchar_t* const said[] = {nullptr, T(L"已即時存檔"), T(L"已回到即時存檔的地方"), T(L"還沒有即時存檔"), T(L"即時存檔的檔案不完整，沒有讀取"),
                                          T(L"這份即時存檔是別的版本存的，不能讀取"), T(L"現在不能即時存讀，請稍後再試"), T(L"即時存檔寫不進去，請檢查磁碟空間")};
    if (int k = sf3_quick_said()) osd(said[k]);
}

static void main_change(int row, int d) {
    switch (row) {
    case M_SPEED_ON: speed_toggle(); break;
    case M_SPEED: g_conf.speed = speed_step(kSpeeds, g_conf.speed, d); break;
    case M_ENEMY: g_conf.enemy_speed = speed_step(kEnemySpeeds, g_conf.enemy_speed, d); break;
    case M_VOLUME: g_conf.volume = std::clamp(g_conf.volume + d * 5, 0, 100); break;
    case M_FULL: set_fullscreen(!g_conf.fullscreen); break;
    case M_WINDOW: g_conf.window = std::clamp(g_conf.window + d, 1, 8); window_size(); break;
    case M_DETAIL: g_conf.detail = (g_conf.detail + 9 + d) % 9; break;
    case M_TEXTURE2D: g_conf.texture2d = (g_conf.texture2d + material_filter::Count + d) % material_filter::Count; break;
    case M_TEXTURE: g_conf.texture = (g_conf.texture + 3 + d) % 3; break;
    case M_FILTER: screen_choose((screen_choice() + 4 + d) % 4); break;
    case M_WIDE: wide_toggle(); break;
    case M_LANG: lang_set(!g_conf.lang); break;
    case M_FONT: font_step(d); break;
    case M_SMOOTH: g_conf.smooth ^= 1; break;
    case M_WATER: g_conf.water ^= 1; break;
    case M_DEAD: g_conf.deadzone = std::clamp(g_conf.deadzone + d * 5, 5, 90); break;
    }
}
static std::wstring main_value(int row) {
    wchar_t s[64] = L"";
    switch (row) {
    case M_QLOAD: { std::wstring t = quick_time(false); return t.empty() ? T(L"（沒有）") : t; }
    case M_SPEED_ON: return g_conf.speed_on ? T(L"開") : T(L"關");
    case M_SPEED: return times(g_conf.speed);
    case M_ENEMY: return enemy_name(g_conf.enemy_speed);
    case M_VOLUME: swprintf(s, 64, L"%d%%", g_conf.volume); break;
    case M_FULL: return g_conf.fullscreen ? T(L"開") : T(L"關");
    case M_WINDOW: swprintf(s, 64, L"%d × %d", window_w(g_conf.window), 240 * g_conf.window); break;
    case M_WIDE: return g_conf.wide ? L"16:9" : T(L"4:3（原版）");
    case M_DETAIL: return detail_name(g_conf.detail);
    case M_TEXTURE2D: return texture2d_name(g_conf.texture2d);
    case M_TEXTURE: return texture_name(g_conf.texture);
    case M_LANG: return !lang_there() ? T(L"日文（找不到 lang 資料夾）") : g_conf.lang ? T(L"繁體中文") : T(L"日文（原版）");
    case M_FONT: return font_name(g_conf.font);
    case M_SMOOTH: return g_conf.smooth ? T(L"開") : T(L"關（原版）");
    case M_WATER: return g_conf.water ? T(L"開") : T(L"關（原版畫法）");
    case M_FILTER: return screen_name(screen_choice());
    case M_DEAD: swprintf(s, 64, L"%d%%", g_conf.deadzone); break;
    }
    return s;
}
static const wchar_t* const kMainName[M_ROWS] = {L"繼續遊戲", L"即時存檔", L"即時讀檔", L"倍速（移動、對話、戰場）", L"倍速數值", L"敵方回合加速", L"減少停頓", L"音量", L"全螢幕", L"語言", L"中文字型", L"視窗大小", L"畫面比例", L"內部解析度", L"2D 素材濾鏡", L"3D 材質濾鏡",
                                                 L"全畫面濾鏡", L"Shader 參數…", L"水面修正（船底沉入水中）", L"搖桿推多少才動", L"數值與難度…", L"按鍵設定…", L"結束遊戲"};

static PadConf* g_new_pad;                      // the one the note was about, until another is used
static void guide_open();
// The party's window: the game waits as it does for the menu, which is there again or not when it closes.
static bool g_party_alone;
static void party_open(bool alone) {
    menu_set(true);
    for (int i = 0; i < 100 && !tune_ready(); ++i) Sleep(5);        // until the game has stopped
    if (!tune_ready()) { if (alone) menu_set(false); osd(T(L"進入遊戲後才能調整")); return; }
    g_party_alone = alone;
    if (g_page==P_SHADER) { shader_edit_finish(false); g_page=P_MAIN; g_row=M_SHADER_PARAMS; }
    if (alone) g_page = P_MAIN;
    input_clear();
    party_window_open(g_wnd, [] { input_clear(); if (g_party_alone) menu_set(false); });
}

static int g_repeats;                           // how often in a row the held direction has come again
static void keys_leave() { g_page = P_MAIN; g_row = M_KEYS; }
static void menu_nav(int n, const PadConf* by = nullptr) {
    if (g_page == P_KEYS) { if (keys_nav(n, by)) keys_leave(); return; }
    int rows = page_rows(), fast = g_repeats > 40 ? 2 : g_repeats > 12 ? 1 : 0;
    if (n == N_UP) g_row = (g_row + rows - 1) % rows;
    if (n == N_DOWN) g_row = (g_row + 1) % rows;
    if (g_page == P_MAIN) {
        if (n == N_LEFT) main_change(g_row, -1);
        if (n == N_RIGHT) main_change(g_row, 1);
        if (n == N_BACK) menu_set(false);
        if (n == N_OK) {
            if (g_row == M_BACK) menu_set(false);
            else if (g_row == M_QSAVE || g_row == M_QLOAD) { sf3_quick(g_row == M_QSAVE ? QUICK_SAVE : QUICK_LOAD); menu_set(false); }
            else if (g_row == M_SHADER_PARAMS) shader_edit_open();
            else if (g_row == M_KEYS) { g_page = P_KEYS; keys_open(); }
            else if (g_row == M_TUNE) { g_page = P_TUNE; g_row = 0; }
            else if (g_row == M_QUIT) g_quit = true;
            else main_change(g_row, 1);
        }
        return;
    }
    if (g_page == P_SHADER) {
        if(!shader_edit_live() || n==N_BACK || (n==N_OK && g_row<2)) {
            shader_edit_finish(n==N_OK && g_row==0); g_page=P_MAIN; g_row=M_SHADER_PARAMS; return;
        }
        if(n==N_OK && g_row==2) { std::map<std::string,float> defaults; for(const auto& p:g_slang_edit) defaults.emplace(p.id,p.initial); shader_edit_transaction(defaults,"reset",false); }
        if(g_row>=3 && (n==N_LEFT || n==N_RIGHT || n==N_OK)) {
            auto& p=g_slang_edit[g_row-3];
            if(p.step>0 && std::isfinite(p.step)) {
                float index=(p.value-p.minimum)/p.step;
                float next=n==N_LEFT?std::ceil(index-0.00001f)-1:std::floor(index+0.00001f)+1;
                float last=std::floor((p.maximum-p.minimum)/p.step+0.00001f);
                float v = next > last ? p.maximum :
                    std::clamp(p.minimum+std::max(0.f,next)*p.step,p.minimum,p.maximum);
                shader_edit_change(p,v);
            }
        }
        return;
    }
    if (g_page == P_TUNE) {
        if (n == N_BACK || (n == N_OK && g_row == T_BACK)) { g_page = P_MAIN; g_row = M_TUNE; return; }
        if (n == N_OK && g_row == T_UNITS) {
            if (!g_by_pad) party_open(false);
            else if (tune_ready()) { unit_open(); g_page = P_UNIT; g_row = 0; } else osd(T(L"進入遊戲後才能調整"));
            return;
        }
        bool act = g_row == T_RESET || g_row == T_BACKUPS;          // these are done, not turned
        if (n == N_LEFT && !act) tune_change(g_row, -1, fast);
        if (n == N_OK || (n == N_RIGHT && !act)) tune_change(g_row, 1, fast);
        return;
    }
    if (g_page == P_UNIT) {
        if (n == N_BACK || (n == N_OK && g_row == U_BACK)) { g_page = P_TUNE; g_row = T_UNITS; return; }
        if (n == N_LEFT && g_row != U_HEAL && g_row != U_FIELD) unit_change(g_row, -1, fast);
        if (n == N_OK || (n == N_RIGHT && g_row != U_HEAL && g_row != U_FIELD)) unit_change(g_row, 1, fast);
        return;
    }
}

static D2D1_RECT_F g_panel;                     // where the menu was drawn, for the mouse
static float g_row_h, g_rows_top, g_back_l, g_back_r;     // ... and the arrow that takes from a number
static void menu_click(float x, float y) {
    if (x < g_panel.left || x > g_panel.right || y < g_rows_top) return;
    int r = (int)((y - g_rows_top) / g_row_h);
    if (r >= page_rows()) return;
    g_row = r;
    // on a number, the left arrow takes from it
    menu_nav((g_page == P_TUNE || g_page == P_UNIT || g_page == P_SHADER) && x > g_back_l && x < g_back_r ? N_LEFT : N_OK);
}

static void draw_menu(float w, float h) {
    ComPtr<ID2D1SolidColorBrush> b;
    g_d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &b);
    auto text = [&](const std::wstring& s, float x, float y, float cw, float size, uint32_t rgb, int align = 0, bool bold = false) {
        ComPtr<IDWriteTextFormat> f;
        g_write->CreateTextFormat(ui_font(), nullptr, bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                  DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, ui_locale(), &f);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetTextAlignment(align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
        b->SetColor(D2D1::ColorF(rgb));
        g_d2d->DrawText(s.c_str(), (UINT32)s.size(), f.Get(), D2D1::RectF(x, y, x + cw, y + size * 1.6f), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    auto note = [&] {
        if (GetTickCount64() >= g_osd_until) return;
        float s = std::max(14.f, h / 24);
        s = std::min(s, w / (g_osd.size() + 3.f));          // a long one in a small window
        b->SetColor(D2D1::ColorF(0, 0, 0, g_menu_open ? .85f : .6f));
        g_d2d->FillRectangle(D2D1::RectF(s, s * .7f, s * 1.8f + g_osd.size() * s, s * 2.5f), b.Get());
        text(g_osd, s * 1.4f, s * .8f, w, s, 0xFFFFFF, 0, true);
    };
    if (!g_menu_open) { note(); return; }
    if (g_page == P_KEYS) { b->SetColor(D2D1::ColorF(0, 0, 0, .55f)); g_d2d->FillRectangle(D2D1::RectF(0, 0, w, h), b.Get()); keys_draw(g_d2d.Get(), g_write.Get(), w, h, GetTickCount64() < g_osd_until ? g_osd : L""); return; }
    b->SetColor(D2D1::ColorF(0, 0, 0, .55f));
    g_d2d->FillRectangle(D2D1::RectF(0, 0, w, h), b.Get());
    int rows = page_rows();
    float tail = g_page == P_MAIN ? 5.2f : 3.2f;
    float rh = std::min(h * .92f / (rows + tail), 46.f), fs = rh * .56f, pw = std::min(w * .96f, rh * (g_page == P_MAIN ? 15.f : 19.f)), ph = rh * (rows + tail);
    g_panel = D2D1::RectF((w - pw) / 2, (h - ph) / 2, (w + pw) / 2, (h + ph) / 2);
    g_row_h = rh; g_rows_top = g_panel.top + rh * 1.9f;
    b->SetColor(D2D1::ColorF(0x10243A, .96f));
    g_d2d->FillRoundedRectangle(D2D1::RoundedRect(g_panel, 10, 10), b.Get());
    float x = g_panel.left + rh * .7f, in = pw - rh * 1.4f;
    const wchar_t* const title[] = {L"SF3-PC-Origin", L"", T(L"數值與難度"), T(L"角色能力"), T(L"Shader 參數…")};
    text(title[g_page], x, g_panel.top + rh * .4f, in, fs * 1.25f, 0xF2D27A, 0, true);
    for (int r = 0; r < rows; ++r) {
        float y = g_rows_top + rh * r, ty = y + rh * .06f;
        bool sel = r == g_row;
        if (sel) {
            b->SetColor(D2D1::ColorF(0x2C5B8A));
            float l = g_panel.left + 6, rr = g_panel.right - 6;
            g_d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, y, rr, y + rh * .95f), 6, 6), b.Get());
        }
        uint32_t c = sel ? 0xFFFFFF : 0xD5DEE8;
        text(g_page == P_MAIN ? T(kMainName[r]) : g_page == P_TUNE ? tune_name(r) : g_page==P_SHADER ? shader_edit_name(r) : unit_name(r), x, ty, in, fs, c);
        std::wstring v = g_page == P_MAIN ? main_value(r) : g_page == P_TUNE ? tune_value(r) : g_page==P_SHADER ? shader_edit_value(r) : unit_value(r);
        if (sel && !v.empty() && !(g_page == P_MAIN && r == M_QLOAD)) v = L"◀  " + v + L"  ▶";
        if (!v.empty()) text(v, x, ty, in, fs, sel ? 0xF2D27A : 0x9FB6CC, 2);
        if (sel) {                                  // where its left arrow is
            ComPtr<IDWriteTextFormat> f;
            ComPtr<IDWriteTextLayout> l;
            DWRITE_TEXT_METRICS m{};
            g_write->CreateTextFormat(ui_font(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fs, ui_locale(), &f);
            if (!v.empty() && SUCCEEDED(g_write->CreateTextLayout(v.c_str(), (UINT32)v.size(), f.Get(), 9999, 99, &l))) l->GetMetrics(&m);
            g_back_r = x + in - m.width + fs * 1.8f; g_back_l = v.empty() ? g_back_r : g_back_r - fs * 3;
        }
    }
    std::wstring foot = g_page == P_MAIN ? g_status : g_page == P_TUNE ? tune_foot(g_row) : g_page==P_SHADER ? screen_status() : std::wstring(T(L"改的是目前進度，存檔後才會寫進存檔"));
    if (g_page == P_MAIN) {
        text(screen_status(), x, g_panel.bottom - rh * 3.05f, in, fs * .80f, 0xF2D27A);
        text(screen_status_size(), x, g_panel.bottom - rh * 2.05f, in, fs * .76f, 0xAFC7DC);
    }
    text(foot, x, g_panel.bottom - rh * 1.05f, in, fs * .8f, 0x8AA0B6);
    note();
}

// ---- the menu bar ------------------------------------------------------------------------------------------
// Everything a mouse can reach at the top of the window, with the keys that do the same beside it.
enum { ID_MENU = 100, ID_SHOT, ID_SHOTS, ID_DISC, ID_QUIT, ID_SPEED_KEY, ID_FULL, ID_SMOOTH, ID_SHARP, ID_WIDE, ID_NARROW, ID_WATER, ID_SMOOTH_CPU, ID_FACES, ID_TITLES, ID_JAPANESE, ID_CHINESE, ID_BOLD, ID_FONT_OTHER, ID_KEYS, ID_KEYS_DEFAULT, ID_TUNE, ID_PARTY, ID_KEEP, ID_GROWTH, ID_FIX, ID_BACKUPS, ID_QSAVE, ID_QLOAD, ID_QLAST, ID_NONE, ID_BLOOD, ID_UI_CHINESE, ID_UI_JAPANESE, ID_GUIDE,
       ID_SPEED = 1000, ID_WINDOW = 2000, ID_VOLUME = 3000, ID_DEAD = 4000, ID_DETAIL = 5000, ID_FONT = 900, ID_EXP = 6000, ID_GOLD = 7000, ID_FRIENDS = 8000, ID_ENEMY = 9000, ID_SKILL = 10000, ID_TEXTURE = 11000, ID_IMPORTED = 8100, ID_TEXTURE2D = 12000, ID_SCREEN_EFFECT = 13000, ID_SLANG = 13005, ID_SLANG_PARAMS = 13006 };
static const PadConf* g_pad_used = &g_conf.xbox;     // the kind of controller whose names the menus and notes give
static std::vector<PadConf*> g_pads_here;       // the kinds that are connected
static std::wstring keys_of(int action) {
    std::wstring s;
    for (int k : g_conf.key[action]) if (k) s += (s.empty() ? L"" : L"、") + key_name(k);
    for (int c : g_pad_used->bind[action]) if (c >= 0) s += (s.empty() ? T(L"手把 ") : T(L"　手把 ")) + pad_name(g_pad_used->type, c);
    return s.empty() ? s : L"\t" + s;
}
static std::wstring pads_said() {
    std::wstring s;
    for (auto* c : g_pads_here) s += (s.empty() ? L"" : L"、") + pad_title(*c);
    return s.empty() ? T(L"未連接") : s;
}
static void guide_open() {                      // the guided setup, straight from the game
    if(g_page==P_SHADER){shader_edit_finish(false);g_page=P_MAIN;g_row=M_SHADER_PARAMS;}
    PadConf* c = g_new_pad && std::find(g_pads_here.begin(), g_pads_here.end(), g_new_pad) != g_pads_here.end() ? g_new_pad
               : std::find(g_pads_here.begin(), g_pads_here.end(), g_pad_used) != g_pads_here.end() ? const_cast<PadConf*>(g_pad_used) : g_pads_here.empty() ? nullptr : g_pads_here[0];
    if (!c) return;
    menu_set(true);
    g_page = P_KEYS;
    keys_open(c);
}
static void bar_fill(HMENU m, int which) {
    while (DeleteMenu(m, 0, MF_BYPOSITION)) {}
    auto add = [&](int id, const std::wstring& s, bool on = false, bool radio = false) {
        MENUITEMINFOW i{sizeof i, MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_FTYPE};
        i.fType = radio ? MFT_RADIOCHECK : MFT_STRING;
        i.fState = (on ? MFS_CHECKED : 0) | (id == ID_NONE ? MFS_DISABLED : 0);
        i.wID = (UINT)id;
        i.dwTypeData = (LPWSTR)s.c_str();
        InsertMenuItemW(m, (UINT)GetMenuItemCount(m), TRUE, &i);
    };
    auto line = [&] { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
    auto filter_group = [&](const wchar_t* title, const auto& name, int selected, const auto& ids) {
        HMENU sub = CreatePopupMenu();
        if (!sub) return;
        for (int n = 0; n < (int)std::size(ids); ++n) {
            std::wstring label = name(n);
            MENUITEMINFOW i{sizeof i, MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_FTYPE};
            i.fType = MFT_RADIOCHECK;
            i.fState = selected == n ? MFS_CHECKED : 0;
            i.wID = (UINT)ids[n]; i.dwTypeData = (LPWSTR)label.c_str();
            InsertMenuItemW(sub, (UINT)n, TRUE, &i);
        }
        if (!AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, title)) DestroyMenu(sub);
    };
    wchar_t s[128];
    switch (which) {
    case 0:
        add(ID_MENU, T(L"遊戲內選單") + keys_of(ACT_MENU));
        line();
        {
            std::wstring t = quick_time(false), l = quick_time(true);
            add(ID_QSAVE, T(L"即時存檔") + keys_of(ACT_QSAVE));
            add(t.empty() ? ID_NONE : ID_QLOAD, T(L"即時讀檔（") + (t.empty() ? T(L"沒有") : t) + L"）" + keys_of(ACT_QLOAD));
            add(l.empty() ? ID_NONE : ID_QLAST, T(L"讀取前一份即時存檔（") + (l.empty() ? T(L"沒有") : l) + L"）");
        }
        line();
        add(ID_SHOT, T(L"擷取畫面") + keys_of(ACT_SHOT));
        add(ID_SHOTS, T(L"開啟截圖資料夾"));
        line();
#ifdef SF3_NATIVE
        if (!g_cfg.media.empty()) {
            HMENU choices = CreatePopupMenu();
            // Four fixed identities; only the same validated resolver used by
            // the Launcher can enable a title. No path or staging enumeration.
            for (const auto& title : sf3_media::titles) {
                int selected = title.scenario - 1;
                const auto dir = imported::current(exe_dir(), selected);
                std::error_code error;
                bool running = title.scenario == g_sf3_scenario;
                bool active = running && !dir.empty() &&
                    std::filesystem::equivalent(g_cfg.media, dir + "Media.txt", error);
                std::wstring label = T(title.label);
                if (active) label += T(L"（使用中）");
                else if (running) label += T(L"（本作品執行中）");
                else if (dir.empty()) label += T(L"（未匯入或資料不完整）");
                UINT flags = MF_STRING | (dir.empty() ? MF_GRAYED : 0) | (running ? MF_CHECKED : 0);
                AppendMenuW(choices, flags, ID_IMPORTED + selected, label.c_str());
            }
            AppendMenuW(m, MF_POPUP, (UINT_PTR)choices, T(L"切換作品（重新啟動）"));
        } else
#endif
            add(ID_DISC, T(L"更換光碟映像…"));
        line();
#ifdef SF3_NATIVE
        add(ID_TITLES, T(L"回到作品選擇畫面"));
#endif
        add(ID_QUIT, T(L"結束遊戲"));
        break;
    case 1:
        add(ID_SPEED_KEY, T(L"切換倍速") + keys_of(ACT_SPEED), g_conf.speed_on);
        line();
        for (int v : kSpeeds)
            add(ID_SPEED + v, v == 100 ? T(L"原速") : times(v), g_conf.speed_on ? g_conf.speed == v : v == 100, true);
        line();
        add(ID_NONE, T(L"只加快移動、對話與戰場，音樂維持原速"));
        line();
        for (int v : kEnemySpeeds) add(ID_ENEMY + v, T(L"敵方回合加速：") + enemy_name(v), g_conf.enemy_speed == v, true);
        line();
        add(ID_SMOOTH_CPU, T(L"減少停頓（縮短轉場與換人時的等待）"), g_conf.smooth == 1);
        break;
    case 2:
        add(ID_FULL, T(L"全螢幕") + keys_of(ACT_FULLSCREEN), g_conf.fullscreen);
        line();
        add(ID_WIDE, T(L"畫面比例 16:9（兩側補上場景）"), g_conf.wide == 1, true);
        add(ID_NARROW, T(L"畫面比例 4:3（原版）"), g_conf.wide == 0, true);
        line();
        for (int v = 1; v <= 8; ++v) {
            swprintf(s, 128, T(L"視窗 %d × %d"), window_w(v), 240 * v);
            add(ID_WINDOW + v, s, !g_conf.fullscreen && g_conf.window == v, true);
        }
        line();
        for (int v = 0; v <= 8; v = v < 4 ? v + 1 : v + 2) add(ID_DETAIL + v, T(L"內部解析度：") + detail_name(v), g_conf.detail == v, true);
        line();
        {
            int ids[material_filter::Count];
            for (int n = 0; n < material_filter::Count; ++n) ids[n] = ID_TEXTURE2D + n;
            filter_group(T(L"2D 素材濾鏡"), texture2d_name, g_conf.texture2d, ids);
        }
        {
            const int ids[] = {ID_TEXTURE, ID_TEXTURE + 1, ID_TEXTURE + 2};
            filter_group(T(L"3D 材質濾鏡"), texture_name, g_conf.texture, ids);
        }
        {
            const int ids[] = {ID_SHARP, ID_SMOOTH, ID_SCREEN_EFFECT + 2, ID_SLANG};
            filter_group(T(L"全畫面濾鏡"), screen_name, screen_choice(), ids);
            add(ID_SLANG_PARAMS, T(L"Shader 參數…"));
            add(ID_NONE, screen_status());
            if (auto size = screen_status_size(); !size.empty()) add(ID_NONE, size);
        }
        line();
        add(ID_WATER, T(L"水面修正（船底沉入水中）"), g_conf.water == 1);
        if (faces_there()) add(ID_FACES, T(L"光轉頭像用特典光碟重繪版"), g_conf.faces == 1);
        break;
    case 3:
        for (int v = 100; v >= 0; v -= 10) {
            swprintf(s, 128, v ? L"%d%%" : T(L"靜音"), v);
            add(ID_VOLUME + v, s, (g_conf.volume + 5) / 10 * 10 == v, true);
        }
        break;
    case 4:
        add(ID_KEYS, T(L"按鍵設定…（鍵盤與手把）"));
        add(g_pads_here.empty() ? ID_NONE : ID_GUIDE, T(L"依序設定手把的每個按鍵…"));
        add(ID_KEYS_DEFAULT, T(L"恢復預設按鍵（鍵盤與所有手把）"));
        line();
        for (int v = 10; v <= 60; v += 10) {
            swprintf(s, 128, T(L"搖桿推超過 %d%% 才動"), v);
            add(ID_DEAD + v, s, (g_conf.deadzone + 5) / 10 * 10 == v, true);
        }
        line();
        add(ID_NONE, T(L"手把：") + pads_said());
        for (int a = 0; a <= ACT_START; ++a) add(ID_NONE, T(kActionName[a]) + keys_of(a));
        break;
    case 5:
        add(ID_CHINESE, T(L"繁體中文"), g_sf3_lang == 1, true);
        add(ID_JAPANESE, T(L"日文（原版）"), g_sf3_lang == 0, true);
        line();
        for (int k = 0; k < (int)std::size(kFonts); ++k)
            if (!k || font_there(kFonts[k].face)) add(ID_FONT + k, T(L"中文字型：") + std::wstring(T(kFonts[k].name)), g_conf.font == kFonts[k].face, true);
        {
            bool other = std::none_of(std::begin(kFonts), std::end(kFonts), [](auto& k) { return g_conf.font == k.face; });
            add(ID_FONT_OTHER, other ? T(L"電腦中的其他字型：") + font_name(g_conf.font) + L"…" : T(L"電腦中的其他字型…"), other, true);
        }
        add(ID_BOLD, T(L"字型加粗"), g_conf.bold == 1);
        line();
        add(ID_NONE, T(L"人名與存檔兩種語言通用，隨時可以切換"));
        line();
        add(ID_UI_CHINESE, T(L"選單與視窗：") + std::wstring(L"繁體中文"), !g_ui, true);          // each in its own language, for whoever cannot read the other
        add(ID_UI_JAPANESE, T(L"選單與視窗：") + std::wstring(L"日本語"), g_ui, true);
        break;
    case 6:
        add(ID_PARTY, T(L"角色資料…（能力、裝備、魔法、熟練度、友情）"));
        add(ID_TUNE, T(L"調整數值與難度…"));
        line();
        for (int v : {100, 150, 200, 300, 500, 1000}) add(ID_EXP + v, T(L"經驗值 ") + (v == 100 ? T(L"1×（原版）") : times(v)), g_tune.exp == v, true);
        line();
        for (int v : {100, 150, 200, 300}) add(ID_GOLD + v, T(L"金錢 ") + (v == 100 ? T(L"1×（原版）") : times(v)), g_tune.gold == v, true);
        line();
        for (int v : {1, 2, 3}) add(ID_FRIENDS + v, T(L"好感度 ") + std::to_wstring(v) + (v == 1 ? T(L"×（原版）") : L"×"), g_tune.friends == v, true);
        add(ID_KEEP, T(L"摯友判定失敗不扣好感度"), g_tune.keep);
        line();
        for (int v : {1, 2, 3}) add(ID_SKILL + v, T(L"武器熟練度 ") + std::to_wstring(v) + (v == 1 ? T(L"×（原版）") : L"×"), g_tune.skill == v, true);
        line();
        add(ID_GROWTH, T(L"升級成長每次都是最大值"), g_tune.growth);
        add(ID_FIX, T(L"修正原版資料錯誤（加洛修、巴納德的成長，敵人強度的順序）"), g_tune.fix);
        if (g_sf3_scenario == 2) add(ID_BLOOD, T(L"隱藏挑戰：神殿戰可以與血雨部隊為敵"), g_tune.blood);
        line();
        add(ID_BACKUPS, T(L"開啟存檔備份資料夾"));
        break;
    }
}
static const wchar_t* const kBarName[] = {L"遊戲(&G)", L"倍速(&S)", L"畫面(&V)", L"聲音(&A)", L"按鍵(&K)", L"語言(&L)", L"數值(&N)"};
const int kBars = 7;
static void bar_make() {
    g_bar = CreateMenu();
    for (int i = 0; i < kBars; ++i) {
        HMENU m = CreatePopupMenu();
        bar_fill(m, i);
        AppendMenuW(g_bar, MF_POPUP, (UINT_PTR)m, T(kBarName[i]));
    }
}
static std::string pick_disc();
static bool disc_is_ours(const std::string& cue);
static void tune_to(int row, int& v, int to) {
    for (int i = 0; i < 8 && v != to; ++i) tune_change(row, 1, 0);
}
static void bar_command(int id) {
    if(g_page==P_SHADER && (id==ID_KEYS || id==ID_GUIDE || id==ID_TUNE || id==ID_PARTY || id==ID_QUIT || id==ID_TITLES)) {
        shader_edit_finish(false);g_page=P_MAIN;g_row=M_SHADER_PARAMS;
    }
#ifdef SF3_NATIVE
    if (!g_cfg.media.empty() && id >= ID_IMPORTED && id < ID_IMPORTED + 4) {
        if (g_quit || g_pending_title != -1) return;
        int selected = id - ID_IMPORTED;
        const auto* title = sf3_media::by_scenario(selected + 1);
        auto result = imported::choose_switch(exe_dir(), g_sf3_scenario, selected, [&] {
            std::wstring question = T(L"切換作品並重新啟動？\n") + std::wstring(T(title->label)) +
                T(L"\n\n未儲存的遊戲進度將遺失。");
            return MessageBoxW(g_wnd, question.c_str(), T(L"切換作品"),
                               MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
        });
        if (result == imported::SwitchDecision::selected) {
            if(g_page==P_SHADER) { shader_edit_finish(false); g_page=P_MAIN; g_row=M_SHADER_PARAMS; }
            g_pending_title = selected;
            g_quit = true;
        } else if (result == imported::SwitchDecision::unavailable) {
            osd(T(L"所選作品的匯入資料不完整，請重新轉換。"));
        }
        return;                         // same / cancel never change settings
    }
#endif
    if (id >= ID_DETAIL && id <= ID_DETAIL + 8) g_conf.detail = id - ID_DETAIL;
    else if (id >= ID_TEXTURE && id <= ID_TEXTURE + 2) g_conf.texture = id - ID_TEXTURE;
    else if (id >= ID_TEXTURE2D && id < ID_TEXTURE2D + material_filter::Count) g_conf.texture2d = id - ID_TEXTURE2D;
    else if (id == ID_SCREEN_EFFECT + 2) screen_choose(2);
    else if (id == ID_SLANG) screen_choose(3);
    else if (id == ID_SLANG_PARAMS) { if(g_page!=P_SHADER) { auto st=slang_status(); if(shader_edit_ready(st)) { menu_set(true); shader_edit_open(); } else osd(T(L"Shader 尚未啟用，無法調整參數")); } }
    else     if (id >= ID_SPEED && id <= ID_SPEED + 300) {
        int v = id - ID_SPEED;
        g_conf.speed_on = v > 100;
        if (v > 100) g_conf.speed = v;
        osd(v > 100 ? T(L"倍速 ") + times(v) : T(L"原速"));
    } else if (id >= ID_WINDOW && id <= ID_WINDOW + 8) {
        if (g_conf.fullscreen) set_fullscreen(false);
        g_conf.window = id - ID_WINDOW;
        window_size();
    } else if (id >= ID_ENEMY && id <= ID_ENEMY + 300) {
        g_conf.enemy_speed = id - ID_ENEMY;
        osd(T(L"敵方回合加速：") + enemy_name(g_conf.enemy_speed));
    } else if (id >= ID_VOLUME && id <= ID_VOLUME + 100) g_conf.volume = id - ID_VOLUME;
    else if (id >= ID_DEAD && id <= ID_DEAD + 90) g_conf.deadzone = id - ID_DEAD;
    else if (id >= ID_EXP && id <= ID_EXP + 1000) tune_to(T_EXP, g_tune.exp, id - ID_EXP);
    else if (id >= ID_GOLD && id <= ID_GOLD + 300) tune_to(T_GOLD, g_tune.gold, id - ID_GOLD);
    else if (id >= ID_FRIENDS && id <= ID_FRIENDS + 3) tune_to(T_FRIENDS, g_tune.friends, id - ID_FRIENDS);
    else if (id >= ID_SKILL && id <= ID_SKILL + 3) tune_to(T_SKILL, g_tune.skill, id - ID_SKILL);
    else if (id >= ID_FONT && id < ID_FONT + (int)std::size(kFonts)) g_conf.font = kFonts[id - ID_FONT].face;
    else switch (id) {
    case ID_MENU: menu_set(!g_menu_open); break;
    case ID_SHOT: g_grab = true; break;
    case ID_QSAVE: case ID_QLOAD: case ID_QLAST: sf3_quick(id == ID_QSAVE ? QUICK_SAVE : id == ID_QLOAD ? QUICK_LOAD : QUICK_LOAD_LAST); menu_set(false); break;
    case ID_SHOTS: {
        std::string d = exe_dir() + "screenshots";
        CreateDirectoryA(d.c_str(), nullptr);
        ShellExecuteA(g_wnd, "open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case ID_DISC: {
#ifdef SF3_NATIVE
        if (!g_cfg.media.empty()) return;  // local titles use ID_IMPORTED only
#endif
        std::string c = pick_disc();
        if (!c.empty()) { g_conf.disc = c; osd(T(L"下次啟動時使用新的映像")); }
        break;
    }
    case ID_QUIT: g_quit = true; break;
#ifdef SF3_NATIVE
    case ID_TITLES: g_pending_title = 4; g_quit = true; break;
#endif
    case ID_SPEED_KEY: speed_toggle(); break;
    case ID_FULL: set_fullscreen(!g_conf.fullscreen); break;
    case ID_SMOOTH: screen_choose(1); break;
    case ID_SHARP: screen_choose(0); break;
    case ID_WIDE: if (!g_conf.wide) wide_toggle(); break;
    case ID_NARROW: if (g_conf.wide) wide_toggle(); break;
    case ID_JAPANESE: case ID_CHINESE: lang_set(id == ID_CHINESE); break;
    case ID_UI_CHINESE: case ID_UI_JAPANESE:
        g_ui = g_conf.ui = id == ID_UI_JAPANESE;
        for (int i = 0; i < kBars; ++i) ModifyMenuW(g_bar, (UINT)i, MF_BYPOSITION | MF_POPUP, (UINT_PTR)GetSubMenu(g_bar, i), T(kBarName[i]));
        DrawMenuBar(g_wnd);
        break;
    case ID_BOLD: g_conf.bold ^= 1; break;
    case ID_FONT_OTHER: font_pick(); break;
    case ID_FACES: g_sf3_faces = g_conf.faces ^= 1; osd(T(L"之後讀取的頭像會用") + std::wstring(g_conf.faces ? T(L"特典重繪版") : T(L"原版"))); break;
    case ID_SMOOTH_CPU: g_conf.smooth ^= 1; osd(g_conf.smooth ? T(L"減少停頓：開") : T(L"減少停頓：關")); break;
    case ID_WATER: g_conf.water ^= 1; osd(g_conf.water ? T(L"水面修正：開") : T(L"水面修正：關")); break;
    case ID_KEYS: menu_set(true); g_page = P_KEYS; keys_open(); break;
    case ID_GUIDE: guide_open(); break;
    case ID_TUNE: menu_set(true); g_page = P_TUNE; g_row = 0; break;
    case ID_PARTY: party_open(!g_menu_open); break;
    case ID_KEEP: tune_change(T_KEEP, 1, 0); break;
    case ID_GROWTH: tune_change(T_GROWTH, 1, 0); break;
    case ID_FIX: tune_change(T_FIX, 1, 0); break;
    case ID_BLOOD: tune_change(T_BLOOD, 1, 0); break;
    case ID_BACKUPS: tune_change(T_BACKUPS, 1, 0); break;
    case ID_KEYS_DEFAULT:
        g_conf.default_keys(); g_conf.xbox.defaults();
        config_pads_default();
        osd(T(L"已恢復預設按鍵")); break;
    }
    if (!g_menu_open) config_save();
}

// ---- drawing the window ----------------------------------------------------------------------------------
static void grab(ID3D11Texture2D* back) {
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> t;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &t))) return;
    g_ctx->CopyResource(t.Get(), back);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g_ctx->Map(t.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
    Frame f;
    f.w = (int)d.Width; f.h = (int)d.Height; f.px.resize((size_t)f.w * f.h);
    for (int y = 0; y < f.h; ++y) for (int x = 0; x < f.w; ++x) f.px[(size_t)y * f.w + x] = ((const uint32_t*)((const char*)m.pData + y * m.RowPitch))[x] & 0xFFFFFF;
    g_ctx->Unmap(t.Get(), 0);
    CreateDirectoryA((exe_dir() + "screenshots").c_str(), nullptr);
    SYSTEMTIME s;
    GetLocalTime(&s);
    char n[128];
    std::snprintf(n, sizeof n, "screenshots/%04d%02d%02d-%02d%02d%02d-%03d.png", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond, s.wMilliseconds);
    std::thread([path = exe_dir() + n, f = std::move(f)] { write_png(path, f); }).detach();
}

static double g_draw_submit_ms;
static int g_draw_field;
static bool g_draw_presented;
// Optional delayed GPU screen-pass measurements, each result carries its own historical frame tag.
static struct ScreenTiming {
    struct Slot { ComPtr<ID3D11Query> d,a,b; bool pending=false; int field=0; uint64_t generation=0,compile=0; SlangPhase phase=SlangPhase::Original; bool requested=false,active=false,external=false; };
    Slot slots[8]; bool initialized=false,available=true; unsigned samples=0, valid=0, ring_full=0, unavailable=0, capped=0, disjoint=0, errors=0;
    const char* skip=nullptr;
    void record(const Slot& s,const char* outcome,double ms=-1) {
        std::fprintf(stderr,"slang-gpu: field=%d screen_ms=%.5f phase=%s requested=%d active=%d generation=%llu compile=%llu external=%d outcome=%s\n",
                     s.field,ms,slang_phase(s.phase),s.requested,s.active,(unsigned long long)s.generation,
                     (unsigned long long)s.compile,s.external,outcome);
    }
    void tag(Slot& s,bool external) {
        const auto st=slang_status();
        s.field=g_draw_field;s.generation=st.generation;s.compile=st.compile_count;s.phase=st.phase;
        s.requested=st.requested;s.active=st.active;s.external=external;
    }
    Slot* begin(bool timed) {
        skip=nullptr;
        if(!timed)return nullptr;
        if(!available) { ++unavailable; skip="unavailable"; return nullptr; }
        if(!initialized) {
            initialized=true;
            for(auto& s:slots) {
                D3D11_QUERY_DESC dis{D3D11_QUERY_TIMESTAMP_DISJOINT,0}, ts{D3D11_QUERY_TIMESTAMP,0};
                if(FAILED(g_dev->CreateQuery(&dis,&s.d)) || FAILED(g_dev->CreateQuery(&ts,&s.a)) || FAILED(g_dev->CreateQuery(&ts,&s.b))) {available=false; ++unavailable; skip="query-create"; return nullptr;}
            }
        }
        for(auto& s:slots) if(s.pending) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{}; UINT64 a=0,b=0;
            HRESULT hd=g_ctx->GetData(s.d.Get(),&d,sizeof d,D3D11_ASYNC_GETDATA_DONOTFLUSH), ha=g_ctx->GetData(s.a.Get(),&a,sizeof a,D3D11_ASYNC_GETDATA_DONOTFLUSH), hb=g_ctx->GetData(s.b.Get(),&b,sizeof b,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(FAILED(hd)||FAILED(ha)||FAILED(hb)) { ++errors; record(s,"query-error"); s.pending=false; available=false; continue; }
            if(hd!=S_OK||ha!=S_OK||hb!=S_OK)continue;
            if(d.Disjoint) { ++disjoint; record(s,"disjoint"); s.pending=false; continue; }
            if(!d.Frequency||b<a) { ++errors; record(s,"invalid-timestamp"); s.pending=false; continue; }
            s.pending=false; ++valid; record(s,"valid",(b-a)*1000.0/d.Frequency);
        }
        if(!available) { ++unavailable; skip="unavailable"; return nullptr; }
        if(samples>=20000) { ++capped; skip="sample-cap"; return nullptr; }
        for(auto& s:slots)if(!s.pending){g_ctx->Begin(s.d.Get());g_ctx->End(s.a.Get());++samples;return &s;}
        ++ring_full; skip="ring-full"; return nullptr; // GPU backlog: never wait or recycle an outstanding slot.
    }
    void end(Slot* s,bool external) {
        if(!s) { if(skip) { Slot missed; tag(missed,external); record(missed,skip); } return; }
        g_ctx->End(s->b.Get());g_ctx->End(s->d.Get());
        tag(*s,external);s->pending=true;
    }
    void finish() {
        if(!initialized)return;
        unsigned pending=0;
        for(auto& s:slots) { if(s.pending) { ++pending; record(s,"tail-unresolved"); } s=Slot{}; }
        std::fprintf(stderr,"slang-gpu-summary: submitted=%u valid=%u skipped=%u ring_full=%u unavailable=%u capped=%u disjoint=%u errors=%u pending=%u\n",
                     samples,valid,ring_full+unavailable+capped,ring_full,unavailable,capped,disjoint,errors,pending);
        initialized=false;
    }
} g_screen_timing;
static bool draw(bool timed) {
    g_draw_presented=false;
    LARGE_INTEGER began{}; if(timed)QueryPerformanceCounter(&began);
    RECT r;
    GetClientRect(g_wnd, &r);
    int w = r.right, h = r.bottom;
    if (w <= 0 || h <= 0) return true;
    if (w != g_win_w || h != g_win_h) {
        g_ctx->ClearState();
        g_d2d->SetTarget(nullptr);
        HR(g_swap->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT));
        g_win_w = w; g_win_h = h;
    }
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> rt;
    HR(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)));
    HR(g_dev->CreateRenderTargetView(back.Get(), nullptr, &rt));
    const float black[4] = {0, 0, 0, 1};
    g_ctx->ClearRenderTargetView(rt.Get(), black);
    if (g_srv) {
        // Process only the composed video; Direct2D host UI remains below this
        // block, and F12 reads the actual presented viewport afterwards.
        auto* timing_slot=g_screen_timing.begin(timed);
        const auto now = g_screen.draw(rt.Get(), g_srv.Get(), (UINT)g_tex_w, (UINT)g_tex_h, g_native_rows,
                                       (UINT)w, (UINT)h, g_across, g_conf.screen_filter, g_conf.filter != 0, &g_slang, (uint64_t)g_draw_field);
        g_screen_timing.end(timing_slot,now.external);
        static ScreenFilterResult prev;
        const bool changed = now.requested != prev.requested || now.effective != prev.effective || now.reason != prev.reason;
        if ((now.requested || prev.requested || now.external || prev.external || slang_status().requested) &&
            (changed || now.external!=prev.external || now.source_w != prev.source_w || now.source_h != prev.source_h ||
             now.target_w != prev.target_w || now.target_h != prev.target_h || now.legacy_smooth != prev.legacy_smooth ||
             now.viewport.TopLeftX!=prev.viewport.TopLeftX || now.viewport.TopLeftY!=prev.viewport.TopLeftY ||
             now.viewport.Width!=prev.viewport.Width || now.viewport.Height!=prev.viewport.Height)) {
            std::fprintf(stderr, "screen-filter: selected=%d effective=%d fallback=%s reason=%d source=%ux%u target=%ux%u viewport=%.1f,%.1f %.1fx%.1f\n",
                now.requested, now.effective, now.legacy_smooth ? "smooth" : "sharp", (int)now.reason, now.source_w, now.source_h,
                now.target_w, now.target_h, now.viewport.TopLeftX, now.viewport.TopLeftY, now.viewport.Width, now.viewport.Height);
        }
        if (changed && now.requested == 1 && now.reason == ScreenFilterResult::Unavailable)
            osd(T(L"全畫面濾鏡：無法啟用，沿用原顯示方式"));
        prev = now;
        g_screen_last = now; g_screen_seen = now.source_w && now.source_h && now.target_w && now.target_h;
        auto st=slang_status(); static SlangStatus old; static bool old_external;
        if(st.phase!=old.phase || st.generation!=old.generation || st.compile_count!=old.compile_count || st.requested!=old.requested || st.active!=old.active || now.external!=old_external) {
            std::fprintf(stderr,"slang-screen: phase=%s requested=%d active=%d generation=%llu compile=%llu external=%d\n",slang_phase(st.phase),st.requested,st.active,(unsigned long long)st.generation,(unsigned long long)st.compile_count,now.external);
            if(st.requested) osd(screen_status()); old=st; old_external=now.external;
        }
        if(!g_menu_open && st.requested && (st.phase==SlangPhase::Loading || st.phase==SlangPhase::Compiling || st.phase==SlangPhase::Ready)) osd(screen_status());
    }
    if (g_menu_open || GetTickCount64() < g_osd_until) {
        ComPtr<IDXGISurface> surf;
        ComPtr<ID2D1Bitmap1> bmp;
        HR(back.As(&surf));
        D2D1_BITMAP_PROPERTIES1 p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                           D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        HR(g_d2d->CreateBitmapFromDxgiSurface(surf.Get(), &p, &bmp));
        g_d2d->SetTarget(bmp.Get());
        g_d2d->BeginDraw();
        draw_menu((float)w, (float)h);
        HRESULT overlay_result=g_d2d->EndDraw();
        g_d2d->SetTarget(nullptr);
        HR(overlay_result);
    }
    if (g_grab.exchange(false)) grab(back.Get());
    if(timed) { LARGE_INTEGER ended{},freq; QueryPerformanceCounter(&ended); QueryPerformanceFrequency(&freq);
        g_draw_submit_ms=(ended.QuadPart-began.QuadPart)*1000.0/freq.QuadPart; }
    HRESULT hr = g_swap->Present(1, 0);
    g_draw_presented=hr==S_OK;
    if(g_draw_presented && g_srv) { auto st=slang_status(); slang_commit_active(st,g_screen_last.external,g_draw_field);apply_after_draw(st,g_screen_last.external); }
    if (hr == DXGI_STATUS_OCCLUDED) Sleep(10);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) { std::fprintf(stderr, "the graphics device was lost\n"); return false; }
    return true;
}

// ---- the window's thread ------------------------------------------------------------------------------------
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_CLOSE: g_quit = true; return 0;
    case WM_KILLFOCUS: input_clear(); return 0;
    case WM_COMMAND: if (!HIWORD(a)) bar_command(LOWORD(a)); return 0;
    case WM_INITMENUPOPUP: for (int i = 0; g_bar && i < kBars; ++i) if (GetSubMenu(g_bar, i) == (HMENU)a) bar_fill((HMENU)a, i); return 0;
    case WM_ENTERMENULOOP: input_clear(); g_bar_open = true; ++g_host_paused; return 0;     // the game waits while it is open
    case WM_EXITMENULOOP: g_bar_open = false; --g_host_paused; g_mask = 0xFFFFFFFFu; return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        g_repeats = 0;
        if (g_menu_open && g_page == P_KEYS) { bool leave; keys_mouse((float)GET_X_LPARAM(b), (float)GET_Y_LPARAM(b), m == WM_RBUTTONDOWN, leave); if (leave) keys_leave(); }
        else if (g_menu_open && m == WM_LBUTTONDOWN) menu_click((float)GET_X_LPARAM(b), (float)GET_Y_LPARAM(b));
        return 0;
    case WM_DEVICECHANGE: input_look(); break;
    case WM_SYSKEYDOWN: if (a == VK_RETURN) { set_fullscreen(!g_conf.fullscreen); return 0; } break;
    case WM_SYSCHAR: return 0;
    case WM_SETCURSOR: if (LOWORD(b) == HTCLIENT && g_conf.fullscreen && !g_menu_open) { SetCursor(nullptr); return TRUE; } break;
    case WM_KEYUP: input_key((int)a, false); return 0;
    case WM_KEYDOWN: {
        int vk = (int)a;
        if (g_menu_open && g_page == P_KEYS) {
            if (keys_busy() && b >> 30 & 1) return 0;
            if (keys_key(vk)) return 0;
        }
        if (g_menu_open) {
            g_repeats = b >> 30 & 1 ? g_repeats + 1 : 0;
            switch (vk) {
            case VK_UP: menu_nav(N_UP); break;
            case VK_DOWN: menu_nav(N_DOWN); break;
            case VK_LEFT: menu_nav(N_LEFT); break;
            case VK_RIGHT: menu_nav(N_RIGHT); break;
            case VK_RETURN: if (!(b >> 30 & 1)) menu_nav(N_OK); break;
            case VK_ESCAPE: if (!(b >> 30 & 1)) menu_nav(N_BACK); return 0;     // not also the action that opens the menu
            case VK_DELETE: menu_nav(N_CLEAR); break;
            }
        } else if (vk == VK_F3 && !(b >> 30 & 1) && std::none_of(&g_conf.key[0][0], &g_conf.key[0][0] + ACT_COUNT * kBinds, [](int k) { return k == VK_F3; })) guide_open();
        if (!(b >> 30 & 1)) input_key(vk, true);        // not the repeats of a key that is held
        return 0;
    }
    }
    return DefWindowProcW(w, m, a, b);
}

// Says it when a controller comes or goes; of one nobody knows, once, how to set it up.
static void pads_changed(const std::vector<PadNow>& pads) {
    std::vector<PadConf*> now;
    for (auto& p : pads) if (std::find(now.begin(), now.end(), p.conf) == now.end()) now.push_back(p.conf);
    if (now == g_pads_here) return;
    for (PadConf* c : now) {
        if (std::find(g_pads_here.begin(), g_pads_here.end(), c) != g_pads_here.end()) continue;
        if (g_pads_here.empty()) g_pad_used = c;
        if (c->type == PT_XBOX) continue;                       // as it always was
        const bool first = c->type == PT_OTHER && !c->keep;
        const int m = c->bind[ACT_MENU][0] >= 0 ? c->bind[ACT_MENU][0] : c->bind[ACT_MENU][1];
        if (first) g_new_pad = c;
        osd(pad_title(*c) + (first ? T(L"：可以用了。按鍵不對請按 F3 依序設定") : m >= 0 ? T(L"　選單：") + pad_name(c->type, m) : T(L"：已連接")));
        g_osd_until += first ? 6500 : 2000;
        if (first) { c->keep = true; if (!g_menu_open) config_save(); }
    }
    for (PadConf* c : g_pads_here) if (c->type != PT_XBOX && std::find(now.begin(), now.end(), c) == now.end()) osd(pad_title(*c) + T(L"：已拔除"));
    g_pads_here = now;
}

// The menu by controller, and the actions that are the window's. Its own fixed keys, so that no binding locks anyone out.
static void poll_actions() {
    static uint32_t was, was_nav;
    static ULONGLONG repeat;
    const std::vector<PadNow> pads = input_pads();
    uint32_t a = input_actions(pads), nav = 0, edge = a & ~was;
    bool open = g_menu_open;
    was = a;
    const PadConf* by = nullptr;
    for (auto& p : pads) { const uint32_t n = pad_nav(*p.conf, p.bits); nav |= n; if (n || !by) by = p.conf; if (p.bits) { g_pad_used = p.conf; if (g_new_pad != p.conf) g_new_pad = nullptr; } }
    pads_changed(pads);
    uint32_t pe = nav & ~was_nav;
    if (party_window()) { was_nav = nav; return; }
    if (open && g_page == P_KEYS && keys_pads(pads)) { was_nav = nav; return; }
    if (open) {
        ULONGLONG t = GetTickCount64();
        for (int d = N_UP; d <= N_RIGHT; ++d) {
            if (pe >> d & 1) { g_repeats = 0; menu_nav(d, by); repeat = t + 400; }
            else if ((nav >> d & 1) && t >= repeat) { ++g_repeats; menu_nav(d, by); repeat = t + 90; }
        }
        g_by_pad = true;
        for (int n = N_OK; n <= N_NEXT; ++n) if ((pe >> n & 1) && (n < N_PREV || g_page == P_KEYS)) { g_repeats = 0; menu_nav(n, by); break; }
        g_by_pad = false;
    }
    was_nav = nav;
    if ((edge >> ACT_MENU & 1) && open == g_menu_open) {
        menu_set(!open);
    }
    if (edge >> ACT_SHOT & 1) g_grab = true;
    if (g_menu_open || open) return;
    if (edge >> ACT_QSAVE & 1) sf3_quick(QUICK_SAVE);
    if (edge >> ACT_QLOAD & 1) sf3_quick(QUICK_LOAD);
    if (edge >> ACT_SPEED & 1) speed_toggle();
    if (edge >> ACT_FULLSCREEN & 1) set_fullscreen(!g_conf.fullscreen);
}

static bool window_open() {
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    c.lpszClassName = L"SF3-PC-Origin";
    RegisterClassExW(&c);
    bar_make();
    wchar_t title[256];
    MultiByteToWideChar(CP_UTF8, 0, g_sf3_title, -1, title, 256);
    g_wnd = CreateWindowExW(0, c.lpszClassName, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 960, 720, nullptr, g_bar, c.hInstance, nullptr);
    if (!g_wnd) return false;
    bool full = g_conf.fullscreen;
    g_conf.fullscreen = false;
    window_size();
    if (!d3d_open()) return false;
    ShowWindow(g_wnd, SW_SHOW);
    if (full) set_fullscreen(true);
    osd(T(L"選單：") + key_name(g_conf.key[ACT_MENU][0]) + T(L" 或手把 ") + pad_name(PT_XBOX, g_conf.xbox.bind[ACT_MENU][0]));
    g_osd_until += 2500;
    return true;
}

static void finish_shader_owner() {
    discard_pending_apply();
    if(g_page==P_SHADER) { shader_edit_finish(false); g_page=P_MAIN; }
    g_screen_timing.finish();
    g_slang.shutdown();
    g_profile_writer.finish();
}
static void window_thread() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct OwnerCleanup { ~OwnerCleanup() { finish_shader_owner(); CoUninitialize(); } } cleanup;
    if (!window_open()) { g_failed = true; g_ready = true; return; }
    std::fprintf(stderr, "window: Direct3D 11 on %s\n", g_gpu_name.c_str());
    g_ready = true;
    pads_open();
    Frame f;
    VideoState st;
    ULONGLONG status_at = 0;
    while(!g_host_finish) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) if (!party_window_message(m)) { TranslateMessage(&m); DispatchMessageW(&m); }
        poll_actions();
        quick_say();
        if(g_profile_writer.failed()) osd(T(L"無法儲存 Shader 設定"));
        if (GetTickCount64() >= status_at) {
            status_at = GetTickCount64() + 1000;
            wchar_t s[300], gpu[200];
            MultiByteToWideChar(CP_UTF8, 0, g_gpu_name.c_str(), -1, gpu, 200);
            swprintf(s, 300, T(L"%ls　手把：%ls"), gpu, pads_said().c_str());
            g_status = s;
        }
        bool fresh = false;
        {
            std::lock_guard<std::mutex> l(g_lock);
            if (g_have_new) { if (g_own) std::swap(st, g_new_state); else std::swap(f, g_new); g_have_new = false; fresh = true; g_draw_field=g_made.load(); }
        }
        if (g_own && (fresh || g_menu_open) ? !render(st, !fresh) : fresh && !upload(f)) { g_failed = true; g_quit = true; return; }
        static ULONGLONG drawn;
        bool overlay = g_menu_open || GetTickCount64() < g_osd_until + 100;
        if (fresh || overlay || GetTickCount64() - drawn > 100) {
            WaitForSingleObjectEx(g_latency, 100, TRUE);
            LARGE_INTEGER draw_end{};
            static const bool timing=std::getenv("SF3_TEST_SLANG_TIMING") && std::strcmp(std::getenv("SF3_TEST_SLANG_TIMING"),"1")==0;
            if (!draw(timing && fresh && !g_menu_open && !g_bar_open)) { g_failed = true; g_quit = true; return; }
            if(timing && fresh && g_draw_presented && !g_menu_open && !g_bar_open) {
                LARGE_INTEGER freq; QueryPerformanceCounter(&draw_end); QueryPerformanceFrequency(&freq);
                auto st=slang_status(); static unsigned samples;
                if(samples++<20000) std::fprintf(stderr,"slang-timing: qpc=%lld freq=%lld field=%d cpu_draw_ms=%.5f gpu_render_ms=-1 phase=%s requested=%d active=%d generation=%llu compile=%llu presented=1 external=%d source=%ux%u client=%dx%d viewport=%.5f,%.5f,%.5f,%.5f\n",
                    draw_end.QuadPart,freq.QuadPart,g_draw_field,g_draw_submit_ms,slang_phase(st.phase),st.requested,st.active,
                    (unsigned long long)st.generation,(unsigned long long)st.compile_count,g_screen_last.external,
                    g_screen_last.source_w,g_screen_last.source_h,g_win_w,g_win_h,g_screen_last.viewport.TopLeftX,
                    g_screen_last.viewport.TopLeftY,g_screen_last.viewport.Width,g_screen_last.viewport.Height);
            }
            drawn = GetTickCount64();
            if (fresh) {                        // how evenly the pictures come, every 600 of them
                static LARGE_INTEGER f, last;
                static double worst, all;
                static int n, from;
                LARGE_INTEGER now;
                QueryPerformanceFrequency(&f); QueryPerformanceCounter(&now);
                double ms = last.QuadPart ? (now.QuadPart - last.QuadPart) * 1000.0 / f.QuadPart : 0;
                last = now;
                worst = std::max(worst, ms); all += ms;
                if (++n == 600) {
                    int made = g_made;
                    std::fprintf(stderr, "picture: %d fields made, 600 drawn at %dx%d, %.1f ms apart, %.1f at most; GPU %.2f ms, %.2f at most\n", made - from, g_tex_w, g_tex_h, all / n, worst, g_clock.n ? g_clock.all / g_clock.n : 0, g_clock.worst);
                    g_clock.n = 0; g_clock.all = g_clock.worst = 0;
                    std::fflush(stderr);
                    n = 0; from = made; worst = all = 0;
                }
            }
        } else {
            MsgWaitForMultipleObjects(1, &g_frame_event, FALSE, 4, QS_ALLINPUT);
        }
    }
}

// ---- what the game's side asks for -----------------------------------------------------------------------------
static bool disc_is_ours(const std::string& cue) {
    uint8_t raw[2352];
    if (!cdrom_open(cue) || !cdrom_read_disc(150, raw)) return false;
    std::string id((const char*)raw + 16 + 0x20, 16);
    return id.find(g_sf3_product) == 0 && id.find(g_sf3_version) != std::string::npos;
}
static std::string pick_disc() {
    std::string out;
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return out;
    COMDLG_FILTERSPEC s{T(L"光碟映像（*.cue）"), L"*.cue"};
    d->SetFileTypes(1, &s);
    wchar_t t[300], n[200];
    MultiByteToWideChar(CP_UTF8, 0, g_sf3_title, -1, n, 200);
    swprintf(t, 300, T(L"選擇你自己的光碟映像：%ls"), n);
    d->SetTitle(t);
    ComPtr<IShellItem> i;
    PWSTR p;
    if (FAILED(d->Show(nullptr)) || FAILED(d->GetResult(&i)) || FAILED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) return out;
    char u[2048];
    WideCharToMultiByte(CP_UTF8, 0, p, -1, u, sizeof u, nullptr, nullptr);
    CoTaskMemFree(p);
    return u;
}

#ifdef SF3_NATIVE
// Called on the runtime thread after the ordinary BUP and quick-save
// shutdown. Re-resolve here, not from a menu's old directory snapshot.
void sf3_finish_switch() {
    const int selected = g_pending_title.exchange(-2);
    if (selected < 0) return;
    if (selected == 4) { sf3_start(""); return; }
    const auto args = imported::start_args(exe_dir(), selected);
    if (args.empty() || !sf3_start(args))
        MessageBoxW(nullptr, T(L"無法啟動所選作品。請重新開啟作品選擇畫面，確認匯入資料完整。"),
                    T(L"切換作品"), MB_OK | MB_ICONERROR);
}
#endif

void sf3_host_start(SaturnConfig& cfg) {
    config_load();
    g_sf3_lang = lang_there() ? g_conf.lang : 0;
    g_sf3_faces = faces_there() && g_conf.faces;
    if (cfg.save.empty()) {
        CreateDirectoryA((exe_dir() + "saves").c_str(), nullptr);
        // One backup memory for the three scenarios, as on the machine: the later ones read the saves of the earlier.
        cfg.save = exe_dir() + "saves/SF3.bup";
        const std::string mine = exe_dir() + "saves/" + g_sf3_product;       // an earlier version of this program had one for each
        if (GetFileAttributesA(cfg.save.c_str()) == INVALID_FILE_ATTRIBUTES) CopyFileA((mine + ".bup").c_str(), cfg.save.c_str(), TRUE);
        if (GetFileAttributesA((exe_dir() + "saves/SF3-cart.bup").c_str()) == INVALID_FILE_ATTRIBUTES)
            CopyFileA((mine + "-cart.bup").c_str(), (exe_dir() + "saves/SF3-cart.bup").c_str(), TRUE);
    }
    if (cfg.out == ".") { cfg.out = exe_dir() + "logs"; CreateDirectoryA(cfg.out.c_str(), nullptr); }
}
bool host_launch(SaturnConfig& cfg) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string cue = g_conf.disc;
    while (cue.empty() || !disc_is_ours(cue)) {
        if (!cue.empty()) {
            wchar_t s[400], n[200];
            MultiByteToWideChar(CP_UTF8, 0, g_sf3_title, -1, n, 200);
            swprintf(s, 400, T(L"找不到這個映像檔，或它不是這個版本需要的光碟：\n%ls"), n);
            MessageBoxW(nullptr, s, L"SF3-PC-Origin", MB_OK | MB_ICONINFORMATION);
        }
        cue = pick_disc();
        if (cue.empty()) return false;
    }
    cfg.cue = g_conf.disc = cue;
#ifdef SF3_NATIVE
    g_conf.discs[g_sf3_scenario - 1] = cue;
#endif
    config_save();
    CoUninitialize();
    return true;
}
void host_fatal(const char* what) {
    if (g_cfg.headless) return;
    wchar_t s[1200], w[1000];
    MultiByteToWideChar(CP_UTF8, 0, what, -1, w, 1000);
    swprintf(s, 1200, T(L"遊戲停止執行。\n\n%ls\n\n詳細紀錄在程式資料夾的 logs。"), T(w));
    MessageBoxW(g_wnd, s, L"SF3-PC-Origin", MB_OK | MB_ICONERROR | MB_TOPMOST);
}

bool host_open() {
    if (g_cfg.headless) return true;
    if (const char* s = std::getenv("SF3_SOFT")) g_own = *s != '1';
    timeBeginPeriod(1);
    g_frame_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if(!g_frame_event) { timeEndPeriod(1); return false; }
    g_host_finish=false; g_window_thread=std::thread(window_thread);
    while (!g_ready) Sleep(1);
    if(g_failed) { sf3_host_finish(); return false; }
    return true;
}
void sf3_host_finish() {
    if(!g_window_thread.joinable()) return;
    if(g_window_thread.get_id()==std::this_thread::get_id()) {
        finish_shader_owner(); // fatal on owner: _Exit will bypass stack unwinding
        return;
    }
    g_host_finish=true;
    SetEvent(g_frame_event);
    g_window_thread.join();
    CloseHandle(g_frame_event); g_frame_event=nullptr;
    timeEndPeriod(1);
}
bool sf3_present() {
    if (g_cfg.headless || !g_own) return false;
    { std::lock_guard<std::mutex> l(g_lock); video_state_take(g_new_state); g_have_new = true; ++g_made; }
    SetEvent(g_frame_event);
    return true;
}
bool host_wants_frame() { return !g_cfg.headless; }
void host_present(const Frame& f) {
    if (g_cfg.headless) return;
    { std::lock_guard<std::mutex> l(g_lock); g_new = f; g_have_new = true; ++g_made; }
    SetEvent(g_frame_event);
}
static int g_speed = 100;                       // percent, made up anew at each field
uint16_t host_pad(int slot) {
    if (slot || g_cfg.headless) return 0;
    if (g_menu_open) { input_taken(); return 0; }
    // Faster than the Saturn a key may be down and up again before the game looks; at its own speed it is asked as it always was
    uint32_t a = input_actions(input_pads(), g_speed > 100), m = g_mask & a;
    input_taken();
    g_mask = m;
    static const bool test = std::getenv("SF3_TEST_PADS");  // tests/pads.py reads what arrives here
    static uint16_t said;
    const uint16_t v = saturn_buttons(a & ~m);
    if (test && v != said) { std::fprintf(stderr, "test: pad %04X\n", said = v); std::fflush(stderr); }
    return v;
}
bool host_pad_connected(int slot) { return slot == 0; }

// The speed: only in the game's own scenes (towns, talk, battles), never for a movie or the title. The sound side
// runs on sf3_sound_ns, which leaves the speed out, so music and effects sound as they do.
static int g_forced, g_forced_enemy;
void sf3_force_speed(int percent) { g_forced = std::clamp(percent, 100, 300); }
void sf3_force_enemy_speed(int percent) { g_forced_enemy = std::clamp(percent, 100, 300); }
static int scene(const char* (*name)(uint32_t) = sh2_loaded_name) {     // 1 the game's own, 0 a movie, -1 not to be told: the title, or one is being loaded
    if (const char* m = name(sf3_at(0x0605E000)); m && m[0] == 'X' && m[1] == '1') return !std::strstr(m, "MOV");
    for (uint32_t at : {0x06054800u, 0x06056000u})          // a battle's program, where its scene has none of its own (scenario 1)
        if (const char* m = name(at); m && !std::strcmp(m, "X007")) return 1;
    return -1;
}
// An enemy's turn goes on at its own speed, if that is the higher one (turn.cpp).
static int g_speed_can = 300;                       // what this computer keeps up with (cpu_can)
int sf3_speed() { return g_speed; }
static void speed_choose() {
    const int want = g_forced ? g_forced : g_cfg.headless || !g_conf.speed_on ? 100 : g_conf.speed;
    const int foe = g_forced_enemy ? g_forced_enemy : g_cfg.headless ? 100 : g_conf.enemy_speed;
    // People and the cursor on the map go on for as long as a direction is held, so a tap that is one step at the Saturn's pace
    // would be three at three times that. So when a direction goes down the game keeps the Saturn's pace for the length of a tap.
    static uint16_t was;
    static int tap;
    const uint16_t held = smpc_held() & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
    tap = held & ~was ? 8 : held && tap ? tap - 1 : 0;
    was = held;
    g_speed = std::max(want, foe) == 100 || scene(sh2_name_at) != 1 ? 100 : std::min(foe > want && sf3_enemy_turn() ? foe : tap ? 100 : want, g_speed_can);
}

// Fewer pauses: where the game has much to work out the Saturn left the picture standing. The game counts its time in
// fields, so a quicker CPU only takes the waiting away. A computer that cannot keep up gets less of it, and if that is not
// enough less of the speed, or the sound would run dry again and again (cpu_can).
static const int kSmooth = 300;
static int g_cpu_forced, g_cpu_can = kSmooth;
void sf3_force_cpu(int percent) { g_cpu_forced = std::clamp(percent, 100, 400); }
static int g_disc_now = 1;
int sf3_disc() { return g_disc_now; }
int sf3_cpu() {                                     // asked all the time, made up its mind once a field
    static uint64_t field = ~0ull;
    static int now = 100;
    if (uint64_t v = sat_vblanks(); v != field) {
        field = v;
        int want = g_cpu_forced ? g_cpu_forced : g_cfg.headless || !g_conf.smooth ? 100 : g_cpu_can;
        static bool own;                        // while the next scene is loaded, as before it: that is where the game is slowest
        const bool on = g_cpu_forced ? g_cpu_forced > 100 : !g_cfg.headless && g_conf.smooth;
        const int s = on ? scene() : 0;
        if (s >= 0) own = s == 1;
        now = own ? want : 100;
        g_disc_now = s ? 4 : 1;                 // more than that hardly shortens a scene's loading; a movie comes as it did
    }
    return now > 100 && sf3_copies_wait() ? 100 : now;
}
static void cpu_can(double worked, double had) {        // seconds
    static double w, h;
    w += worked; h += had;
    if (h < 0.5) return;
    if (g_speed > 100 && g_cpu_can == 100 && w > h * 0.9) g_speed_can = std::clamp((int)(g_speed * 0.8 * h / w), 100, 300);
    else if (g_speed_can < 300 && w < h * 0.65) g_speed_can = std::min(300, g_speed_can + 20);
    else if (w > h * 0.7) g_cpu_can = g_speed > 100 && w > h ? 100 : std::max(100, g_cpu_can - 50);
    else if (w < h * 0.35) g_cpu_can = std::min(kSmooth, g_cpu_can + 50);
    w = h = 0;
}

static std::mutex g_hold;                       // the menu may use the game's memory while it waits below
static bool g_waiting;
bool game_hold() { g_hold.lock(); if (g_waiting) return true; g_hold.unlock(); return false; }
void game_release() { g_hold.unlock(); }

void host_pace(uint64_t now) {
    const int speed = g_speed;                          // of the field that has just ended
    speed_choose();
    sf3_repeat_waits(g_speed);
    if (g_cfg.headless) return;
    static LARGE_INTEGER freq;
    static double due;
    static uint64_t last;
    static HANDLE timer;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        last = now;
    }
    if (g_quit) sat_stop("the window was closed");
    if (g_menu_open || g_bar_open) {
        for (;; Sleep(5)) {
            std::lock_guard<std::mutex> l(g_hold);
            g_waiting = (g_menu_open || g_bar_open) && !g_quit;
            if (!g_waiting) break;
        }
        due = 0;
        host_audio_paused();
        if (g_quit) sat_stop("the window was closed");
    }
    auto clock = [&] { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / freq.QuadPart; };
    double t = clock();
    static double began;                                // when the game went on after the last wait
    const double step = (double)(now - last) / 1e9 * 100 / speed;
    if (began && t - began < 0.1) cpu_can(t - began, step);
    due += step;
    last = now;
    if (t - due > 0.1 || due - t > 0.1) due = t;            // the first time, after the menu, or a computer too slow
    while ((t = clock()) < due) {
        double left = due - t;
        if (timer && left > 0.001) {
            LARGE_INTEGER d;
            d.QuadPart = -(LONGLONG)((left - 0.0005) * 1e7);
            SetWaitableTimer(timer, &d, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 100);
        } else YieldProcessor();
    }
    began = t;
}
