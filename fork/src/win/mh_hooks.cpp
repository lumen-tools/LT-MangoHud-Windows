// In-game overlay hooks for Direct3D 9, Direct3D 11, Direct3D 12 and OpenGL.
//
// This DLL is loaded into games by Special K (global injection, [Import]
// Role=ThirdParty) and also by the Vulkan loader as an implicit layer.
// Vulkan is drawn by vulkan.cpp; everything else is drawn here.
//
// All hooks use MinHook (the same library Special K uses). Hooks are only
// installed when Special K is present in the process, so plain Vulkan apps
// that merely load the layer are not touched.

#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <GL/gl.h>
#include <atomic>
#include <mutex>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <cstdio>
#include <cstdarg>

#include <MinHook.h>
#include <imgui.h>
#include <implot.h>
#include "imgui_impl_dx9.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_opengl3.h"

#include "d3d_shared.h"
#include "mh_state.h"
#include "../overlay.h"
#include "../hud_elements.h"
#include "../imgui_utils.h"
#include "../notify.h"
#include "../blacklist.h"
#include "../file_utils.h"

extern notify_thread g_d3d_notifier;

// ---------------------------------------------------------------------------
// Small log file: %APPDATA%\MangoHud\hook.log
// ---------------------------------------------------------------------------
static std::mutex g_log_mtx;
static void mh_log(const char* fmt, ...)
{
    std::lock_guard<std::mutex> lk(g_log_mtx);
    std::string path = get_config_dir() + "\\MangoHud\\hook.log";
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 1024 * 1024)
        DeleteFileA(path.c_str());
    FILE* f = fopen(path.c_str(), "a");
    if (!f) return;
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const char* base = strrchr(exe, '\\');
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d [%s:%lu] ", st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, base ? base + 1 : exe, GetCurrentProcessId());
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// ---------------------------------------------------------------------------
// Common helpers
// ---------------------------------------------------------------------------
static thread_local int t_in_present = 0;
struct present_guard {
    present_guard() { ++t_in_present; }
    ~present_guard() { --t_in_present; }
};

static std::recursive_mutex g_render_mtx;
static std::unordered_set<void*> g_hooked_targets;

static bool hook(void* target, void* detour, void** original, const char* name)
{
    if (!target) return false;
    if (g_hooked_targets.count(target)) return false;
    MH_STATUS s = MH_CreateHook(target, detour, original);
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) {
        mh_log("hook %s failed: %s", name, MH_StatusToString(s));
        return false;
    }
    g_hooked_targets.insert(target);
    mh_log("hooked %s", name);
    return true;
}

static void* vt(void* obj, int index) { return (*reinterpret_cast<void***>(obj))[index]; }

static HWND dummy_window()
{
    static HWND hwnd = nullptr;
    if (hwnd) return hwnd;
    WNDCLASSEXA wc = { sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "MangoHudDummyWindow";
    RegisterClassExA(&wc);
    hwnd = CreateWindowExA(0, wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                           nullptr, nullptr, wc.hInstance, nullptr);
    return hwnd;
}

static ULONGLONG g_last_frame_qpc = 0;
static float frame_delta()
{
    LARGE_INTEGER f, n;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&n);
    float dt = g_last_frame_qpc ? float(double(n.QuadPart - g_last_frame_qpc) / double(f.QuadPart)) : 1.f / 60.f;
    g_last_frame_qpc = n.QuadPart;
    return dt > 0.f ? dt : 1.f / 60.f;
}

// Runs once per presented frame. Returns false if nothing should be drawn.
static bool frame_begin(int api)
{
    if (mh_suspended()) return false;
    if (!mh_try_claim(api)) return false;
    if (!cfg_inited) init_d3d_shared();
    dx_version = api;
    d3d_run();
    return !get_params()->no_display;
}

// Builds the ImGui draw data for the HUD. The caller must have made its
// ImGui context current and called the backend's NewFrame().
static void build_hud(float w, float h)
{
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(w, h);
    io.DeltaTime = frame_delta();
    if (HUDElements.colors.update)
        HUDElements.convert_colors(params);
    ImGui::NewFrame();
    {
        std::lock_guard<std::mutex> lk(g_d3d_notifier.mutex);
        overlay_new_frame(params);
        position_layer(sw_stats, params, window_size);
        render_imgui(sw_stats, params, window_size, false);
        overlay_end_frame();
    }
    ImGui::Render();
}

static imgui_contexts new_contexts()
{
    imgui_contexts c = create_imgui_contexts();
    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(c);
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().LogFilename = nullptr;
    ImGui::StyleColorsDark();
    create_fonts(nullptr, params, sw_stats.font_small, sw_stats.font_text, sw_stats.font_secondary);
    sw_stats.font_params_hash = params.font_params_hash;
    HUDElements.convert_colors(false, params);
    make_imgui_contexts_current(saved);
    return c;
}

static bool fonts_changed()
{
    if (sw_stats.font_params_hash == params.font_params_hash) return false;
    sw_stats.font_params_hash = params.font_params_hash;
    create_fonts(nullptr, params, sw_stats.font_small, sw_stats.font_text, sw_stats.font_secondary);
    return true;
}

static DXGI_FORMAT typed_format(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:    return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:    return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:    return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}

