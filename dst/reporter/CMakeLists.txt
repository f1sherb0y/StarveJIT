cmake_minimum_required(VERSION 3.24)
project(StarveJITReporter LANGUAGES C CXX)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
  message(FATAL_ERROR "A Windows or Linux x64 toolchain is required")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
file(STRINGS "../../workshop/modinfo.lua" sj_version REGEX "^version = ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" sj_version "${sj_version}")
if(NOT sj_version)
  message(FATAL_ERROR "No release version in modinfo.lua")
endif()
option(SJ_REPORTER_TESTS "Build only loopback test binaries" OFF)
if(WIN32)
  set(reporter StarveJITReporter)
  set(fixture SJReportFixture)
  set(platform monitor_win.cpp)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  if(MSVC)
    add_compile_options(/utf-8 /W4 /EHsc)
  else()
    add_link_options(-static -static-libgcc -static-libstdc++)
  endif()
else()
  set(reporter starvejit-reporter)
  set(fixture sj_report_fixture)
  set(platform monitor_linux.cpp)
endif()
if(NOT MSVC)
  add_compile_options(-Wall -Wextra)
endif()
add_executable(${reporter}
  monitor.cpp ${platform} report.cpp transport.cpp log.cpp
  ../updater/sj_updater_worker.cpp
  ../updater/sj_minisign.c
  ../updater/sj_archive_min.c
  ../updater/sj_updater.c)
target_include_directories(${reporter} PRIVATE ../updater)
target_compile_definitions(${reporter} PRIVATE SJ_RELEASE="${sj_version}" SJ_ENGINE_VERSION="${sj_version}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
  set(sj_glibc_compat_src "${CMAKE_CURRENT_SOURCE_DIR}/../../vm/src/sj_glibc_compat.c")
  target_sources(${reporter} PRIVATE "${sj_glibc_compat_src}")
  set_source_files_properties("${sj_glibc_compat_src}" PROPERTIES
    COMPILE_OPTIONS "-O2;-fPIC;-fno-lto;-fno-stack-protector;-ffunction-sections;-fdata-sections;-U_FORTIFY_SOURCE;-DSJ_COMPAT_ALL_NOMATH=1")
  target_link_options(${reporter} PRIVATE
    -static-libstdc++
    -Wl,--wrap=__libc_start_main,--wrap=arc4random,--wrap=arc4random_buf
    -Wl,--wrap=stat,--wrap=stat64,--wrap=fstat,--wrap=fstat64,--wrap=lstat,--wrap=lstat64,--wrap=fstatat,--wrap=fstatat64
    -Wl,--wrap=dlopen,--wrap=dlsym,--wrap=dlclose,--wrap=dlerror,--wrap=dladdr
    -Wl,--wrap=pthread_create,--wrap=pthread_join,--wrap=pthread_detach,--wrap=pthread_once
    -Wl,--wrap=pthread_key_create,--wrap=pthread_key_delete,--wrap=pthread_getspecific,--wrap=pthread_setspecific
    -Wl,--wrap=pthread_mutex_trylock,--wrap=pthread_mutex_timedlock,--wrap=pthread_mutexattr_init,--wrap=pthread_mutexattr_destroy,--wrap=pthread_mutexattr_settype
    -Wl,--wrap=pthread_sigmask,--wrap=pthread_kill,--wrap=pthread_getname_np,--wrap=pthread_setname_np
    -Wl,--wrap=__isoc23_strtol,--wrap=__isoc23_strtoul,--wrap=__isoc23_strtoll,--wrap=__isoc23_strtoull,--wrap=__isoc23_strtoimax,--wrap=__isoc23_strtoumax
    -Wl,--wrap=__isoc23_fscanf,--wrap=__isoc23_sscanf,--wrap=__isoc23_scanf,--wrap=__isoc23_vfscanf,--wrap=__isoc23_vsscanf,--wrap=__isoc23_vscanf
    -Wl,--wrap=__memcmpeq
    -Wl,--no-as-needed -l:libdl.so.2 -l:libpthread.so.0 -Wl,--as-needed)
endif()
if(NOT MSVC)
  target_compile_options(${reporter} PRIVATE -ffunction-sections -fdata-sections
    $<$<CONFIG:Release,RelWithDebInfo>:-Os>)
  target_link_options(${reporter} PRIVATE -Wl,--gc-sections)
endif()
if(WIN32)
  target_link_libraries(${reporter} PRIVATE winhttp ole32 psapi user32 advapi32)
  if(MINGW)
    target_link_options(${reporter} PRIVATE -municode)
  endif()
else()
  target_link_libraries(${reporter} PRIVATE dl pthread)
endif()
if(SJ_REPORTER_TESTS)
  target_compile_definitions(${reporter} PRIVATE SJ_TEST_FIXTURES)
  add_executable(${fixture} ../../tests/reporter/fixture.cpp)
  target_compile_definitions(${fixture} PRIVATE SJ_RELEASE="${sj_version}")
  if(WIN32)
    target_link_libraries(${fixture} PRIVATE dbghelp user32)
  else()
    target_link_libraries(${fixture} PRIVATE dl)
    # Exercise the optimized server ABI even on builders with libunwind-dev.
    target_compile_options(${fixture} PRIVATE -O2 -fomit-frame-pointer -fasynchronous-unwind-tables)
    target_compile_definitions(${fixture} PRIVATE SJ_UNWIND_NO_HEADERS)
    target_link_options(${fixture} PRIVATE -Wl,--build-id)
  endif()
else()
  install(TARGETS ${reporter} RUNTIME DESTINATION StarveJIT)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/reporter.version" "${sj_version}\n")
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/reporter.version" dsn.txt DESTINATION StarveJIT)
endif()
