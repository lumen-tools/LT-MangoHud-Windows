project('spdlog', 'cpp', version: '1.14.1', license: 'MIT')
inc = include_directories('include')
thread_dep = dependency('threads')
args = ['-DSPDLOG_COMPILED_LIB']
lib = static_library('spdlog', files('src/spdlog.cpp','src/stdout_sinks.cpp','src/color_sinks.cpp','src/file_sinks.cpp','src/async.cpp','src/cfg.cpp','src/bundled_fmtlib_format.cpp'),
  include_directories: inc, cpp_args: args, dependencies: thread_dep)
spdlog_dep = declare_dependency(link_with: lib, include_directories: inc, compile_args: args, dependencies: thread_dep)
