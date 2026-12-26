cmake_minimum_required(VERSION 3.25)
project(sydrahynth VERSION 0.2.0 LANGUAGES C CXX)  # the one place the version is set: bundle, UI and changelog follow it

# generated/BuildInfo.h: the version and the git description of the build (tag, commits since, hash, -dirty).
set(HYDRA_BUILD_INFO ${CMAKE_BINARY_DIR}/generated/BuildInfo.h)
set(HYDRA_BUILD_INFO_COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${HYDRA_BUILD_INFO} -DVERSION=${PROJECT_VERSION}
    -P ${CMAKE_SOURCE_DIR}/cmake/BuildInfo.cmake)
execute_process(COMMAND ${HYDRA_BUILD_INFO_COMMAND})  # so the file exists before anything compiles
add_custom_target(HydraBuildInfo ALL COMMAND ${HYDRA_BUILD_INFO_COMMAND} BYPRODUCTS ${HYDRA_BUILD_INFO})

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# The plugin is a shared library, so everything linked into it must be PIC.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# Dynarmic (vendored, patched: see patches/). Only the A32 frontend is needed.
set(DYNARMIC_FRONTENDS "A32" CACHE STRING "" FORCE)
set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
add_subdirectory(external/dynarmic EXCLUDE_FROM_ALL)

add_library(hydra_core STATIC
    src/a5_peripherals.cpp
    src/a5pack.cpp
    src/bus.cpp
    src/arm_system.cpp
    src/cp15.cpp
    src/cortex_m3.cpp
    src/cpu.cpp
    src/dsp_block.cpp
    src/dsp_core.cpp
    src/effects_rack.cpp
    src/emulator.cpp
    src/fx_dsp.cpp
    src/i2c.cpp
    src/machine.cpp
    src/nor_flash.cpp
    src/front_panel.cpp
    src/oled.cpp
    src/panel_mcu.cpp
    src/patch_bank.cpp
    src/patch_library.cpp
    src/spi.cpp
    src/stm32.cpp
    src/sysex.cpp
    src/threads.cpp
    src/tone_generator.cpp
    src/wave_rom.cpp
)
# (An x86-64 build on an Apple Silicon Mac, run under Rosetta, names its target in CMAKE_OSX_ARCHITECTURES.)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
    target_sources(hydra_core PRIVATE src/dsp_jit.cpp)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    # AArch64 translator, written with oaknut (the assembler Dynarmic's arm64 backend uses, MIT licensed).
    target_sources(hydra_core PRIVATE src/dsp_jit_a64.cpp)
    target_link_libraries(hydra_core PRIVATE merry::oaknut)
endif()
target_include_directories(hydra_core PUBLIC src)
target_include_directories(hydra_core SYSTEM PUBLIC ${Boost_INCLUDE_DIRS} ${Boost_INCLUDE_DIR})
target_link_libraries(hydra_core PUBLIC dynarmic merry::mcl)
# Dynarmic only creates this target for x86-64 hosts. The DSP JIT and the
# ARM guest emulator do not need it on other architectures.
if (TARGET xbyak::xbyak)
    target_link_libraries(hydra_core PRIVATE xbyak::xbyak)
endif()
# Same Xbyak configuration as Dynarmic: its inline functions are shared (ODR).
target_compile_definitions(hydra_core PRIVATE XBYAK_STRICT_CHECK_MEM_REG_SIZE=0)
target_compile_options(hydra_core PRIVATE -Wall -Wextra)

add_executable(hydraboot tools/hydraboot.cpp)
target_link_libraries(hydraboot PRIVATE hydra_core)
target_compile_options(hydraboot PRIVATE -Wall -Wextra)

add_executable(armdis tools/armdis.cpp)
target_link_libraries(armdis PRIVATE hydra_core)

add_executable(dspjittest tools/dspjittest.cpp)
target_link_libraries(dspjittest PRIVATE hydra_core)
target_compile_options(dspjittest PRIVATE -Wall -Wextra)

add_executable(dsptest tools/dsptest.cpp)
target_link_libraries(dsptest PRIVATE hydra_core)
target_compile_options(dsptest PRIVATE -Wall -Wextra)

add_executable(waverom tools/waverom.cpp)
target_link_libraries(waverom PRIVATE hydra_core)

add_executable(panelboot tools/panelboot.cpp)
target_link_libraries(panelboot PRIVATE hydra_core)
target_compile_options(panelboot PRIVATE -Wall -Wextra)

add_executable(emurun tools/emurun.cpp)
target_link_libraries(emurun PRIVATE hydra_core)
target_compile_options(emurun PRIVATE -Wall -Wextra)

add_executable(patchlibrarytest tools/patchlibrarytest.cpp)
target_link_libraries(patchlibrarytest PRIVATE hydra_core)
target_compile_options(patchlibrarytest PRIVATE -Wall -Wextra)

add_executable(initbodytest tools/initbodytest.cpp)
target_link_libraries(initbodytest PRIVATE hydra_core)
target_compile_options(initbodytest PRIVATE -Wall -Wextra)

add_executable(paneldiag tools/paneldiag.cpp)
target_link_libraries(paneldiag PRIVATE hydra_core)
target_compile_options(paneldiag PRIVATE -Wall -Wextra)

add_executable(encoderstats tools/encoderstats.cpp)
target_link_libraries(encoderstats PRIVATE hydra_core)
target_compile_options(encoderstats PRIVATE -Wall -Wextra)

add_executable(bootdiagtest tools/bootdiagtest.cpp)
target_link_libraries(bootdiagtest PRIVATE hydra_core)
target_compile_options(bootdiagtest PRIVATE -Wall -Wextra)

