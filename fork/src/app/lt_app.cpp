// LT MangoHud Windows
// SteamOS-style MangoHud overlay for Windows without injecting into games.
// A click-through, always-on-top window draws the HUD; frame rates come from
// Windows' own present events (ETW), like PresentMon.
//
// UI: tray icon (right-click menu) + small settings window with the same
// options: overlay level 0-4, 1% low on/off (levels 2-4), show always / only in
// games, overlay size, smooth with Lossless Scaling, start with Windows,
// and a "Bypass" list of programs (.exe) that never get the overlay.

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <initguid.h>
#include <knownfolders.h>
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <unordered_map>
#include <ctime>
#include "../net.h"

#include <imgui.h>
#include <implot.h>
#include "imgui_impl_dx11.h"
#include "../overlay.h"
#include "../overlay_params.h"
#include "../hud_elements.h"
#include "../notify.h"
#include "../cpu.h"
#include "../gpu.h"
#include "lt_etw.h"
#include "frame_pacer.h"
#include "../fps_metrics.h"

extern overlay_params* _params;
extern uint32_t get_device_id_dxgi();
extern void init_spdlog();
extern double fps;
extern float frametime;

#define APP_NAME    L"LT MangoHud Windows"
#define WND_CLASS   L"LTMangoHudWindowsTray"
#define UI_CLASS    L"LTMangoHudWindowsSettings"
#define OVL_CLASS   L"LTMangoHudWindowsOverlay"
#define BP_CLASS    L"LTMangoHudWindowsBypass"
#define REG_KEY     L"Software\\LT MangoHud Windows"
#define RUN_KEY     L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE   L"LT MangoHud Windows"
#define WM_TRAY     (WM_APP + 1)
#define WM_APP_EXIT (WM_APP + 2)   // sent by "--quit" (uninstaller)
#define WM_APP_ETW  (WM_APP + 3)   // overlay thread reports ETW status
#define WM_APP_KEYREC (WM_APP + 4) // a key pressed for the reset shortcut
#define ID_TRAY     1
#define IDI_APP     101

enum { MODE_GAMES = 0, MODE_ALWAYS = 1 };
enum { SCALE_SCREEN = 0, SCALE_LINUX = 1 };

enum {
    IDM_LEVEL0 = 1000, IDM_LEVEL1, IDM_LEVEL2, IDM_LEVEL3, IDM_LEVEL4,
    IDM_MODE_GAMES = 1050, IDM_MODE_ALWAYS,
    IDM_SCALE_SCREEN = 1060, IDM_SCALE_LINUX,
    IDM_AUTOSTART = 1100, IDM_OPEN, IDM_EXIT, IDM_BYPASS, IDM_ONE_PCT, IDM_SMOOTH_LS, IDM_RESET_PCT,
    IDC_RADIO0 = 2000, IDC_RADIO1, IDC_RADIO2, IDC_RADIO3, IDC_RADIO4,
    IDC_MODE_GAMES = 2050, IDC_MODE_ALWAYS,
    IDC_SCALE_SCREEN = 2060, IDC_SCALE_LINUX, IDC_TITLE3,
    IDC_AUTOSTART = 2100, IDC_EXIT, IDC_TITLE, IDC_TITLE2, IDC_BYPASS, IDC_ONE_PCT, IDC_SMOOTH_LS,
    IDC_RESET_LABEL, IDC_RESET_KEY, IDC_RESET_PCT,
    IDC_BP_TEXT = 2200, IDC_BP_LIST, IDC_BP_ADD, IDC_BP_DELETE, IDC_BP_CLOSE,
};

static const wchar_t* kLevelNames[5] = {
    L"Off",
    L"Level 1 – Frame rate",
    L"Level 2 – Horizontal bar",
    L"Level 3 – Extended",
    L"Level 4 – Detailed",
};
static const wchar_t* kModeNames[2] = {
    L"Show only in games",
    L"Show always",
};
static const wchar_t* kScaleNames[2] = {
    L"Same size on every screen",
    L"Like Linux (24 px on every screen)",
};

static HINSTANCE g_inst;
static HWND g_msgwnd, g_ui, g_bp;
static HFONT g_font, g_font_bold, g_bp_font;
static UINT g_taskbar_created;
static std::wstring g_cfg_dir;
static std::atomic<int> g_level{2};
static std::atomic<int> g_mode{MODE_GAMES};
static std::atomic<int> g_scale{SCALE_LINUX};
static std::atomic<bool> g_one_pct{false};   // show the 1% low in levels 2-4
static const wchar_t* kOnePctName = L"Show 1% low (levels 2–4)";
// Shortcut that starts the 1% low over, in the hotkey control's format
// (LOBYTE: virtual key, HIBYTE: HOTKEYF_* modifiers). 0 = no shortcut.
static const WORD kResetKeyDefault = MAKEWORD('O', HOTKEYF_CONTROL | HOTKEYF_ALT);
static WORD g_reset_key = kResetKeyDefault;
static std::atomic<bool> g_reset_req{false};   // picked up by the overlay thread
#define HOTKEY_RESET 1
static std::atomic<bool> g_smooth_ls{true};  // draw on the CPU, like Live Meter
static const wchar_t* kSmoothLsName = L"Smooth with Lossless Scaling";
static std::atomic<bool> g_quit{false};
static DWORD g_overlay_tid = 0;
static std::thread g_overlay_thread;
static bool g_etw_warned = false;

// ===========================================================================
// Helpers
// ===========================================================================
static std::wstring known_folder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

static std::mutex g_log_mtx;
static void log_line(const wchar_t* fmt, ...)
{
    std::lock_guard<std::mutex> lk(g_log_mtx);
    if (g_cfg_dir.empty()) return;
    std::wstring path = g_cfg_dir + L"\\app.log";
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 256 * 1024)
        DeleteFileW(path.c_str());
    FILE* f = _wfopen(path.c_str(), L"a, ccs=UTF-8");
    if (!f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap; va_start(ap, fmt); vfwprintf(f, fmt, ap); va_end(ap);
    fputwc(L'\n', f);
    fclose(f);
}

static bool write_text_file(const std::wstring& path, const std::string& data)
{
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

static DWORD reg_dword(const wchar_t* name, DWORD def)
{
    DWORD v = def, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, name, RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS)
        return def;
    return v;
}

static void set_reg_dword(const wchar_t* name, DWORD v)
{
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_KEY, name, REG_DWORD, &v, sizeof(v));
}

// Autostart is a scheduled task created by Setup (runs elevated at logon,
// without a UAC prompt). We only enable/disable it.
#define TASK_NAME L"LT MangoHud Windows"

static bool autostart_enabled()
{
    return reg_dword(L"Autostart", 1) != 0;
}

static void run_hidden(const std::wstring& cmdline)
{
    std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
    buf.push_back(0);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static void set_autostart(bool on)
{
    set_reg_dword(L"Autostart", on ? 1 : 0);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    run_hidden(L"\"" + std::wstring(sys) + L"\\schtasks.exe\" /Change /TN \"" TASK_NAME L"\" " +
               (on ? L"/ENABLE" : L"/DISABLE"));
}

static int font_size_for_screen()
{
    // Like Linux: MangoHud's default font_size 24, in real pixels on every screen.
    if (g_scale.load() == SCALE_LINUX) return 24;
    // Same size on every screen: 24 px at 1080 p, in proportion to the screen height.
    int h = GetSystemMetrics(SM_CYSCREEN);
    int fs = (int)(24.0 * h / 1080.0 + 0.5);
    return fs < 12 ? 12 : fs > 64 ? 64 : fs;
}

extern bool cpu_power_supported();
extern bool cpu_temp_supported();
extern bool cpu_power_supported_without_driver();
#include "../win/lt_pawnio.h"

// Show one GPU like the Steam Deck: on PCs with an integrated and a dedicated
// GPU, pick the one with the most dedicated video memory (the gaming GPU).
// Index matches MangoHud's GPU list (same DXGI order, software adapter skipped).
static int pick_gpu_index(int& count)
{
    count = 0;
    int best = 0;
    SIZE_T best_mem = 0;
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return 0;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.VendorId == 0x1414 && d.DeviceId == 0x008c)) {
            if (d.DedicatedVideoMemory > best_mem) { best_mem = d.DedicatedVideoMemory; best = count; }
            count++;
        }
        a->Release();
    }
    f->Release();
    return best;
}

// Config lines that hide values this PC does not report (they would always
// read 0). Filled in by the overlay thread once the sensors are known.
static std::mutex g_cfg_mtx;
static std::string g_hide_lines =
    "gpu_fan=0\ngpu_junction_temp=0\ngpu_voltage=0\ngpu_mem_temp=0\nram_temp=0\ncpu_temp=0\n";
static std::string g_last_cfg;
static int g_gpu_count = -1, g_gpu_index = 0;

// Rebuilds g_hide_lines from what the hardware reports. Overlay thread only.
static bool update_hide_lines()
{
    std::string h;
    if (gpus && !gpus->available_gpus.empty()) {
        size_t idx = (size_t)g_gpu_index < gpus->available_gpus.size() ? (size_t)g_gpu_index : 0;
        auto& g = gpus->available_gpus[idx];
        // Hide when known to be unsupported ...
        if (g->cap(LT_CAP_TEMP) < 0)       h += "gpu_temp=0\n";
        if (g->cap(LT_CAP_POWER) < 0)      h += "gpu_power=0\n";
        if (g->cap(LT_CAP_CORE_CLOCK) < 0) h += "gpu_core_clock=0\n";
        if (g->cap(LT_CAP_MEM_CLOCK) < 0)  h += "gpu_mem_clock=0\n";
        // ... and these unless known to be supported (rarely available).
        if (g->cap(LT_CAP_FAN) <= 0)       h += "gpu_fan=0\n";
        if (g->cap(LT_CAP_JUNCTION) <= 0)  h += "gpu_junction_temp=0\n";
        if (g->cap(LT_CAP_VOLTAGE) <= 0)   h += "gpu_voltage=0\n";
        if (g->cap(LT_CAP_MEM_TEMP) <= 0)  h += "gpu_mem_temp=0\n";
    } else {
        h += "gpu_fan=0\ngpu_junction_temp=0\ngpu_voltage=0\ngpu_mem_temp=0\n";
    }
    h += "ram_temp=0\n";                        // no RAM temperature API on Windows
    if (!cpu_temp_supported()) h += "cpu_temp=0\n";   // needs the optional PawnIO driver
    if (!cpu_power_supported()) h += "cpu_power=0\n";
    std::lock_guard<std::mutex> lk(g_cfg_mtx);
    if (h == g_hide_lines) return false;
    g_hide_lines = h;
    return true;
}

// The 1% low (MangoHud's fps_metrics=0.01) in levels 2-4, the same way the
// Decky plugin "MangoHud 1% Low" adds it on SteamOS: MangoHud reads
// %APPDATA%\MangoHud\presets.conf, where "[preset N]" replaces the built-in
// preset N. Level 2 is a horizontal bar in the order of the preset options, so
// it is written out with fps_metrics right after fps; levels 3 and 4 use the
// fixed layout (fps_metrics right below the frame rate) and inherit.
// To make room for it, level 2 leaves out the CPU and GPU power, and level 4
// the frame-time debug graph and "Display Hz" (as the Decky plugin does).
static const char kOnePctPresets[] =
    "# Written by LT MangoHud Windows for \"Show 1% low\". Removed when it is turned off.\n"
    "[preset 2]\n"
    "horizontal=1\nlegacy_layout=0\nfps=1\nfps_metrics=0.01\ntable_columns=20\nframe_timing=1\n"
    "frametime=0\ncpu_stats=1\ngpu_stats=1\nram=1\nvram=1\nbattery=1\nhud_no_margin=1\n"
    "gpu_power=0\ncpu_power=0\nbattery_watt=1\nbattery_time=1\n"
    "\n[preset 3]\ninherit\nfps_metrics=0.01\n"
    "\n[preset 4]\ninherit\nfps_metrics=0.01\ndebug=0\nrefresh_rate=0\n";

