#pragma once
// Which program is a game. LT MangoHud Windows decides this by itself, from what Windows tells about every program,
// without RTSS and without touching the program (no DLL inside it, no handle to it that anti-cheat could refuse).
// The rules follow RTSS's: a program counts when it draws frames, unless it is a known desktop program, or its window
// belongs to an ordinary user interface (RTSS leaves those out too: WPF and WinUI).
#include <windows.h>
#include <algorithm>
#include <string>
#include <unordered_map>

namespace game_detect {

// Desktop programs that draw frames all the time or now and then. Lower case, sorted.
static const wchar_t* const kNotGames[] = {
    L"3dviewer.exe", L"7zfm.exe", L"ableton.exe", L"acrobat.exe", L"acrord32.exe", L"action_x64.bin",
    L"action_x86.bin", L"adguard.exe", L"adobe premiere pro.exe", L"affinity.exe", L"afterfx.exe", L"agent.exe",
    L"agilebits.onepassword.desktop.exe", L"aida64.exe", L"aisuite3.exe", L"allshareagent.exe", L"amazon games.exe",
    L"amd ryzen master.exe", L"amd storemi.exe", L"amddvr.exe", L"amdrsserv.exe", L"amdrssrcext.exe",
    L"amplibraryagent.exe", L"anydesk.exe", L"appcloser.exe", L"applemusic.exe", L"applicationframehost.exe",
    L"arc.exe", L"artemis.exe", L"asuscloselid.exe", L"atitool.exe", L"atitray.exe", L"atom.exe", L"audacity.exe",
    L"avastui.exe", L"avira.oe.systray.exe", L"avira.systray.exe", L"battle.net helper.exe", L"battle.net.exe",
    L"bdcam.exe", L"bethesdanetlauncher.exe", L"bfgclient.exe", L"blender.exe", L"bluestacks.exe", L"brave.exe",
    L"brawlhallaeac.exe", L"brightnesshost.exe", L"browser.exe", L"bsglauncher.exe", L"bsplayer.exe", L"bttray.exe",
    L"builder3d.exe", L"bvckup2.exe", L"calculator.exe", L"calculatorapp.exe", L"ccc.exe", L"ccleaner.exe",
    L"charmbar.exe", L"chatgpt.exe", L"chemdoodle.exe", L"chrome.exe", L"chromium.exe", L"chxsmartscreen.exe",
    L"cinebench.exe", L"cinema 4d.exe", L"claude.exe", L"clion64.exe", L"cmd.exe", L"cnext.exe", L"code.exe",
    L"conhost.exe", L"consent.exe", L"control.exe", L"corsairlink.exe", L"corsairlink4.exe", L"cortana.exe",
    L"cpuz.exe", L"cpuz_x64.exe", L"crashreportclient.exe", L"crystaldiskinfo64.exe", L"cursor.exe",
    L"d3doverrider.exe", L"dbgview.exe", L"desktopok.exe", L"desktopok_64.exe", L"devenv.exe", L"dexplore.exe",
    L"discord.exe", L"discordptb.exe", L"disneyplus.exe", L"ditto.exe", L"dllhost.exe", L"dlss swapper.exe",
    L"dolbyaccess.exe", L"dropbox.exe", L"dthtml.exe", L"duckduckgo.exe", L"dwm.exe", L"dxtory.exe",
    L"eabackgroundservice.exe", L"eacrashreporter.exe", L"eadesktop.exe", L"ealauncher.exe", L"ealaunchhelper.exe",
    L"edlaunch.exe", L"element.exe", L"encoderserver.exe", L"encoderserver64.exe",
    L"eosoverlayrenderer-win64-shipping.exe", L"epicgameslauncher.exe", L"epiconlineservicesuihelper.exe",
    L"epicwebhelper.exe", L"errorreporter.exe", L"everest.exe", L"everything.exe", L"evga_oc_scanner.exe",
    L"evgaprecision.exe", L"excel.exe", L"explorer.exe", L"fastboot.exe", L"fdm.exe", L"feeddemon.exe",
    L"ffxiv_textools.exe", L"figma.exe", L"firefox.exe", L"floorp.exe", L"flux.exe", L"fmsiscan.exe",
    L"fortnitelauncher.exe", L"foxit reader.exe", L"fpsmon32.exe", L"fpsmon64.exe", L"fpsmonitor.exe", L"fraps.exe",
    L"furmark.exe", L"galaxyclient helper.exe", L"galaxyclient.exe", L"gamebar.exe", L"gamebarftserver.exe",
    L"gamecenter.exe", L"gameoverlayui.exe", L"gamerosd.exe", L"gamingservicesui.exe", L"gethelp.exe",
    L"gfexperience.exe", L"gimp-2.10.exe", L"gimp-3.0.exe", L"gimp-3.exe", L"gimp.exe", L"godot.exe",
    L"gog galaxy notifications renderer.exe", L"goggalaxy.exe", L"googledrivefs.exe", L"googletalk.exe",
    L"googletalkplugin.exe", L"gpu-z.exe", L"gtavlauncher.exe", L"handbrake.exe", L"hatintimeeditor.exe",
    L"hd-agent.exe", L"hd-multiinstancemanager.exe", L"hd-player.exe", L"heroic.exe", L"hola_cr.exe", L"huesync.exe",
    L"hulu.exe", L"hwinfo32.exe", L"hwinfo64.exe", L"hwmonitor.exe", L"hxaccounts.exe", L"hxcalendarappimm.exe",
    L"hxmail.exe", L"hxoutlook.exe", L"hxtsr.exe", L"i_view64.exe", L"icloudservices.exe", L"icq.exe", L"idea64.exe",
    L"iexplore.exe", L"igcctray.exe", L"illustrator.exe", L"indesign.exe", L"infium.exe", L"inkscape.exe",
    L"installmanagerapp.exe", L"irfanview.exe", L"itch.exe", L"itunes.exe", L"jdownloader2.exe",
    L"jellyfinmediaplayer.exe", L"kmplayer.exe", L"kmplayer64.exe", L"kodi.exe", L"komodo.exe", L"krita.exe",
    L"launcher.exe", L"launcherpatcher.exe", L"lcdhype.exe", L"lcdyt.exe", L"lcore.exe", L"legendary.exe",
    L"lghub_agent.exe", L"lghub_system_tray.exe", L"libreoffice.exe", L"librewolf.exe", L"lightroom.exe",
    L"lightshot.exe", L"lingvo.exe", L"live meter.exe", L"live.meter.exe", L"livemeter.exe",
    L"livemeteruiaccess.exe", L"liveupdate.exe", L"lockapp.exe", L"logiaipromptbuilder.exe", L"logicapture.exe",
    L"logioptions.exe", L"logioptionsmgr.exe", L"logioptionsplus_agent.exe", L"logitechupdate.exe",
    L"losslessscaling.exe", L"ltmangohudwindows.exe", L"magent.exe", L"maps.exe", L"maxthon.exe", L"mbam.exe",
    L"megafon modem.exe", L"megasync.exe", L"microsoft.media.player.exe", L"microsoft.msn.news.exe",
    L"microsoft.msn.weather.exe", L"microsoft.notes.exe", L"microsoft.photos.exe", L"mmaceprev.exe", L"mmc.exe",
    L"mmloaddrv.exe", L"moviemaker.exe", L"mpc-be.exe", L"mpc-be64.exe", L"mpc-hc.exe", L"mpc-hc64.exe",
    L"mplayerc.exe", L"mpv.exe", L"mpvnet.exe", L"mrls_browser.bin", L"ms-teams.exe", L"msdev.exe", L"msedge.exe",
    L"msedgewebview2.exe", L"msiafterburner.exe", L"msnmsgr.exe", L"msosync.exe", L"mspaint.exe", L"mstsc.exe",
    L"music.ui.exe", L"netflix.exe", L"nextcloud.exe", L"ngenuity2.exe", L"notepad++.exe", L"notepad.exe",
    L"notion.exe", L"nvbackend.exe", L"nvcontainer.exe", L"nvcplui.exe", L"nvdvd.exe", L"nvidia app.exe",
    L"nvidia broadcast.exe", L"nvidia geforce experience.exe", L"nvidia overlay.exe", L"nvidia share.exe",
    L"nvidia web helper.exe", L"nvmixer.exe", L"nvspcaps64.exe", L"objectdock.exe", L"obs.exe", L"obs32.exe",
    L"obs64.exe", L"obsidian.exe", L"occt.exe", L"olk.exe", L"onedrive.exe", L"onenote.exe", L"openconsole.exe",
    L"openglex.exe", L"opera.exe", L"origin.exe", L"originthinsetupinternal.exe", L"outlook.exe", L"overwolf.exe",
    L"ow-obs.exe", L"ow-overlay.exe", L"owncloud.exe", L"paintapp.exe", L"paintdotnet.exe", L"paintstudio.view.exe",
    L"palemoon.exe", L"parsecd.exe", L"pdisdkhelper.exe", L"peopleapp.exe", L"phoneexperiencehost.exe", L"photo.exe",
    L"photos.exe", L"photosapp.exe", L"photoshop.exe", L"photoviewer.exe", L"pia-client.exe", L"picpick.exe",
    L"pilotshubapp.exe", L"pingplotter.exe", L"playclaw5.exe", L"playclawhook32.exe", L"playclawhook64.exe",
    L"playnite.desktopapp.exe", L"playnite.fullscreenapp.exe", L"playstv.exe", L"plex.exe", L"plugin-container.exe",
    L"potplayer.exe", L"potplayermini.exe", L"potplayermini64.exe", L"powerdvd.exe", L"powerdvd11.exe",
    L"powerpnt.exe", L"powershell.exe", L"powertoys.colorpickerui.exe", L"powertoys.exe",
    L"powertoys.fancyzones.exe", L"powertoys.settings.exe", L"premiere.exe", L"presentmon.exe", L"primevideo.exe",
    L"print3d.exe", L"profilemanager.exe", L"pwsh.exe", L"pycharm64.exe", L"qip.exe", L"quicklook.exe",
    L"quicktimeplayer.exe", L"radeonsettings.exe", L"radeonsoftware.exe", L"raptr.exe", L"reaper.exe",
    L"redlauncher.exe", L"regedit.exe", L"resolve.exe", L"rgsc.exe", L"rider64.exe", L"rivatuner.exe",
    L"rivatunerstatisticsserver.exe", L"roccat_swarm.exe", L"roccat_swarm_monitor.exe", L"rocketdock.exe",
    L"rockstarservice.exe", L"rtkngui64.exe", L"rtkuwp.exe", L"rtss.exe", L"rtsshooksloader.exe",
    L"rtsshooksloader64.exe", L"rundll32.exe", L"rustdesk.exe", L"rzsynapse.exe", L"samplebrowser.exe",
    L"samsung link tray agent.exe", L"sbz.exe", L"screenclippinghost.exe", L"screensketch.exe",
    L"scriptedsandbox64.exe", L"searchapp.exe", L"searchhost.exe", L"setpoint.exe", L"setup.exe",
    L"shellexperiencehost.exe", L"signal.exe", L"skif.exe", L"skylight horizon 360.exe", L"skype.exe",
    L"skypeapp.exe", L"slack.exe", L"smartscreen.exe", L"snippingtool.exe", L"socialclubhelper.exe", L"soffice.bin",
    L"soffice.exe", L"softwareupdate.exe", L"soundrec.exe", L"sourcetree.exe", L"splashlite.exe", L"splashpro.exe",
    L"spotify.exe", L"ssexp.exe", L"startmenuexperiencehost.exe", L"steam.exe", L"steamtarget.exe",
    L"steamwebhelper.exe", L"stickynotes.exe", L"streamdeck.exe", L"streaming_client.exe", L"stremio.exe",
    L"studio64.exe", L"sublime_text.exe", L"supernoteuiagent.exe", L"svpmanager.exe", L"systemsettings.exe",
    L"taskmgr.exe", L"teams.exe", L"teamviewer.exe", L"telegram.exe", L"textinputhost.exe", L"thorium.exe",
    L"thunderbird.exe", L"time.exe", L"totalcmd32.exe", L"totalcmd64.exe", L"touchmote.exe", L"trackir5.exe",
    L"twinmotion-win64-shipping.exe", L"ubisoftconnect.exe", L"ue4editor.exe", L"ue5editor.exe", L"ui32.exe",
    L"unity.exe", L"unrealcefsubprocess.exe", L"unrealeditor.exe", L"upc.exe", L"updatechecker.exe",
    L"uplaywebcore.exe", L"utorrentie.exe", L"vbcable_asiobridge.exe", L"vegas.exe", L"viber.exe", L"video.ui.exe",
    L"virtualbox.exe", L"virtualboxvm.exe", L"virtualdub.exe", L"virtualsurroundhost.exe", L"vivaldi.exe",
    L"vlc.exe", L"vmconnect.exe", L"vmplayer.exe", L"vmware.exe", L"voicerecorder.exe", L"wallpaper32.exe",
    L"wallpaper64.exe", L"waterfox.exe", L"webstorm64.exe", L"webwallpaper32.exe", L"whale.exe", L"whatsapp.exe",
    L"winamp.exe", L"windowscamera.exe", L"windowshdrcalibration.exe", L"windowslivephotoviewer.exe",
    L"windowsterminal.exe", L"windvd.exe", L"winglass.exe", L"winstore.app.exe", L"winword.exe", L"wlmail.exe",
    L"wlxphotogallery.exe", L"wmplayer.exe", L"wwahost.exe", L"xbox.exe", L"xboxapp.exe", L"xboxappservices.exe",
    L"xboxgamebarwidgets.exe", L"xboxpcapp.exe", L"xboxpcappft.exe", L"xfire.exe", L"xfire64.exe",
    L"yahoomessenger.exe", L"yourphone.exe", L"zen.exe", L"zoom.exe", L"zplayer.exe",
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
                              [](const wchar_t* a, const wchar_t* b) { return wcscmp(a, b) < 0; });
}