// ===========================================================================
// Direct3D 11
// ===========================================================================
namespace d11 {
static IDXGISwapChain*         sc = nullptr;
static ULONGLONG               sc_last = 0;
static ID3D11Device*           dev = nullptr;
static ID3D11DeviceContext*    ctx = nullptr;
static ID3D11RenderTargetView* rtv = nullptr;
static imgui_contexts          im;
static bool                    ready = false;

static void release_rtv() { if (rtv) { rtv->Release(); rtv = nullptr; } }

static void shutdown()
{
    release_rtv();
    if (ready) {
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ImGui_ImplDX11_Shutdown();
        make_imgui_contexts_current(saved);
        destroy_imgui_contexts(im);
    }
    if (ctx) { ctx->Release(); ctx = nullptr; }
    if (dev) { dev->Release(); dev = nullptr; }
    sc = nullptr;
    ready = false;
}

static bool create_rtv()
{
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb)
        return false;
    D3D11_TEXTURE2D_DESC td;
    bb->GetDesc(&td);
    D3D11_RENDER_TARGET_VIEW_DESC rd = {};
    rd.Format = typed_format(td.Format);
    rd.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
    HRESULT hr = dev->CreateRenderTargetView(bb, &rd, &rtv);
    bb->Release();
    return SUCCEEDED(hr);
}

// Returns true if this swapchain belongs to D3D11 (handled here).
static bool present(IDXGISwapChain* swap, UINT flags)
{
    ID3D11Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), (void**)&d)) || !d)
        return false;

    if (flags & DXGI_PRESENT_TEST) { d->Release(); return true; }
    ULONGLONG now = GetTickCount64();
    if (sc && swap != sc && now - sc_last < 1000) { d->Release(); return true; } // secondary window
    if (!frame_begin(MH_API_D3D11)) { d->Release(); return true; }
    sc_last = now;

    if (swap != sc || d != dev) {
        shutdown();
        sc = swap;
        dev = d; dev->AddRef();
        dev->GetImmediateContext(&ctx);
        im = new_contexts();
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ready = ImGui_ImplDX11_Init(dev, ctx);
        make_imgui_contexts_current(saved);
        mh_log("D3D11 overlay init: %s", ready ? "ok" : "failed");
    }
    d->Release();
    if (!ready) return true;
    // Per frame: holding a back-buffer reference would block the game from
    // recreating its (flip-model) swapchain.
    release_rtv();
    if (!create_rtv()) return true;

    DXGI_SWAP_CHAIN_DESC sd;
    swap->GetDesc(&sd);

    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(im);
    if (fonts_changed()) {
        ImGui_ImplDX11_InvalidateDeviceObjects();
        ImGui_ImplDX11_CreateDeviceObjects();
    }
    ImGui_ImplDX11_NewFrame();
    build_hud((float)sd.BufferDesc.Width, (float)sd.BufferDesc.Height);

    ID3D11RenderTargetView* old_rtv = nullptr;
    ID3D11DepthStencilView* old_dsv = nullptr;
    ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
    if (old_rtv) old_rtv->Release();
    if (old_dsv) old_dsv->Release();
    release_rtv();
    make_imgui_contexts_current(saved);
    return true;
}

static void before_resize(IDXGISwapChain* swap) { if (swap == sc) release_rtv(); }
} // namespace d11

// ===========================================================================
// Direct3D 12
// ===========================================================================
namespace d12 {
static std::mutex q_mtx;
static std::unordered_map<IDXGISwapChain*, ID3D12CommandQueue*> queue_of_swapchain;
static ID3D12CommandQueue* last_direct_queue = nullptr;

struct frame_t {
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12Resource* buffer = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = {};
    UINT64 fence_value = 0;
};

static IDXGISwapChain3*            sc = nullptr;
static ULONGLONG                   sc_last = 0;
static ID3D12Device*               dev = nullptr;
static ID3D12CommandQueue*         queue = nullptr;
static ID3D12DescriptorHeap*       rtv_heap = nullptr;
static ID3D12DescriptorHeap*       srv_heap = nullptr;
static ID3D12GraphicsCommandList*  list = nullptr;
static ID3D12Fence*                fence = nullptr;
static HANDLE                      fence_event = nullptr;
static UINT64                      fence_counter = 0;
static std::vector<frame_t>        frames;
static DXGI_FORMAT                 format = DXGI_FORMAT_UNKNOWN;
static imgui_contexts              im;
static bool                        ready = false;
static IDXGISwapChain3*            failed_sc = nullptr;

static void wait_idle()
{
    if (!queue || !fence) return;
    ++fence_counter;
    if (SUCCEEDED(queue->Signal(fence, fence_counter)) && fence->GetCompletedValue() < fence_counter) {
        fence->SetEventOnCompletion(fence_counter, fence_event);
        WaitForSingleObject(fence_event, 2000);
    }
}

static void release_buffers()
{
    wait_idle();
    for (auto& f : frames) {
        if (f.buffer) { f.buffer->Release(); f.buffer = nullptr; }
    }
}

static void shutdown()
{
    release_buffers();
    if (ready) {
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ImGui_ImplDX12_Shutdown();
        make_imgui_contexts_current(saved);
        destroy_imgui_contexts(im);
    }
    for (auto& f : frames) if (f.alloc) f.alloc->Release();
    frames.clear();
    if (list) { list->Release(); list = nullptr; }
    if (rtv_heap) { rtv_heap->Release(); rtv_heap = nullptr; }
    if (srv_heap) { srv_heap->Release(); srv_heap = nullptr; }
    if (fence) { fence->Release(); fence = nullptr; }
    if (fence_event) { CloseHandle(fence_event); fence_event = nullptr; }
    if (dev) { dev->Release(); dev = nullptr; }
    sc = nullptr; queue = nullptr; ready = false;
}

static ID3D12CommandQueue* find_queue(IDXGISwapChain* swap, ID3D12Device* d)
{
    std::lock_guard<std::mutex> lk(q_mtx);
    auto it = queue_of_swapchain.find(swap);
    if (it != queue_of_swapchain.end()) return it->second;
    if (last_direct_queue) {
        ID3D12Device* qd = nullptr;
        if (SUCCEEDED(last_direct_queue->GetDevice(__uuidof(ID3D12Device), (void**)&qd)) && qd) {
            bool same = qd == d;
            qd->Release();
            if (same) return last_direct_queue;
        }
    }
    return nullptr;
}

static bool create_buffers()
{
    DXGI_SWAP_CHAIN_DESC sd;
    sc->GetDesc(&sd);
    UINT n = sd.BufferCount;
    if (n == 0 || n > 16) return false;
    format = typed_format(sd.BufferDesc.Format);

    if (frames.size() != n || !rtv_heap) {
        for (auto& f : frames) if (f.alloc) f.alloc->Release();
        frames.assign(n, frame_t{});
        if (rtv_heap) { rtv_heap->Release(); rtv_heap = nullptr; }
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = n;
        if (FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&rtv_heap)))
            return false;
        for (auto& f : frames)
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&f.alloc)))
                return false;
    }

    UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < n; i++) {
        frames[i].rtv = h;
        h.ptr += inc;
    }
    return true;
}

