# Wave Lab 0.1 -- CLAP, VST3 and AUv2 from one implementation.
#
# The Makefile beside this file still builds the Linux LV2 plugin and its X11
# GUI, and remains the reference build. This adds the formats that LV2 cannot
# reach: VST3 everywhere, and Audio Units on macOS.
#
# HOW IT WORKS. clap-wrapper's "clap-first" model compiles the plugin once into
# a static library and then projects that same library into each format, so the
# VST3 and the AU are not ports -- they are the same object code behind a
# different host-facing shim. Combined with wavelab_clap.c driving the DSP
# through wavelab.c's own vtable, the audio path is identical in all four
# formats by construction rather than by discipline. claptest.c is the proof.
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#
# Everything is downloaded at configure time (CPM), so the first configure needs
# network and a few minutes; after that it is cached under build/.
#
# To use SDKs you already have on disk instead:
#   cmake -B build -DCLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=FALSE \
#         -DCLAP_SDK_ROOT=/path/to/clap -DVST3_SDK_ROOT=/path/to/vst3sdk
#
# LICENSING, read before shipping a VST3: the Steinberg VST3 SDK is dual
# licensed GPLv3 or Steinberg's proprietary agreement. Building the VST3 target
# links it. The CLAP and the AU carry no such condition.
cmake_minimum_required(VERSION 3.21)
project(WaveLab VERSION 0.2.0 LANGUAGES C CXX)

# The AUv2 wrapper is Objective-C++, and clap-wrapper enables that language
# from inside its own subdirectory. That is too late: CMake only emits the
# compile rules for a language enabled in TOP-LEVEL scope, so the configure
# succeeds, the AUv2 target is created, and then the generate step dies with
#
#   Missing variable is: CMAKE_OBJCXX_COMPILE_OBJECT
#
# which reads like a broken CMake install and is nothing of the sort. Enabling
# both here, before clap-wrapper is pulled in, is the fix. Measured on macOS
# 13.7.8 with CMake 4.4.0 and AppleClang 14.
if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ---- the DSP + CLAP implementation, as a static library -----------------
#
# wavelab.c is the same file the LV2 plugin is built from, unmodified. It is
# compiled here as the DSP; wavelab_clap.c drives it.
# The GUI. wavelab_gui.c is the existing LV2 X11/cairo panel, compiled in
# unchanged; otr_view_x11.c drives it through its own vtable. On macOS neither
# applies and otr_view_cocoa.m takes its place, putting the same panel in an
# NSView -- built and rendering since 2026-08-14, in the CLAP, the VST3 and
# the AU alike.
# WAVELAB_CAIRO_STATIC points at the prefix built by build-cairo-static.sh.
# It is what makes a GUI possible on macOS at all: macOS ships neither cairo
# nor pixman and a plugin cannot ask its customers to install Homebrew.
set(WAVELAB_CAIRO_STATIC "" CACHE PATH
    "Prefix of a static cairo build (see build-cairo-static.sh)")

if(APPLE)
    if(WAVELAB_CAIRO_STATIC)
        # wavelab_gui.c compiled with OTR_GUI_CORE is the same panel with no
        # window system under it; otr_view_cocoa.m puts it in an NSView.
        set(WAVELAB_GUI_SOURCES otr_view_cocoa.m wavelab_gui.c)
    else()
        # No static cairo, no GUI -- and that is the right default. A macOS
        # build without it still produces a working AU and VST3 showing the
        # host's generic panel, which beats a plugin that will not link.
        set(WAVELAB_GUI_SOURCES)
    endif()
elseif(UNIX)
    set(WAVELAB_GUI_SOURCES otr_view_x11.c wavelab_gui.c)
else()
    set(WAVELAB_GUI_SOURCES)          # TODO: otr_view_win32.c
endif()

