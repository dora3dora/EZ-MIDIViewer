cmake_minimum_required(VERSION 3.20)
project(ez_midiviewer CXX)

# One source tree, two desks:
#   Windows - MSVC, an hwnd painted with Direct2D (build.ps1 drives this)
#   macOS   - clang, an NSView painted with CoreGraphics (build-mac.sh drives this)
# The desks meet in src/port: port/port.h and port/gfx.h hand out the Win32 names on Windows
# and the stand-in of src/port/apple on a Mac, so core/, plugin/ and gui/ are built from the
# same files either way.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Two desks, and only two: the plug-in is built for Windows (MSVC, Direct2D) and for macOS
# (clang, Objective-C++ and CoreGraphics). Anywhere else this file cannot be used - the
# portable checks of the macOS stand-in on Linux live in scripts/dev_*.sh instead, which call
# the compiler directly.
if(NOT WIN32 AND NOT APPLE)
   message(FATAL_ERROR
      "EZ-MIDIViewer builds for Windows and macOS. On another system the checks of the "
      "portable layer are:  sh scripts/dev_posix_check.sh   (and scripts/dev_linux_syntax.sh)")
endif()

# The version the plug-in reports lives in src/core/naming.h (kVersionUtf8). CMake reads it
# from there, so the Info.plist of a macOS bundle can never disagree with what the host is told.
# The plug-in id and the vendor (kPluginIdUtf8 / kVendorUtf8) are read the same way.
file(READ ${CMAKE_SOURCE_DIR}/src/core/naming.h EZMV_NAMING_H)
string(REGEX MATCH "kVersionUtf8[^\"]*\"([0-9][0-9.]*)\"" _ "${EZMV_NAMING_H}")
set(EZMV_VERSION "${CMAKE_MATCH_1}")
if(NOT EZMV_VERSION)
   set(EZMV_VERSION "0.0.0")
endif()
string(REGEX MATCH "kPluginIdUtf8[^\"]*\"([^\"]+)\"" _ "${EZMV_NAMING_H}")
set(EZMV_PLUGIN_ID "${CMAKE_MATCH_1}")
if(NOT EZMV_PLUGIN_ID)
   set(EZMV_PLUGIN_ID "dev.dora3dora.midi-viewer")
endif()
string(REGEX MATCH "kVendorUtf8[^\"]*\"([^\"]+)\"" _ "${EZMV_NAMING_H}")
set(EZMV_VENDOR "${CMAKE_MATCH_1}")
if(NOT EZMV_VENDOR)
   set(EZMV_VENDOR "dora3dora")
endif()

option(EZMV_BUILD_TESTS   "build tmselftest (the library checks)"          ON)
option(EZMV_BUILD_HARNESS "build tmharness, the test host of this project" ${WIN32})
option(EZMV_MAC_BUNDLE    "on macOS, wrap the .dylib in a .clap bundle"    ON)

if(MSVC)
   # static run-time: a plug-in must not depend on a shared CRT of its own
   set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
   add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
                           WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000F)
   add_compile_options(/W4 /utf-8 /EHsc /permissive- /Zc:__cplusplus /bigobj /MP)
else()
   add_compile_options(-Wall -Wextra -Wno-unused-parameter)
   # the entry symbol has to stay visible: hiding it would lose clap_entry from the .clap
   set(CMAKE_C_VISIBILITY_PRESET default)
   set(CMAKE_CXX_VISIBILITY_PRESET default)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set(CLAP_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/clap/include)

# ---------------------------------------------------------------- the OS boundary
# The part that is not this project's own code: the file / clock / text stand-in, the desktop
# services, and the canvas that answers Direct2D on a Mac.
set(EZMV_PORT_SOURCES src/port/port.h src/port/gfx.h src/port/os.h src/port/wformat.cpp src/port/wpath.cpp)
if(WIN32)
   list(APPEND EZMV_PORT_SOURCES src/port/os_win.cpp)