static void write_presets_file()
{
    std::wstring path = g_cfg_dir + L"\\presets.conf";
    if (g_one_pct.load()) {
        if (!write_text_file(path, kOnePctPresets))
            log_line(L"could not write presets.conf (error %lu)", GetLastError());
    } else if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(path.c_str());
    }
}

// MangoHud reads %APPDATA%\MangoHud\MangoHud.conf and reloads it on change.
static void write_mangohud_config()
{
    std::lock_guard<std::mutex> lk(g_cfg_mtx);
    if (g_gpu_count < 0) g_gpu_index = pick_gpu_index(g_gpu_count);

    CreateDirectoryW(g_cfg_dir.c_str(), nullptr);
    int level = g_level.load();
    std::string cfg = "# Written by LT MangoHud Windows. Use the tray icon to change the level.\n";
    char buf[128];
    snprintf(buf, sizeof(buf), "preset=%d\nfont_size=%d\n", level == 0 ? 1 : level, font_size_for_screen());
    cfg += buf;
    if (g_gpu_count > 1) {
        snprintf(buf, sizeof(buf), "gpu_list=%d\n", g_gpu_index);
        cfg += buf;
    }
    cfg += g_hide_lines;
    // The external overlay cannot tell the game's graphics API: label "FPS".
    cfg += "hide_engine_names=1\n";
    // "%T" (MangoHud default) is not understood by the Windows C runtime.
    cfg += "time_format=%H:%M:%S\n";
    // Presets are read when MangoHud.conf is loaded: this line changes the file
    // when the option changes, so MangoHud reloads and reads presets.conf again.
    cfg += g_one_pct.load() ? "# 1% low: on (presets.conf)\n" : "# 1% low: off\n";
    if (cfg == g_last_cfg) return;
    g_last_cfg = cfg;
    write_presets_file();
    if (!write_text_file(g_cfg_dir + L"\\MangoHud.conf", cfg))
        log_line(L"could not write MangoHud.conf (error %lu)", GetLastError());
}

// ===========================================================================
// Bypass list: programs that never get the overlay.
// Stored in HKCU\Software\LT MangoHud Windows, value "Bypass" (REG_MULTI_SZ),
// as full paths, e.g. "C:\RetroBat\retrobat.exe". A program counts as
// bypassed when
//   - its exe name is on the list,
//   - it was started by a program on the list (launchers such as RetroBat
//     start EmulationStation and the emulators as separate programs), or
//   - it is in the folder of a program on the list, or a subfolder of it.
// ===========================================================================
static std::mutex g_bypass_mtx;
static std::vector<std::wstring> g_bypass;   // full paths (older entries: file name only)

static void load_bypass()
{
    std::vector<std::wstring> list;
    DWORD sz = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, L"Bypass", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &sz) == ERROR_SUCCESS && sz) {
        std::vector<wchar_t> buf(sz / sizeof(wchar_t) + 2, 0);
        DWORD sz2 = (DWORD)(buf.size() * sizeof(wchar_t));
        if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, L"Bypass", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &sz2) == ERROR_SUCCESS) {
            for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1)
                list.push_back(p);
        }
    }
    std::lock_guard<std::mutex> lk(g_bypass_mtx);
    g_bypass = list;
}

static void save_bypass()
{
    std::wstring data;
    {
        std::lock_guard<std::mutex> lk(g_bypass_mtx);
        for (auto& n : g_bypass) { data += n; data.push_back(0); }
    }
    data.push_back(0);
    if (data.size() == 1) data.push_back(0);   // empty list: two terminators
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_KEY, L"Bypass", REG_MULTI_SZ, data.data(),
                    (DWORD)(data.size() * sizeof(wchar_t)));
}


// ===========================================================================
// Game detection
// ===========================================================================
static const wchar_t* kNotGames[] = {
    L"explorer.exe", L"dwm.exe", L"ltmangohudwindows.exe", L"applicationframehost.exe",
    L"systemsettings.exe", L"searchhost.exe", L"searchapp.exe", L"startmenuexperiencehost.exe",
    L"shellexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe", L"taskmgr.exe",
    L"chrome.exe", L"msedge.exe", L"firefox.exe", L"opera.exe", L"brave.exe", L"vivaldi.exe",
    L"iexplore.exe", L"msedgewebview2.exe", L"arc.exe", L"thorium.exe", L"zen.exe", L"floorp.exe",
    L"steam.exe", L"steamwebhelper.exe", L"epicgameslauncher.exe", L"epicwebhelper.exe",
    L"galaxyclient.exe", L"battle.net.exe", L"eadesktop.exe", L"upc.exe", L"ubisoftconnect.exe",
    L"playnite.desktopapp.exe", L"playnite.fullscreenapp.exe", L"heroic.exe", L"xboxpcapp.exe",
    L"discord.exe", L"spotify.exe", L"teams.exe", L"ms-teams.exe", L"slack.exe", L"zoom.exe",
    L"whatsapp.exe", L"telegram.exe", L"signal.exe", L"code.exe", L"devenv.exe", L"obs64.exe",
    L"vlc.exe", L"mpv.exe", L"mpc-hc64.exe", L"mpc-be64.exe", L"potplayermini64.exe",
    L"wmplayer.exe", L"video.ui.exe", L"microsoft.media.player.exe", L"photos.exe",
    L"winword.exe", L"excel.exe", L"powerpnt.exe", L"outlook.exe", L"olk.exe", L"onenote.exe",
    L"acrobat.exe", L"acrord32.exe", L"windowsterminal.exe", L"cmd.exe", L"powershell.exe",
    L"pwsh.exe", L"conhost.exe", L"notepad.exe", L"mspaint.exe", L"nvidia app.exe",
    L"radeonsoftware.exe", L"msiafterburner.exe", L"rtss.exe",
};

// Exe names come from a process snapshot, so no handle to the game is needed
// (anti-cheat protected games refuse handles).
// Overlay thread only.
struct proc_entry {
    std::wstring name;     // lower case
    DWORD parent = 0;
    bool path_known = false;
    std::wstring path;     // full exe path, lower case ("" if Windows refuses it)
};
static std::unordered_map<DWORD, proc_entry> g_procs;

static proc_entry* proc_lookup(DWORD pid)
{
    static ULONGLONG snap_time = 0;
    auto it = g_procs.find(pid);
    if (it != g_procs.end() && GetTickCount64() - snap_time < 5000) return &it->second;

    g_procs.clear();
    snap_time = GetTickCount64();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(pe) };
        if (Process32FirstW(snap, &pe)) {
            do {
                proc_entry e;
                e.name = pe.szExeFile;
                for (auto& c : e.name) c = (wchar_t)towlower(c);
                e.parent = pe.th32ParentProcessID;
                g_procs[pe.th32ProcessID] = e;
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    it = g_procs.find(pid);
    return it != g_procs.end() ? &it->second : nullptr;
}

static std::wstring process_name(DWORD pid)
{
    proc_entry* e = proc_lookup(pid);
    return e ? e->name : std::wstring();
}

static const std::wstring& process_path(DWORD pid)
{
    static const std::wstring empty;
    proc_entry* e = proc_lookup(pid);
    if (!e) return empty;
    if (!e->path_known) {
        e->path_known = true;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            wchar_t buf[MAX_PATH * 2];
            DWORD n = MAX_PATH * 2;
            if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
                e->path.assign(buf, n);
                for (auto& c : e->path) c = (wchar_t)towlower(c);
            }
            CloseHandle(h);
        }
    }
    return e->path;
}

static std::wstring lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// Folders too general to bypass everything inside them (a program added from
// C:\, Program Files, Downloads, ...): there only the program itself counts.
static bool folder_rule_allowed(const std::wstring& dir)
{
    if (dir.size() <= 3) return false;   // "c:" or "c:\"
    static std::vector<std::wstring> general;
    if (general.empty()) {
        const KNOWNFOLDERID* ids[] = {
            &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFilesCommon,
            &FOLDERID_ProgramFilesCommonX86, &FOLDERID_Windows, &FOLDERID_System, &FOLDERID_SystemX86,
            &FOLDERID_Desktop, &FOLDERID_PublicDesktop, &FOLDERID_Downloads, &FOLDERID_Documents,
            &FOLDERID_Profile, &FOLDERID_ProgramData, &FOLDERID_UserProgramFiles,
            &FOLDERID_LocalAppData, &FOLDERID_RoamingAppData,
        };
        for (auto id : ids) {
            std::wstring f = lower(known_folder(*id));
            while (!f.empty() && f.back() == L'\\') f.pop_back();
            if (!f.empty()) general.push_back(f);
        }
        general.push_back(L"");   // marks the list as filled, even if no folder was found
    }
    for (auto& g : general)
        if (!g.empty() && g == dir) return false;
    return true;
}

// Overlay thread only.
static bool is_bypassed(DWORD pid)
{
    struct rule { std::wstring name, dir; };
    std::vector<rule> rules;
    {
        std::lock_guard<std::mutex> lk(g_bypass_mtx);
        if (g_bypass.empty()) return false;
        for (auto& b : g_bypass) {
            std::wstring l = lower(b);
            size_t slash = l.find_last_of(L'\\');
            rule r;
            r.name = slash == std::wstring::npos ? l : l.substr(slash + 1);
            if (slash != std::wstring::npos) {
                std::wstring d = l.substr(0, slash);
                if (folder_rule_allowed(d)) r.dir = d + L"\\";
            }
            rules.push_back(r);
        }
    }

    // The program itself and the programs that started it.
    DWORD cur = pid;
    std::vector<DWORD> seen;
    for (int depth = 0; depth < 16 && cur > 4; depth++) {
        if (std::find(seen.begin(), seen.end(), cur) != seen.end()) break;
        seen.push_back(cur);
        proc_entry* e = proc_lookup(cur);
        if (!e) break;
        for (auto& r : rules)
            if (e->name == r.name) return true;
        cur = e->parent;
    }

    // Programs in the folder (or a subfolder) of a program on the list.
    const std::wstring& path = process_path(pid);
    if (!path.empty())
        for (auto& r : rules)
            if (!r.dir.empty() && path.compare(0, r.dir.size(), r.dir) == 0) return true;
    return false;
}

static bool is_not_game(const std::wstring& name)
{
    for (auto n : kNotGames)
        if (name == n) return true;
    return false;
}

static DWORD find_dwm_pid()
{
    static DWORD cached = 0;
    if (cached) {
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, cached);
        if (h) {
            bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
            CloseHandle(h);
            if (alive) return cached;
        }
        cached = 0;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = { sizeof(pe) };
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"dwm.exe") == 0) { cached = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return cached;
}

struct target_t {
    bool  show = false;
    bool  desktop = false;   // outside games ("Show always"): measure the desktop compositor
    DWORD pid = 0;
    RECT  rect = {};
};

static target_t pick_target_impl(HWND own_overlay);

