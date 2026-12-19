glslang = find_program('glslang', 'glslangValidator')

# Windows-only build - no Linux LD_PRELOAD paths needed
libdir_mangohud = join_paths(get_option('prefix'), get_option('libdir'))

git = find_program('git', required: false)
if git.found()
  git_describe = run_command([git, 'describe', '--tags', '--dirty=+'], check: false)
endif
if git.found() and git_describe.returncode() == 0
  describe_ver = git_describe.stdout().strip()
else
  describe_ver = meson.project_version()
endif

conf_data = configuration_data()
conf_data.set('ld_libdir_mangohud_abs', libdir_mangohud)
conf_data.set('ld_libdir_mangohud', libdir_mangohud)
conf_data.set('cpu_family', host_machine.cpu_family())
conf_data.set('version', describe_ver)

overlay_shaders = [
  'overlay.frag',
  'overlay.vert',
]
overlay_spv = []
foreach s : ['overlay.frag', 'overlay.vert']
  overlay_spv += custom_target(
    s + '.spv.h', input : s, output : s + '.spv.h',
    command : [glslang, '-V', '-x', '-o', '@OUTPUT@', '@INPUT@'])
endforeach

util_files = files(
  'mesa/util/os_socket.c',
  'mesa/util/os_time.c',
)

# Core files shared between all platforms
vklayer_files = files(
  'hud_elements.cpp',
  'overlay.cpp',
  'overlay_params.cpp',
  'font.cpp',
  'keybinds.cpp',
  'font_unispace.c',
  'logging.cpp',
  'config.cpp',
  'gpu.cpp',
  'blacklist.cpp',
  'file_utils.cpp',
  'nvidia.cpp',
)

# Windows-specific source files
vklayer_files += files(
  'dxgi_gpu.cpp',
  'win_gpu_extra.cpp',
  'file_utils_win32.cpp',
  'cpu_win32.cpp',
  'memory_win32.cpp',
  'battery_win32.cpp',
  'net_win32.cpp',
  'iostats_win32.cpp',
  'notify_win32.cpp',
  'nvapi.cpp',
  'adl.cpp',
  'win/dxgi.cpp',
  'win/mh_state.cpp',
  'win/lt_pawnio.cpp',
  'win/mh_hooks.cpp',
  'win/d3d_shared.cpp',
)

# NVML support (works on Windows via nvml.dll)
nvml_h_found = get_option('with_nvml') == 'enabled'
if get_option('with_nvml') == 'system'
  nvml_h_found = cc.has_header('nvml.h')
  if not nvml_h_found
    error('nvml.h was not found. Disable with \'-Dwith_nvml=disabled\' if gpu stats by NVML are not needed.')
  endif
  pre_args += '-DUSE_SYSTEM_NVML'
endif

if nvml_h_found
  pre_args += '-DHAVE_NVML'
  pre_args += '-DNVML_NO_UNVERSIONED_FUNC_DEFS'
  vklayer_files += files(
    'loaders/loader_nvml.cpp',
  )
endif

link_args = cc.get_supported_link_arguments(['-static-libstdc++', '-static-libgcc', '-static'])
if host_machine.cpu_family() == 'x86'
  link_args += ['-Wl,--kill-at']
endif

mangohud_static_lib = static_library(
  'MangoHud',
  mangohud_version,
  files('vulkan.cpp'),
  util_files,
  vk_enum_to_str,
  vk_dispatch_table,
  vk_extensions,
  vklayer_files,
  overlay_spv,
  c_args : [
    pre_args,
    vulkan_wsi_args
    ],
  cpp_args : [
    pre_args,
    vulkan_wsi_args
    ],
  gnu_symbol_visibility : 'hidden',
  dependencies : [
    mangohud_version_dep,
    vulkan_wsi_deps,
    dearimgui_dep,
    spdlog_dep,
    dep_dl,
    dep_rt,
    dep_pthread,
    dep_vulkan_headers,
    dep_vulkan_utility_libraries,
    windows_deps,
    implot_dep,
    dep_d3d11,
    dep_d3d12,
    dep_dxgi,
    dep_psapi,
    dep_iphlpapi],
  include_directories : [inc_common],
  link_args : link_args,
  install_dir : libdir_mangohud,
  install : false
)

mangohud_shared_lib = shared_library(
  'MangoHud',
  name_prefix: '',
  objects: mangohud_static_lib.extract_all_objects(),
  link_with: mangohud_static_lib,
  link_args : link_args,
  install_dir : libdir_mangohud,
  install: true
)

