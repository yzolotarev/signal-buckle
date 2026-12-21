# VST3 plug-in. The Steinberg SDK is pinned in external/vst3sdk (tag v3.8.1_build_84, see THIRD_PARTY.md).
set(vst3sdk_SOURCE_DIR "${CMAKE_SOURCE_DIR}/external/vst3sdk")
if(NOT EXISTS "${vst3sdk_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "VST3 SDK missing: run  git submodule update --init --recursive")
endif()

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)  # the validator is built regardless
option(SB_WITH_GUI "Build the record-style editor (VSTGUI). OFF: hosts show their generic editor" ON)
# VSTGUI is added below by hand: the SDK's helper also builds the VSTGUI standalone library,
# which needs gtkmm on Linux. The plug-in editor itself needs only xcb, cairo and pango.
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)            # install explicitly, never touch ~/.vst3 on build
set(SMTG_CREATE_MODULE_INFO ON CACHE BOOL "" FORCE)

add_subdirectory("${vst3sdk_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/vst3sdk")
smtg_enable_vst3_sdk()

smtg_add_vst3plugin(SignalBuckle
    source/ids.h
    source/processor.h
    source/processor.cpp
    source/controller.h
    source/controller.cpp
    source/factory.cpp
)
target_compile_features(SignalBuckle PRIVATE cxx_std_17)
target_link_libraries(SignalBuckle PRIVATE sdk sb_core)

if(SB_WITH_GUI)
    set(VSTGUI_DISABLE_UNITTESTS ON)
    set(VSTGUI_STANDALONE OFF CACHE BOOL "" FORCE)
    set(VSTGUI_STANDALONE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(VSTGUI_TOOLS OFF CACHE BOOL "" FORCE)
    set(VSTGUI_UISCRIPTING OFF CACHE BOOL "" FORCE)
    set(VSTGUI_ENABLE_WAYLAND_SUPPORT OFF CACHE BOOL "" FORCE)  # would fetch code at configure time
    set(VSTGUI_ENABLE_OPENGL_SUPPORT OFF CACHE BOOL "" FORCE)
    set(VSTGUI_ENABLE_DEPRECATED_METHODS OFF CACHE BOOL "" FORCE)
    set(VSTGUI_ENABLE_XMLPARSER OFF CACHE BOOL "" FORCE)
    add_subdirectory("${vst3sdk_SOURCE_DIR}/vstgui4/vstgui" "${PROJECT_BINARY_DIR}/vstgui")

    target_sources(SignalBuckle PRIVATE
        source/editor.h
        source/editor.cpp
        "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstguieditor.cpp"
        "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstgui_linux_runloop_support.cpp")
    target_include_directories(SignalBuckle PRIVATE "${vst3sdk_SOURCE_DIR}/vstgui4")
    # must match how the vstgui library itself was compiled (its definitions are PRIVATE)
    target_compile_definitions(SignalBuckle PRIVATE SB_WITH_GUI=1 VSTGUI_ENABLE_DEPRECATED_METHODS=0
        $<$<CONFIG:Debug>:DEBUG VSTGUI_LIVE_EDITING> $<$<NOT:$<CONFIG:Debug>>:NDEBUG RELEASE>)
    target_link_libraries(SignalBuckle PRIVATE vstgui)
    smtg_target_add_plugin_resources(SignalBuckle RESOURCES
        "${CMAKE_SOURCE_DIR}/plugin/resources/label.png"
        "${CMAKE_SOURCE_DIR}/plugin/resources/backdrop.png")
endif()

# ---- sbhost: offline VST3 host used by the end-to-end tests ----------------------------------
add_executable(sbhost
    "${CMAKE_SOURCE_DIR}/tools/sbhost.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_linux.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/common/memorystream.cpp"
)
target_include_directories(sbhost PRIVATE "${CMAKE_SOURCE_DIR}/tools")
target_compile_features(sbhost PRIVATE cxx_std_17)
target_link_libraries(sbhost PRIVATE sdk_hosting sdk sb_core ${CMAKE_DL_LIBS})

# ---- factory presets as .vstpreset (source of truth: core/include/sb/presets.h) -------------
add_executable(make_presets "${CMAKE_SOURCE_DIR}/tools/make_presets.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/common/memorystream.cpp")
target_compile_features(make_presets PRIVATE cxx_std_17)
target_link_libraries(make_presets PRIVATE sdk sb_core)

# ---- sbgui: opens the editor in an X11 window like a Linux host (tests/gui_e2e.sh) -----------
if(SB_WITH_GUI)
    find_package(X11 REQUIRED)
    add_executable(sbgui
        "${CMAKE_SOURCE_DIR}/tools/sbgui.cpp"
        "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_linux.cpp"
        "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp")
    target_include_directories(sbgui PRIVATE "${CMAKE_SOURCE_DIR}/tools")
    target_compile_features(sbgui PRIVATE cxx_std_17)
    target_link_libraries(sbgui PRIVATE sdk_hosting sdk sb_core X11::X11 ${CMAKE_DL_LIBS})
endif()