// While our tray menu / settings window or the taskbar is in front, keep
// showing the game that was active before (otherwise FPS would drop to 0).
// The window Lossless Scaling shows a scaled game in: a visible, topmost
// window of LosslessScaling.exe that covers the game's monitor.
struct ls_find { RECT mon; HWND found; };
static BOOL CALLBACK ls_enum(HWND w, LPARAM lp)
{
    ls_find* f = (ls_find*)lp;
    if (!IsWindowVisible(w) || !(GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST)) return TRUE;
    RECT r;
    if (!GetWindowRect(w, &r)) return TRUE;
    if (r.left > f->mon.left || r.top > f->mon.top || r.right < f->mon.right || r.bottom < f->mon.bottom) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (process_name(pid) != L"losslessscaling.exe") return TRUE;
    f->found = w;
    return FALSE;
}

static HWND find_ls_window(const RECT& game)
{
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromRect(&game, MONITOR_DEFAULTTONEAREST), &mi)) return nullptr;
    ls_find f = { mi.rcMonitor, nullptr };
    EnumWindows(ls_enum, (LPARAM)&f);
    return f.found;
}

static target_t pick_target(HWND own_overlay)
{
    static target_t last;
    static ULONGLONG last_game = 0;
    HWND fg = GetForegroundWindow();
    DWORD fg_pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fg_pid);
    wchar_t cls[64] = {};
    if (fg) GetClassNameW(fg, cls, 64);
    bool ours_or_shell = fg_pid == GetCurrentProcessId() ||
                         !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd") ||
                         !wcscmp(cls, L"NotifyIconOverflowWindow") || !wcscmp(cls, L"#32768") ||
                         !wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") ||
                         !wcscmp(cls, L"Xaml_WindowedPopupClass");
    ULONGLONG now = GetTickCount64();
    if (ours_or_shell && last.show && !last.desktop && now - last_game < 30000)
        return last;
    target_t t = pick_target_impl(own_overlay);
    last = t;
    if (t.show && !t.desktop) last_game = now;
    return t;
}

static target_t pick_target_impl(HWND own_overlay)
{
    target_t t;
    HWND fg = GetForegroundWindow();
    DWORD fg_pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fg_pid);

    RECT mon = {};
    HMONITOR hm = MonitorFromWindow(fg ? fg : GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hm, &mi);
    mon = mi.rcMonitor;

    // Once a game is detected, keep showing the overlay while it stays in the
    // foreground, even if it briefly renders few frames (loading screens).
    static DWORD sticky_pid = 0;
    static ULONGLONG sticky_seen = 0;
    ULONGLONG now = GetTickCount64();
    bool sticky = fg_pid && fg_pid == sticky_pid && now - sticky_seen < 15000;
    // Also when no frames of it are counted: under Lossless Scaling's picture Windows may not report the game's own
    // frames as shown, and while the frame counting starts again there are none at all.
    bool held = fg_pid && fg_pid == sticky_pid && (lt_etw::troubled() || find_ls_window(mon));

    // Program on the bypass list in front: no overlay at all, not even with
    // "Show always".
    if (fg && fg_pid && fg_pid != GetCurrentProcessId()) {
        bool bypass = is_bypassed(fg_pid);
        static DWORD logged_pid = 0;
        static bool logged_bypass = false;
        if (fg_pid != logged_pid || bypass != logged_bypass) {
            logged_pid = fg_pid;
            logged_bypass = bypass;
            const std::wstring& path = process_path(fg_pid);
            log_line(L"foreground %ls (pid %lu)%ls", path.empty() ? process_name(fg_pid).c_str() : path.c_str(),
                     (unsigned long)fg_pid, bypass ? L": bypassed" : L"");
        }
        if (bypass) return t;
    }

    bool is_game = false;
    RECT game_rect = mon;
    if (fg && fg != own_overlay && fg_pid != GetCurrentProcessId() && IsWindowVisible(fg) && !IsIconic(fg)) {
        std::wstring name = process_name(fg_pid);
        int presents = lt_etw::presents_last_second(fg_pid);
        if (!is_not_game(name) && (presents >= 10 || held || (sticky && presents > 0) || (sticky && now - sticky_seen < 3000))) {
            RECT wr;
            GetWindowRect(fg, &wr);
            bool fullscreen = wr.left <= mon.left && wr.top <= mon.top && wr.right >= mon.right && wr.bottom >= mon.bottom;
            if (fullscreen) {
                is_game = true;
            } else {
                // Windowed game: use its client area.
                RECT cr;
                GetClientRect(fg, &cr);
                POINT tl = { cr.left, cr.top };
                ClientToScreen(fg, &tl);
                int w = cr.right - cr.left, h = cr.bottom - cr.top;
                if (w >= 640 && h >= 400) {
                    is_game = true;
                    RECT client = { tl.x, tl.y, tl.x + w, tl.y + h };
                    // Maximized windows reach past the screen edges by their
                    // (invisible) border; with a custom title bar that part is
                    // client area too. Keep the overlay on the visible screen,
                    // otherwise its top rows are cut off.
                    if (!IntersectRect(&game_rect, &client, &mon)) game_rect = client;
                }
            }
        }
    }

    if (is_game) {
        if (lt_etw::presents_last_second(fg_pid) > 0 || held) { sticky_pid = fg_pid; sticky_seen = now; }
        t.show = true;
        t.pid = fg_pid;
        t.rect = game_rect;
    } else if (g_mode.load() == MODE_ALWAYS) {
        t.show = true;
        t.desktop = true;
        t.pid = 0;
        t.rect = mon;
    }
    return t;
}

// ===========================================================================
// Overlay window (own thread)
// ===========================================================================
static LRESULT CALLBACK overlay_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(w, msg, wp, lp);
}

// The adapter that drives the primary monitor (logged once).
static IDXGIAdapter1* display_adapter()
{
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return nullptr;
    HMONITOR primary = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    IDXGIAdapter1* found = nullptr;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; !found && f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        IDXGIOutput* o = nullptr;
        for (UINT j = 0; !found && a->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; j++) {
            DXGI_OUTPUT_DESC od;
            if (SUCCEEDED(o->GetDesc(&od)) && od.Monitor == primary) {
                found = a;
                found->AddRef();
            }
            o->Release();
        }
        a->Release();
    }
    f->Release();
    DXGI_ADAPTER_DESC1 d;
    if (found && SUCCEEDED(found->GetDesc1(&d)))
        log_line(L"overlay GPU: %ls", d.Description);
    else
        log_line(L"overlay GPU: Windows default");
    return found;
}

struct overlay_gfx {
    HWND hwnd = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain1* sc = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    IDCompositionDevice* dcomp = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    int w = 0, h = 0;

    // CPU mode ("Smooth with Lossless Scaling", like Live Meter): the HUD is drawn by WARP,
    // Direct3D's software renderer, into a texture, copied into a bitmap and
    // handed to Windows with UpdateLayeredWindow, the way plain GDI windows
    // are shown. The overlay then never waits for the GPU, which is fully
    // busy with the game and Lossless Scaling; only the compositor (DWM)
    // puts the finished bitmap on screen.
    bool cpu = false;
    ID3D11Texture2D* tex = nullptr;      // render target
    ID3D11Texture2D* staging = nullptr;  // CPU-readable copy
    HDC mem_dc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old_bmp = nullptr;
    void* dib_bits = nullptr;

    bool create_rtv()
    {
        if (cpu) {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = w; td.Height = h;
            td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) return false;
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;   // top-down, like the texture
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
            if (!dib || !dib_bits) return false;
            old_bmp = SelectObject(mem_dc, dib);
            return SUCCEEDED(dev->CreateRenderTargetView(tex, nullptr, &rtv));
        }
        ID3D11Texture2D* bb = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return false;
        HRESULT hr = dev->CreateRenderTargetView(bb, nullptr, &rtv);
        bb->Release();
        return SUCCEEDED(hr);
    }

    void release_cpu_buffers()
    {
        if (old_bmp) { SelectObject(mem_dc, old_bmp); old_bmp = nullptr; }
        if (dib) { DeleteObject(dib); dib = nullptr; dib_bits = nullptr; }
        if (staging) { staging->Release(); staging = nullptr; }
        if (tex) { tex->Release(); tex = nullptr; }
    }

    // Show the frame that was just drawn.
    void present()
    {
        if (!cpu) {
            // Never block on the display; if it has not taken the last frames
            // yet, skip this one.
            sc->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
            return;
        }
        if (!tex || !staging || !dib_bits) return;
        ctx->CopyResource(staging, tex);
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &ms))) return;
        // ImGui's blending into a cleared target gives premultiplied alpha,
        // which is what UpdateLayeredWindow expects.
        for (int y = 0; y < h; y++)
            memcpy((uint8_t*)dib_bits + (size_t)y * w * 4, (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch, (size_t)w * 4);
        ctx->Unmap(staging, 0);
        GdiFlush();
        SIZE size = { w, h };
        POINT src = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, mem_dc, &src, 0, &bf, ULW_ALPHA);
    }

    bool init(int width, int height, bool cpu_mode)
    {
        w = width; h = height;
        cpu = cpu_mode;
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
                               WS_EX_NOACTIVATE | (cpu ? 0 : WS_EX_NOREDIRECTIONBITMAP),
                               OVL_CLASS, L"LT MangoHud Windows Overlay", WS_POPUP,
                               0, 0, w, h, nullptr, nullptr, g_inst, nullptr);
        if (!hwnd) return false;
        if (cpu) {
            HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
            if (FAILED(hr)) { log_line(L"WARP device failed 0x%08lx", (unsigned long)hr); return false; }
            mem_dc = CreateCompatibleDC(nullptr);
            if (!mem_dc) return false;
            return create_rtv();
        }
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        // Keep the overlay out of screenshots/recordings of the desktop? No: leave it visible
        // so it behaves like the SteamOS overlay in captures.

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL lvl;
        // Draw on the GPU the screen is connected to. On laptops with two
        // GPUs Windows may otherwise pick the gaming GPU, which is fully
        // busy with the game and Lossless Scaling: the overlay then waited
        // up to seconds for its turn, and every frame had to be copied over
        // to the other GPU as well.
        HRESULT hr = E_FAIL;
        if (IDXGIAdapter1* disp = display_adapter()) {
            hr = D3D11CreateDevice(disp, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev, &lvl, &ctx);
            disp->Release();
        }
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev, &lvl, &ctx);
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev, &lvl, &ctx);
        if (FAILED(hr)) { log_line(L"D3D11CreateDevice failed 0x%08lx", (unsigned long)hr); return false; }

        IDXGIDevice* xdev = nullptr; IDXGIAdapter* ad = nullptr; IDXGIFactory2* fac = nullptr;
        dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&xdev);
        if (xdev) xdev->GetAdapter(&ad);
        if (ad) ad->GetParent(__uuidof(IDXGIFactory2), (void**)&fac);
        if (!fac) { log_line(L"no IDXGIFactory2"); if (ad) ad->Release(); if (xdev) xdev->Release(); return false; }

        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = w; sd.Height = h;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        hr = fac->CreateSwapChainForComposition(dev, &sd, nullptr, &sc);
        fac->Release(); ad->Release();
        if (FAILED(hr)) { log_line(L"CreateSwapChainForComposition failed 0x%08lx", (unsigned long)hr); xdev->Release(); return false; }

        // The overlay draws very little, but when a game and Lossless Scaling
        // keep the GPU busy, that little waited seconds for its turn. We run
        // elevated, so Windows allows a higher GPU priority.
        xdev->SetGPUThreadPriority(7);
        hr = DCompositionCreateDevice(xdev, __uuidof(IDCompositionDevice), (void**)&dcomp);
        xdev->Release();
        if (FAILED(hr)) { log_line(L"DCompositionCreateDevice failed 0x%08lx", (unsigned long)hr); return false; }
        dcomp->CreateTargetForHwnd(hwnd, TRUE, &target);
        dcomp->CreateVisual(&visual);
        if (!target || !visual) return false;
        visual->SetContent(sc);
        target->SetRoot(visual);
        dcomp->Commit();
        return create_rtv();
    }

    void resize(int width, int height)
    {
        if (width == w && height == h && rtv) return;
        if (rtv) { rtv->Release(); rtv = nullptr; }
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->Flush();
        if (cpu) {
            release_cpu_buffers();
            w = width; h = height;
            if (!create_rtv()) {
                // Try again with the next frame.
                if (rtv) { rtv->Release(); rtv = nullptr; }
                release_cpu_buffers();
            }
            return;
        }
        // On failure keep w/h unchanged so the next frame tries again.
        if (FAILED(sc->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) return;
        w = width; h = height;
        create_rtv();
    }

    void shutdown()
    {
        if (rtv) rtv->Release();
        release_cpu_buffers();
        if (mem_dc) DeleteDC(mem_dc);
        if (visual) visual->Release();
        if (target) target->Release();
        if (dcomp) dcomp->Release();
        if (sc) sc->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
        if (hwnd) DestroyWindow(hwnd);
        *this = overlay_gfx{};
    }
};