static bool sd_buffer_count_changed(IDXGISwapChain* swap)
{
    DXGI_SWAP_CHAIN_DESC sd;
    swap->GetDesc(&sd);
    return sd.BufferCount != frames.size();
}

static bool init(IDXGISwapChain3* swap, ID3D12Device* d, ID3D12CommandQueue* q)
{
    sc = swap; dev = d; dev->AddRef(); queue = q;
    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&fence)))
        return false;
    fence_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!create_buffers()) return false;

    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 1;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&srv_heap)))
        return false;
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames[0].alloc, nullptr,
                                      __uuidof(ID3D12GraphicsCommandList), (void**)&list)))
        return false;
    list->Close();

    im = new_contexts();
    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(im);
    ready = ImGui_ImplDX12_Init(dev, (int)frames.size(), format, srv_heap,
                                srv_heap->GetCPUDescriptorHandleForHeapStart(),
                                srv_heap->GetGPUDescriptorHandleForHeapStart());
    make_imgui_contexts_current(saved);
    return ready;
}

static bool present(IDXGISwapChain* swap, UINT flags)
{
    ID3D12Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D12Device), (void**)&d)) || !d)
        return false;
    if (flags & DXGI_PRESENT_TEST) { d->Release(); return true; }
    ULONGLONG now = GetTickCount64();
    if (sc && (IDXGISwapChain*)sc != swap && now - sc_last < 1000) { d->Release(); return true; }
    if (!frame_begin(MH_API_D3D12)) { d->Release(); return true; }
    sc_last = now;

    IDXGISwapChain3* swap3 = nullptr;
    swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&swap3);
    if (!swap3) { d->Release(); return true; }
    swap3->Release(); // the game holds the reference

    ID3D12CommandQueue* q = find_queue(swap, d);
    if (!q || swap3 == failed_sc) { d->Release(); return true; } // no queue seen yet, try next frame

    DXGI_SWAP_CHAIN_DESC cur;
    swap->GetDesc(&cur);
    bool format_changed = ready && typed_format(cur.BufferDesc.Format) != format;

    if (swap3 != sc || d != dev || q != queue || format_changed) {
        shutdown();
        bool ok = init(swap3, d, q);
        mh_log("D3D12 overlay init: %s", ok ? "ok" : "failed");
        if (!ok) { shutdown(); failed_sc = swap3; }
    }
    d->Release();
    if (!ready) return true;
    if (sd_buffer_count_changed(swap) && !create_buffers()) return true;

    UINT idx = swap3->GetCurrentBackBufferIndex();
    if (idx >= frames.size()) return true;
    frame_t& fr = frames[idx];
    // Hold the back buffer only while recording this frame.
    if (FAILED(swap3->GetBuffer(idx, __uuidof(ID3D12Resource), (void**)&fr.buffer)) || !fr.buffer)
        return true;
    {
        D3D12_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = format;
        rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        dev->CreateRenderTargetView(fr.buffer, &rd, fr.rtv);
    }
    if (fence->GetCompletedValue() < fr.fence_value) {
        fence->SetEventOnCompletion(fr.fence_value, fence_event);
        WaitForSingleObject(fence_event, 1000);
    }

    DXGI_SWAP_CHAIN_DESC sd;
    swap->GetDesc(&sd);

    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(im);
    if (fonts_changed()) {
        ImGui_ImplDX12_InvalidateDeviceObjects();
        ImGui_ImplDX12_CreateDeviceObjects();
    }
    ImGui_ImplDX12_NewFrame();
    build_hud((float)sd.BufferDesc.Width, (float)sd.BufferDesc.Height);

    fr.alloc->Reset();
    list->Reset(fr.alloc, nullptr);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = fr.buffer;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &b);
    list->OMSetRenderTargets(1, &fr.rtv, FALSE, nullptr);
    list->SetDescriptorHeaps(1, &srv_heap);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    list->ResourceBarrier(1, &b);
    list->Close();
    ID3D12CommandList* lists[] = { list };
    queue->ExecuteCommandLists(1, lists);
    fr.fence_value = ++fence_counter;
    queue->Signal(fence, fr.fence_value);
    fr.buffer->Release();
    fr.buffer = nullptr;
    make_imgui_contexts_current(saved);
    return true;
}

