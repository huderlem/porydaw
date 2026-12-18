cmake_minimum_required(VERSION 3.21)
project(porydaw VERSION 1.4.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# AddressSanitizer build for the harness sweep (tools/run_checks.sh): memory
# bugs abort with a stack trace instead of corrupting silently. GCC/Clang
# only. Use a separate build dir, e.g.:
#   cmake -B build-asan -DPORYDAW_ASAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
#
# For every build type but Debug, the C++ compiles at -O1 and everything at
# -g1 (these come after CMAKE_<LANG>_FLAGS_<CONFIG> on the command line, so
# they win). A Debug ASAN build keeps -O0 -g, for debugging with locals. At -O2 -g, GCC's variable tracking chokes on the multi-thousand-line
# harness functions ("variable tracking size limit exceeded", then a retry):
# one harness file took 46 s instead of 11 s and a cold build 114 s instead
# of 44 s. ASAN instruments the same accesses at any -O level, and -g1 keeps
# the function names and line numbers its stack traces need; only local-
# variable inspection in a debugger is lost. The C sources (poryaaaa,
# miniaudio, stb_vorbis, miniz) keep the build type's -O level: they compile
# quickly at any level and are the hot audio/decode paths.
option(PORYDAW_ASAN "Build with AddressSanitizer" OFF)
if(PORYDAW_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer
        $<$<NOT:$<CONFIG:Debug>>:-g1>
        $<$<AND:$<NOT:$<CONFIG:Debug>>,$<COMPILE_LANGUAGE:CXX,OBJCXX>>:-O1>)
    add_link_options(-fsanitize=address)
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets)

# Scripting/plugins (docs/scripting/PLAN.md): the JavaScript host lives in
# Qt6::Qml (QJSEngine only; no Qt Quick). OFF drops the module and every
# src/scripting/ source so the app still builds against a Widgets-only Qt
# (Ubuntu's qt6-base-dev without qt6-declarative-dev).
option(PORYDAW_SCRIPTING "Embed the JavaScript plugin host (needs Qt6::Qml)" ON)
if(PORYDAW_SCRIPTING)
    find_package(Qt6 REQUIRED COMPONENTS Qml)
endif()

# ---- poryaaaa engine core (statically linked) ----
# MIT, except m4a_psg (MPL 2.0, from mGBA) and m4a_resampler (LGPL 2.1, from
# blip_buf); see external/poryaaaa/THIRD_PARTY_LICENSES.md. The sequencer,
# song parser and cry player (m4a_sequencer/m4a_song/m4a_cry) are not built:
# porydaw drives the engine's MIDI-style entry points from its own timeline
# (m4a_seq_estimate charges the CPU cost of those events, from the
# sequencer's header only).
set(PORYAAAA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/poryaaaa)
add_library(poryaaaa_engine STATIC
    ${PORYAAAA_DIR}/plugin/m4a_engine.c
    ${PORYAAAA_DIR}/plugin/m4a_channel.c
    ${PORYAAAA_DIR}/plugin/m4a_tables.c
    ${PORYAAAA_DIR}/plugin/m4a_mixer.c
    ${PORYAAAA_DIR}/plugin/m4a_hq_mixer.c
    ${PORYAAAA_DIR}/plugin/m4a_resampler.c
    ${PORYAAAA_DIR}/plugin/m4a_gba.c
    ${PORYAAAA_DIR}/plugin/m4a_psg.c
    ${PORYAAAA_DIR}/plugin/m4a_seq_estimate.c
    ${PORYAAAA_DIR}/plugin/voicegroup_loader.c
)
target_include_directories(poryaaaa_engine PUBLIC ${PORYAAAA_DIR}/plugin)
if(UNIX)
    target_link_libraries(poryaaaa_engine PUBLIC m)
endif()