extern void (*lt_log_hook)(const char*);
static void nvml_log_hook(const char* s) { log_line(L"%hs", s); }

static void overlay_main()
{
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // create the message queue

    init_spdlog();
    static overlay_params params {};
    _params = &params;
    parse_overlay_config(&params, getenv("MANGOHUD_CONFIG"), false);
    if (!gpus) gpus = std::make_unique<GPUS>(&params);
    init_cpu_stats(params);
    init_system_info();
    if (!logger) logger = std::make_unique<Logger>(&params);
    static notify_thread notifier;
    notifier.params = &params;
    start_notifier(notifier);
    uint32_t vendor = get_device_id_dxgi();
    static swapchain_stats sw_stats {};
    ImVec2 window_size;

    lt_etw::start_result er = lt_etw::start();
    log_line(L"ETW: %ls", er == lt_etw::start_result::ok ? L"ok" :
                          er == lt_etw::start_result::access_denied ? L"access denied" : L"failed");
    PostMessageW(g_msgwnd, WM_APP_ETW, (WPARAM)er, 0);

    overlay_gfx gfx;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (!gfx.init(sw, sh, false)) {
        log_line(L"overlay init failed");
        gfx.shutdown();
        lt_etw::stop();
        stop_notifier(notifier);
        return;
    }

    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImGui::StyleColorsDark();
    HUDElements.convert_colors(false, params);
    ImGui_ImplDX11_Init(gfx.dev, gfx.ctx);
    create_fonts(nullptr, params, sw_stats.font_small, sw_stats.font_text, sw_stats.font_secondary);
    sw_stats.font_params_hash = params.font_params_hash;

    bool visible = false;
    HWND ls_wnd = nullptr;   // Lossless Scaling's window while it scales the game
    bool cpu_failed = false; // WARP could not be used: stay on the GPU
    int ow = 0, oh = 0;   // overlay window size: only the HUD's area, not the whole game
    RECT cur = {};
    target_t tgt;
    ULONGLONG last_pick = 0, last_topmost = 0, last_frame = 0, last_hw = 0, last_tick = GetTickCount64();
    DWORD last_pid = 0;
    bool new_target = false;
    int last_shown = -1;          // logged frame source: 1 shown, 0 presents
    uint64_t fps_win_ns = 0;      // frame rate window: time and frames so far
    uint32_t fps_win_frames = 0;
    double fps_from_frames = 0;
    frame_pacer pacer;            // frames on their way into the graph
    ULONGLONG last_desktop_draw = 0;
    LARGE_INTEGER qf, q0, q1;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);

    // Draw at the monitor's refresh rate on our own clock. Waiting for the
    // display (Present with sync) made the overlay stutter over games that
    // Lossless Scaling shows with VRR: the display then only refreshes when
    // the scaled game presents, at an uneven rate.
    HANDLE frame_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                                TIMER_ALL_ACCESS);
    if (!frame_timer) frame_timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    LARGE_INTEGER next_frame;
    QueryPerformanceCounter(&next_frame);

    ULONGLONG caps_start = GetTickCount64(), caps_last = 0;
    while (!g_quit.load()) {
        // Sensors become known shortly after start (first samples): re-check
        // for the first minute and hide values this PC does not report.
        {
            ULONGLONG t = GetTickCount64();
            if (t - caps_last >= (t - caps_start < 60000 ? 3000u : 10000u)) {
                caps_last = t;
                static unsigned long lost_logged = 0;
                unsigned long lost = lt_etw::events_lost();
                if (lost > lost_logged) {
                    log_line(L"ETW: %lu events lost", lost);
                    lost_logged = lost;
                }
                if (update_hide_lines())
                    log_line(L"sensor fields updated");
                write_mangohud_config();   // also follows a changed screen resolution
            }
        }
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) g_quit = true;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (g_quit.load()) break;

        ULONGLONG now = GetTickCount64();
        if (now - last_pick >= 250) {
            last_pick = now;
            tgt = pick_target(gfx.hwnd);
            // Drawn on the GPU: while Lossless Scaling scales the game, hide the overlay from
            // screen capture (like Lossless Scaling does with its own window).
            // Otherwise its "DXGI" capture would take every overlay update as
            // a new game frame: wrong base frame rate and uneven pacing.
            // Only then, so screenshots and recordings still show it.
            HWND ls = (tgt.show && !tgt.desktop) ? find_ls_window(tgt.rect) : nullptr;
            if (ls != ls_wnd) {
                ls_wnd = ls;
                BOOL ok = SetWindowDisplayAffinity(gfx.hwnd, (ls && !gfx.cpu) ? 0x11 /* WDA_EXCLUDEFROMCAPTURE */ : WDA_NONE);
                log_line(L"Lossless Scaling %ls (capture exclusion %ls)", ls ? L"scaling" : L"not scaling",
                         ok ? L"ok" : L"failed");
                last_topmost = 0;
            }
        }

        // "Smooth with Lossless Scaling": draw on the CPU (see overlay_gfx),
        // like Live Meter. Switching recreates the overlay window.
        bool want_cpu = g_smooth_ls.load() && !cpu_failed;
        if (want_cpu != gfx.cpu) {
            ImGui_ImplDX11_Shutdown();
            gfx.shutdown();
            int iw = ow > 0 ? ow : sw, ih = oh > 0 ? oh : sh;
            if (!gfx.init(iw, ih, want_cpu)) {
                gfx.shutdown();
                if (want_cpu) {
                    log_line(L"drawing on the CPU failed, back to the GPU");
                    cpu_failed = true;
                }
                if (!gfx.init(iw, ih, false)) {
                    log_line(L"overlay init failed");
                    gfx.shutdown();
                    break;
                }
            } else {
                log_line(L"overlay drawn on the %ls", gfx.cpu ? L"CPU" : L"GPU");
            }
            ImGui_ImplDX11_Init(gfx.dev, gfx.ctx);
            SetWindowDisplayAffinity(gfx.hwnd, (ls_wnd && !gfx.cpu) ? 0x11 /* WDA_EXCLUDEFROMCAPTURE */ : WDA_NONE);
            visible = false;   // show and place the new window below
        }

        bool want = tgt.show && g_level.load() > 0;
        if (!want) {
            if (visible) { ShowWindow(gfx.hwnd, SW_HIDE); visible = false; }
            if (tgt.pid) lt_etw::drain(tgt.pid);
            if (ls_wnd) {
                DWORD ls_pid = 0;
                GetWindowThreadProcessId(ls_wnd, &ls_pid);
                if (ls_pid) lt_etw::drain(ls_pid);
            }
            Sleep(100);
            continue;
        }

        int w = tgt.rect.right - tgt.rect.left, h = tgt.rect.bottom - tgt.rect.top;
        if (w < 1 || h < 1) { Sleep(100); continue; }
        if (memcmp(&cur, &tgt.rect, sizeof(RECT)) != 0 || !visible) {
            cur = tgt.rect;
            if (ow < 1 || oh < 1) { ow = w; oh = h; }
            ow = std::min(ow, w); oh = std::min(oh, h);
            gfx.resize(ow, oh);
            SetWindowPos(gfx.hwnd, HWND_TOPMOST, cur.left, cur.top, ow, oh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            visible = true;
            last_topmost = now;
        } else if (now - last_topmost > 1000) {
            // Fullscreen games are often topmost too; stay above them.
            SetWindowPos(gfx.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            last_topmost = now;
        }

        // Outside games Windows offers no frame rate to measure: show "-".
        // Values only change twice a second there, so redraw at that rate.
        // User prefers "0" + flat graph on the desktop. While frames cannot be counted, "-" instead of a wrong 0.
        lt_no_fps = !tgt.desktop && lt_etw::troubled();
        if (tgt.desktop && now - last_desktop_draw < 500) {
            Sleep(10);
            continue;
        }

        // Feed the frames that reach the screen into MangoHud, like gamescope
        // does on SteamOS. While Lossless Scaling scales the game, those are
        // the frames of Lossless Scaling's window, generated frames included
        // (on SteamOS, Lossless Scaling runs inside the game, so gamescope
        // counts them as the game's frames).
        DWORD src_pid = tgt.pid;
        if (ls_wnd && !tgt.desktop) {
            DWORD ls_pid = 0;
            GetWindowThreadProcessId(ls_wnd, &ls_pid);
            if (ls_pid) src_pid = ls_pid;
        }
        DWORD key = tgt.desktop ? 0xFFFFFFFF : src_pid;
        if (key != last_pid) {
            last_pid = key;
            sw_stats.last_present_time = 0;
            sw_stats.n_frames_since_update = 0;
            sw_stats.last_fps_update = os_time_get_nano();
            fps_win_ns = 0;
            fps_win_frames = 0;
            fps_from_frames = 0;
            last_shown = -1;
            new_target = true;
            pacer.clear();
        }
        {
            std::lock_guard<std::mutex> lk(notifier.mutex);
            // The 1% low covers the last 10,000 frames: start over for a new
            // game (or the desktop), so it never mixes two programs.
            if (new_target) {
                new_target = false;
                if (fpsmetrics) fpsmetrics->clear();
            }
            // "Reset 1% low" (shortcut, tray menu or settings window).
            if (g_reset_req.exchange(false) && fpsmetrics) {
                fpsmetrics->clear();
                fpsmetrics->reset_shown_until_ns = os_time_get_nano() + 2000000000ull;
            }
            std::vector<uint64_t> frames;
            bool shown = false;
            if (tgt.desktop)
                last_desktop_draw = now;
            else
                frames = lt_etw::drain(src_pid, &shown);
            if (!frames.empty() && (int)shown != last_shown) {
                last_shown = shown;
                log_line(L"frame rate from %ls (pid %lu)", shown ? L"frames shown on screen" : L"presents",
                         (unsigned long)src_pid);
            }
            for (uint64_t ft : frames) {
                // The frame rate as MangoHud computes it (frames / time, every
                // fps_sampling_period), but over the frames' own times: ETW
                // hands frames over in batches, and the time they are read
                // would make the value jump by a frame or two.
                fps_win_ns += ft;
                fps_win_frames++;
                if (fps_win_ns >= params.fps_sampling_period) {
                    fps_from_frames = 1e9 * fps_win_frames / (double)fps_win_ns;
                    fps_win_ns = 0;
                    fps_win_frames = 0;
                }
            }
            // Into the graph each frame goes at its own time, a tenth of a second late: Windows reports them in
            // batches, and the graph jumped by several at once.
            {
                LARGE_INTEGER c;
                QueryPerformanceCounter(&c);
                const int64_t ns = (int64_t)((double)c.QuadPart * 1e9 / qf.QuadPart);
                pacer.add(ns, frames);
                for (uint64_t ft : pacer.take(pacer.due(ns - 100000000)))
                    update_hud_info_with_frametime(sw_stats, params, vendor, ft);
            }
            if (fps_from_frames > 0)
                sw_stats.fps = fps_from_frames;
            if (!frames.empty()) {
                last_frame = now;
            } else {
                if (now - last_frame > 1000) {
                    sw_stats.fps = 0;
                    fps = 0;
                    fps_win_ns = 0;
                    fps_win_frames = 0;
                    fps_from_frames = 0;
                }
                // Only while no frames arrive: otherwise MangoHud's own
                // updater thread does this, and both at once corrupted memory.
                if (now - last_frame > 1000 && now - last_hw >= 500) {
                    last_hw = now;
                    update_hw_info(params, vendor);
                    // MangoHud refreshes these only while frames arrive.
                    if (HUDElements.net) HUDElements.net->update();
                    auto rp = get_params();
                    if (rp && rp->enabled[OVERLAY_PARAM_ENABLED_time]) {
                        std::time_t tt = std::time(nullptr);
                        char tb[64] = {};
                        std::strftime(tb, sizeof(tb), rp->time_format.c_str(), std::localtime(&tt));
                        sw_stats.time = tb;
                    }
                }
            }

            if (HUDElements.colors.update)
                HUDElements.convert_colors(params);
            if (sw_stats.font_params_hash != params.font_params_hash) {
                sw_stats.font_params_hash = params.font_params_hash;
                create_fonts(nullptr, params, sw_stats.font_small, sw_stats.font_text, sw_stats.font_secondary);
                ImGui_ImplDX11_InvalidateDeviceObjects();
                ImGui_ImplDX11_CreateDeviceObjects();
            }

            QueryPerformanceCounter(&q1);
            io.DeltaTime = std::max(0.0001f, (float)((double)(q1.QuadPart - q0.QuadPart) / qf.QuadPart));
            q0 = q1;
            io.DisplaySize = ImVec2((float)w, (float)h);
            ImGui_ImplDX11_NewFrame();
            ImGui::NewFrame();
            overlay_new_frame(params);
            position_layer(sw_stats, params, window_size);
            render_imgui(sw_stats, params, window_size, false);
            overlay_end_frame();
            ImGui::Render();
        }

        // Shrink the overlay window to the area the HUD actually covers. A
        // transparent window over the whole screen made Windows blend the full
        // screen for every frame, which stalled the overlay for seconds over
        // games scaled by Lossless Scaling.
        {
            ImDrawData* dd = ImGui::GetDrawData();
            float mx = 0, my = 0;
            for (int i = 0; dd && i < dd->CmdListsCount; i++)
                for (const ImDrawVert& v : dd->CmdLists[i]->VtxBuffer) {
                    if (v.pos.x > mx) mx = v.pos.x;
                    if (v.pos.y > my) my = v.pos.y;
                }
            if (mx > 0 && my > 0) {
                int nw = std::min(w, ((int)mx + 16 + 63) / 64 * 64);
                int nh = std::min(h, ((int)my + 16 + 63) / 64 * 64);
                if (nw != ow || nh != oh) {
                    ow = nw; oh = nh;
                    gfx.resize(ow, oh);
                    SetWindowPos(gfx.hwnd, nullptr, cur.left, cur.top, ow, oh, SWP_NOACTIVATE | SWP_NOZORDER);
                }
            }
        }

        if (!gfx.rtv) gfx.resize(ow, oh);
        if (!gfx.rtv) { Sleep(50); continue; }
        const float clear[4] = { 0, 0, 0, 0 };
        gfx.ctx->OMSetRenderTargets(1, &gfx.rtv, nullptr);
        gfx.ctx->ClearRenderTargetView(gfx.rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        gfx.present();

        {
            DEVMODEW dm = { };
            dm.dmSize = sizeof(dm);
            static DWORD hz = 0;
            static ULONGLONG hz_checked = 0;
            if (!hz || now - hz_checked > 5000) {
                hz_checked = now;
                MONITORINFOEXW mi = { };
                mi.cbSize = sizeof(mi);
                hz = 60;
                if (GetMonitorInfoW(MonitorFromWindow(gfx.hwnd, MONITOR_DEFAULTTOPRIMARY), &mi) &&
                    EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
                    hz = dm.dmDisplayFrequency;
                if (hz > 360) hz = 360;
            }
            LARGE_INTEGER t;
            QueryPerformanceCounter(&t);
            // Drawn on the GPU ("Smooth with Lossless Scaling" off) while
            // Lossless Scaling scales, the overlay stalls behind the busy GPU:
            // fewer frames there mean fewer stalls. Drawn on the CPU it keeps
            // the full refresh rate.
            DWORD rate = (ls_wnd && !gfx.cpu) ? std::min<DWORD>(hz, 30) : hz;
            next_frame.QuadPart += qf.QuadPart / rate;
            if (next_frame.QuadPart < t.QuadPart) next_frame = t;   // fell behind: don't catch up
            LONGLONG wait_100ns = (next_frame.QuadPart - t.QuadPart) * 10000000 / qf.QuadPart;
            if (wait_100ns > 0) {
                LARGE_INTEGER due;
                due.QuadPart = -wait_100ns;
                if (frame_timer && SetWaitableTimer(frame_timer, &due, 0, nullptr, nullptr, FALSE))
                    WaitForSingleObject(frame_timer, 100);
                else
                    Sleep((DWORD)(wait_100ns / 10000));
            }
        }
        (void)last_tick;
    }

    if (frame_timer) CloseHandle(frame_timer);
    if (gfx.dev) ImGui_ImplDX11_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    gfx.shutdown();
    lt_etw::stop();
    stop_notifier(notifier);
    stop_hw_updater();
}

// ===========================================================================
// Crash safety: log where it crashed, and don't start at the same level again
// ===========================================================================
static wchar_t g_crash_log_path[MAX_PATH * 2];
static wchar_t g_crash_dump_path[MAX_PATH * 2];
static DWORD g_main_tid = 0;

// MiniDumpWriteDump from dbghelp.dll, loaded at start (not while crashing).
typedef BOOL (WINAPI *MiniDumpWriteDump_t)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                           PMINIDUMP_EXCEPTION_INFORMATION,
                                           PMINIDUMP_USER_STREAM_INFORMATION,
                                           PMINIDUMP_CALLBACK_INFORMATION);
static MiniDumpWriteDump_t g_write_dump = nullptr;

// A stack overflow leaves the crashed thread almost no stack, not even
// enough to write the log. Reserve some for the crash handler on every
// thread of ours, and do the real work on a fresh thread (crash_report).
void lt_reserve_crash_stack()
{
    ULONG sz = 64 * 1024;
    SetThreadStackGuarantee(&sz);
}

struct crash_info {
    EXCEPTION_POINTERS* ep;
    DWORD tid;
};

static void crash_write(HANDLE f, const char* fmt, ...)
{
    char line[1024];
    va_list ap; va_start(ap, fmt);
    int n = _vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(line);
    DWORD w;
    WriteFile(f, line, (DWORD)n, &w, nullptr);
}

static void crash_write_addr(HANDLE f, const char* prefix, DWORD64 addr)
{
    HMODULE mod = nullptr;
    wchar_t modname[MAX_PATH] = L"?";
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(ULONG_PTR)addr, &mod);
    if (mod) GetModuleFileNameW(mod, modname, MAX_PATH);
    const wchar_t* base = wcsrchr(modname, L'\\');
    crash_write(f, "%s%ls+0x%llX\r\n", prefix, base ? base + 1 : modname,
                (unsigned long long)(addr - (DWORD64)(ULONG_PTR)mod));
}