static void before_resize(IDXGISwapChain* swap)
{
    if (swap == (IDXGISwapChain*)sc) release_buffers();
}
} // namespace d12

// ---------------------------------------------------------------------------
// DXGI detours (shared by D3D11 and D3D12)
// ---------------------------------------------------------------------------
typedef HRESULT (STDMETHODCALLTYPE *Present_t)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE *Present1_t)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE *ResizeBuffers_t)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
typedef HRESULT (STDMETHODCALLTYPE *ResizeBuffers1_t)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
typedef void    (STDMETHODCALLTYPE *ExecuteCommandLists_t)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
typedef HRESULT (STDMETHODCALLTYPE *CreateSwapChain_t)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
typedef HRESULT (STDMETHODCALLTYPE *CreateSwapChainForHwnd_t)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
typedef HRESULT (STDMETHODCALLTYPE *CreateSwapChainForCoreWindow_t)(IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
typedef HRESULT (STDMETHODCALLTYPE *CreateSwapChainForComposition_t)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);

// Two slots each: the D3D11-created and D3D12-created swapchains may live in
// different code inside dxgi.dll (or DXVK), so each gets its own trampoline.
static Present_t        oPresent[2];
static Present1_t       oPresent1[2];
static ResizeBuffers_t  oResize[2];
static ResizeBuffers1_t oResize1[2];
static ExecuteCommandLists_t oECL;
static CreateSwapChain_t oCreateSwapChain;
static CreateSwapChainForHwnd_t oCreateSwapChainForHwnd;
static CreateSwapChainForCoreWindow_t oCreateSwapChainForCoreWindow;
static CreateSwapChainForComposition_t oCreateSwapChainForComposition;

static void on_dxgi_present(IDXGISwapChain* swap, UINT flags)
{
    if (t_in_present > 1) return;
    std::lock_guard<std::recursive_mutex> lk(g_render_mtx);
    if (!d11::present(swap, flags))
        d12::present(swap, flags);
}

static void on_dxgi_resize(IDXGISwapChain* swap)
{
    std::lock_guard<std::recursive_mutex> lk(g_render_mtx);
    d11::before_resize(swap);
    d12::before_resize(swap);
}

template <int N>
static HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* swap, UINT sync, UINT flags)
{
    present_guard g;
    on_dxgi_present(swap, flags);
    return oPresent[N](swap, sync, flags);
}

template <int N>
static HRESULT STDMETHODCALLTYPE hkPresent1(IDXGISwapChain1* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p)
{
    present_guard g;
    on_dxgi_present(swap, flags);
    return oPresent1[N](swap, sync, flags, p);
}

template <int N>
static HRESULT STDMETHODCALLTYPE hkResize(IDXGISwapChain* swap, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl)
{
    on_dxgi_resize(swap);
    return oResize[N](swap, c, w, h, f, fl);
}

template <int N>
static HRESULT STDMETHODCALLTYPE hkResize1(IDXGISwapChain3* swap, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* m, IUnknown* const* q)
{
    on_dxgi_resize(swap);
    return oResize1[N](swap, c, w, h, f, fl, m, q);
}

static void STDMETHODCALLTYPE hkECL(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists)
{
    if (q != d12::last_direct_queue) {
        D3D12_COMMAND_QUEUE_DESC desc = q->GetDesc();
        if (desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            std::lock_guard<std::mutex> lk(d12::q_mtx);
            q->AddRef();
            if (d12::last_direct_queue) d12::last_direct_queue->Release();
            d12::last_direct_queue = q;
        }
    }
    oECL(q, n, lists);
}

static void remember_queue(IUnknown* device, IUnknown* swap)
{
    if (!device || !swap) return;
    ID3D12CommandQueue* q = nullptr;
    if (SUCCEEDED(device->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&q)) && q) {
        std::lock_guard<std::mutex> lk(d12::q_mtx);
        auto& slot = d12::queue_of_swapchain[(IDXGISwapChain*)swap];
        if (slot) slot->Release();
        slot = q; // keep the reference
    }
}