add_library(wavelab-impl STATIC
    wavelab_clap.c
    wavelab.c
    ${WAVELAB_GUI_SOURCES}
)
target_compile_definitions(wavelab-impl PRIVATE OTR_CLAP_EXTERNAL_ENTRY=1)
target_include_directories(wavelab-impl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# The LV2 headers are needed only for the LV2_Descriptor type that wavelab.c is
# written against. Header-only: nothing links an LV2 runtime, and no LV2 host is
# involved in a CLAP, a VST3 or an AU.
#
# They are searched for rather than assumed because the machine building the
# Audio Unit is a Mac, where LV2 is not a system package and never will be. The
# first version of this failed there with advice to run pacman.
if(NOT LV2_INCLUDE_DIR AND WAVELAB_SDK_DIR
        AND EXISTS "${WAVELAB_SDK_DIR}/lv2/core/lv2.h")
    set(LV2_INCLUDE_DIR "${WAVELAB_SDK_DIR}")
endif()
if(NOT LV2_INCLUDE_DIR)
    find_path(LV2_INCLUDE_DIR lv2/core/lv2.h)
endif()
if(LV2_INCLUDE_DIR)
    message(STATUS "WaveLab: LV2 headers at ${LV2_INCLUDE_DIR}")
    target_include_directories(wavelab-impl PRIVATE ${LV2_INCLUDE_DIR})
else()
    message(FATAL_ERROR
        "LV2 headers not found -- they are header-only and only a type "
        "definition is needed.\n"
        "  macOS : they ship beside this kit; pass -DLV2_INCLUDE_DIR=<dir "
        "containing lv2/core/lv2.h>, or put them in WAVELAB_SDK_DIR/lv2\n"
        "  Linux : install lv2 (pacman -S lv2, apt install lv2-dev)")
endif()

# SIMD. -mavx2 -mfma is what every measurement in doc/ was taken with on x86;
# Apple Silicon gets the compiler's own vectoriser, and a CPU figure from there
# does not compare directly with the Linux numbers.
include(CheckCCompilerFlag)
list(LENGTH CMAKE_OSX_ARCHITECTURES OTR_NARCH)
if(OTR_NARCH GREATER 1)
    # A universal binary compiles every source once per architecture with ONE
    # set of flags, and -mavx2 is not a thing on arm64 -- the arm64 slice fails
    # to compile. So a fat build gets no explicit SIMD, and the x86_64 slice is
    # then slower than the Linux reference and not comparable with it.
    #
    # For a release, build each architecture separately with its own flags and
    # join them with `lipo -create`, rather than taking the penalty here.
    message(WARNING
        "WaveLab: universal build (${CMAKE_OSX_ARCHITECTURES}) -- no explicit "
        "SIMD, so the x86_64 slice is slower than the documented figures. "
        "Build per-arch and lipo for a release.")
elseif(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR
       CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    message(STATUS "WaveLab: arm64 -- NEON via the compiler's vectoriser")
else()
    check_c_compiler_flag("-mavx2 -mfma" OTR_HAS_AVX2)
    if(OTR_HAS_AVX2)
        target_compile_options(wavelab-impl PRIVATE -mavx2 -mfma)
        message(STATUS "WaveLab: AVX2 + FMA")
    else()
        message(WARNING "WaveLab: no AVX2 -- slower, and not comparable "
                        "with the documented measurements")
    endif()
endif()

if(NOT MSVC)
    target_compile_options(wavelab-impl PRIVATE -Wall -Wextra)
endif()

# ---- the panel's own dependencies ---------------------------------------
if(WAVELAB_GUI_SOURCES AND APPLE)
    # The core draws with no window system; the Cocoa view presents it.
    set_source_files_properties(wavelab_gui.c PROPERTIES
                                COMPILE_DEFINITIONS OTR_GUI_CORE=1)
    # The PARENT of the cairo directory, not the cairo directory itself: the
    # sources say #include <cairo/cairo.h>, and cairo installs its headers into
    # $PREFIX/include/cairo/. Pointing at .../include/cairo makes <cairo.h>
    # findable and <cairo/cairo.h> -- the spelling actually used -- not.
    # (On Linux this works by accident: pkg-config hands over /usr/include/cairo
    # and the /usr/include half of the pair is a default search path.)
    target_include_directories(wavelab-impl PRIVATE
                               ${WAVELAB_CAIRO_STATIC}/include
                               ${WAVELAB_CAIRO_STATIC}/include/cairo)
    # Order matters for static archives: cairo needs pixman and png, png needs
    # zlib. zlib is a system library on macOS, so it stays dynamic.
    target_link_libraries(wavelab-impl PUBLIC
        ${WAVELAB_CAIRO_STATIC}/lib/libcairo.a
        ${WAVELAB_CAIRO_STATIC}/lib/libpixman-1.a
        ${WAVELAB_CAIRO_STATIC}/lib/libpng16.a
        z
        "-framework Cocoa" "-framework CoreGraphics"
        "-framework CoreText" "-framework CoreFoundation")
    message(STATUS "WaveLab: GUI enabled (Cocoa + static cairo at "
                   "${WAVELAB_CAIRO_STATIC})")
elseif(WAVELAB_GUI_SOURCES AND UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WLGUI REQUIRED cairo x11 xext)
    target_include_directories(wavelab-impl PRIVATE ${WLGUI_INCLUDE_DIRS})
    target_link_libraries(wavelab-impl PUBLIC ${WLGUI_LIBRARIES})
    target_link_directories(wavelab-impl PUBLIC ${WLGUI_LIBRARY_DIRS})
    target_compile_definitions(wavelab-impl PRIVATE OTR_HAVE_GUI=1)
    message(STATUS "WaveLab: GUI enabled (X11 + cairo)")
else()
    message(STATUS "WaveLab: no GUI in this build -- host generic panel")
endif()

# ---- clap-wrapper --------------------------------------------------------
include(FetchContent)
set(CLAP_WRAPPER_BUILD_AUV2 TRUE CACHE BOOL "build the AUv2 wrapper")

# OFFLINE BUILD. Point this at a directory holding clap-wrapper, clap, vst3sdk
# and AudioUnitSDK and nothing is downloaded at all:
#
#   cmake -B build -DWAVELAB_SDK_DIR=/path/to/sdks
#
# This exists because the machine that has to build the Audio Unit is not
# necessarily the machine with a network connection, and "configure needs the
# internet" is a poor thing to discover on the far side of a USB stick.
set(WAVELAB_SDK_DIR "" CACHE PATH
    "Directory of pre-downloaded SDKs: clap-wrapper, clap, vst3sdk, AudioUnitSDK")

if(WAVELAB_SDK_DIR)
    foreach(sdk clap-wrapper clap vst3sdk)
        if(NOT EXISTS "${WAVELAB_SDK_DIR}/${sdk}")
            message(FATAL_ERROR
                "WAVELAB_SDK_DIR is set but ${WAVELAB_SDK_DIR}/${sdk} is missing.")
        endif()
    endforeach()
    if(APPLE AND NOT EXISTS "${WAVELAB_SDK_DIR}/AudioUnitSDK")
        message(FATAL_ERROR "AUv2 needs ${WAVELAB_SDK_DIR}/AudioUnitSDK")
    endif()

    set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES FALSE CACHE BOOL "" FORCE)
    set(CLAP_SDK_ROOT      "${WAVELAB_SDK_DIR}/clap"         CACHE PATH "" FORCE)
    set(VST3_SDK_ROOT      "${WAVELAB_SDK_DIR}/vst3sdk"      CACHE PATH "" FORCE)
    set(AUDIOUNIT_SDK_ROOT "${WAVELAB_SDK_DIR}/AudioUnitSDK" CACHE PATH "" FORCE)
    # RtAudio is the standalone's device layer -- CoreAudio on macOS, ALSA/JACK
    # on Linux -- and it is the ONLY dependency the plugin formats do not
    # already need, so it is only fatal when a standalone is actually asked for.
    # RtMidi comes with it: the standalone host opens a MIDI input whether or
    # not the plugin has any use for one, so both must be present or neither.
    if(EXISTS "${WAVELAB_SDK_DIR}/rtaudio/RtAudio.h"
       AND EXISTS "${WAVELAB_SDK_DIR}/rtmidi/RtMidi.h")
        set(RTAUDIO_SDK_ROOT "${WAVELAB_SDK_DIR}/rtaudio" CACHE PATH "" FORCE)
        set(RTMIDI_SDK_ROOT  "${WAVELAB_SDK_DIR}/rtmidi"  CACHE PATH "" FORCE)
    endif()
    message(STATUS "WaveLab: OFFLINE build from ${WAVELAB_SDK_DIR}")
    FetchContent_Declare(clap-wrapper SOURCE_DIR "${WAVELAB_SDK_DIR}/clap-wrapper")
else()

set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES TRUE CACHE BOOL "fetch CLAP/VST3 SDKs")
FetchContent_Declare(clap-wrapper
    GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
    # Pinned to a commit, not to a branch. A parameter id or a state blob
    # written by one version of the wrapper must keep meaning the same thing
    # later, and a VST3/AU identity that shifts underneath a shipped plugin
    # orphans users' sessions. This moves only on purpose.
    #   1cca996 = "Version 0.16.0" (2026-08-08), the build these notes and the
    #   verification below were made against.
    GIT_TAG        1cca996e96f29ab2be7ae9f8cfe532bbc92e1dd6
    # A commit pin cannot be shallow-cloned by ref, so no GIT_SHALLOW here.
)