add_executable(loadnosavetest tools/loadnosavetest.cpp)
target_link_libraries(loadnosavetest PRIVATE hydra_core)
target_compile_options(loadnosavetest PRIVATE -Wall -Wextra)

add_executable(flashimagetest tools/flashimagetest.cpp)
target_link_libraries(flashimagetest PRIVATE hydra_core)
target_compile_options(flashimagetest PRIVATE -Wall -Wextra)

add_executable(panelstoretest tools/panelstoretest.cpp)
target_link_libraries(panelstoretest PRIVATE hydra_core)
target_compile_options(panelstoretest PRIVATE -Wall -Wextra)

add_executable(banksavetest tools/banksavetest.cpp)
target_link_libraries(banksavetest PRIVATE hydra_core)
target_compile_options(banksavetest PRIVATE -Wall -Wextra)

add_executable(knobprobe tools/knobprobe.cpp)
target_link_libraries(knobprobe PRIVATE hydra_core)
target_compile_options(knobprobe PRIVATE -Wall -Wextra)

add_executable(cvprobe tools/cvprobe.cpp)
target_link_libraries(cvprobe PRIVATE hydra_core)

add_executable(patchbanktest tools/patchbanktest.cpp)
target_link_libraries(patchbanktest PRIVATE hydra_core)
target_compile_options(patchbanktest PRIVATE -Wall -Wextra)

# The plugin (needs JUCE in external/JUCE: scripts/fetch-deps.sh).
option(HYDRA_BUILD_PLUGIN "Build the VST3/LV2/standalone plugin" ON)
if (HYDRA_BUILD_PLUGIN AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt)
    add_subdirectory(external/JUCE EXCLUDE_FROM_ALL)
    juce_add_plugin(HYDRASCHMERZ
        PRODUCT_NAME "HYDRASCHMERZ"
        COMPANY_NAME "SCHMERZPUNKT"
        PLUGIN_MANUFACTURER_CODE Sydr
        PLUGIN_CODE Sdhy
        FORMATS VST3 LV2 Standalone
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        VST3_CATEGORIES Instrument Synth
        LV2URI "urn:sydrahynth:plugin"
        COPY_PLUGIN_AFTER_BUILD FALSE)
    # The panel artwork (plugin/assets), compiled into the plugin.
    juce_add_binary_data(HydraAssets NAMESPACE HydraAssets HEADER_NAME HydraAssets.h SOURCES
        plugin/assets/panel_texture.png plugin/assets/encoder_body.png plugin/assets/encoder_ring.png
        plugin/assets/knob_base.png plugin/assets/knob_pointer.png plugin/assets/pad_cap.png plugin/assets/pad_pink.png plugin/assets/pad_cyan.png plugin/assets/pad_blue.png
        plugin/assets/jack.png plugin/assets/logo.svg)
    target_sources(HYDRASCHMERZ PRIVATE
        plugin/HydraProcessor.cpp
        plugin/HydraEditor.cpp
        plugin/PanelView.cpp
        plugin/LibraryBrowser.cpp)
    target_include_directories(HYDRASCHMERZ PRIVATE plugin ${CMAKE_BINARY_DIR}/generated)
    add_dependencies(HYDRASCHMERZ HydraBuildInfo)
    target_compile_definitions(HYDRASCHMERZ PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(HYDRASCHMERZ
        PRIVATE hydra_core HydraAssets juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags)
    target_compile_options(HYDRASCHMERZ PRIVATE -Wall -Wextra)

    # Headless host that loads the built VST3 (tools/plugintest.cpp).
    juce_add_console_app(plugintest PRODUCT_NAME "plugintest")
    target_sources(plugintest PRIVATE tools/plugintest.cpp)
    target_compile_definitions(plugintest PRIVATE
        JUCE_PLUGINHOST_VST3=1
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0)
    target_link_libraries(plugintest PRIVATE hydra_core juce::juce_audio_processors juce::juce_audio_formats
        juce::juce_recommended_config_flags)

    # Opens the plugin's editor headlessly and writes PNG snapshots (tools/uisnapshot.cpp).
    add_executable(uisnapshot tools/uisnapshot.cpp plugin/HydraProcessor.cpp plugin/HydraEditor.cpp plugin/PanelView.cpp plugin/LibraryBrowser.cpp)
    target_include_directories(uisnapshot PRIVATE plugin ${CMAKE_BINARY_DIR}/generated)
    add_dependencies(uisnapshot HydraBuildInfo)
    target_compile_definitions(uisnapshot PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="HYDRASCHMERZ" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(uisnapshot PRIVATE hydra_core HydraAssets juce::juce_audio_processors juce::juce_audio_utils juce::juce_gui_basics juce::juce_recommended_config_flags)

    # Timing tests: MIDI timestamps and host clock (tools/synctest.cpp).
    add_executable(synctest tools/synctest.cpp plugin/HydraProcessor.cpp plugin/HydraEditor.cpp plugin/PanelView.cpp plugin/LibraryBrowser.cpp)
    target_include_directories(synctest PRIVATE plugin ${CMAKE_BINARY_DIR}/generated)
    add_dependencies(synctest HydraBuildInfo)
    target_compile_definitions(synctest PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="HYDRASCHMERZ" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(synctest PRIVATE hydra_core HydraAssets juce::juce_audio_processors juce::juce_audio_utils juce::juce_gui_basics juce::juce_recommended_config_flags)
endif()


add_executable(dsp_start_race tools/dsp_start_race.cpp)
target_link_libraries(dsp_start_race PRIVATE hydra_core)