static HRESULT STDMETHODCALLTYPE hkCreateSwapChain(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out)
{
    HRESULT hr = oCreateSwapChain(f, dev, d, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkCreateSwapChainForHwnd(IDXGIFactory2* f, IUnknown* dev, HWND w, const DXGI_SWAP_CHAIN_DESC1* d, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fd, IDXGIOutput* o, IDXGISwapChain1** out)
{
    HRESULT hr = oCreateSwapChainForHwnd(f, dev, w, d, fd, o, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkCreateSwapChainForCoreWindow(IDXGIFactory2* f, IUnknown* dev, IUnknown* w, const DXGI_SWAP_CHAIN_DESC1* d, IDXGIOutput* o, IDXGISwapChain1** out)
{
    HRESULT hr = oCreateSwapChainForCoreWindow(f, dev, w, d, o, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkCreateSwapChainForComposition(IDXGIFactory2* f, IUnknown* dev, const DXGI_SWAP_CHAIN_DESC1* d, IDXGIOutput* o, IDXGISwapChain1** out)
{
    HRESULT hr = oCreateSwapChainForComposition(f, dev, d, o, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}

static void hook_swapchain_vtable(IDXGISwapChain* swap, int slot, const char* tag)
{
    std::string t(tag);
    hook(vt(swap, 8),  (void*)(slot ? &hkPresent<1> : &hkPresent<0>), (void**)&oPresent[slot], (t + " Present").c_str());
    hook(vt(swap, 13), (void*)(slot ? &hkResize<1>  : &hkResize<0>),  (void**)&oResize[slot],  (t + " ResizeBuffers").c_str());
    IDXGISwapChain1* s1 = nullptr;
    if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&s1)) && s1) {
        hook(vt(s1, 22), (void*)(slot ? &hkPresent1<1> : &hkPresent1<0>), (void**)&oPresent1[slot], (t + " Present1").c_str());
        s1->Release();
    }
    IDXGISwapChain3* s3 = nullptr;
    if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) && s3) {
        hook(vt(s3, 39), (void*)(slot ? &hkResize1<1> : &hkResize1<0>), (void**)&oResize1[slot], (t + " ResizeBuffers1").c_str());
        s3->Release();
    }
}

static HMODULE system_module(const char* name)
{
    HMODULE m = GetModuleHandleA(name);
    if (m) return m;
    char path[MAX_PATH];
    GetSystemDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\");
    strcat_s(path, name);
    return LoadLibraryA(path);
}

static bool install_dxgi_d3d11()
{
    HMODULE m = system_module("d3d11.dll");
    if (!m) return false;
    auto create = (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)GetProcAddress(m, "D3D11CreateDeviceAndSwapChain");
    if (!create) return false;

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy_window();
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swap = nullptr; ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL lvl;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                        &sd, &swap, &dev, &lvl, &ctx);
    if (FAILED(hr))
        hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                    &sd, &swap, &dev, &lvl, &ctx);
    if (FAILED(hr) || !swap) { mh_log("D3D11 dummy device failed: 0x%08lx", (unsigned long)hr); return false; }

    hook_swapchain_vtable(swap, 0, "DXGI(D3D11)");

    // Factory hooks so D3D12 swapchains can be matched to their command queue.
    IDXGIDevice* xdev = nullptr; IDXGIAdapter* adapter = nullptr; IDXGIFactory2* factory = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&xdev)) && xdev &&
        SUCCEEDED(xdev->GetAdapter(&adapter)) && adapter &&
        SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory)) && factory) {
        hook(vt(factory, 10), (void*)&hkCreateSwapChain, (void**)&oCreateSwapChain, "IDXGIFactory::CreateSwapChain");
        hook(vt(factory, 15), (void*)&hkCreateSwapChainForHwnd, (void**)&oCreateSwapChainForHwnd, "IDXGIFactory2::CreateSwapChainForHwnd");
        hook(vt(factory, 16), (void*)&hkCreateSwapChainForCoreWindow, (void**)&oCreateSwapChainForCoreWindow, "IDXGIFactory2::CreateSwapChainForCoreWindow");
        hook(vt(factory, 24), (void*)&hkCreateSwapChainForComposition, (void**)&oCreateSwapChainForComposition, "IDXGIFactory2::CreateSwapChainForComposition");
    }
    if (factory) factory->Release();
    if (adapter) adapter->Release();
    if (xdev) xdev->Release();

    swap->Release(); ctx->Release(); dev->Release();
    return true;
}

static bool install_d3d12()
{
    HMODULE m12 = GetModuleHandleA("d3d12.dll");
    HMODULE mdx = system_module("dxgi.dll");
    if (!m12 || !mdx) return false;
    auto create_dev = (PFN_D3D12_CREATE_DEVICE)GetProcAddress(m12, "D3D12CreateDevice");
    typedef HRESULT (WINAPI *CreateFactory1_t)(REFIID, void**);
    auto create_factory = (CreateFactory1_t)GetProcAddress(mdx, "CreateDXGIFactory1");
    if (!create_dev || !create_factory) return false;

    ID3D12Device* dev = nullptr;
    if (FAILED(create_dev(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev)) || !dev) {
        mh_log("D3D12 dummy device failed");
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* q = nullptr;
    if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&q)) || !q) {
        dev->Release();
        return false;
    }
    hook(vt(q, 10), (void*)&hkECL, (void**)&oECL, "ID3D12CommandQueue::ExecuteCommandLists");

    IDXGIFactory2* factory = nullptr;
    if (SUCCEEDED(create_factory(__uuidof(IDXGIFactory2), (void**)&factory)) && factory) {
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = 64; sd.Height = 64;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        IDXGISwapChain1* swap = nullptr;
        // Call through the original if we already hooked it.
        HRESULT hr = oCreateSwapChainForHwnd
            ? oCreateSwapChainForHwnd(factory, q, dummy_window(), &sd, nullptr, nullptr, &swap)
            : factory->CreateSwapChainForHwnd(q, dummy_window(), &sd, nullptr, nullptr, &swap);
        if (SUCCEEDED(hr) && swap) {
            hook_swapchain_vtable(swap, 1, "DXGI(D3D12)");
            swap->Release();
        } else {
            mh_log("D3D12 dummy swapchain failed: 0x%08lx", (unsigned long)hr);
        }
        factory->Release();
    }
    q->Release();
    dev->Release();
    return true;
}