endif()

FetchContent_MakeAvailable(clap-wrapper)

target_link_libraries(wavelab-impl PUBLIC clap clap-wrapper-extensions)

# ---- the shipping artefacts ---------------------------------------------
set(WAVELAB_FORMATS CLAP VST3)
if(APPLE)
    list(APPEND WAVELAB_FORMATS AUV2)
endif()

# ---- the standalone -----------------------------------------------------
# A real application rather than a plugin: clap-wrapper supplies the host --
# an AppKit window on macOS, RtAudio underneath it -- and drives the same CLAP
# entry point the DAW formats use, so it is the same DSP and the same panel
# with no fourth copy of anything.
#
# Off unless RtAudio is available, and deliberately not fatal when it is not:
# the plugin formats need nothing extra, and a missing standalone dependency
# must never be able to stop the AU and VST3 from building. That is the same
# rule WAVELAB_CAIRO_STATIC follows for the GUI.
#
# Linux keeps its own JACK standalone in standalone/, which predates this and
# is not replaced by it: it exists to run the DSP under a real-time JACK graph
# for measurement, which is a different job from shipping an app.
# ibtool compiles clap-wrapper's MainMenu.xib and ships ONLY with the full
# Xcode app, not the Command Line Tools. clap-wrapper asks for it with
# find_program(... REQUIRED), so on a CLT-only machine the configure aborts and
# nothing builds -- not even the plugins, which need no menu bar at all.
#
# Satisfying that lookup with a stub, and building the menu, the delegate and
# the window in otr_standalone_nib.m instead, keeps a ~10 GB Xcode install off
# the requirements list for the sake of a Quit item. Same trade as static cairo
# and the offline SDK bundle. If ibtool IS present, none of this engages and
# clap-wrapper's own nib is used.
set(WAVELAB_STANDALONE_NO_NIB FALSE)
if(APPLE)
    # RUN it, do not merely find it. /usr/bin/ibtool exists on every Mac as an
    # xcode-select shim that forwards to the active developer directory; with
    # only the Command Line Tools installed it is present, executable, and
    # fails the moment it is invoked:
    #
    #   xcode-select: error: tool 'ibtool' requires Xcode, but active developer
    #   directory '/Library/Developer/CommandLineTools' is a command line tools
    #   instance
    #
    # find_program() is perfectly happy with that shim, so testing for
    # existence detects the opposite of what it appears to.
    execute_process(COMMAND ibtool --version
                    RESULT_VARIABLE OTR_IBTOOL_RC
                    OUTPUT_QUIET ERROR_QUIET)
    if(NOT OTR_IBTOOL_RC EQUAL 0)
        set(_otr_stub "${CMAKE_BINARY_DIR}/no-ibtool.sh")
        file(WRITE "${_otr_stub}"
"#!/bin/sh\n\
# Stands in for ibtool, which needs full Xcode. The nib it would have compiled\n\
# is replaced by otr_standalone_nib.m. Exits 0 so the build continues.\n\
exit 0\n")
        file(CHMOD "${_otr_stub}" PERMISSIONS
             OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE)
        set(IBTOOL "${_otr_stub}" CACHE FILEPATH "ibtool stub (no Xcode)" FORCE)
        set(WAVELAB_STANDALONE_NO_NIB TRUE)
        message(STATUS "WaveLab: no ibtool (no Xcode) -- standalone builds its "
                       "menu and window in code")
    endif()