# MIDI keyboard input (docs/midi-input/PLAN.md): vendored RtMidi 6.0.0
# (external/rtmidi/LICENSES.md) with one native backend per platform. A
# missing backend (Linux without libasound2-dev) still builds, on RtMidi's
# dummy API, and the Settings → MIDI page says so. OFF compiles RtMidi out
# entirely; MidiInput then reports no backend.
option(PORYDAW_MIDI "MIDI keyboard input (vendored RtMidi)" ON)
if(PORYDAW_MIDI)
    add_library(rtmidi STATIC
        external/rtmidi/RtMidi.cpp
        external/rtmidi/RtMidi.h
    )
    target_include_directories(rtmidi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external/rtmidi)
    if(WIN32)
        target_compile_definitions(rtmidi PRIVATE __WINDOWS_MM__)
        # Port names without RtMidi's appended device index, which shifts as
        # devices come and go; MidiInput numbers same-named ports itself.
        # PUBLIC so midiinput.cpp can check it.
        target_compile_definitions(rtmidi PUBLIC RTMIDI_DO_NOT_ENSURE_UNIQUE_PORTNAMES)
        target_link_libraries(rtmidi PUBLIC winmm)
    elseif(APPLE)
        target_compile_definitions(rtmidi PRIVATE __MACOSX_CORE__)
        find_library(COREMIDI_FRAMEWORK CoreMIDI REQUIRED)
        find_library(COREAUDIO_FRAMEWORK CoreAudio REQUIRED)
        find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
        target_link_libraries(rtmidi PUBLIC
            ${COREMIDI_FRAMEWORK}
            ${COREAUDIO_FRAMEWORK}
            ${COREFOUNDATION_FRAMEWORK}
        )
    else()
        find_package(ALSA)
        if(ALSA_FOUND)
            target_compile_definitions(rtmidi PRIVATE __LINUX_ALSA__)
            find_package(Threads REQUIRED)
            target_link_libraries(rtmidi PUBLIC ALSA::ALSA Threads::Threads)
        else()
            message(WARNING "ALSA development files not found (install libasound2-dev); "
                            "building without MIDI input devices (RtMidi dummy API)")
            target_compile_definitions(rtmidi PRIVATE __RTMIDI_DUMMY__)
        endif()
    endif()
endif()