// Runs on its own thread with a fresh stack while the crashed thread waits.
static DWORD WINAPI crash_report(LPVOID param)
{
    crash_info* ci = (crash_info*)param;
    EXCEPTION_RECORD* er = ci->ep->ExceptionRecord;
    const char* thread = ci->tid == g_main_tid ? "main" : ci->tid == g_overlay_tid ? "overlay" : "other";

    HANDLE f = CreateFileW(g_crash_log_path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        HMODULE mod = nullptr;
        wchar_t modname[MAX_PATH] = L"?";
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)er->ExceptionAddress, &mod);
        if (mod) GetModuleFileNameW(mod, modname, MAX_PATH);
        SYSTEMTIME st; GetLocalTime(&st);
        crash_write(f, "%04d-%02d-%02d %02d:%02d:%02d CRASH code 0x%08lX at %ls+0x%llX (level %d, %s thread %lu)\r\n",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                    (unsigned long)er->ExceptionCode, modname,
                    (unsigned long long)((char*)er->ExceptionAddress - (char*)mod),
                    g_level.load(), thread, (unsigned long)ci->tid);
#if defined(__x86_64__) || defined(_M_X64)
        // Call stack of the crashed thread. A stack overflow shows the
        // functions that keep calling each other.
        CONTEXT ctx = *ci->ep->ContextRecord;
        for (int i = 0; i < 64 && ctx.Rip; i++) {
            char prefix[16];
            _snprintf(prefix, sizeof(prefix), "  #%02d ", i);
            crash_write_addr(f, prefix, ctx.Rip);
            DWORD64 image = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &image, nullptr);
            if (fn) {
                PVOID handler_data = nullptr;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx.Rip, fn, &ctx, &handler_data, &frame, nullptr);
            } else {
                // Leaf function: the return address is on top of the stack.
                ctx.Rip = *(DWORD64*)ctx.Rsp;
                ctx.Rsp += 8;
            }
        }