// Launchers, crash reporters and the like, whatever the store.
static bool helper(const std::wstring& name)
{
    for (auto part : { L"launcher", L"helper", L"crashreport", L"crashhandler", L"overlay", L"updater", L"installer", L"webhelper" })
        if (name.find(part) != std::wstring::npos) return true;
    return name.size() > 4 && name.compare(name.size() - 4, 4, L".tmp") == 0;   // a setup that runs
}

// Folders where the stores put their games (lower case path).
static bool in_game_folder(const std::wstring& path)
{
    for (auto part : { L"\\steamapps\\common\\", L"\\epic games\\", L"\\gog galaxy\\games\\", L"\\gog games\\",
                       L"\\ubisoft game launcher\\games\\", L"\\ea games\\", L"\\origin games\\", L"\\xboxgames\\",
                       L"\\amazon games\\library\\", L"\\riot games\\", L"\\rockstar games\\" })
        if (path.find(part) != std::wstring::npos) return true;
    return false;
}

// Windows of desktop user interfaces: WPF and WinUI 3 (no game is made with them), Chromium/Electron and Firefox (a few
// games are). Only the window's class is asked.
static bool desktop_ui(HWND w, bool web)
{
    wchar_t cls[128] = {};
    GetClassNameW(w, cls, 128);
    for (auto start : { L"HwndWrapper[", L"WinUIDesktopWin32WindowClass" })
        if (wcsncmp(cls, start, wcslen(start)) == 0) return true;
    if (web)
        for (auto start : { L"Chrome_WidgetWin_", L"MozillaWindowClass" })
            if (wcsncmp(cls, start, wcslen(start)) == 0) return true;
    return false;
}

// Frames for a while, not just a burst: a list that scrolls or a dialog that fades in draws for a moment only.
// Asked for again and again (every 250 ms); one state per program.
static bool steady(DWORD pid, int presents, ULONGLONG now)
{
    struct state { ULONGLONG since = 0, asked = 0; };
    static std::unordered_map<DWORD, state> states;
    if (states.size() > 500) states.clear();
    state& s = states[pid];
    if (presents < 10 || now - s.asked > 1500) s.since = presents < 10 ? 0 : now;
    s.asked = now;
    return s.since && now - s.since >= 1500;
}

// `presents`: frames of the last second; `path` may be empty (Windows refuses it for some protected games).
static bool is_game(HWND w, DWORD pid, const std::wstring& name, const std::wstring& path, int presents, bool fullscreen, ULONGLONG now)
{
    const bool lasting = steady(pid, presents, now);
    if (name.empty() || listed(name) || helper(name)) return false;
    const bool store = in_game_folder(path);
    if (desktop_ui(w, !store)) return false;
    if (store) return presents >= 3;        // a loading screen may draw few
    return presents >= 10 && (fullscreen || lasting);
}

}