// ===========================================================================
// Direct3D 9
// ===========================================================================
namespace d9 {
static IDirect3DDevice9* dev = nullptr;
static imgui_contexts im;
static bool ready = false;

static void shutdown()
{
    if (ready) {
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ImGui_ImplDX9_Shutdown();
        make_imgui_contexts_current(saved);
        destroy_imgui_contexts(im);
    }
    ready = false;
    dev = nullptr;
}

static void present(IDirect3DDevice9* d)
{
    if (!frame_begin(MH_API_D3D9)) return;
    if (d->TestCooperativeLevel() != D3D_OK) return;
    if (d != dev) {
        shutdown();
        dev = d;
        im = new_contexts();
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ready = ImGui_ImplDX9_Init(dev);
        make_imgui_contexts_current(saved);
        mh_log("D3D9 overlay init: %s", ready ? "ok" : "failed");
    }
    if (!ready) return;

    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    D3DSURFACE_DESC desc;
    bb->GetDesc(&desc);

    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(im);
    if (fonts_changed()) {
        ImGui_ImplDX9_InvalidateDeviceObjects();
        ImGui_ImplDX9_CreateDeviceObjects();
    }
    ImGui_ImplDX9_NewFrame();
    build_hud((float)desc.Width, (float)desc.Height);

    IDirect3DSurface9* old_rt = nullptr;
    d->GetRenderTarget(0, &old_rt);
    d->SetRenderTarget(0, bb);
    if (SUCCEEDED(d->BeginScene())) {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        d->EndScene();
    }
    d->SetRenderTarget(0, old_rt);
    if (old_rt) old_rt->Release();
    bb->Release();
    make_imgui_contexts_current(saved);
}

static void before_reset(IDirect3DDevice9* d)
{
    if (d == dev && ready) {
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ImGui_ImplDX9_InvalidateDeviceObjects();
        make_imgui_contexts_current(saved);
    }
}

static void after_reset(IDirect3DDevice9* d, HRESULT hr)
{
    if (d == dev && ready && SUCCEEDED(hr)) {
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ImGui_ImplDX9_CreateDeviceObjects();
        make_imgui_contexts_current(saved);
    }
}
} // namespace d9

typedef HRESULT (STDMETHODCALLTYPE *D9Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (STDMETHODCALLTYPE *D9Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE *D9PresentEx_t)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
typedef HRESULT (STDMETHODCALLTYPE *D9ResetEx_t)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);
typedef HRESULT (STDMETHODCALLTYPE *D9SCPresent_t)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
static D9Present_t   oD9Present;
static D9Reset_t     oD9Reset;
static D9PresentEx_t oD9PresentEx;
static D9ResetEx_t   oD9ResetEx;
static D9SCPresent_t oD9SCPresent;

static void d9_present(IDirect3DDevice9* d)
{
    if (t_in_present > 1) return;
    std::lock_guard<std::recursive_mutex> lk(g_render_mtx);
    d9::present(d);
}