#endif
        CloseHandle(f);
    }

    if (g_write_dump) {
        HANDLE d = CreateFileW(g_crash_dump_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (d != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei = { ci->tid, ci->ep, FALSE };
            g_write_dump(GetCurrentProcess(), GetCurrentProcessId(), d,
                         (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
                         &mei, nullptr, nullptr);
            CloseHandle(d);
        }
    }

    DWORD lvl = (DWORD)g_level.load();
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_KEY, L"CrashedAtLevel", REG_DWORD, &lvl, sizeof(lvl));
    return 0;
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
{
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    crash_info ci = { ep, GetCurrentThreadId() };
    HANDLE t = CreateThread(nullptr, 256 * 1024, crash_report, &ci, 0, nullptr);
    if (t) {
        WaitForSingleObject(t, 15000);
        CloseHandle(t);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// ===========================================================================
// Tray icon, menu and settings window (main thread)
// ===========================================================================
static void tray_tip(NOTIFYICONDATAW& nid)
{
    if (g_level.load() == 0)
        swprintf(nid.szTip, 128, L"%ls – Off", APP_NAME);
    else
        swprintf(nid.szTip, 128, L"%ls – %ls", APP_NAME, kLevelNames[g_level.load()]);
}

static void tray_add()
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = g_msgwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    tray_tip(nid);
    Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

static void tray_update()
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = g_msgwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_TIP;
    tray_tip(nid);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void tray_balloon(const wchar_t* title, const wchar_t* text)
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = g_msgwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void tray_remove()
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = g_msgwnd;
    nid.uID = ID_TRAY;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void ui_sync()
{
    if (!g_ui) return;
    for (int i = 0; i < 5; i++)
        SendDlgItemMessageW(g_ui, IDC_RADIO0 + i, BM_SETCHECK, i == g_level.load() ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int i = 0; i < 2; i++)
        SendDlgItemMessageW(g_ui, IDC_MODE_GAMES + i, BM_SETCHECK, i == g_mode.load() ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int i = 0; i < 2; i++)
        SendDlgItemMessageW(g_ui, IDC_SCALE_SCREEN + i, BM_SETCHECK, i == g_scale.load() ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_ui, IDC_AUTOSTART, BM_SETCHECK, autostart_enabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_ui, IDC_ONE_PCT, BM_SETCHECK, g_one_pct.load() ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_ui, IDC_SMOOTH_LS, BM_SETCHECK, g_smooth_ls.load() ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void apply_level(int level)
{
    if (level < 0 || level > 4) return;
    g_level = level;
    set_reg_dword(L"Level", level);
    write_mangohud_config();
    tray_update();
    ui_sync();
    log_line(L"level %d", level);
}

static void apply_one_pct(bool on)
{
    g_one_pct = on;
    set_reg_dword(L"OnePercentLow", on ? 1 : 0);
    write_mangohud_config();
    ui_sync();
    log_line(L"1%% low %ls", on ? L"on" : L"off");
}

static void apply_smooth_ls(bool on)
{
    g_smooth_ls = on;
    set_reg_dword(L"SmoothLosslessScaling", on ? 1 : 0);
    ui_sync();
    log_line(L"smooth with Lossless Scaling %ls", on ? L"on" : L"off");
}

// The name of a key as written in the app: "M", "F9", "Space", "Num 5"...
// Always English, never in capitals, whatever language Windows uses.
static std::wstring key_name(BYTE vk)
{
    wchar_t b[32];
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { b[0] = vk; b[1] = 0; return b; }
    if (vk >= VK_F1 && vk <= VK_F24) { swprintf(b, 32, L"F%d", vk - VK_F1 + 1); return b; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { swprintf(b, 32, L"Num %d", vk - VK_NUMPAD0); return b; }
    switch (vk) {
    case VK_SPACE: return L"Space";      case VK_RETURN: return L"Enter";
    case VK_TAB: return L"Tab";          case VK_ESCAPE: return L"Esc";
    case VK_BACK: return L"Backspace";   case VK_INSERT: return L"Insert";
    case VK_DELETE: return L"Delete";    case VK_HOME: return L"Home";
    case VK_END: return L"End";          case VK_PRIOR: return L"PageUp";
    case VK_NEXT: return L"PageDown";    case VK_LEFT: return L"Left";
    case VK_RIGHT: return L"Right";      case VK_UP: return L"Up";
    case VK_DOWN: return L"Down";        case VK_PAUSE: return L"Pause";
    case VK_SNAPSHOT: return L"PrintScreen"; case VK_SCROLL: return L"ScrollLock";
    case VK_MULTIPLY: return L"Num *";   case VK_ADD: return L"Num +";
    case VK_SUBTRACT: return L"Num -";   case VK_DIVIDE: return L"Num /";
    case VK_DECIMAL: return L"Num .";
    }
    // Punctuation keys: the character printed on the key.
    UINT ch = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0x7fffffff;
    if (ch > ' ') { b[0] = (wchar_t)towlower((wint_t)ch); b[1] = 0; return b; }
    swprintf(b, 32, L"Key %u", vk);
    return b;
}

// "Ctrl+Alt+O" for a shortcut (LOBYTE: virtual key, HIBYTE: HOTKEYF_* modifiers).
static std::wstring hotkey_text(WORD hk)
{
    if (!hk) return L"None";
    std::wstring t;
    BYTE mods = HIBYTE(hk);
    if (mods & HOTKEYF_CONTROL) t += L"Ctrl+";
    if (mods & HOTKEYF_ALT) t += L"Alt+";
    if (mods & HOTKEYF_SHIFT) t += L"Shift+";
    return t + key_name(LOBYTE(hk));
}

static bool register_reset_key(WORD hk)
{
    UnregisterHotKey(g_msgwnd, HOTKEY_RESET);
    if (!hk) return true;
    BYTE m = HIBYTE(hk);
    UINT mods = MOD_NOREPEAT | ((m & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
                ((m & HOTKEYF_ALT) ? MOD_ALT : 0) | ((m & HOTKEYF_SHIFT) ? MOD_SHIFT : 0);
    return RegisterHotKey(g_msgwnd, HOTKEY_RESET, mods, LOBYTE(hk)) != 0;
}

// Start the 1% low over. The overlay thread does it and shows "Reset".
static void reset_one_pct()
{
    g_reset_req = true;
    log_line(L"1%% low reset");
}

static void set_reset_key(WORD hk)
{
    if (hk == g_reset_key) return;
    if (!register_reset_key(hk)) {
        register_reset_key(g_reset_key);   // keep the old one
        if (g_ui) SetDlgItemTextW(g_ui, IDC_RESET_KEY, hotkey_text(g_reset_key).c_str());
        MessageBoxW(g_ui, (hotkey_text(hk) + L" is already used by another program. Choose another shortcut.").c_str(),
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    g_reset_key = hk;
    set_reg_dword(L"ResetHotkey", hk);
    if (g_ui) SetDlgItemTextW(g_ui, IDC_RESET_KEY, hotkey_text(hk).c_str());
    log_line(L"reset shortcut %ls", hotkey_text(hk).c_str());
}

static void apply_mode(int mode)
{
    if (mode != MODE_GAMES && mode != MODE_ALWAYS) return;
    g_mode = mode;
    set_reg_dword(L"Mode", mode);
    ui_sync();
    log_line(L"mode %d", mode);
}

static void apply_scale(int scale)
{
    if (scale != SCALE_SCREEN && scale != SCALE_LINUX) return;
    g_scale = scale;
    set_reg_dword(L"Scale", scale);
    write_mangohud_config();
    ui_sync();
    log_line(L"scale %d", scale);
}

static void show_menu()
{
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < 5; i++)
        AppendMenuW(m, MF_STRING, IDM_LEVEL0 + i, kLevelNames[i]);
    CheckMenuRadioItem(m, IDM_LEVEL0, IDM_LEVEL4, IDM_LEVEL0 + g_level.load(), MF_BYCOMMAND);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_one_pct.load() ? MF_CHECKED : 0), IDM_ONE_PCT, kOnePctName);
    std::wstring reset_item = L"Reset 1% low";
    if (g_reset_key) reset_item += L"\t" + hotkey_text(g_reset_key);
    AppendMenuW(m, MF_STRING, IDM_RESET_PCT, reset_item.c_str());
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < 2; i++)
        AppendMenuW(m, MF_STRING, IDM_MODE_GAMES + i, kModeNames[i]);
    CheckMenuRadioItem(m, IDM_MODE_GAMES, IDM_MODE_ALWAYS, IDM_MODE_GAMES + g_mode.load(), MF_BYCOMMAND);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (int i : { SCALE_LINUX, SCALE_SCREEN })   // the default first
        AppendMenuW(m, MF_STRING, IDM_SCALE_SCREEN + i, kScaleNames[i]);
    UINT scale_id = IDM_SCALE_SCREEN + g_scale.load();
    CheckMenuRadioItem(m, scale_id, scale_id, scale_id, MF_BYCOMMAND);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_smooth_ls.load() ? MF_CHECKED : 0), IDM_SMOOTH_LS, kSmoothLsName);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (autostart_enabled() ? MF_CHECKED : 0), IDM_AUTOSTART, L"Start with Windows");
    AppendMenuW(m, MF_STRING, IDM_BYPASS, L"Bypass…");
    AppendMenuW(m, MF_STRING, IDM_OPEN, L"Open…");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit");
    SetMenuDefaultItem(m, IDM_OPEN, FALSE);

    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(g_msgwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_msgwnd, nullptr);
    PostMessageW(g_msgwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

// The shortcut button: click it ("Press keys..."), then press the new key or
// keys. While it waits, every key press goes to it, wherever the keyboard
// focus is, and the shortcut does nothing (no reset). Esc cancels,
// Backspace removes the shortcut, clicking elsewhere cancels.
static WNDPROC g_key_btn_proc;
static bool g_key_rec = false;
static HHOOK g_key_hook;

static bool is_modifier(DWORD vk)
{
    switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN:
        return true;
    }
    return false;
}

static LRESULT CALLBACK key_rec_hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && g_key_rec) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (!is_modifier(k->vkCode)) {
            if (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) {
                BYTE mods = (GetAsyncKeyState(VK_CONTROL) < 0 ? HOTKEYF_CONTROL : 0) |
                            (GetAsyncKeyState(VK_MENU) < 0 ? HOTKEYF_ALT : 0) |
                            (GetAsyncKeyState(VK_SHIFT) < 0 ? HOTKEYF_SHIFT : 0);
                PostMessageW(g_msgwnd, WM_APP_KEYREC, k->vkCode, mods);
            }
            return 1;   // the key is for the shortcut button only
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

static void key_rec_start(HWND btn)
{
    g_key_rec = true;
    UnregisterHotKey(g_msgwnd, HOTKEY_RESET);
    if (!g_key_hook) g_key_hook = SetWindowsHookExW(WH_KEYBOARD_LL, key_rec_hook, g_inst, 0);
    SetWindowTextW(btn, L"Press keys…");
    log_line(L"waiting for the reset shortcut (hook %ls)", g_key_hook ? L"ok" : L"failed");
}

// apply: use hk; otherwise keep the old shortcut.
static void key_rec_stop(bool apply, WORD hk)
{
    if (!g_key_rec) return;
    g_key_rec = false;
    if (g_key_hook) { UnhookWindowsHookEx(g_key_hook); g_key_hook = nullptr; }
    if (apply && hk != g_reset_key)
        set_reset_key(hk);            // registers the new one, or keeps the old
    else
        register_reset_key(g_reset_key);
    if (g_ui) SetDlgItemTextW(g_ui, IDC_RESET_KEY, hotkey_text(g_reset_key).c_str());
}

// A key pressed while the button waits (from key_rec_hook).
static void key_rec_key(BYTE vk, BYTE mods)
{
    if (!g_key_rec) return;
    if (vk == VK_ESCAPE && !mods) key_rec_stop(false, 0);
    else if (vk == VK_BACK && !mods) key_rec_stop(true, 0);
    else key_rec_stop(true, MAKEWORD(vk, mods));
}

static LRESULT CALLBACK key_btn_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_key_rec && msg == WM_KILLFOCUS)
        key_rec_stop(false, 0);   // clicked elsewhere
    return CallWindowProcW(g_key_btn_proc, w, msg, wp, lp);
}

static UINT window_dpi(HWND w)
{
    typedef UINT (WINAPI *GetDpiForWindow_t)(HWND);
    static auto fn = (GetDpiForWindow_t)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    return fn ? fn(w) : 96;
}

static void ui_create_controls(HWND w)
{
    int dpi = (int)window_dpi(w);
    if (g_font) DeleteObject(g_font);
    if (g_font_bold) DeleteObject(g_font_bold);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ncm.lfMessageFont.lfHeight = -MulDiv(10, dpi, 72);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    ncm.lfMessageFont.lfWeight = FW_SEMIBOLD;
    g_font_bold = CreateFontIndirectW(&ncm.lfMessageFont);

    auto S = [&](int v) { return MulDiv(v, dpi, 96); };
    int x = S(20), y = S(16), cw = S(290), rh = S(26);
    auto ctl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int cx, int cy, int cww, int chh, int id, HFONT f) {
        HWND c = CreateWindowW(cls, text, WS_CHILD | WS_VISIBLE | style, cx, cy, cww, chh, w,
                               (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    };

    ctl(L"STATIC", L"Performance overlay level", 0, x, y, cw, rh, IDC_TITLE, g_font_bold);
    y += rh + S(2);
    for (int i = 0; i < 5; i++) {
        ctl(L"BUTTON", kLevelNames[i], WS_TABSTOP | BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP : 0),
            x + S(8), y, cw, rh, IDC_RADIO0 + i, g_font);
        y += rh;
    }
    y += S(6);
    ctl(L"BUTTON", kOnePctName, WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX, x + S(8), y, cw, rh, IDC_ONE_PCT, g_font);
    y += rh + S(4);
    {
        // "Reset 1% low: [Ctrl + Alt + M] [Reset]"
        int lw = S(88), bw = S(64), kx = x + S(8) + lw, kw = cw - S(8) - lw - bw - S(6);
        ctl(L"STATIC", L"Reset 1% low:", SS_CENTERIMAGE, x + S(8), y, lw, S(24), IDC_RESET_LABEL, g_font);
        ctl(L"BUTTON", hotkey_text(g_reset_key).c_str(), WS_TABSTOP | BS_PUSHBUTTON,
            kx, y, kw, S(24), IDC_RESET_KEY, g_font);
        HWND hk = GetDlgItem(w, IDC_RESET_KEY);
        g_key_btn_proc = (WNDPROC)SetWindowLongPtrW(hk, GWLP_WNDPROC, (LONG_PTR)key_btn_proc);
        ctl(L"BUTTON", L"Reset", WS_TABSTOP | BS_PUSHBUTTON, kx + kw + S(6), y, bw, S(24), IDC_RESET_PCT, g_font);
        y += S(24);
    }
    y += S(12);
    ctl(L"STATIC", L"Where to show it", WS_GROUP, x, y, cw, rh, IDC_TITLE2, g_font_bold);
    y += rh + S(2);
    for (int i = 0; i < 2; i++) {
        ctl(L"BUTTON", kModeNames[i], WS_TABSTOP | BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP : 0),
            x + S(8), y, cw, rh, IDC_MODE_GAMES + i, g_font);
        y += rh;
    }
    y += S(12);
    ctl(L"STATIC", L"Overlay size", WS_GROUP, x, y, cw, rh, IDC_TITLE3, g_font_bold);
    y += rh + S(2);
    for (int i : { SCALE_LINUX, SCALE_SCREEN }) {   // the default first
        ctl(L"BUTTON", kScaleNames[i], WS_TABSTOP | BS_AUTORADIOBUTTON | (i == SCALE_LINUX ? WS_GROUP : 0),
            x + S(8), y, cw, rh, IDC_SCALE_SCREEN + i, g_font);
        y += rh;
    }
    y += S(12);
    ctl(L"BUTTON", kSmoothLsName, WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX, x, y, cw, rh, IDC_SMOOTH_LS, g_font);
    y += rh;
    ctl(L"BUTTON", L"Start with Windows", WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX, x, y, cw, rh, IDC_AUTOSTART, g_font);
    y += rh + S(16);
    ctl(L"BUTTON", L"Bypass…", WS_TABSTOP | BS_PUSHBUTTON, x, y, S(100), S(30), IDC_BYPASS, g_font);
    ctl(L"BUTTON", L"Exit", WS_TABSTOP | BS_PUSHBUTTON, x + cw - S(100), y, S(100), S(30), IDC_EXIT, g_font);
    y += S(30) + S(16);

    RECT rc = { 0, 0, x * 2 + cw, y };
    AdjustWindowRectEx(&rc, GetWindowLongW(w, GWL_STYLE), FALSE, GetWindowLongW(w, GWL_EXSTYLE));
    SetWindowPos(w, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER);
}

static void do_exit();
static void open_bypass();

static LRESULT CALLBACK ui_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        ui_create_controls(w);
        return 0;
    case WM_DPICHANGED: {
        for (HWND c = GetWindow(w, GW_CHILD); c; ) { HWND n = GetWindow(c, GW_HWNDNEXT); DestroyWindow(c); c = n; }
        RECT* r = (RECT*)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        ui_create_controls(w);
        ui_sync();
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= IDC_RADIO0 && id <= IDC_RADIO4 && HIWORD(wp) == BN_CLICKED) apply_level(id - IDC_RADIO0);
        else if ((id == IDC_MODE_GAMES || id == IDC_MODE_ALWAYS) && HIWORD(wp) == BN_CLICKED) apply_mode(id - IDC_MODE_GAMES);
        else if ((id == IDC_SCALE_SCREEN || id == IDC_SCALE_LINUX) && HIWORD(wp) == BN_CLICKED) apply_scale(id - IDC_SCALE_SCREEN);
        else if (id == IDC_AUTOSTART) { set_autostart(SendDlgItemMessageW(w, IDC_AUTOSTART, BM_GETCHECK, 0, 0) == BST_CHECKED); ui_sync(); }
        else if (id == IDC_ONE_PCT) apply_one_pct(SendDlgItemMessageW(w, IDC_ONE_PCT, BM_GETCHECK, 0, 0) == BST_CHECKED);
        else if (id == IDC_RESET_PCT) reset_one_pct();
        else if (id == IDC_RESET_KEY && HIWORD(wp) == BN_CLICKED && !g_key_rec) key_rec_start((HWND)lp);
        else if (id == IDC_SMOOTH_LS) apply_smooth_ls(SendDlgItemMessageW(w, IDC_SMOOTH_LS, BM_GETCHECK, 0, 0) == BST_CHECKED);
        else if (id == IDC_BYPASS) open_bypass();
        else if (id == IDC_EXIT) do_exit();
        else if (id == IDCANCEL) DestroyWindow(w);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);   // closing the window keeps the app running in the tray
        return 0;
    case WM_DESTROY:
        key_rec_stop(false, 0);   // window closed while waiting for keys
        g_ui = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void open_ui()
{
    if (g_ui) {
        ShowWindow(g_ui, SW_SHOWNORMAL);
        SetForegroundWindow(g_ui);
        return;
    }
    g_ui = CreateWindowExW(0, UI_CLASS, APP_NAME, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, 380, 480, nullptr, nullptr, g_inst, nullptr);
    if (!g_ui) return;
    RECT wr, wa;
    GetWindowRect(g_ui, &wr);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(g_ui, nullptr, wa.left + ((wa.right - wa.left) - (wr.right - wr.left)) / 2,
                 wa.top + ((wa.bottom - wa.top) - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ui_sync();
    ShowWindow(g_ui, SW_SHOWNORMAL);
    SetForegroundWindow(g_ui);
}

// ---------------------------------------------------------------------------
// Bypass window: list of programs without overlay, "Add…" and "Delete".
// ---------------------------------------------------------------------------
static void bp_fill(HWND w, const std::wstring& select = std::wstring())
{
    HWND lb = GetDlgItem(w, IDC_BP_LIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    std::vector<std::wstring> list;
    {
        std::lock_guard<std::mutex> lk(g_bypass_mtx);
        list = g_bypass;
    }
    for (auto& n : list) {
        LRESULT i = SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)n.c_str());
        if (!select.empty() && _wcsicmp(n.c_str(), select.c_str()) == 0)
            SendMessageW(lb, LB_SETCURSEL, (WPARAM)i, 0);
    }
    EnableWindow(GetDlgItem(w, IDC_BP_DELETE), SendMessageW(lb, LB_GETCURSEL, 0, 0) != LB_ERR);
}

static void bp_add(HWND w)
{
    std::vector<wchar_t> buf(32768, 0);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = w;
    ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.lpstrTitle = L"Add a program to the bypass list";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER |
                OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    // One file: buf = full path. Several: buf = folder \0 name \0 name \0 \0.
    std::vector<std::wstring> names;   // full paths
    const wchar_t* first = buf.data();
    const wchar_t* next = first + wcslen(first) + 1;
    if (!*next) {
        names.push_back(first);
    } else {
        std::wstring dir = first;
        if (!dir.empty() && dir.back() != L'\\') dir += L'\\';
        for (; *next; next += wcslen(next) + 1) names.push_back(dir + next);
    }

    std::wstring last;
    {
        std::lock_guard<std::mutex> lk(g_bypass_mtx);
        for (auto& n : names) {
            if (n.empty()) continue;
            last = n;
            bool dup = false;
            for (auto& e : g_bypass)
                if (_wcsicmp(e.c_str(), n.c_str()) == 0) { dup = true; break; }
            if (!dup) g_bypass.push_back(n);
        }
        std::sort(g_bypass.begin(), g_bypass.end(), [](const std::wstring& a, const std::wstring& b) {
            return _wcsicmp(a.c_str(), b.c_str()) < 0;
        });
    }
    save_bypass();
    for (auto& n : names) log_line(L"bypass add %ls", n.c_str());
    bp_fill(w, last);
}

static void bp_delete(HWND w)
{
    HWND lb = GetDlgItem(w, IDC_BP_LIST);
    LRESULT i = SendMessageW(lb, LB_GETCURSEL, 0, 0);
    if (i == LB_ERR) return;
    LRESULT len = SendMessageW(lb, LB_GETTEXTLEN, (WPARAM)i, 0);
    if (len == LB_ERR) return;
    std::wstring name((size_t)len + 1, 0);
    SendMessageW(lb, LB_GETTEXT, (WPARAM)i, (LPARAM)&name[0]);
    name.resize(wcslen(name.c_str()));
    {
        std::lock_guard<std::mutex> lk(g_bypass_mtx);
        g_bypass.erase(std::remove_if(g_bypass.begin(), g_bypass.end(), [&](const std::wstring& e) {
            return _wcsicmp(e.c_str(), name.c_str()) == 0;
        }), g_bypass.end());
    }
    save_bypass();
    log_line(L"bypass delete %ls", name.c_str());
    bp_fill(w);
    // Keep a row selected so several entries can be deleted in a row.
    LRESULT n = SendMessageW(lb, LB_GETCOUNT, 0, 0);
    if (n > 0) {
        SendMessageW(lb, LB_SETCURSEL, (WPARAM)std::min<LRESULT>(i, n - 1), 0);
        EnableWindow(GetDlgItem(w, IDC_BP_DELETE), TRUE);
    }
}

static void bp_create_controls(HWND w)
{
    int dpi = (int)window_dpi(w);
    if (g_bp_font) DeleteObject(g_bp_font);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ncm.lfMessageFont.lfHeight = -MulDiv(10, dpi, 72);
    g_bp_font = CreateFontIndirectW(&ncm.lfMessageFont);

    auto S = [&](int v) { return MulDiv(v, dpi, 96); };
    int x = S(16), y = S(14), cw = S(460), bw = S(90), bh = S(30), lh = S(240);
    auto ctl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, DWORD exstyle,
                   int cx, int cy, int cww, int chh, int id) {
        HWND c = CreateWindowExW(exstyle, cls, text, WS_CHILD | WS_VISIBLE | style, cx, cy, cww, chh, w,
                                 (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_bp_font, TRUE);
    };

    ctl(L"STATIC", L"The overlay is never shown for these programs, for programs they start, "
                   L"and for programs in their folder:", 0, 0, x, y, cw, S(40), IDC_BP_TEXT);
    y += S(46);
    ctl(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_WANTKEYBOARDINPUT, WS_EX_CLIENTEDGE,
        x, y, cw, lh, IDC_BP_LIST);
    y += lh + S(12);
    ctl(L"BUTTON", L"Add…", WS_TABSTOP | BS_PUSHBUTTON, 0, x, y, bw, bh, IDC_BP_ADD);
    ctl(L"BUTTON", L"Delete", WS_TABSTOP | BS_PUSHBUTTON, 0, x + bw + S(8), y, bw, bh, IDC_BP_DELETE);
    ctl(L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, 0, x + cw - bw, y, bw, bh, IDC_BP_CLOSE);
    y += bh + S(14);

    RECT rc = { 0, 0, x * 2 + cw, y };
    AdjustWindowRectEx(&rc, GetWindowLongW(w, GWL_STYLE), FALSE, GetWindowLongW(w, GWL_EXSTYLE));
    SetWindowPos(w, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER);
    bp_fill(w);
}

static LRESULT CALLBACK bp_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        bp_create_controls(w);
        return 0;
    case WM_DPICHANGED: {
        for (HWND c = GetWindow(w, GW_CHILD); c; ) { HWND n = GetWindow(c, GW_HWNDNEXT); DestroyWindow(c); c = n; }
        RECT* r = (RECT*)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        bp_create_controls(w);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_VKEYTOITEM:
        // Del key in the list deletes the selected program.
        if (LOWORD(wp) == VK_DELETE) { bp_delete(w); return -2; }
        return -1;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDC_BP_LIST && HIWORD(wp) == LBN_SELCHANGE)
            EnableWindow(GetDlgItem(w, IDC_BP_DELETE),
                         SendDlgItemMessageW(w, IDC_BP_LIST, LB_GETCURSEL, 0, 0) != LB_ERR);
        else if (id == IDC_BP_ADD) bp_add(w);
        else if (id == IDC_BP_DELETE) bp_delete(w);
        else if (id == IDC_BP_CLOSE || id == IDCANCEL) DestroyWindow(w);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        g_bp = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void open_bypass()
{
    if (g_bp) {
        ShowWindow(g_bp, SW_SHOWNORMAL);
        SetForegroundWindow(g_bp);
        return;
    }
    g_bp = CreateWindowExW(0, BP_CLASS, L"Bypass – " APP_NAME, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, 400, 400, nullptr, nullptr, g_inst, nullptr);
    if (!g_bp) return;
    RECT wr, wa;
    GetWindowRect(g_bp, &wr);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(g_bp, nullptr, wa.left + ((wa.right - wa.left) - (wr.right - wr.left)) / 2,
                 wa.top + ((wa.bottom - wa.top) - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(g_bp, SW_SHOWNORMAL);
    SetForegroundWindow(g_bp);
}

static void do_exit()
{
    log_line(L"exit");
    g_quit = true;
    if (g_overlay_tid) PostThreadMessageW(g_overlay_tid, WM_QUIT, 0, 0);
    if (g_overlay_thread.joinable()) g_overlay_thread.join();
    tray_remove();
    if (g_bp) DestroyWindow(g_bp);
    if (g_ui) DestroyWindow(g_ui);
    DestroyWindow(g_msgwnd);
}

static LRESULT CALLBACK main_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_taskbar_created && msg == g_taskbar_created) {
        tray_add();
        return 0;
    }
    switch (msg) {
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            open_ui();
            break;
        case WM_CONTEXTMENU:   // NOTIFYICON_VERSION_4 sends this once per right-click
            show_menu();
            break;
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= IDM_LEVEL0 && id <= IDM_LEVEL4) apply_level(id - IDM_LEVEL0);
        else if (id == IDM_MODE_GAMES || id == IDM_MODE_ALWAYS) apply_mode(id - IDM_MODE_GAMES);
        else if (id == IDM_SCALE_SCREEN || id == IDM_SCALE_LINUX) apply_scale(id - IDM_SCALE_SCREEN);
        else if (id == IDM_AUTOSTART) { set_autostart(!autostart_enabled()); ui_sync(); }
        else if (id == IDM_OPEN) open_ui();
        else if (id == IDM_ONE_PCT) apply_one_pct(!g_one_pct.load());
        else if (id == IDM_RESET_PCT) reset_one_pct();
        else if (id == IDM_SMOOTH_LS) apply_smooth_ls(!g_smooth_ls.load());
        else if (id == IDM_BYPASS) open_bypass();
        else if (id == IDM_EXIT) do_exit();
        return 0;
    }
    case WM_APP_ETW:
        if ((lt_etw::start_result)wp != lt_etw::start_result::ok && !g_etw_warned) {
            g_etw_warned = true;
            tray_balloon(APP_NAME,
                L"Frame rate measurement could not be started. The overlay will show 0 FPS.");
        }
        return 0;
    case WM_HOTKEY:
        if (wp == HOTKEY_RESET) reset_one_pct();
        return 0;
    case WM_APP_KEYREC:
        key_rec_key((BYTE)wp, (BYTE)lp);
        return 0;
    case WM_APP_EXIT:
        do_exit();
        return 0;

    case WM_ENDSESSION:
        if (wp) do_exit();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdline, int)
{
    g_inst = inst;
    typedef BOOL (WINAPI *SetCtx_t)(HANDLE);
    if (auto fn = (SetCtx_t)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"))
        fn((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */);

    // Setup asks which optional extras this PC needs (exit code bits):
    //   1 = CPU power is reported by Windows without a driver
    //   2 = CPU is supported by the PawnIO modules (Intel / AMD Zen)
    //   4 = PawnIO is already installed on this PC
    if (cmdline && wcsstr(cmdline, L"--hwcheck")) {
        int code = 0;
        if (cpu_power_supported_without_driver()) code |= 1;
        if (lt_pawnio_cpu_supported()) code |= 2;
        if (lt_pawnio_installed()) code |= 4;
        return code;
    }

    bool quit_request = cmdline && wcsstr(cmdline, L"--quit");

    // UIAccess: LTMangoHudWindows.exe asks Windows for the band above all normal windows (as the on-screen keyboard),
    // so the overlay shows above games in full screen too. Windows grants it only to a signed program in Program
    // Files started through the shell - not by Task Scheduler. The task and the Start menu run LTMangoHudStart.exe
    // (the same program without uiAccess), which starts LTMangoHudWindows.exe through the shell; if Windows refuses,
    // it runs the overlay itself (below full screen games, as before).
    {
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        wchar_t* name = wcsrchr(self, L'\\');
        if (!quit_request && name && _wcsicmp(name + 1, L"LTMangoHudStart.exe") == 0) {
            std::wstring main_exe = std::wstring(self, name + 1) + L"LTMangoHudWindows.exe";
            SHELLEXECUTEINFOW sei = { sizeof(sei) };
            sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            sei.lpFile = main_exe.c_str();
            sei.lpParameters = cmdline;
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei)) return 0;
        }
    }

    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\LTMangoHudWindows");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(WND_CLASS, nullptr);
        if (other) {
            if (quit_request) {
                DWORD pid = 0;
                GetWindowThreadProcessId(other, &pid);
                HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
                PostMessageW(other, WM_APP_EXIT, 0, 0);
                if (h) { WaitForSingleObject(h, 5000); CloseHandle(h); }
            } else {
                PostMessageW(other, WM_COMMAND, IDM_OPEN, 0);
            }
        }
        return 0;
    }
    if (quit_request) return 0;

    g_cfg_dir = known_folder(FOLDERID_RoamingAppData) + L"\\MangoHud";
    CreateDirectoryW(g_cfg_dir.c_str(), nullptr);
    g_level = (int)std::min<DWORD>(reg_dword(L"Level", 2), 4);
    wcsncpy_s(g_crash_log_path, (g_cfg_dir + L"\\app.log").c_str(), _TRUNCATE);
    wcsncpy_s(g_crash_dump_path, (g_cfg_dir + L"\\crash.dmp").c_str(), _TRUNCATE);
    if (HMODULE dbg = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        g_write_dump = (MiniDumpWriteDump_t)(void*)GetProcAddress(dbg, "MiniDumpWriteDump");
    g_main_tid = GetCurrentThreadId();
    lt_reserve_crash_stack();
    SetUnhandledExceptionFilter(crash_filter);
    // If the last run crashed at this level, start at a safe level instead so
    // the app stays usable.
    DWORD crashed = reg_dword(L"CrashedAtLevel", 0xFFFF);
    bool crash_fallback = false;
    if (crashed != 0xFFFF) {
        HKEY k;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegDeleteValueW(k, L"CrashedAtLevel");
            RegCloseKey(k);
        }
        if ((int)crashed == g_level.load() && g_level.load() != 0) {
            g_level = g_level.load() == 2 ? 1 : 2;
            set_reg_dword(L"Level", g_level.load());
            crash_fallback = true;
        }
    }
    g_mode = reg_dword(L"Mode", MODE_GAMES) == MODE_ALWAYS ? MODE_ALWAYS : MODE_GAMES;
    g_scale = reg_dword(L"Scale", SCALE_LINUX) == SCALE_SCREEN ? SCALE_SCREEN : SCALE_LINUX;
    g_one_pct = reg_dword(L"OnePercentLow", 0) != 0;
    g_reset_key = (WORD)reg_dword(L"ResetHotkey", kResetKeyDefault);
    g_smooth_ls = reg_dword(L"SmoothLosslessScaling", 1) != 0;
    load_bypass();
    write_mangohud_config();
    log_line(L"start (level %d, mode %d, %d bypassed)", g_level.load(), g_mode.load(), (int)g_bypass.size());
    {
        DWORD ui = 0, len = 0;
        HANDLE tok = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
            GetTokenInformation(tok, TokenUIAccess, &ui, sizeof(ui), &len);
            CloseHandle(tok);
        }
        log_line(ui ? L"uiAccess: the overlay shows above full screen games"
                    : L"no uiAccess: the overlay stays below games in exclusive full screen");
    }
    lt_log_hook = nvml_log_hook;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    HICON big = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    HICON small = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.lpszClassName = WND_CLASS;
    wc.hIcon = big;
    RegisterClassExW(&wc);

    WNDCLASSEXW uc = { sizeof(uc) };
    uc.lpfnWndProc = ui_proc;
    uc.hInstance = inst;
    uc.lpszClassName = UI_CLASS;
    uc.hIcon = big;
    uc.hIconSm = small;
    uc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    uc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    RegisterClassExW(&uc);

    WNDCLASSEXW bc = { sizeof(bc) };
    bc.lpfnWndProc = bp_proc;
    bc.hInstance = inst;
    bc.lpszClassName = BP_CLASS;
    bc.hIcon = big;
    bc.hIconSm = small;
    bc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    bc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    RegisterClassExW(&bc);

    WNDCLASSEXW oc = { sizeof(oc) };
    oc.lpfnWndProc = overlay_proc;
    oc.hInstance = inst;
    oc.lpszClassName = OVL_CLASS;
    RegisterClassExW(&oc);

    g_msgwnd = CreateWindowExW(0, WND_CLASS, APP_NAME, 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    // We run elevated: let Explorer and other instances reach our window.
    ChangeWindowMessageFilterEx(g_msgwnd, g_taskbar_created, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_msgwnd, WM_COMMAND, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_msgwnd, WM_APP_EXIT, MSGFLT_ALLOW, nullptr);
    if (!register_reset_key(g_reset_key))
        log_line(L"reset shortcut %ls is used by another program", hotkey_text(g_reset_key).c_str());
    tray_add();

    if (crash_fallback) {
        wchar_t msg[200];
        swprintf(msg, 200, L"The overlay closed unexpectedly at level %lu last time. Switched to %ls.",
                 (unsigned long)crashed, kLevelNames[g_level.load()]);
        tray_balloon(APP_NAME, msg);
        log_line(L"crash fallback from level %lu", (unsigned long)crashed);
    }

    g_overlay_thread = std::thread([] {
        g_overlay_tid = GetCurrentThreadId();
        lt_reserve_crash_stack();
        overlay_main();
    });

    if (!(cmdline && wcsstr(cmdline, L"--autostart"))) open_ui();

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (g_ui && IsDialogMessageW(g_ui, &m)) continue;
        if (g_bp && IsDialogMessageW(g_bp, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_overlay_thread.joinable()) { g_quit = true; g_overlay_thread.join(); }
    ReleaseMutex(mtx);
    return 0;
}
