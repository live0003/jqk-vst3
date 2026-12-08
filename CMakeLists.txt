cmake_minimum_required(VERSION 3.25)

# macOS：打通用二进制（Apple Silicon + Intel 都能加载）
if(APPLE)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version" FORCE)
    endif()
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Target architectures" FORCE)
    endif()
endif()

project(JQKCut
    VERSION 0.1.0
    DESCRIPTION "剪气口 VST3 — 把本地去气口引擎包成 AU 可用的效果器"
    LANGUAGES CXX)

# macOS 的 VSTGUI 需要 Objective-C++。必须在顶层目录启用，
# 否则 CMAKE_OBJCXX_COMPILE_OBJECT 只在 sdk 子目录作用域里被设置，
# 生成阶段会报 "Missing variable is: CMAKE_OBJCXX_COMPILE_OBJECT"
if(APPLE)
    enable_language(OBJCXX)
endif()

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT ON CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)

add_subdirectory(sdk)

set(JQK_COMMON_SOURCES
    source/entry.cpp
    source/plugids.h
    source/jqk_processor.h
    source/jqk_processor.cpp
    source/jqk_controller.h
    source/jqk_controller.cpp
    source/jqk_engine.h
    source/jqk_engine.cpp
    source/jqk_params.h
    source/jqk_params.cpp
    source/jqk_plat.h
    source/jqk_plat.cpp
)

# 平台入口按平台显式选择：Windows 用 dllmain.cpp，macOS 用 macmain.cpp。
# （SDK 的 smtg_target_add_library_main 在这条路径上并不生效，必须自己指定）
if(APPLE)
    set(JQK_PLATFORM_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/sdk/public.sdk/source/main/macmain.cpp)
elseif(WIN32)
    set(JQK_PLATFORM_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/sdk/public.sdk/source/main/dllmain.cpp)
else()
    set(JQK_PLATFORM_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/sdk/public.sdk/source/main/linuxmain.cpp)
endif()

smtg_add_vst3plugin(JQKCut
    ${JQK_PLATFORM_MAIN}
    ${JQK_COMMON_SOURCES}
)

target_compile_features(JQKCut PUBLIC cxx_std_17)

target_include_directories(JQKCut PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
    ${CMAKE_CURRENT_SOURCE_DIR}/source
)

target_compile_definitions(JQKCut PRIVATE
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_definitions(JQKCut PRIVATE UNICODE _UNICODE)
    target_compile_options(JQKCut PRIVATE /utf-8 /W3 /MP)
elseif(APPLE)
    target_compile_options(JQKCut PRIVATE -fno-omit-frame-pointer)
endif()

target_link_libraries(JQKCut PRIVATE
    sdk
    vstgui_support
)

# ---- 引擎桥自测（控制台程序，不需要宿主）----
add_executable(jqk_engine_test
    tools/test_engine.cpp
    source/jqk_engine.h
    source/jqk_engine.cpp
    source/jqk_plat.h
    source/jqk_plat.cpp
    source/plugids.h
)
target_include_directories(jqk_engine_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
    ${CMAKE_CURRENT_SOURCE_DIR}/source
)
target_compile_features(jqk_engine_test PRIVATE cxx_std_17)
if(MSVC)
    target_compile_definitions(jqk_engine_test PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(jqk_engine_test PRIVATE /utf-8 /W3)
endif()
target_link_libraries(jqk_engine_test PRIVATE sdk)
if(APPLE)
    # SDK 的 FUID::generate 用 CFUUID，控制台程序不会自动带框架，手动补上
    target_link_libraries(jqk_engine_test PRIVATE
        "-framework CoreFoundation"
        "-framework Foundation")
endif()
