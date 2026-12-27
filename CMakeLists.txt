cmake_minimum_required(VERSION 3.22)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SHED_VERSION LIMIT_COUNT 1)
project(Shed VERSION ${SHED_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Point this at your JUCE checkout:  cmake -B build -DJUCE_DIR=/path/to/JUCE
# If not set, we expect JUCE as a subfolder (git clone https://github.com/juce-framework/JUCE.git)
set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "Path to JUCE")
add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE)

option(SHED_JACK "Enable JACK audio on Linux (needs libjack-jackd2-dev)" OFF)
option(SHED_BUILD_GUI "Build the GUI apps (Shed, Shed Live)" ON)
option(SHED_LIVE_TOOLS "Build ShedLiveRender, the headless Shed Live test bench" ON)

# Shed Live core (song format, engine, show logic) - shared by Shed Live and its tools,
# and includable from Shed for exporting songs.
set(SHEDLIVE_CORE
    Live/Core/SongFormat.cpp
    Live/Core/LiveEngine.cpp
    Live/Core/ShowController.cpp
    Live/Core/Analysis.cpp)

if(SHED_BUILD_GUI)

juce_add_gui_app(Shed
    PRODUCT_NAME "Shed"
    COMPANY_NAME "JCS"
    BUNDLE_ID com.jcs.shed
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/ShedIcon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Shed needs audio input to record."
    BLUETOOTH_PERMISSION_ENABLED TRUE
    BLUETOOTH_PERMISSION_TEXT "Shed uses Bluetooth to talk to Bluetooth MIDI devices.")

juce_generate_juce_header(Shed)

target_sources(Shed PRIVATE
    Source/Main.cpp
    Source/Engine.cpp
    Source/ArrangeView.cpp
    Source/PianoRoll.cpp
    Source/MidiIO.cpp
    Source/Mixer.cpp
    Source/ExportDialog.cpp
    Source/PluginScanner.cpp
    Source/MainComponent.cpp
    Source/SongMap.cpp
    Source/LiveExport.cpp
    Source/RegionsEditor.cpp
    Source/Reaper.cpp
    Live/Core/SongFormat.cpp)

target_compile_definitions(Shed PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Shed,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Shed,JUCE_VERSION>"
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_LAME_AUDIO_FORMAT=1
    JUCE_USE_FLAC=1
    JUCE_USE_OGGVORBIS=1
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_DISPLAY_SPLASH_SCREEN=0)

if(SHED_JACK)
    target_compile_definitions(Shed PRIVATE JUCE_JACK=1)
endif()

target_link_libraries(Shed PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_formats
    juce::juce_audio_devices
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
endif() # SHED_BUILD_GUI

#==============================================================================
# Shed Live - multitrack backing-track player (Cymatic LP-16 style)
#==============================================================================
if(SHED_BUILD_GUI)
    juce_add_gui_app(ShedLive
        PRODUCT_NAME "ShedLive"
        COMPANY_NAME "JCS"
        BUNDLE_ID com.jcs.shedlive
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/ShedLiveIcon.png"
        BLUETOOTH_PERMISSION_ENABLED TRUE
        BLUETOOTH_PERMISSION_TEXT "Shed Live uses Bluetooth to talk to Bluetooth MIDI controllers and devices.")

    juce_generate_juce_header(ShedLive)

    juce_add_binary_data(ShedLiveDocs SOURCES docs/ShedLiveManual.md)

    target_sources(ShedLive PRIVATE
        ${SHEDLIVE_CORE}
        Live/App/Main.cpp
        Live/App/LiveComponent.cpp
        Live/App/SongEditor.cpp)

    target_include_directories(ShedLive PRIVATE Live/Core)

    target_compile_definitions(ShedLive PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:ShedLive,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:ShedLive,JUCE_VERSION>"
        JUCE_USE_FLAC=1
        JUCE_USE_OGGVORBIS=1
        JUCE_DISPLAY_SPLASH_SCREEN=0)

    if(SHED_JACK)
        target_compile_definitions(ShedLive PRIVATE JUCE_JACK=1)
    endif()

    target_link_libraries(ShedLive PRIVATE
        ShedLiveDocs
        juce::juce_audio_utils
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
endif()

if(SHED_LIVE_TOOLS AND SHED_BUILD_GUI)
    # Headless test of Shed's Reaper import/export (run in CI)
    juce_add_console_app(ShedRppTest PRODUCT_NAME "ShedRppTest")
    juce_generate_juce_header(ShedRppTest)
    target_sources(ShedRppTest PRIVATE
        Source/Tools/RppTest.cpp
        Source/LiveExport.cpp
        Source/Engine.cpp
        Source/SongMap.cpp
        Source/Reaper.cpp
        Live/Core/SongFormat.cpp)
    target_compile_definitions(ShedRppTest PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_LV2=1
        JUCE_PLUGINHOST_AU=1
        JUCE_USE_LAME_AUDIO_FORMAT=1
        JUCE_USE_FLAC=1
        JUCE_USE_OGGVORBIS=1
        JUCE_USE_MP3AUDIOFORMAT=1)
    target_link_libraries(ShedRppTest PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_audio_formats
        juce::juce_audio_devices
        juce::juce_gui_extra
        juce::juce_recommended_config_flags)
endif()

if(SHED_LIVE_TOOLS)
    juce_add_console_app(ShedLiveRender PRODUCT_NAME "ShedLiveRender")
    target_sources(ShedLiveRender PRIVATE ${SHEDLIVE_CORE} Live/Tools/RenderTool.cpp)
    target_include_directories(ShedLiveRender PRIVATE Live/Core)
    target_compile_definitions(ShedLiveRender PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_USE_FLAC=1
        JUCE_USE_OGGVORBIS=1)
    target_link_libraries(ShedLiveRender PRIVATE
        juce::juce_audio_formats
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
endif()

#==============================================================================
# ASIO (Windows). JUCE needs Steinberg's ASIO SDK for this, and it isn't in the repo.
#   cmake -B build -A x64 -DSHED_ASIO=ON -DASIO_SDK_DIR=C:/path/to/asiosdk
# ASIO_SDK_DIR is the folder that contains common/iasiodrv.h.
#==============================================================================
option(SHED_ASIO "Enable ASIO on Windows (needs the Steinberg ASIO SDK)" OFF)
set(ASIO_SDK_DIR "" CACHE PATH "Path to the Steinberg ASIO SDK")

if(WIN32 AND SHED_ASIO AND SHED_BUILD_GUI)
    if(NOT EXISTS "${ASIO_SDK_DIR}/common/iasiodrv.h")
        message(FATAL_ERROR "SHED_ASIO is on but ${ASIO_SDK_DIR}/common/iasiodrv.h wasn't found. Set ASIO_SDK_DIR.")
    endif()
    foreach(app Shed ShedLive)
        target_compile_definitions(${app} PRIVATE JUCE_ASIO=1)
        target_include_directories(${app} PRIVATE "${ASIO_SDK_DIR}/common")
    endforeach()
    message(STATUS "ASIO enabled (SDK: ${ASIO_SDK_DIR})")
endif()