configure_file(input : 'mangohud.json.in',
  output : '@0@.@1@.json'.format(meson.project_name(), host_machine.cpu_family()),
  configuration : conf_data,
  install : true,
  install_dir : join_paths(get_option('datadir'), 'vulkan', 'implicit_layer.d'),
  install_tag : 'runtime',
)


# LT MangoHud Windows: tray app + click-through overlay window (no injection)
windows_mod = import('windows')
lt_res = windows_mod.compile_resources('app/lt_app.rc', include_directories: include_directories('app'))
# LTMangoHudStart.exe: the same program without uiAccess (app_start.manifest). Task Scheduler cannot start a uiAccess
# program; the task starts this one, which starts LTMangoHudWindows.exe through the shell (see lt_app.cpp).
lt_start_res = windows_mod.compile_resources('app/lt_start.rc', include_directories: include_directories('app'))
# Frame tracking: PresentMon's PresentData library (MIT, app/presentmon) and
# the code that uses it. C++20, built with a few MinGW-w64 additions
# (app/presentmon/mingw_compat.h).
lt_presentmon = static_library(
  'lt_presentmon',
  files(
    'app/lt_etw.cpp',
    'app/presentmon/PresentData/Debug.cpp',
    'app/presentmon/PresentData/GpuTrace.cpp',
    'app/presentmon/PresentData/InterPresentActivity.cpp',
    'app/presentmon/PresentData/NvidiaTraceConsumer.cpp',
    'app/presentmon/PresentData/PresentMonTraceConsumer.cpp',
    'app/presentmon/PresentData/PresentMonTraceSession.cpp',
    'app/presentmon/PresentData/TraceConsumer.cpp',
    'app/presentmon/PresentData/TraceLogging.cpp',
    'app/presentmon/mingw_compat.cpp',
    'app/presentmon/IntelPresentMon/CommonUtilities/Hash.cpp',
    'app/presentmon/IntelPresentMon/CommonUtilities/Qpc.cpp',
  ),
  cpp_args : ['-include', meson.current_source_dir() / 'app/presentmon/mingw_compat.h',
              '-DNDEBUG', '-DWIN32_LEAN_AND_MEAN', '-D_WIN32_WINNT=0x0A00', '-DNTDDI_VERSION=0x0A000000',
              '-DUNICODE', '-D_UNICODE', '-w'],
  override_options : ['cpp_std=c++20', 'warning_level=0'],
  include_directories : include_directories('app'),
)

lt_app = executable(
  'LTMangoHudWindows',
  files('app/lt_app.cpp'),
  lt_res,
  cpp_args : [pre_args, vulkan_wsi_args, '-municode', '-DUNICODE', '-D_UNICODE'],
  link_args : link_args + ['-municode'],
  win_subsystem : 'windows',
  link_with : [mangohud_static_lib, lt_presentmon],
  dependencies : [
    mangohud_version_dep, vulkan_wsi_deps, dearimgui_dep, spdlog_dep, dep_dl, dep_rt, dep_pthread,
    dep_vulkan_headers, dep_vulkan_utility_libraries, windows_deps, implot_dep,
    dep_d3d11, dep_d3d12, dep_dxgi, dep_psapi, dep_iphlpapi,
    cc.find_library('dcomp'), cc.find_library('dwmapi'), cc.find_library('advapi32'),
    cc.find_library('comctl32'), cc.find_library('comdlg32'), cc.find_library('shell32'), cc.find_library('ole32'),
    cc.find_library('uuid'), cc.find_library('tdh')],
  include_directories : [inc_common],
  install : true,
)

lt_start = executable(
  'LTMangoHudStart',
  lt_start_res,
  objects : lt_app.extract_objects('app/lt_app.cpp'),
  link_args : link_args + ['-municode'],
  win_subsystem : 'windows',
  link_with : [mangohud_static_lib, lt_presentmon],
  dependencies : [
    mangohud_version_dep, vulkan_wsi_deps, dearimgui_dep, spdlog_dep, dep_dl, dep_rt, dep_pthread,
    dep_vulkan_headers, dep_vulkan_utility_libraries, windows_deps, implot_dep,
    dep_d3d11, dep_d3d12, dep_dxgi, dep_psapi, dep_iphlpapi,
    cc.find_library('dcomp'), cc.find_library('dwmapi'), cc.find_library('advapi32'),
    cc.find_library('comctl32'), cc.find_library('comdlg32'), cc.find_library('shell32'), cc.find_library('ole32'),
    cc.find_library('uuid'), cc.find_library('tdh')],
  install : true,
)
