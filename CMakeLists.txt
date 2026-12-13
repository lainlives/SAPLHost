cmake_minimum_required(VERSION 3.25)

project(SAPLHost
    VERSION 0.1.0
    DESCRIPTION "Stand-Alone Plug-in Host"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup(REQUIRES 6.5)

set(PA_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(PA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PA_ENABLE_DEBUG_OUTPUT OFF CACHE BOOL "" FORCE)
add_subdirectory(third-party/portaudio EXCLUDE_FROM_ALL)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(PM_USE_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
add_subdirectory(third-party/portmidi EXCLUDE_FROM_ALL)

include(cmake/SAPLHostVst3.cmake)

qt_add_executable(SAPLHost
    MANUAL_FINALIZATION
    src/main.cpp
    src/app/MainWindow.cpp
    src/app/MainWindow.h
    src/audio/AudioEngine.cpp
    src/audio/AudioEngine.h
    src/audio/AudioTypes.h
    src/audio/IAudioDriver.h
    src/audio/IPluginProcessor.h
    src/audio/JackDriver.cpp
    src/audio/JackDriver.h
    src/audio/NullDriver.cpp
    src/audio/NullDriver.h
    src/audio/PortAudioDriver.cpp
    src/audio/PortAudioDriver.h
    src/ui/AudioSettingsDialog.cpp
    src/ui/AudioSettingsDialog.h
    src/ui/ParameterPanel.cpp
    src/ui/ParameterPanel.h
    src/ui/MidiKeyboardWidget.cpp
    src/ui/MidiKeyboardWidget.h
    src/ui/PluginContainer.cpp
    src/ui/PluginContainer.h
    src/host/vst3/Vst3Host.h
    src/host/vst3/Vst3Instance.cpp
    src/host/vst3/Vst3Instance.h
    src/host/clap/ClapInstance.cpp
    src/host/clap/ClapInstance.h
    src/plugin/PluginInstance.h
    src/midi/MidiInput.cpp
    src/midi/MidiInput.h
)

target_include_directories(SAPLHost PRIVATE
    src
    third-party/portmidi/pm_common
    third-party/clap/include
)

target_compile_definitions(SAPLHost PRIVATE
    SAPLHOST_VERSION="${PROJECT_VERSION}"
    QT_NO_CAST_FROM_ASCII
    QT_NO_CAST_TO_ASCII
)

target_link_libraries(SAPLHost PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    portaudio
    portmidi
    sapl_vst3
)

if(UNIX AND NOT APPLE)
    target_sources(SAPLHost PRIVATE
        src/host/lv2/Lv2Instance.cpp
        src/host/lv2/Lv2Instance.h)
    include(cmake/Lv2Kit.cmake)
endif()

if(WIN32)
    # GUI subsystem: no console window for the desktop build.
    set_target_properties(SAPLHost PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(MINGW)
    # Keep the portable Windows build free of MinGW runtime DLLs.
    target_link_options(SAPLHost PRIVATE -static)
endif()

if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    target_link_libraries(SAPLHost PRIVATE X11::X11)

    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(JACK IMPORTED_TARGET jack)
        if(JACK_FOUND)
            target_compile_definitions(SAPLHost PRIVATE SAPLHOST_HAVE_JACK=1)
            target_link_libraries(SAPLHost PRIVATE PkgConfig::JACK)
        endif()
    endif()
endif()

if(MSVC)
    target_compile_options(SAPLHost PRIVATE /W4 /permissive-)
else()
    target_compile_options(SAPLHost PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # The VST3 SDK headers toggle #pragma pack; keep the host build quiet.
    target_compile_options(SAPLHost PRIVATE -Wno-pragma-pack)
endif()

# A static Qt build stores platform plugins as static archives, so the
# platform plugin has to be linked into the executable explicitly.
if(WIN32)
    qt_import_plugins(SAPLHost INCLUDE Qt6::QWindowsIntegrationPlugin)
elseif(UNIX AND NOT APPLE)
    qt_import_plugins(SAPLHost INCLUDE Qt6::QXcbIntegrationPlugin)
endif()

qt_finalize_executable(SAPLHost)

include(GNUInstallDirs)
install(TARGETS SAPLHost
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