# ---- porydaw application ----
qt_add_library(porydaw_app STATIC
    src/mainwindow.cpp
    src/mainwindow.h
    src/songsession.h
    src/ui/layout.cpp
    src/ui/layout.h
    src/ui/companionwidget.cpp
    src/ui/companionwidget.h
    src/ui/typography.cpp
    src/ui/typography.h
    # Editable swatches and color policy stay separate from Qt runtime mapping;
    # paint code consumes only fully resolved roles.
    src/ui/theme/theme.h
    src/ui/theme/themeruntime.cpp
    src/ui/theme/themeruntime.h
    src/ui/theme/theme_roles.h
    src/ui/theme/color_math.cpp
    src/ui/theme/color_math.h
    src/ui/theme/presetcolors.h
    src/ui/theme/trackidentitycolors.h
    src/ui/theme/trackidentitycolors.cpp
    src/ui/theme/themeresolver.cpp
    src/ui/theme/themeresolver.h
    src/ui/theme/themecontroller.cpp
    src/ui/theme/themecontroller.h
    src/ui/theme/oklchpicker.cpp
    src/ui/theme/oklchpicker.h
    src/ui/theme/themepage.cpp
    src/ui/theme/themepage.h

    src/audio/audiodeviceconfig.h
    src/audio/audioengine.cpp
    src/audio/audiotap.cpp
    src/audio/audiotap.h
    src/audio/audioengine.h
    src/audio/auditionslots.cpp
    src/audio/auditionslots.h
    src/audio/midiinput.cpp
    src/audio/midiinput.h
    src/audio/mcu.cpp
    src/audio/mcu.h
    src/audio/midiroutes.cpp
    src/audio/midiroutes.h
    src/audio/metronome.cpp
    src/audio/metronome.h
    src/audio/miniaudio_impl.c
    src/audio/stb_vorbis_impl.c
    src/audio/cpuprofile.cpp
    src/audio/cpuprofile.h
    src/audio/wavexport.cpp
    src/audio/wavexport.h
    src/audio/sampledata.h
    src/audio/sampledsp.cpp
    src/audio/sampledsp.h
    src/audio/sampleimport.cpp
    src/audio/sampleimport.h
    src/audio/sampledoc.cpp
    src/audio/sampledoc.h
    src/audio/samplewav.cpp
    src/audio/samplewav.h
    src/audio/sf2reader.cpp
    src/audio/sf2reader.h
    src/core/clickgrid.cpp
    src/core/clickgrid.h
    src/core/mid2agbtables.cpp
    src/core/mid2agbtables.h
    src/core/miditimeline.cpp
    src/core/miditimeline.h
    src/core/noteid.h
    src/core/captureevent.h
    src/core/recordingtake.cpp
    src/core/recordingtake.h
    src/core/ripplescope.h
    src/core/smf.cpp
    src/core/smf.h
    src/core/songdocument.cpp
    src/core/songdocument.h
    src/core/chord.cpp
    src/core/chord.h
    src/core/songkey.cpp
    src/core/songkey.h
    src/core/timelineplayer.cpp
    src/core/timelineplayer.h
    src/core/velocitymodel.cpp
    src/core/velocitymodel.h
    src/core/midiimport.cpp
    src/core/midiimport.h
    src/core/noteends.cpp
    src/core/noteends.h
    src/project/decompproject.cpp
    src/project/decompproject.h
    src/project/songregistry.cpp
    src/project/songregistry.h
    src/project/songsmk.cpp
    src/project/songsmk.h
    src/project/samplereg.cpp
    src/project/samplereg.h
    src/project/bundlearchive.cpp
    src/project/bundlearchive.h
    src/project/bundleexport.cpp
    src/project/bundleexport.h
    src/project/bundleimport.cpp
    src/project/bundleimport.h
    src/project/bundlesources.cpp
    src/project/bundlesources.h
    src/project/songbundle.cpp
    src/project/songbundle.h
    src/project/miniz_impl.c
    src/project/sidecar.cpp
    src/project/sidecar.h
    src/project/voicegroupsource.cpp
    src/project/voicegroupsource.h
    src/ui/m4asemantics.cpp
    src/ui/m4asemantics.h
    src/ui/applicationstartup.cpp
    src/ui/applicationstartup.h
    src/ui/newsongwizard.cpp
    src/ui/newsongwizard.h
    src/ui/sampleeditordialog.cpp
    src/ui/sampleeditordialog.h
    src/ui/sf2zonepicker.cpp
    src/ui/sf2zonepicker.h
    src/ui/waveformview.cpp
    src/ui/waveformview.h
    src/ui/samplepicker.cpp
    src/ui/samplepicker.h
    src/ui/voicegroupbrowser.cpp
    src/ui/voicegroupbrowser.h
    src/ui/keymap.cpp
    src/ui/keymap.h
    src/ui/keyboardshortcutspage.cpp
    src/ui/keyboardshortcutspage.h
    src/ui/enginesettings.cpp
    src/ui/enginesettings.h
    src/ui/audiosettingspage.cpp
    src/ui/audiosettingspage.h
    src/ui/midisettingspage.cpp
    src/ui/midisettingspage.h
    src/ui/virtualkeyboardwindow.cpp
    src/ui/virtualkeyboardwindow.h
    src/ui/appearancesettingspage.cpp
    src/ui/appearancesettingspage.h
    src/ui/settingsdialog.cpp
    src/ui/settingsdialog.h
    src/ui/bundleimportdialog.cpp
    src/ui/bundleimportdialog.h
    src/ui/songsettingsdialog.cpp
    src/ui/songsettingsdialog.h
    src/ui/keypickerdialog.cpp
    src/ui/keypickerdialog.h
    src/ui/cpupanel.cpp
    src/ui/cpubudget.h
    src/ui/cpupanel.h
    src/ui/polyphonypanel.cpp
    src/ui/polyphonypanel.h
    src/ui/songlistpanel.cpp
    src/ui/songlistpanel.h
    src/ui/songviewmodel.cpp
    src/ui/songviewmodel.h
    src/ui/timelinesurface.cpp
    src/ui/timelinesurface.h
    src/ui/velocityaxis.cpp
    src/ui/velocityaxis.h
    src/ui/velocitygesturemodel.cpp
    src/ui/velocitygesturemodel.h
    src/ui/contextmenu.cpp
    src/ui/contextmenu.h
    src/ui/songview.cpp
    src/ui/songview.h
    src/ui/playheadoverlay.cpp
    src/ui/playheadoverlay.h
    src/ui/eventlistview.cpp
    src/ui/eventlistview.h
    src/ui/viewsidecar.cpp
    src/ui/viewsidecar.h
)
if(APPLE)
    target_sources(porydaw_app PRIVATE
        src/ui/playheadrenderer_macos.mm
    )
    target_compile_definitions(porydaw_app PUBLIC PORYDAW_USE_DIRECT_PLAYHEAD)
    find_library(APPKIT_FRAMEWORK AppKit REQUIRED)
    find_library(QUARTZCORE_FRAMEWORK QuartzCore REQUIRED)
    target_link_libraries(porydaw_app PRIVATE
        ${APPKIT_FRAMEWORK}
        ${QUARTZCORE_FRAMEWORK}
    )
