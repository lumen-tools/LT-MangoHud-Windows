#include "d3d_shared.h"
#include "overlay.h"
#include "../notify.h"
#include "mh_state.h"

bool cfg_inited = false;
ImVec2 window_size;
overlay_params params {};
struct swapchain_stats sw_stats {};
uint32_t vendorID;
int dx_version;

notify_thread g_d3d_notifier;

void init_d3d_shared(){
    if (!logger) logger = std::make_unique<Logger>(&params);
    vendorID = get_device_id_dxgi();
    if (cfg_inited)
        return;
    parse_overlay_config(&params, getenv("MANGOHUD_CONFIG"), false);
    cfg_inited = true;
    // Live reload of MangoHud.conf (the tray app writes the preset there).
    g_d3d_notifier.params = &params;
    start_notifier(g_d3d_notifier);
}

void d3d_run(){
    if (mh_suspended())
        return;
    check_keybinds(params);
    update_hud_info(sw_stats, params, vendorID);
}