else()
   list(APPEND EZMV_PORT_SOURCES
      src/port/apple/win32_base.h src/port/apple/win32_base.cpp
      src/port/apple/cocoa_view.h src/port/apple/os_cocoa.mm
      src/port/apple/d2d_canvas.h src/port/apple/d2d_canvas.mm)
   enable_language(OBJCXX)
   # The Objective-C++ of this project keeps its objects by hand (`[x alloc]` / `[x release]`),
   # so the build stays on the plain non-ARC runtime: adding -fobjc-arc would free twice.
   set(CMAKE_OBJCXX_STANDARD 17)
   set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
   set(CMAKE_OBJCXX_EXTENSIONS OFF)
endif()
add_library(ezmv_port STATIC ${EZMV_PORT_SOURCES})
target_include_directories(ezmv_port PUBLIC ${CMAKE_SOURCE_DIR}/src ${CLAP_INCLUDE_DIR})
if(NOT WIN32)
   find_library(EZMV_ICONV_LIBRARY iconv)
   target_link_libraries(ezmv_port PUBLIC
      "-framework Foundation" "-framework AppKit" "-framework CoreGraphics" "-framework CoreText")
   if(EZMV_ICONV_LIBRARY)
      target_link_libraries(ezmv_port PUBLIC ${EZMV_ICONV_LIBRARY})
   endif()
endif()

# ---------------------------------------------------------------- core library
add_library(ezmv_core STATIC
   src/core/midi.cpp
   src/core/tree.cpp
   src/core/model.cpp
   src/core/state.cpp
   src/core/settings.cpp
   src/core/notemap.cpp
   src/core/theme.cpp
   src/core/sound.cpp
   src/core/naming.cpp
   src/audio/synth.cpp
)
target_include_directories(ezmv_core PUBLIC ${CMAKE_SOURCE_DIR}/src ${CLAP_INCLUDE_DIR})
target_link_libraries(ezmv_core PUBLIC ezmv_port)
if(WIN32)
   target_link_libraries(ezmv_core PUBLIC shell32)
endif()

# ---------------------------------------------------------------- drag & drop
# The payload of a drag is a library of its own: the plug-in needs it, and so does the self
# test, which reads the very buffers a DAW would see. On Windows that is OLE (CF_HDROP,
# FileGroupDescriptorW, ...); on a Mac it is a dragging session and the pasteboard, behind the
# same names (src/dnd/dnd_cocoa.h).
if(WIN32)
   add_library(ezmv_dnd STATIC src/dnd/dnd.cpp)
   target_link_libraries(ezmv_dnd PUBLIC ezmv_core ole32 uuid shell32 user32)
else()
   add_library(ezmv_dnd STATIC src/dnd/dnd_cocoa.mm)
   target_link_libraries(ezmv_dnd PUBLIC ezmv_core)
endif()

# ---------------------------------------------------------------- tests
# The test programs keep their own names: they are how this project is checked, not what the
# user of the tool sees. tmselftest walks mididata/ and the settings, presets and kits that
# belong to them; on a Mac it leans on the stand-in, so it is also the check that the stand-in
# answers the calls the library really makes.
if(EZMV_BUILD_TESTS)
   add_executable(tmselftest tests/selftest.cpp)
   target_link_libraries(tmselftest PRIVATE ezmv_core ezmv_dnd)
endif()

# The stand-in of src/port/apple has a check of its own: the path spelling, the ini reader
# that still opens a Shift-JIS file of an old install, the clock, the known folders. On
# Windows these names come from the system itself, so there is nothing to check there.
if(EZMV_BUILD_TESTS AND NOT WIN32)
   add_executable(tmportcheck tests/portcheck.cpp)
   target_link_libraries(tmportcheck PRIVATE ezmv_port)
   add_test(NAME port_stand_in COMMAND tmportcheck)
endif()

