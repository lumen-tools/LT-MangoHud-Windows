project('imgui', 'cpp', version: '1.91.6', license: 'MIT')
cpp = meson.get_compiler('cpp')
add_project_arguments('-DWIDL_EXPLICIT_AGGREGATE_RETURNS', language: 'cpp')
inc = include_directories('.', 'backends')
src = files('imgui.cpp','imgui_demo.cpp','imgui_draw.cpp','imgui_tables.cpp','imgui_widgets.cpp',
  'backends/imgui_impl_win32.cpp','backends/imgui_impl_dx9.cpp','backends/imgui_impl_dx11.cpp',
  'backends/imgui_impl_opengl3.cpp')
deps = []
foreach l : ['d3dcompiler','d3d9','d3d11','d3d12','dxgi','dwmapi','gdi32']
  deps += cpp.find_library(l)
endforeach
dx12lib = static_library('imgui_dx12', files('backends/imgui_impl_dx12.cpp'), include_directories: inc, cpp_args: ['-include', meson.current_source_dir() / 'mingw_dx12_fix.h'], dependencies: deps)
lib = static_library('imgui', src, link_whole: dx12lib, include_directories: inc, dependencies: deps)
imgui_dep = declare_dependency(link_with: lib, include_directories: inc, dependencies: deps,
  compile_args: ['-DWIDL_EXPLICIT_AGGREGATE_RETURNS'])