endif()
if(UNIX AND NOT APPLE)
    # The Virtual MIDI Keyboard rewrites its X11 window type under WSLg
    # (virtualkeyboardwindow.cpp), which needs libxcb's headers
    # (libxcb1-dev). Optional: without them that window is unreachable under
    # WSLg only, and every other desktop is unaffected.
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(XCB QUIET IMPORTED_TARGET xcb)
    endif()
    if(XCB_FOUND)
        target_compile_definitions(porydaw_app PRIVATE PORYDAW_HAVE_XCB)
        target_link_libraries(porydaw_app PRIVATE PkgConfig::XCB)
    else()
        message(STATUS "libxcb development files not found (install libxcb1-dev); "
                       "the Virtual MIDI Keyboard will not take input under WSLg")
    endif()
endif()
target_include_directories(porydaw_app PUBLIC
    src
    ${PORYAAAA_DIR}/third_party
    external/dr_libs
    external/stb
    external/miniz
)
# miniz (song bundles): no stdio (all file I/O goes through Qt, miniz only
# sees memory buffers), no time (entries carry fixed timestamps so identical
# exports are byte-identical), no zlib-compatible names (Qt may link zlib).
# PUBLIC so harnesses that include miniz.h see the same configuration.
target_compile_definitions(porydaw_app PUBLIC
    MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
# The project() version is the single source of truth (docs/RELEASING.md);
# release CI refuses a tag that doesn't match it.
target_compile_definitions(porydaw_app PUBLIC
    PORYDAW_VERSION="${PROJECT_VERSION}")
target_link_libraries(porydaw_app PUBLIC Qt6::Widgets poryaaaa_engine)
if(PORYDAW_SCRIPTING)
    target_compile_definitions(porydaw_app PUBLIC PORYDAW_SCRIPTING)
    target_link_libraries(porydaw_app PUBLIC Qt6::Qml)
    target_sources(porydaw_app PRIVATE
        src/scripting/pluginmanifest.cpp
        src/scripting/pluginmanifest.h
        src/scripting/scripthost.cpp
        src/scripting/scripthost.h
        src/scripting/scriptapi.cpp
        src/scripting/scriptapi.h
        src/scripting/scriptconsole.cpp
        src/scripting/scriptconsole.h
        src/scripting/pluginspage.cpp
        src/scripting/pluginspage.h
        src/scripting/scriptwidgets.cpp
        src/scripting/scriptwidgets.h
        src/scripting/scriptmenus.cpp
        src/scripting/scriptmenus.h
    )
    qt_add_resources(porydaw_app "scripting_prelude"
        PREFIX "/scripting"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting"
        FILES src/scripting/prelude.js
    )
endif()
if(PORYDAW_MIDI)
    target_compile_definitions(porydaw_app PUBLIC PORYDAW_MIDI)
    target_link_libraries(porydaw_app PRIVATE rtmidi)
endif()
if(WIN32)
    target_sources(porydaw_app PRIVATE src/ui/playheadrenderer_dcomp.cpp)
    target_compile_definitions(porydaw_app PUBLIC PORYDAW_USE_DIRECT_PLAYHEAD)
    target_link_libraries(porydaw_app PRIVATE d2d1 d3d11 dcomp dxgi)
endif()
if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(porydaw_app PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()

qt_add_executable(porydaw
    src/main.cpp
    src/tabcheck.cpp
    src/draftcheck.cpp
    src/eventviewcheck.cpp
    src/rollcheck.cpp
    src/rollcheckplayhead.cpp
    src/rollcheckplayhead.h
    src/viewcheck.cpp
    src/roundtrip.cpp
    src/editcheck.cpp
    src/noteidcheck.cpp
    src/savecheck.cpp
    src/onboardcheck.cpp
    src/vgcheck.cpp
    src/vgsavecheck.cpp
    src/exportcheck.cpp
    src/loopcheck.cpp
    src/polycheck.cpp
    src/cpucheck.cpp
    src/cpuprofilecheck.cpp
    src/markercheck.cpp
    src/chordcheck.cpp
    src/primecheck.cpp
    src/xcmdcheck.cpp
    src/smfcheck.cpp
    src/transportcheck.cpp
    src/audiocheck.cpp
    src/mkcheck.cpp
    src/ignorecheck.cpp
    src/bundlecheck.cpp
    src/bundlecheckfixtures.h
    src/bundleexportcheck.cpp
    src/bundleimportcheck.cpp
    src/bundletabcheck.cpp
    src/samplecheck.cpp
    src/sessioncheck.cpp
    src/settingscheck.cpp
    src/keymapcheck.cpp
    src/midicheck.cpp
    src/metrocheck.cpp
    src/reccheck.cpp
    src/vkeycheck.cpp
    src/velcheck.cpp
    resources/fonts.qrc
)
if(PORYDAW_SCRIPTING)
    target_sources(porydaw PRIVATE src/scriptcheck.cpp)
endif()
if(APPLE)
    target_sources(porydaw PRIVATE
        src/rollcheckplayhead_macos.mm
    )
endif()
qt_add_resources(porydaw "app_icon"
    PREFIX "/icons"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    FILES
        resources/porydaw-16.png
        resources/porydaw-32.png
        resources/porydaw-48.png
        resources/porydaw-128.png
        resources/porydaw-256.png
)
qt_add_resources(porydaw "cursor_images"
    PREFIX "/cursors"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    FILES
        resources/left-drag.png
        resources/left-drag@2x.png
        resources/pencil.png
        resources/pencil@2x.png
        resources/right-drag.png
        resources/right-drag@2x.png
)
target_link_libraries(porydaw PRIVATE porydaw_app)
if(WIN32)
    # Stage the Qt DLLs beside porydaw.exe so the build tree runs directly.
    # Static Qt links everything into the exe, leaving windeployqt nothing
    # to stage — it fails with "does not seem to be a Qt executable" — so
    # the step only runs against a shared Qt. The imported windeployqt
    # target ships with Qt 6.3+; without it the build still succeeds and
    # the DLLs must come from PATH.
    get_target_property(porydaw_qt_core_type Qt6::Core TYPE)
    if(porydaw_qt_core_type STREQUAL "STATIC_LIBRARY")
        # Nothing to deploy.
    elseif(TARGET Qt6::windeployqt)
        add_custom_command(TARGET porydaw POST_BUILD
            COMMAND Qt6::windeployqt
                    --no-translations
                    --no-opengl-sw
                    --no-system-d3d-compiler
                    "$<TARGET_FILE:porydaw>"
            VERBATIM
        )
    else()
        message(WARNING "Qt6::windeployqt not available (needs Qt >= 6.3); "
                        "porydaw.exe will need the Qt DLLs on PATH")
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    # Font and theme checks link the real application library but stay out of
    # the shipping executable and its command-line surface.
    qt_add_executable(porydaw_themechecks
        src/ui/theme/themechecks_main.cpp
        src/fontcheck.cpp
        src/ui/theme/themecheck.cpp
        src/ui/theme/themecheck.h
        resources/fonts.qrc
    )
    target_link_libraries(porydaw_themechecks PRIVATE porydaw_app)

    add_test(NAME porydaw_theme_checks
             COMMAND porydaw_themechecks --themecheck)
    add_test(NAME porydaw_fontcheck
             COMMAND porydaw_themechecks --fontcheck)
    add_test(NAME porydaw_darkbase_check
             COMMAND porydaw_themechecks --darkbasecheck)
    set_tests_properties(porydaw_theme_checks porydaw_darkbase_check
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # fontcheck runs on the native platform on Windows so it exercises the
    # real font stack the TTF hinting targets; everywhere else offscreen
    # keeps headless runs (CI, WSL) working.
    if(NOT WIN32)
        set_tests_properties(porydaw_fontcheck
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()

if(WIN32)
    set_target_properties(porydaw PROPERTIES WIN32_EXECUTABLE TRUE)
    # Embeds resources/porydaw.ico as the executable's Explorer/taskbar icon.
    target_sources(porydaw PRIVATE resources/porydaw.rc)
    target_link_libraries(porydaw_app PRIVATE dwmapi)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # MinGW: statically link libgcc/libstdc++/winpthread so the exe
        # doesn't depend on libgcc_s_seh-1.dll etc. at runtime.
        target_link_options(porydaw PRIVATE -static)
    endif()
endif()
if(APPLE)
    set_target_properties(porydaw PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_GUI_IDENTIFIER com.huderlem.porydaw
        MACOSX_BUNDLE_ICON_FILE porydaw.icns)
    target_sources(porydaw PRIVATE resources/porydaw.icns)
    set_source_files_properties(resources/porydaw.icns PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
endif()

# ---- Offline render CLI (development/testing: parity vs poryaaaa_render) ----
add_executable(porydaw_render_cli
    tools/porydaw_render_cli.cpp
    src/core/clickgrid.cpp
    src/core/mid2agbtables.cpp
    src/core/miditimeline.cpp
    src/core/smf.cpp
    src/core/timelineplayer.cpp
)
target_include_directories(porydaw_render_cli PRIVATE src)
target_link_libraries(porydaw_render_cli PRIVATE Qt6::Core poryaaaa_engine)
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(porydaw_render_cli PRIVATE -static)
endif()