static HRESULT STDMETHODCALLTYPE hkD9Present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r)
{
    present_guard g; d9_present(d);
    return oD9Present(d, a, b, w, r);
}
static HRESULT STDMETHODCALLTYPE hkD9PresentEx(IDirect3DDevice9Ex* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r, DWORD f)
{
    present_guard g; d9_present(d);
    return oD9PresentEx(d, a, b, w, r, f);
}
static HRESULT STDMETHODCALLTYPE hkD9SCPresent(IDirect3DSwapChain9* sc, const RECT* a, const RECT* b, HWND w, const RGNDATA* r, DWORD f)
{
    present_guard g;
    IDirect3DDevice9* d = nullptr;
    if (SUCCEEDED(sc->GetDevice(&d)) && d) {
        // Only draw on the implicit swapchain (index 0).
        IDirect3DSwapChain9* sc0 = nullptr;
        if (SUCCEEDED(d->GetSwapChain(0, &sc0)) && sc0) {
            if (sc0 == sc) d9_present(d);
            sc0->Release();
        }
        d->Release();
    }
    return oD9SCPresent(sc, a, b, w, r, f);
}
static HRESULT STDMETHODCALLTYPE hkD9Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p)
{
    { std::lock_guard<std::recursive_mutex> lk(g_render_mtx); d9::before_reset(d); }
    HRESULT hr = oD9Reset(d, p);
    { std::lock_guard<std::recursive_mutex> lk(g_render_mtx); d9::after_reset(d, hr); }
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkD9ResetEx(IDirect3DDevice9Ex* d, D3DPRESENT_PARAMETERS* p, D3DDISPLAYMODEEX* m)
{
    { std::lock_guard<std::recursive_mutex> lk(g_render_mtx); d9::before_reset(d); }
    HRESULT hr = oD9ResetEx(d, p, m);
    { std::lock_guard<std::recursive_mutex> lk(g_render_mtx); d9::after_reset(d, hr); }
    return hr;
}

static bool install_d3d9()
{
    HMODULE m = GetModuleHandleA("d3d9.dll");
    if (!m) return false;
    typedef IDirect3D9* (WINAPI *Create9_t)(UINT);
    typedef HRESULT (WINAPI *Create9Ex_t)(UINT, IDirect3D9Ex**);
    auto create9 = (Create9_t)GetProcAddress(m, "Direct3DCreate9");
    auto create9ex = (Create9Ex_t)GetProcAddress(m, "Direct3DCreate9Ex");

    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = dummy_window();
    bool any = false;

    if (create9ex) {
        IDirect3D9Ex* d3d = nullptr;
        if (SUCCEEDED(create9ex(D3D_SDK_VERSION, &d3d)) && d3d) {
            IDirect3DDevice9Ex* dev = nullptr;
            if (SUCCEEDED(d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, pp.hDeviceWindow,
                    D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp, nullptr, &dev)) && dev) {
                hook(vt(dev, 17),  (void*)&hkD9Present,   (void**)&oD9Present,   "IDirect3DDevice9::Present");
                hook(vt(dev, 16),  (void*)&hkD9Reset,     (void**)&oD9Reset,     "IDirect3DDevice9::Reset");
                hook(vt(dev, 121), (void*)&hkD9PresentEx, (void**)&oD9PresentEx, "IDirect3DDevice9Ex::PresentEx");
                hook(vt(dev, 132), (void*)&hkD9ResetEx,   (void**)&oD9ResetEx,   "IDirect3DDevice9Ex::ResetEx");
                IDirect3DSwapChain9* sc = nullptr;
                if (SUCCEEDED(dev->GetSwapChain(0, &sc)) && sc) {
                    hook(vt(sc, 3), (void*)&hkD9SCPresent, (void**)&oD9SCPresent, "IDirect3DSwapChain9::Present");
                    sc->Release();
                }
                dev->Release();
                any = true;
            }
            d3d->Release();
        }
    }
    if (!any && create9) {
        IDirect3D9* d3d = create9(D3D_SDK_VERSION);
        if (d3d) {
            IDirect3DDevice9* dev = nullptr;
            if (SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, pp.hDeviceWindow,
                    D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp, &dev)) && dev) {
                hook(vt(dev, 17), (void*)&hkD9Present, (void**)&oD9Present, "IDirect3DDevice9::Present");
                hook(vt(dev, 16), (void*)&hkD9Reset,   (void**)&oD9Reset,   "IDirect3DDevice9::Reset");
                dev->Release();
                any = true;
            }
            d3d->Release();
        }
    }
    if (!any) mh_log("D3D9 dummy device failed");
    return any;
}

// ===========================================================================
// OpenGL
// ===========================================================================
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER         0x8CA9
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB         0x8DB9
#endif

namespace gl {
typedef void (APIENTRY *BindFramebuffer_t)(GLenum, GLuint);
// Resolved from the game's opengl32.dll so this DLL never imports OpenGL itself.
static HGLRC (WINAPI *p_wglGetCurrentContext)();
static PROC  (WINAPI *p_wglGetProcAddress)(LPCSTR);
static const GLubyte* (APIENTRY *p_glGetString)(GLenum);
static void  (APIENTRY *p_glGetIntegerv)(GLenum, GLint*);
static GLboolean (APIENTRY *p_glIsEnabled)(GLenum);
static void  (APIENTRY *p_glEnable)(GLenum);
static void  (APIENTRY *p_glDisable)(GLenum);
static GLenum (APIENTRY *p_glGetError)();
static bool load(HMODULE m)
{
    p_wglGetCurrentContext = (decltype(p_wglGetCurrentContext))GetProcAddress(m, "wglGetCurrentContext");
    p_wglGetProcAddress = (decltype(p_wglGetProcAddress))GetProcAddress(m, "wglGetProcAddress");
    p_glGetString   = (decltype(p_glGetString))GetProcAddress(m, "glGetString");
    p_glGetIntegerv = (decltype(p_glGetIntegerv))GetProcAddress(m, "glGetIntegerv");
    p_glIsEnabled   = (decltype(p_glIsEnabled))GetProcAddress(m, "glIsEnabled");
    p_glEnable      = (decltype(p_glEnable))GetProcAddress(m, "glEnable");
    p_glDisable     = (decltype(p_glDisable))GetProcAddress(m, "glDisable");
    p_glGetError    = (decltype(p_glGetError))GetProcAddress(m, "glGetError");
    return p_wglGetCurrentContext && p_wglGetProcAddress && p_glGetString && p_glGetIntegerv &&
           p_glIsEnabled && p_glEnable && p_glDisable && p_glGetError;
}
static HGLRC ctx = nullptr;
static ULONGLONG ctx_last_used = 0;
static imgui_contexts im;
static bool ready = false;
static BindFramebuffer_t glBindFramebuffer_ = nullptr;

static void present(HDC dc)
{
    HGLRC cur = p_wglGetCurrentContext();
    if (!cur) return;
    ULONGLONG now = GetTickCount64();
    if (ctx && cur != ctx && now - ctx_last_used < 3000)
        return; // another context presenting; keep ours
    if (!frame_begin(MH_API_GL)) return;

    HWND hwnd = WindowFromDC(dc);
    RECT rc = {};
    if (!hwnd || !GetClientRect(hwnd, &rc)) return;
    float w = float(rc.right - rc.left), h = float(rc.bottom - rc.top);
    if (w < 1 || h < 1) return;

    if (cur != ctx) {
        // Old context gone or idle: drop our state without touching its GL objects.
        if (ready) destroy_imgui_contexts(im);
        ready = false;
        ctx = cur;
        im = new_contexts();
        auto saved = get_current_imgui_contexts();
        make_imgui_contexts_current(im);
        ready = ImGui_ImplOpenGL3_Init(nullptr);
        make_imgui_contexts_current(saved);
        glBindFramebuffer_ = (BindFramebuffer_t)p_wglGetProcAddress("glBindFramebuffer");
        mh_log("OpenGL overlay init: %s (%s)", ready ? "ok" : "failed",
               (const char*)p_glGetString(GL_VERSION));
    }
    ctx_last_used = now;
    if (!ready) return;

    GLint old_fb = 0;
    if (glBindFramebuffer_) {
        p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_fb);
        glBindFramebuffer_(GL_DRAW_FRAMEBUFFER, 0);
    }
    GLboolean srgb = p_glIsEnabled(GL_FRAMEBUFFER_SRGB);
    if (srgb) p_glDisable(GL_FRAMEBUFFER_SRGB);
    while (p_glGetError() != GL_NO_ERROR) {}

