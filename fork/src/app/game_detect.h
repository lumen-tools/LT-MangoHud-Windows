#pragma once
// Which program is a game: RTSS's rules, without RTSS and without touching the program (nothing is loaded into it).
//   1. It draws with Direct3D, OpenGL or Vulkan. RTSS sees that from inside the program; here Windows' own frame events
//      tell it (lt_etw). One frame is enough, and from then on it counts until it ends, as in RTSS.
//   2. It is not one of the programs RTSS leaves out (its profile templates with EnableHooking = 0).
//   3. It is no WPF or WinUI program (RTSS: InjectionIgnoreTriggers).
// Two things RTSS has no need for: Windows' own programs are left out (from outside, the pictures of Windows' user
// interface look like any others), and so are the helpers that belong to LT MangoHud and Sidebar.
#include <windows.h>
#include <algorithm>
#include <string>
#include <unordered_map>

namespace game_detect {

// RTSS 7.3.5: every profile template with EnableHooking = 0, unchanged. Lower case, sorted.
static const wchar_t* const kNotGames[] = {
    L"3dviewer.exe", L"7zfm.exe", L"acrord32.exe", L"action.exe", L"action_x64.bin", L"action_x86.bin",
    L"adguard.exe", L"adobe premiere pro.exe", L"agent.exe", L"agilebits.onepassword.desktop.exe", L"aida64.exe",
    L"aisuite3.exe", L"allshareagent.exe", L"amd ryzen master.exe", L"amd storemi.exe", L"amddvr.exe",
    L"amdrsserv.exe", L"amdrssrcext.exe", L"amplibraryagent.exe", L"applemusic.exe", L"artemis.exe",
    L"asuscloselid.exe", L"atitool.exe", L"atitray.exe", L"avastui.exe", L"avira.oe.systray.exe",
    L"avira.systray.exe", L"battle.net.exe", L"bdcam.exe", L"bethesdanetlauncher.exe", L"bfgclient.exe",
    L"blender.exe", L"bluestacks.exe", L"brawlhallaeac.exe", L"brightnesshost.exe", L"bsglauncher.exe",
    L"bsplayer.exe", L"bttray.exe", L"builder3d.exe", L"bvckup2.exe", L"ccc.exe", L"ccleaner.exe", L"charmbar.exe",
    L"chemdoodle.exe", L"chrome.exe", L"cinebench.exe", L"cinema 4d.exe", L"cnext.exe", L"corsairlink.exe",
    L"corsairlink4.exe", L"cpuz.exe", L"crashreportclient.exe", L"d3doverrider.exe", L"dbgview.exe",
    L"desktopok.exe", L"desktopok_64.exe", L"devenv.exe", L"dexplore.exe", L"discord.exe", L"discordptb.exe",
    L"ditto.exe", L"dlss swapper.exe", L"dropbox.exe", L"dthtml.exe", L"dxtory.exe", L"eacrashreporter.exe",
    L"eadesktop.exe", L"ealaunchhelper.exe", L"edlaunch.exe", L"encoderserver.exe", L"encoderserver64.exe",
    L"epicgameslauncher.exe", L"epicwebhelper.exe", L"errorreporter.exe", L"everest.exe", L"everything.exe",
    L"evga_oc_scanner.exe", L"evgaprecision.exe", L"excel.exe", L"fastboot.exe", L"fdm.exe", L"feeddemon.exe",
    L"ffxiv_textools.exe", L"firefox.exe", L"flux.exe", L"fmsiscan.exe", L"fortnitelauncher.exe",
    L"foxit reader.exe", L"fpsmon32.exe", L"fpsmon64.exe", L"fpsmonitor.exe", L"fraps.exe",
    L"galaxyclient helper.exe", L"galaxyclient.exe", L"gamebarftserver.exe", L"gamecenter.exe", L"gameoverlayui.exe",
    L"gamerosd.exe", L"gfexperience.exe", L"gog galaxy notifications renderer.exe", L"googledrivefs.exe",
    L"googletalk.exe", L"googletalkplugin.exe", L"gpu-z.exe", L"gtavlauncher.exe", L"handbrake.exe",
    L"hatintimeeditor.exe", L"hd-agent.exe", L"hd-multiinstancemanager.exe", L"hd-player.exe", L"hola_cr.exe",
    L"huesync.exe", L"hwinfo32.exe", L"hwinfo64.exe", L"hxaccounts.exe", L"hxmail.exe", L"hxoutlook.exe",
    L"icloudservices.exe", L"icq.exe", L"iexplore.exe", L"igcctray.exe", L"infium.exe", L"installmanagerapp.exe",
    L"itunes.exe", L"jdownloader2.exe", L"kmplayer.exe", L"kmplayer64.exe", L"kodi.exe", L"komodo.exe",
    L"launcher.exe", L"lcdhype.exe", L"lcdyt.exe", L"lcore.exe", L"lghub_agent.exe", L"lghub_system_tray.exe",
    L"lightshot.exe", L"lingvo.exe", L"liveupdate.exe", L"logiaipromptbuilder.exe", L"logicapture.exe",
    L"logioptions.exe", L"logioptionsmgr.exe", L"logioptionsplus_agent.exe", L"logitechupdate.exe", L"magent.exe",
    L"maps.exe", L"maxthon.exe", L"mbam.exe", L"megafon modem.exe", L"megasync.exe", L"microsoft.photos.exe",
    L"mmaceprev.exe", L"mmloaddrv.exe", L"moviemaker.exe", L"mpc-be.exe", L"mpc-be64.exe", L"mpc-hc.exe",
    L"mpc-hc64.exe", L"mplayerc.exe", L"mpv.exe", L"mrls_browser.bin", L"msdev.exe", L"msedge.exe",
    L"msiafterburner.exe", L"msnmsgr.exe", L"msosync.exe", L"mspaint.exe", L"music.ui.exe", L"n360.exe",
    L"ngenuity2.exe", L"notepad++.exe", L"notepad.exe", L"nvbackend.exe", L"nvcontainer.exe", L"nvcplui.exe",
    L"nvdvd.exe", L"nvidia geforce experience.exe", L"nvidia overlay.exe", L"nvidia share.exe",
    L"nvidia web helper.exe", L"nvmixer.exe", L"nvspcaps64.exe", L"objectdock.exe", L"obs.exe", L"obs64.exe",
    L"occt.exe", L"onedrive.exe", L"openconsole.exe", L"openglex.exe", L"opera.exe", L"origin.exe",
    L"originthinsetupinternal.exe", L"outlook.exe", L"overwolf.exe", L"ow-obs.exe", L"ow-overlay.exe",
    L"owncloud.exe", L"paintdotnet.exe", L"paintstudio.view.exe", L"palemoon.exe", L"pdisdkhelper.exe",
    L"peopleapp.exe", L"photosapp.exe", L"photoshop.exe", L"pia-client.exe", L"picpick.exe", L"pingplotter.exe",
    L"playclaw5.exe", L"playclawhook32.exe", L"playclawhook64.exe", L"playstv.exe", L"plugin-container.exe",
    L"potplayermini.exe", L"powerdvd.exe", L"powerdvd11.exe", L"powerpnt.exe", L"powertoys.colorpickerui.exe",
    L"powertoys.exe", L"powertoys.fancyzones.exe", L"powertoys.settings.exe", L"presentmon.exe", L"print3d.exe",
    L"profilemanager.exe", L"qip.exe", L"quicktimeplayer.exe", L"radeonsettings.exe", L"radeonsoftware.exe",
    L"raptr.exe", L"redlauncher.exe", L"rgsc.exe", L"rivatuner.exe", L"rivatunerstatisticsserver.exe",
    L"roccat_swarm.exe", L"roccat_swarm_monitor.exe", L"rocketdock.exe", L"rtkngui64.exe", L"rtss.exe",
    L"rtsshooksloader.exe", L"rtsshooksloader64.exe", L"rzsynapse.exe", L"samplebrowser.exe",
    L"samsung link tray agent.exe", L"sandbox.exe", L"sbz.exe", L"scriptedsandbox64.exe", L"setpoint.exe",
    L"setup.exe", L"sidebar.exe", L"skif.exe", L"skype.exe", L"soffice.bin", L"softwareupdate.exe",
    L"sourcetree.exe", L"splashlite.exe", L"splashpro.exe", L"spotify.exe", L"ssexp.exe", L"steam.exe",
    L"steamtarget.exe", L"steamwebhelper.exe", L"streaming_client.exe", L"supernoteuiagent.exe", L"svpmanager.exe",
    L"teamviewer.exe", L"telegram.exe", L"thunderbird.exe", L"totalcmd32.exe", L"totalcmd64.exe", L"touchmote.exe",
    L"trackir5.exe", L"twinmotion-win64-shipping.exe", L"ue4editor.exe", L"ui32.exe", L"unity.exe",
    L"unrealcefsubprocess.exe", L"upc.exe", L"updatechecker.exe", L"uplaywebcore.exe", L"utorrentie.exe",
    L"vegas.exe", L"video.ui.exe", L"virtualbox.exe", L"virtualboxvm.exe", L"virtualdub.exe", L"vlc.exe",
    L"wallpaper32.exe", L"wallpaper64.exe", L"waterfox.exe", L"webwallpaper32.exe", L"whatsapp.exe", L"winamp.exe",
    L"windowscamera.exe", L"windowshdrcalibration.exe", L"windowslivephotoviewer.exe", L"windowsterminal.exe",
    L"windvd.exe", L"winstore.app.exe", L"winword.exe", L"wlmail.exe", L"wlxphotogallery.exe", L"wmplayer.exe",
    L"xbox.exe", L"xboxapp.exe", L"xboxappservices.exe", L"xboxpcapp.exe", L"xfire.exe", L"xfire64.exe",
    L"yahoomessenger.exe", L"zplayer.exe",
};

// Lossless Scaling shows the game's picture a second time; the others are drawn over games by Sidebar.
static const wchar_t* const kOwnHelpers[] = {
    L"losslessscaling.exe", L"ltmangohudwindows.exe", L"winglass.exe", L"livemeter.exe", L"live meter.exe",
    L"live.meter.exe", L"livemeteruiaccess.exe", L"rtssgeneratedframes.exe",
};

// Apps from the Microsoft Store (UWP) have no window of their own on the desktop: Windows shows them in a frame that
// belongs to ApplicationFrameHost.exe. The app's window is the CoreWindow inside it, of another process. (Only a few,
// mostly older games are such apps.) While the app starts or rests the frame is empty: then it is the frame itself.
static HWND content_window(HWND w)
{
    wchar_t cls[64] = {};
    if (!w || !GetClassNameW(w, cls, 64) || wcscmp(cls, L"ApplicationFrameWindow")) return w;
    HWND core = FindWindowExW(w, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
    return core ? core : w;
}

// The program a window belongs to, also inside such a frame.
static DWORD program_of(HWND w)
{
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(content_window(w), &pid);
    return pid;
}

static bool listed(const std::wstring& name)
{
    return std::binary_search(std::begin(kNotGames), std::end(kNotGames), name.c_str(),
                              [](const wchar_t* a, const wchar_t* b) { return wcscmp(a, b) < 0; })
        || std::find(std::begin(kOwnHelpers), std::end(kOwnHelpers), name) != std::end(kOwnHelpers);
}

// C:\Windows and below, lower case (Store apps and games are in Program Files\WindowsApps).
static bool part_of_windows(const std::wstring& path)
{
    static const std::wstring folder = [] {
        wchar_t dir[MAX_PATH] = {};
        GetWindowsDirectoryW(dir, MAX_PATH);
        std::wstring s = dir;
        for (auto& c : s) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        return s + L"\\";
    }();
    return path.compare(0, folder.size(), folder) == 0;
}

// WPF and WinUI 3, told by the class of the window.
static bool desktop_ui(HWND w)
{
    wchar_t cls[128] = {};
    GetClassNameW(w, cls, 128);
    for (auto start : { L"HwndWrapper[", L"WinUIDesktopWin32WindowClass" })
        if (wcsncmp(cls, start, wcslen(start)) == 0) return true;
    return false;
}

// `frames`: 3D frames of the last second; `path` in lower case.
static bool is_game(HWND w, DWORD pid, const std::wstring& name, const std::wstring& path, int frames)
{
    static std::unordered_map<DWORD, std::wstring> drew;    // programs that have drawn, by process id
    if (drew.size() > 1000) drew.clear();
    if (name.empty()) return false;
    if (frames > 0) drew[pid] = name;
    auto it = drew.find(pid);
    if (it == drew.end() || it->second != name) return false;   // another program has the id now
    return !listed(name) && !part_of_windows(path) && !desktop_ui(w);
}

}