# ---------------------------------------------------------------- plug-in
set(EZMV_PLUGIN_SOURCES
   src/plugin/entry.cpp
   src/plugin/plugin.cpp
   src/plugin/params.cpp
   src/plugin/state.cpp
   src/gui/gui_window.cpp
   src/gui/gui_panes.cpp
   src/gui/gui_input.cpp
)
if(NOT WIN32)
   list(APPEND EZMV_PLUGIN_SOURCES src/gui/gui_cocoa.mm)
endif()

set(EZMV_ALL_PRESENT TRUE)
foreach(src IN LISTS EZMV_PLUGIN_SOURCES)
   if(NOT EXISTS ${CMAKE_SOURCE_DIR}/${src})
      set(EZMV_ALL_PRESENT FALSE)
   endif()
endforeach()

if(EZMV_ALL_PRESENT)
   if(WIN32)
      add_library(ez_midiviewer SHARED ${EZMV_PLUGIN_SOURCES})
      set_target_properties(ez_midiviewer PROPERTIES PREFIX "" SUFFIX ".clap"
                            OUTPUT_NAME "ez_midiviewer")
      target_link_libraries(ez_midiviewer PRIVATE
        ezmv_core ezmv_dnd d2d1 dwrite ole32 oleaut32 uuid shell32 user32 gdi32 comdlg32)
   else()
      # A CLAP on a Mac is a bundle: X.clap/Contents/MacOS/X. The library is built first and
      # wrapped afterwards, so the plain .dylib is still there for a host that wants it.
      add_library(ez_midiviewer SHARED ${EZMV_PLUGIN_SOURCES})
      set_target_properties(ez_midiviewer PROPERTIES PREFIX "lib" SUFFIX ".dylib"
                            OUTPUT_NAME "ez_midiviewer")
      target_link_libraries(ez_midiviewer PRIVATE
        ezmv_core ezmv_dnd "-framework Foundation" "-framework AppKit"
        "-framework CoreGraphics" "-framework CoreText")
      if(EZMV_MAC_BUNDLE)
         add_custom_command(TARGET ez_midiviewer POST_BUILD
            COMMAND /bin/sh ${CMAKE_SOURCE_DIR}/scripts/make_clap_bundle.sh
                    "$<TARGET_FILE:ez_midiviewer>"
                    "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}/ez_midiviewer.clap"
                    "ez_midiviewer"
                    "${EZMV_VERSION}"
                    "${EZMV_PLUGIN_ID}"
                    "${EZMV_VENDOR}"
            VERBATIM)
      endif()
   endif()

   # ---------------------------------------------------------------- test host
   # tmharness is a Win32 host with a window of its own: it drives the plug-in's hwnd and
   # takes screenshots of it. The Mac build checks itself with tmselftest, and in a DAW.
   if(EZMV_BUILD_HARNESS AND EXISTS ${CMAKE_SOURCE_DIR}/src/host/harness.cpp)
      add_executable(tmharness src/host/harness.cpp)
      target_link_libraries(tmharness PRIVATE
        ezmv_core d2d1 dwrite ole32 oleaut32 uuid shell32 user32 gdi32 comdlg32 winmm)
      add_test(NAME host_smoke
               COMMAND tmharness --mididata ${CMAKE_SOURCE_DIR}/mididata $<TARGET_FILE:ez_midiviewer>)
   endif()
else()
   message(STATUS "plug-in / harness sources not complete yet: only core + selftest are built")
endif()

enable_testing()
if(EZMV_BUILD_TESTS)
   # tmselftest walks a library of MIDI files. That library is not in the repository (it is the
   # Toontrack folder, or a folder of one's own), so the check is only registered when the files
   # are actually here - a plain clone then has a ctest run that says "the checks I could run".
   if(EXISTS ${CMAKE_SOURCE_DIR}/mididata)
      add_test(NAME midi_selftest COMMAND tmselftest ${CMAKE_SOURCE_DIR}/mididata)
   else()
      message(STATUS "no mididata/ here: midi_selftest is not registered "
                     "(build-*/bin/tmselftest <a folder of .mid> runs it anyway)")
   endif()
endif()