    auto saved = get_current_imgui_contexts();
    make_imgui_contexts_current(im);
    if (fonts_changed()) {
        ImGui_ImplOpenGL3_DestroyDeviceObjects();
        ImGui_ImplOpenGL3_CreateDeviceObjects();
    }
    ImGui_ImplOpenGL3_NewFrame();
    build_hud(w, h);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    make_imgui_contexts_current(saved);

    if (srgb) p_glEnable(GL_FRAMEBUFFER_SRGB);
    if (glBindFramebuffer_) glBindFramebuffer_(GL_DRAW_FRAMEBUFFER, (GLuint)old_fb);
}
} // namespace gl

typedef BOOL (WINAPI *wglSwapBuffers_t)(HDC);
typedef BOOL (WINAPI *wglSwapLayerBuffers_t)(HDC, UINT);
static wglSwapBuffers_t oSwapBuffers;
static wglSwapLayerBuffers_t oSwapLayerBuffers;

static void gl_present(HDC dc)
{
    if (t_in_present > 1) return;
    std::lock_guard<std::recursive_mutex> lk(g_render_mtx);
    gl::present(dc);
}
static BOOL WINAPI hkSwapBuffers(HDC dc)
{
    present_guard g; gl_present(dc);
    return oSwapBuffers(dc);
}
static BOOL WINAPI hkSwapLayerBuffers(HDC dc, UINT planes)
{
    present_guard g;
    if (planes & WGL_SWAP_MAIN_PLANE) gl_present(dc);
    return oSwapLayerBuffers(dc, planes);
}

static bool install_gl()
{
    HMODULE m = GetModuleHandleA("opengl32.dll");
    if (!m || !gl::load(m)) return false;
    bool ok = hook((void*)GetProcAddress(m, "wglSwapBuffers"), (void*)&hkSwapBuffers, (void**)&oSwapBuffers, "wglSwapBuffers");
    hook((void*)GetProcAddress(m, "wglSwapLayerBuffers"), (void*)&hkSwapLayerBuffers, (void**)&oSwapLayerBuffers, "wglSwapLayerBuffers");
    return ok;
}

// ===========================================================================
// Install loop
// ===========================================================================
static bool special_k_present()
{
    return GetModuleHandleA("SpecialK64.dll") || GetModuleHandleA("SpecialK32.dll");
}

static DWORD WINAPI hook_thread(LPVOID)
{
    if (is_blacklisted()) return 0;
    const char* force = getenv("MANGOHUD_DXHOOK");
    bool forced = force && force[0] == '1';

    bool dxgi_done = false, d3d12_done = false, d3d9_done = false, gl_done = false;
    bool announced = false;
    for (int i = 0; ; i++) {
        if (forced || special_k_present()) {
            if (!announced) {
                announced = true;
                MH_STATUS s = MH_Initialize();
                mh_log("in-game hook active (MinHook: %s)", MH_StatusToString(s));
            }
            if (!dxgi_done && (GetModuleHandleA("d3d11.dll") || GetModuleHandleA("d3d12.dll")))
                dxgi_done = install_dxgi_d3d11();
            if (!d3d12_done && GetModuleHandleA("d3d12.dll"))
                d3d12_done = install_d3d12();
            if (!d3d9_done && GetModuleHandleA("d3d9.dll"))
                d3d9_done = install_d3d9();
            if (!gl_done && GetModuleHandleA("opengl32.dll"))
                gl_done = install_gl();
            if (dxgi_done && d3d12_done && d3d9_done && gl_done)
                return 0;
        }
        Sleep(i < 240 ? 250 : 1000);
    }
    return 0;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID);
extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        // The Vulkan loader may unload layers; our thread and hooks must stay valid.
        HMODULE pinned = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           (LPCSTR)&DllMain, &pinned);
        HANDLE t = CreateThread(nullptr, 0, hook_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