endif()

# The app icon, drawn by mkicon.py and compiled to .icns with iconutil. It is
# committed rather than generated here: the Mac has no pycairo, and an icon is
# an asset that should not change silently between builds anyway.
set(WAVELAB_ICON_ARGS)
set(WAVELAB_ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/OTR-nodal-DK.icns")
if(APPLE AND EXISTS "${WAVELAB_ICON}")
    set(WAVELAB_ICON_ARGS STANDALONE_MACOS_ICON "${WAVELAB_ICON}")
endif()

set(WAVELAB_STANDALONE_ARGS)
if(APPLE AND RTAUDIO_SDK_ROOT AND EXISTS "${RTAUDIO_SDK_ROOT}/RtAudio.h")
    set(WAVELAB_STANDALONE_ARGS
        STANDALONE_CONFIGURATIONS
            standalone                       # target suffix
            "On The Road Wave Lab"           # the .app's name
            "org.saldev.wavelab.v1")         # which CLAP id it hosts
    message(STATUS "WaveLab: standalone enabled (RtAudio at ${RTAUDIO_SDK_ROOT})")
elseif(APPLE)
    message(STATUS "WaveLab: no standalone -- no rtaudio in the SDK bundle")
endif()

make_clapfirst_plugins(
    TARGET_NAME       wavelab
    IMPL_TARGET       wavelab-impl
    # No version in the file name: 0.2 REPLACES 0.1 under the same identity
    # (same CLAP id, AU codes, AAX ids), so it must not install as a second
    # bundle beside it. build-installer.sh removes the old "... 0.1" bundles.
    # The name hosts SHOW comes from the CLAP descriptor in wavelab_clap.c.
    OUTPUT_NAME       "On The Road Wave Lab"
    ENTRY_SOURCE      wavelab_clap_entry.c
    BUNDLE_IDENTIFIER "org.saldev.wavelab.v1"
    BUNDLE_VERSION    ${PROJECT_VERSION}
    COPY_AFTER_BUILD  FALSE
    PLUGIN_FORMATS    ${WAVELAB_FORMATS}
    ASSET_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/assets
    ${WAVELAB_STANDALONE_ARGS}
    ${WAVELAB_ICON_ARGS}

    # AUv2 identity. These four are as permanent as the parameter ids: the
    # subtype and manufacturer codes are what macOS uses to match a saved
    # session to a plugin, so changing them orphans every project that used
    # the old pair. Four characters each, and the manufacturer code must be
    # registered with Apple for a public release.
    #
    # aumf (music effect), not aufx: MIDI input is planned, and the type is
    # part of the AU's identity, so it changes now rather than after release.
    # The plugin reads no MIDI yet; until it does, Logic shows a MIDI input
    # menu on it that does nothing. (auval's "MusicDeviceMIDIEvent on an aufx"
    # warning was clap-wrapper's doing -- it builds every AU on the instrument
    # factory -- not a reason by itself.) Changed 2026-12-03, before any public
    # release; the one test copy
    # of 0.1.0 shipped as aufx, so a session saved with that copy will not find
    # this one. clap-wrapper's AU build helper does not know aumf and would
    # wrap it as an instrument; build-au.sh / build-universal.sh patch it.
    AUV2_MANUFACTURER_NAME "saldev"
    AUV2_MANUFACTURER_CODE "Sldv"
    AUV2_SUBTYPE_CODE      "Wlb1"
    AUV2_INSTRUMENT_TYPE   "aumf"
)

# ---- AAX, for Pro Tools ---------------------------------------------------
#
#   cmake ... -DWAVELAB_AAX_SDK=/path/to/aax-sdk-2.10.0
#
# clap-wrapper has no AAX target, so wavelab_aax.cpp is that projection: it
# hosts the same wavelab-impl library the other formats wrap. Off unless the
# SDK is given, like the standalone and the GUI: the AAX SDK is Avid's, under
# their commercial license, it is NOT in this repository, and its absence must
# never stop the other formats from building.
#
# The SDK is added as a subdirectory, examples off, and its own aax_plugin()
# makes the .aaxplugin bundle (Info.plist type TDMw, creator PTul). It is
# unsigned: Pro Tools Developer loads that, retail Pro Tools needs PACE's
# signing (wraptool), which is a release step like notarisation.
set(WAVELAB_AAX_SDK "" CACHE PATH "Avid AAX SDK root (builds the AAX when set)")
if(WAVELAB_AAX_SDK)
    if(NOT EXISTS "${WAVELAB_AAX_SDK}/cmake/AAX_SDKFunctions.cmake")
        message(FATAL_ERROR "WAVELAB_AAX_SDK=${WAVELAB_AAX_SDK} is not an AAX SDK "
                            "(no cmake/AAX_SDKFunctions.cmake)")
    endif()
    set(AAX_BUILD_EXAMPLES      OFF CACHE BOOL "" FORCE)
    set(AAX_BUILD_PTSL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(AAX_BUILD_TI_INTERFACE  OFF CACHE BOOL "" FORCE)
    add_subdirectory("${WAVELAB_AAX_SDK}" aax-sdk EXCLUDE_FROM_ALL)
    include("${WAVELAB_AAX_SDK}/cmake/AAX_SDKFunctions.cmake")

    aax_plugin(TARGET_NAME       wavelab_aax
               OUTPUT_NAME       "On The Road Wave Lab"
               VERSION           ${PROJECT_VERSION}
               COPYRIGHT_STRING  "saldev"
               BUNDLE_IDENTIFIER "org.saldev.wavelab.aax"
               # The page table: which parameter is on which control-surface
               # knob. Generated by mkaax_pages.py; re-run it when
               # clap_params.inc changes.
               RESOURCE_FILES    WaveLabPages.xml)
    target_sources(wavelab_aax PRIVATE wavelab_aax.cpp)
    target_link_libraries(wavelab_aax PRIVATE wavelab-impl)
    # Beside the other bundles, so build-universal.sh and build-installer.sh
    # find it with the same glob.
    set_target_properties(wavelab_aax PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/assets")
    message(STATUS "WaveLab: AAX enabled (SDK at ${WAVELAB_AAX_SDK})")
endif()

# ---- standalone: the nib replacement -------------------------------------
if(TARGET wavelab_standalone AND WAVELAB_STANDALONE_NO_NIB)
    target_sources(wavelab_standalone PRIVATE otr_standalone_nib.m)

    # NSMainNibFile must go, or NSApplicationMain looks for a MainMenu.nib that
    # the stubbed ibtool never produced. Deleting the key is what makes the app
    # start cleanly instead of failing to load a nib on every launch.
    #
    # Through a script rather than an inline `sh -c`: a redirection written
    # into a CMake COMMAND is split into arguments by the time it reaches the
    # shell, and the first attempt died with
    #     /bin/sh: /dev/null 2: Operation not permitted
    # which says nothing at all about the actual mistake. A file takes exactly
    # one argument and has no quoting to get wrong.
    set(_otr_strip "${CMAKE_BINARY_DIR}/strip-nib-key.sh")
    file(WRITE "${_otr_strip}"
"#!/bin/sh\n\
# Remove NSMainNibFile from a built .app's Info.plist. PlistBuddy exits\n\
# non-zero when the key is already gone, which is a fine outcome, not a\n\
# build failure.\n\
/usr/libexec/PlistBuddy -c 'Delete :NSMainNibFile' \"$1\" >/dev/null 2>&1\n\
exit 0\n")
    file(CHMOD "${_otr_strip}" PERMISSIONS
         OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE)
    add_custom_command(TARGET wavelab_standalone POST_BUILD
        COMMAND "${_otr_strip}"
                "$<TARGET_FILE_DIR:wavelab_standalone>/../Info.plist"
        COMMENT "WaveLab: removing NSMainNibFile (menu is built in code)")
endif()

# clap-wrapper copies the .icns into Contents/Resources but leaves
# CFBundleIconFile as an EMPTY STRING in its Info.plist template -- so the file
# is there, correct, and never used, and the app shows the blank generic icon.
# Nothing warns about this; the icon is simply absent.
if(TARGET wavelab_standalone AND APPLE AND EXISTS "${WAVELAB_ICON}")
    set(_otr_icon_key "${CMAKE_BINARY_DIR}/set-icon-key.sh")
    file(WRITE "${_otr_icon_key}"
"#!/bin/sh\n\
# Point CFBundleIconFile at the Icon.icns clap-wrapper installed. Set, not\n\
# Add: the key already exists and is empty, and Add would fail on that.\n\
/usr/libexec/PlistBuddy -c 'Set :CFBundleIconFile Icon' \"$1\" >/dev/null 2>&1 \\\n\
  || /usr/libexec/PlistBuddy -c 'Add :CFBundleIconFile string Icon' \"$1\" >/dev/null 2>&1\n\
exit 0\n")
    file(CHMOD "${_otr_icon_key}" PERMISSIONS
         OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE)
    add_custom_command(TARGET wavelab_standalone POST_BUILD
        COMMAND "${_otr_icon_key}"
                "$<TARGET_FILE_DIR:wavelab_standalone>/../Info.plist"
        COMMENT "WaveLab: pointing CFBundleIconFile at Icon.icns")
endif()

# clap-wrapper's standalone Info.plist template builds CFBundleIdentifier as
# "${MACOSX_BUNDLE_BUNDLE_NAME}.standalone" -- here "On The Road Wave Lab.
# standalone", spaces included. That is not a valid bundle identifier: codesign
# and notarisation reject it, and Installer receipts key on it. Same pattern as
# the icon fix above: set it after the plist is generated.
if(TARGET wavelab_standalone AND APPLE)
    set(_otr_bundle_id "${CMAKE_BINARY_DIR}/set-bundle-id.sh")
    file(WRITE "${_otr_bundle_id}"
"#!/bin/sh\n\
/usr/libexec/PlistBuddy -c 'Set :CFBundleIdentifier org.saldev.wavelab.standalone' \"$1\" >/dev/null 2>&1\n\
exit 0\n")
    file(CHMOD "${_otr_bundle_id}" PERMISSIONS
         OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE)
    add_custom_command(TARGET wavelab_standalone POST_BUILD
        COMMAND "${_otr_bundle_id}"
                "$<TARGET_FILE_DIR:wavelab_standalone>/../Info.plist"
        COMMENT "WaveLab: setting a valid standalone CFBundleIdentifier")
endif()
