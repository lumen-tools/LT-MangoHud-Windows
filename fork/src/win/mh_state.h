#pragma once
// Shared runtime state between the Vulkan layer path and the in-game hook path.

enum mh_api {
    MH_API_NONE  = 0,
    MH_API_VK    = 1,
    MH_API_D3D9  = 2,
    MH_API_D3D11 = 3,
    MH_API_D3D12 = 4,
    MH_API_GL    = 5,
};

// True while the tray app is closed ("Beenden"): the overlay draws nothing
// and ignores hotkeys. Backed by a marker file in %APPDATA%\MangoHud.
bool mh_suspended();

// Only one graphics API draws the HUD per process. Returns true if `api`
// may draw this frame (nobody else drew in the last 2 seconds, or it is us).
bool mh_try_claim(int api);
