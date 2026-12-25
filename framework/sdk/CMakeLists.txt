# SPDX-License-Identifier: Apache-2.0
# GSDF SDK: our own audio plugin framework.
#
# No framework dependency. The third-party code is vendored under third_party/:
# the CLAP, VST3 (C ABI) and LV2 headers, and the minimp3 and stb_vorbis
# decoders (see THIRD_PARTY_NOTICES.md). Everything in include/gsdf is ours.
#
#   add_subdirectory(sdk)
#   gsdf_add_clap(MyPlugin SOURCES plugin.cpp)
#
# produces MyPlugin.clap, ready to drop in the host's CLAP folder; see
# gsdf_add_plugin() in cmake/GsdfSDKHelpers.cmake for every format from
# one compile.
cmake_minimum_required(VERSION 3.21)
# 2.0.0: the first GSDF SDK. The SDK it derives from (ORIGIN) was 1.0.0; the
# rename to gsdf breaks every name, so the major moves (CHANGELOG.md).
project(GsdfSDK VERSION 4.4.0 LANGUAGES CXX)
# Threads::Threads rather than a literal -lpthread: on Android the threads
# are in libc, and there is no libpthread to find.
find_package(Threads REQUIRED)

# ── The SDK itself: header-only, so an INTERFACE target ──────────────────────
set(GSDF_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "GSDF SDK root")
add_library(gsdf_sdk INTERFACE)
# BUILD_INTERFACE / INSTALL_INTERFACE: a source-tree path baked into an
# exported target is a configure error at install(EXPORT), and rightly: a
# consumer's machine has no C:/dev/gsdf-sdk. Installed, both header sets
# land in one include dir, so one INSTALL_INTERFACE entry covers them.
target_include_directories(gsdf_sdk INTERFACE
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/clap/include>"
  "$<INSTALL_INTERFACE:include>")
target_compile_features(gsdf_sdk INTERFACE cxx_std_17)

# MSVC mangles UTF-8 literals without /utf-8, and sellers build with stock MSVC.
#
# Both flags are this BUILD's, not the export's. Written into the installed
# targets they were the decision of whatever compiler configured the install:
# an SDK installed with MSVC handed /utf-8 and /bigobj to a MinGW g++ project,
# which read them as file names. GsdfSDKConfig.cmake adds them again by the
# consumer's own compiler.
if(MSVC)
  target_compile_options(gsdf_sdk INTERFACE $<BUILD_INTERFACE:/utf-8>)
  # A Debug object holds a section per inline function, and COFF counts them
  # in sixteen bits: sdk_tests stopped compiling in Debug (C1128) -- the
  # configuration Visual Studio builds when none is named -- and a plugin
  # compiling every format into one object is heading the same way. /bigobj
  # only widens the count.
  target_compile_options(gsdf_sdk INTERFACE $<BUILD_INTERFACE:/bigobj>)
  # fopen/getenv/sscanf are the portable calls, and the CRT's "unsafe" notices
  # about them are noise MSVC hides in its default project settings but
  # clang-cl prints 400 times over.
  target_compile_definitions(gsdf_sdk INTERFACE _CRT_SECURE_NO_WARNINGS)
endif()

# The same floating point on every machine. GCC and Clang CONTRACT a*b + c
# into one fused multiply-add wherever the target has the instruction -- every
# arm64 CPU, and x86 built with -mfma -- and a fused result is rounded once
# where the written expression is rounded twice. The browser build never
# contracts (WebAssembly has no FMA), so a plugin on Apple Silicon computed
# different bits from its own preview, and the first macOS test run found it
# everywhere two paths are meant to agree exactly: an APVTS default snapped
# to its 0.1 grid read -60 + 600 * 0.1f as 8.9e-7 instead of 0, the polyphase
# oversampler stopped matching its direct form, a filter given a fallback rate
# stopped matching one given that rate. Off, every compiler rounds as written.
# A build-interface flag for the reason /utf-8 is; GsdfSDKConfig.cmake adds
# it again by the consumer's own compiler.
#
# clang-cl too, which CMake counts as MSVC and so was skipped: it contracts by
# default like any clang, and it needs no FMA instruction to do damage. The
# optimiser FOLDS a contracted a*b + c whose operands it knows as one fused
# operation, while the same expression computed at run time rounds twice -- so
# a value came out differently depending on whether a caller's constants were
# inlined into it. ReverbAudioSource and a Reverb run by hand on the same input
# drifted apart 383 samples into the tail, on clang-cl alone.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  if(MSVC)
    target_compile_options(gsdf_sdk INTERFACE $<BUILD_INTERFACE:/clang:-ffp-contract=off>)
  else()
    target_compile_options(gsdf_sdk INTERFACE $<BUILD_INTERFACE:-ffp-contract=off>)
  endif()
endif()

# advapi32 is the registry (ASIO driver lookup, Bluetooth MIDI),
# uiautomationcore the accessibility provider of the native window
# (gfx/uia_win32.h) and oleaut32 the BSTR/SAFEARRAY helpers it answers with.
# All ship with Windows. Linked for every Windows build: the native window is
# in a plugin with GSDF_GUI=OFF too, which leaves out only the webview. MSVC
# picks the last two up from #pragma comment(lib) in the header as well; this
# is here so a build with any other compiler works the same.
if(WIN32)
  target_link_libraries(gsdf_sdk INTERFACE advapi32 uiautomationcore oleaut32)
endif()

# ── The webview interface ────────────────────────────────────────────────────
# A plugin with a page of its own (GSDF_UI_HTML) shows it in an OS webview.
# Windows uses Edge WebView2, whose SDK is fetched at configure time (see
# cmake/FetchWebView2.cmake) rather than vendored: the static loader is ~10 MB
# per architecture. GSDF_GUI=OFF leaves the webview out, and the download
# with it, which is what CI without network wants; the SDK-drawn native editor
# is not part of this switch and still opens.
option(GSDF_GUI "Build the webview interface" ON)

# GSDF_TUNING (the live dev-tuning build) was removed in SDK 4.0.0: tuning values are the constants of a
# plugin's kTuning table (<gsdf/tuning.h>), edited and rebuilt. A project that still passes it builds as before.
if(GSDF_TUNING)
  message(DEPRECATION "GSDF_TUNING is ignored: the live tuning build was removed in GSDF SDK 4.0.0; "
                      "edit the plugin's kTuning table and rebuild")
endif()

# A tuning build: every plugin that names its tuning table (#define GSDF_TUNING_TABLE kTuning, <gsdf/tuning.h>)
# shows one host parameter per row and writes the values to <its folder>/tuning/kept.txt. The build type is
# untouched: a Release tuning build is the release, plus the controls (GsdfSDKHelpers.cmake, _gsdf_tuning_controls).
option(GSDF_TUNING_CONTROLS "Show each plugin's tuning table as host parameters (a tuning build)" OFF)

if(GSDF_GUI AND WIN32)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchWebView2.cmake")
  # The WebView2 target is fetched into THIS build and is not exportable: a
  # target file cannot carry a .lib that lives in our _deps. BUILD_INTERFACE
  # here, and GsdfSDKConfig.cmake runs the same fetch in the consumer's
  # build and links it there, so an installed SDK gets WebView2 the way we do.
  target_link_libraries(gsdf_sdk INTERFACE $<BUILD_INTERFACE:gsdf_webview2>)
elseif(GSDF_GUI AND CMAKE_SYSTEM_NAME STREQUAL "iOS")
  # The same WKWebView on iOS, and UIKit where the Mac has AppKit: the native
  # editor's view (gfx/window_uikit.h), its display link (QuartzCore), its
  # images (CoreGraphics).
  target_link_libraries(gsdf_sdk INTERFACE "-framework WebKit" "-framework UIKit" "-framework Foundation"
    "-framework CoreGraphics" "-framework QuartzCore" "-framework AVFoundation" objc)
elseif(GSDF_GUI AND APPLE)
  # WKWebView is driven through the Objective-C runtime, so there is no .mm file
  # and no mixed-language build: just the frameworks.
  target_link_libraries(gsdf_sdk INTERFACE
    "-framework WebKit" "-framework Cocoa" "-framework Foundation" objc)
elseif(GSDF_GUI AND UNIX)
  # GTK and WebKitGTK are dlopened at RUNTIME (see webview_gtk.h): webkit2gtk
  # 4.1 and 4.0 cannot share a process, and linking either would make the plugin
  # refuse to load on half the distributions. Only libdl is needed at link time,
  # which means the SDK also builds on a machine with no GTK dev packages.
  target_link_libraries(gsdf_sdk INTERFACE ${CMAKE_DL_LIBS})
elseif(GSDF_GUI)
  message(STATUS "GSDF GUI: no webview backend for this platform yet: "
                 "plugins build headless (hosts show generic controls)")
endif()
if(ANDROID)
  # AAudio for the standalone's audio, the NDK's native window, input and
  # activity for its window, and the log for what a phone has instead of a
  # terminal. System libraries every device has from Android 9 on.
  target_link_libraries(gsdf_sdk INTERFACE aaudio android log)
endif()
if(APPLE)
  # The audio and MIDI headers call CoreAudio, AudioToolbox and CoreMIDI
  # directly (system_volume.h, system_audio_format.h, the device and MIDI
  # backends), so anything that includes them links these, GUI or not: the
  # first macOS CI run failed to link audio_io_test without them. The plugin
  # helpers name them as well; the linker takes each once.
  target_link_libraries(gsdf_sdk INTERFACE "-framework AudioToolbox"
    "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" objc)
  # The AudioUnit framework is the Mac's alone: on iOS its API is in
  # AudioToolbox, and asking for it fails the link.
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(gsdf_sdk INTERFACE "-framework AudioUnit")
  endif()
endif()

# ── The gsdf_add_* helpers ─────────────────────────────────────────────────
# In their own module so that an INSTALLED SDK ships them: find_package()
# users get gsdf_add_clap() and friends from GsdfSDKConfig.cmake, which
# includes the same file. See the note at the top of it.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GsdfSDKHelpers.cmake")

# The example builds only when the SDK is the top-level project, so a generated
# plugin embedding the SDK never pays for it. A phone or tablet build takes its
# own list (tests/mobile.cmake): the desktop one drives every format with a
# desktop host.
set(GSDF_MOBILE FALSE)
if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(GSDF_MOBILE TRUE)
endif()
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND GSDF_MOBILE)
  include("${CMAKE_CURRENT_SOURCE_DIR}/tests/mobile.cmake")
elseif(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  # The saturator and the synth -- the two every validator and host test
  # exercises -- are built the way the farm builds a plugin: ONE compile, one
  # bundle per format (gsdf_add_plugin). The rest stay one target per
  # format, so both ways of using the helpers are proven on every run.
  # AAX builds only where GSDF_AAX_SDK_ROOT points at Avid's SDK, which
  # this repository does not carry; elsewhere gsdf_add_aax() says it skipped.
  # AUv3 beside AUv2 on Apple, each under its own subtype (Sat1/Sat3): one
  # component per code is what a Mac host expects.
  gsdf_add_plugin(GsdfSaturator SOURCES examples/saturator/plugin.cpp
    CLAP GsdfSaturator VST3 GsdfSaturatorVST3 AU GsdfSaturatorAU LV2 GsdfSaturatorLV2
    AAX GsdfSaturatorAAX AUV3 GsdfSaturatorAUv3
    AU_SUBTYPE "Sat1" AU_MANUFACTURER "Gsdf" AU_VENDOR "GSDF" AUV3_SUBTYPE "Sat3"
    AAX_MANUFACTURER "Gsdf" AAX_PRODUCT "Sat1")
  gsdf_add_plugin(GsdfSynth SOURCES examples/synth/plugin.cpp
    CLAP GsdfSynth VST3 GsdfSynthVST3 AU GsdfSynthAU LV2 GsdfSynthLV2
    AAX GsdfSynthAAX AUV3 GsdfSynthAUv3
    AU_SUBTYPE "Syn1" AU_TYPE "aumu" AU_MANUFACTURER "Gsdf" AU_VENDOR "GSDF" AUV3_SUBTYPE "Syn3"
    AAX_MANUFACTURER "Gsdf" AAX_PRODUCT "Syn1")
  gsdf_add_clap(GsdfDucker SOURCES examples/ducker/plugin.cpp)
  gsdf_add_clap(GsdfTrim SOURCES examples/trim/plugin.cpp)
  gsdf_add_clap(GsdfSplitter SOURCES examples/splitter/plugin.cpp)
  gsdf_add_clap(GsdfArp SOURCES examples/arp/plugin.cpp)
  gsdf_add_clap(GsdfSampler SOURCES examples/sampler/plugin.cpp)
  gsdf_add_clap(GsdfReverb SOURCES examples/reverb/plugin.cpp)
  # A face drawn with three.js, served from a folder (gsdf_add_ui). three.js
  # is fetched at configure, pinned and checked (examples/three/three.cmake);
  # offline, or with GSDF_EXAMPLE_THREE=OFF, the example is skipped.
  option(GSDF_EXAMPLE_THREE "Build examples/three (fetches three.js from npm at configure)" ON)
  if(GSDF_EXAMPLE_THREE)
    include("${CMAKE_CURRENT_SOURCE_DIR}/examples/three/three.cmake")
    if(GSDF_THREE_UI)
      gsdf_add_plugin(GsdfThree SOURCES examples/three/plugin.cpp
        CLAP GsdfThree VST3 GsdfThreeVST3
        UI_DIR "${GSDF_THREE_UI}" UI_ENTRY index.html)
      gsdf_add_standalone(GsdfThreeApp SOURCES examples/three/plugin.cpp
        UI_DIR "${GSDF_THREE_UI}" UI_ENTRY index.html)
      if(WIN32 AND GSDF_GUI)
        add_test(NAME clap_three COMMAND clap_host_test $<TARGET_FILE:GsdfThree> --expect-web-editor)
      endif()
    endif()
  endif()
  # The two examples that put the newer pieces together. The showcase is a
  # plugin with a NATIVE editor of its own -- APVTS attachments, menus, an SVG
  # logo, a JPEG backdrop, a typed curve -- built like the saturator: one
  # compile, every format. The player is an APPLICATION, not a plugin: a
  # DocumentWindow, the AudioSource chain and the OS's audio device.
  gsdf_add_plugin(GsdfShowcase SOURCES examples/showcase/plugin.cpp
    CLAP GsdfShowcase VST3 GsdfShowcaseVST3 AU GsdfShowcaseAU LV2 GsdfShowcaseLV2
    AAX GsdfShowcaseAAX
    AU_SUBTYPE "Shw1" AU_MANUFACTURER "Gsdf" AU_VENDOR "GSDF"
    AAX_MANUFACTURER "Gsdf" AAX_PRODUCT "Shw1")
  # The AAX paths the three above do not reach: the key input, MIDI out, and
  # aux output stems. Only with the SDK, so a build without it says "skipped"
  # three times rather than six.
  if(GSDF_AAX_SDK_ROOT)
    gsdf_add_aax(GsdfDuckerAAX SOURCES examples/ducker/plugin.cpp
      MANUFACTURER "Gsdf" PRODUCT "Dck1")
    gsdf_add_aax(GsdfArpAAX SOURCES examples/arp/plugin.cpp
      MANUFACTURER "Gsdf" PRODUCT "Arp1")
    gsdf_add_aax(GsdfSplitterAAX SOURCES examples/splitter/plugin.cpp
      MANUFACTURER "Gsdf" PRODUCT "Spl1")
  endif()
  add_executable(GsdfPlayer examples/player/main.cpp)
  target_link_libraries(GsdfPlayer PRIVATE gsdf_sdk)
  if(WIN32)
    # WASAPI is COM; shell32 tells the OS about recent files.
    target_link_libraries(GsdfPlayer PRIVATE ole32 shell32)
  elseif(APPLE)
    target_link_libraries(GsdfPlayer PRIVATE "-framework AudioToolbox" "-framework AudioUnit"
      "-framework CoreAudio" "-framework CoreFoundation" "-framework Cocoa" objc)
  elseif(UNIX)
    target_link_libraries(GsdfPlayer PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  endif()

  enable_testing()

  # The guides' code (sdk/docs/guides), built -- and run where a block says
  # so -- with the tests, so a guide whose code stopped compiling fails here.
  include("${CMAKE_CURRENT_SOURCE_DIR}/tests/doc_snippets.cmake")

  # Not a ctest: it measures, and a timing assertion on shared CI hardware is
  # a flaky test rather than a useful one. Run it by hand, and run it twice
  # (once built -DGSDF_NO_SIMD) to compare both speed AND checksums.
  add_executable(simd_bench tests/simd_bench.cpp)
  target_link_libraries(simd_bench PRIVATE gsdf_sdk)

  # What simd_bench left to a person, as a test: the same program built with
  # and without GSDF_NO_SIMD must print the same hash of its float bits.
  add_executable(simd_identity tests/simd_identity.cpp)
  target_link_libraries(simd_identity PRIVATE gsdf_sdk)
  add_executable(simd_identity_scalar tests/simd_identity.cpp)
  target_link_libraries(simd_identity_scalar PRIVATE gsdf_sdk)
  target_compile_definitions(simd_identity_scalar PRIVATE GSDF_NO_SIMD=1)
  # And on x86-64 a third build with AVX switched on, where Vec8f and Vec4d
  # are one 256-bit register instead of two 128-bit ones: the same hash again.
  set(_simd_wide "")
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|amd64)$" AND NOT CMAKE_CROSSCOMPILING)
    add_executable(simd_identity_avx tests/simd_identity.cpp)
    target_link_libraries(simd_identity_avx PRIVATE gsdf_sdk)
    target_compile_options(simd_identity_avx PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/arch:AVX,-mavx>)
    set(_simd_wide "-DWIDE=$<TARGET_FILE:simd_identity_avx>")
  endif()
  add_test(NAME simd_identity
           COMMAND "${CMAKE_COMMAND}" "-DVECTOR=$<TARGET_FILE:simd_identity>"
                   "-DSCALAR=$<TARGET_FILE:simd_identity_scalar>" ${_simd_wide}
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/simd_identity.cmake")

  # The toolkit in two translation units of one program, which the vendored
  # codecs' C linkage once made fail to link.
  add_executable(two_tu_test tests/two_tu_a.cpp tests/two_tu_b.cpp)
  target_link_libraries(two_tu_test PRIVATE gsdf_sdk)
  add_test(NAME two_translation_units COMMAND two_tu_test)
  # The Audio Unit plist, configured with a vendor and name that need
  # escaping, read as XML: no host registers a component whose plist is not.
  add_test(NAME au_plist
           COMMAND "${CMAKE_COMMAND}" "-DSDK=${CMAKE_CURRENT_SOURCE_DIR}"
                   "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/au_plist_check.plist"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_plist_check.cmake")
  # The SDK as a stranger gets it: this build installed into a fresh prefix,
  # and a project that knows only find_package(GsdfSDK) builds a program, a
  # CLAP and a VST3 against it. The installed layout broke three times with
  # every other test green.
  add_test(NAME install_consume
           COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_CURRENT_BINARY_DIR}"
                   "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/install_consume" "-DCONFIG=$<CONFIG>"
                   "-DGEN=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                   "-DSDK_VERSION=${PROJECT_VERSION}"
                   "-DTOOLSET=${CMAKE_GENERATOR_TOOLSET}"
                   "-DPLUGIN=${CMAKE_CURRENT_SOURCE_DIR}/examples/trim/plugin.cpp"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/install_consume.cmake")
  # cmake/gsdf_new_plugin.cmake, run as a new user runs it, and its project
  # built and tested.
  add_test(NAME new_plugin
           COMMAND "${CMAKE_COMMAND}" "-DSDK=${CMAKE_CURRENT_SOURCE_DIR}"
                   "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/new_plugin" "-DCONFIG=$<CONFIG>"
                   "-DGEN=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                   "-DTOOLSET=${CMAKE_GENERATOR_TOOLSET}"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/new_plugin.cmake")
  # gsdf_add_plugin's manifest of the bundles it ships (and the FIXTURE it leaves out), read
  # from a scratch project's build.
  add_test(NAME products_manifest
           COMMAND "${CMAKE_COMMAND}" "-DSDK=${CMAKE_CURRENT_SOURCE_DIR}"
                   "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/products_manifest" "-DCONFIG=$<CONFIG>"
                   "-DGEN=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                   "-DTOOLSET=${CMAKE_GENERATOR_TOOLSET}"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/products_manifest.cmake")
  # The widgets with RTTI off, which a dynamic_cast once made throw.
  add_executable(no_rtti_test tests/no_rtti_test.cpp)
  target_link_libraries(no_rtti_test PRIVATE gsdf_sdk)
  target_compile_options(no_rtti_test PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/GR-,-fno-rtti>)
  add_test(NAME no_rtti COMMAND no_rtti_test)
  # One program per area: these replace operator new to count allocations,
  # start threads and processes, or talk to the OS, so they stay out of
  # sdk_tests. Each prints its checks and fails on any.
  find_package(Threads REQUIRED)
  foreach(_area dsp_maths dsp_options filter_design simd_types fft convolution precision spectrum midi_osc core_crypto audio_io core_data gui_widgets audio_sources gui_infra system modules opengl mac_input javascript app_infra app_windows mac_host)
    add_executable(${_area}_test tests/${_area}_test.cpp)
    target_link_libraries(${_area}_test PRIVATE gsdf_sdk Threads::Threads)
    add_test(NAME ${_area} COMMAND ${_area}_test)
  endforeach()
  # dsp_options decodes the audio fixtures from memory against the files.
  target_compile_definitions(dsp_options_test PRIVATE GSDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  # images reads its fixtures from tests/data; code_editor shares sdk_tests'
  # temp_path.h.
  add_executable(images_test tests/images_test.cpp)
  target_link_libraries(images_test PRIVATE gsdf_sdk Threads::Threads)
  target_compile_definitions(images_test PRIVATE GSDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  add_test(NAME images COMMAND images_test)
  # The PNG writer against PngDecoder, and against macOS's own reader (sips) where there is one.
  add_executable(png_write_test tests/png_write_test.cpp)
  target_link_libraries(png_write_test PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME png_write COMMAND png_write_test)
  # A font compiled into the test through gsdf_embed_files, loaded in place, moved along its weight axis.
  gsdf_embed_files(_embedded_font_src NAME gsdf_test_fonts
                   FILES "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/svgtext/GsdfTextVar.ttf")
  add_executable(embedded_font_test tests/embedded_font_test.cpp "${_embedded_font_src}")
  target_link_libraries(embedded_font_test PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME embedded_font COMMAND embedded_font_test)
  # Text cut by its clip. A pointer sum that leaves its buffer stops it: the check traps, so it needs no runtime.
  add_executable(font_clip_test tests/font_clip_test.cpp "${_embedded_font_src}")
  target_link_libraries(font_clip_test PRIVATE gsdf_sdk Threads::Threads)
  if(NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(font_clip_test PRIVATE -fsanitize=pointer-overflow -fsanitize-undefined-trap-on-error)
  endif()
  add_test(NAME font_clip COMMAND font_clip_test)
  add_executable(code_editor_test tests/code_editor_test.cpp)
  target_link_libraries(code_editor_test PRIVATE gsdf_sdk Threads::Threads)
  target_include_directories(code_editor_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  add_test(NAME code_editor COMMAND code_editor_test)
  if(UNIX AND NOT APPLE)
    target_link_libraries(opengl_test PRIVATE dl)
  endif()
  # Box2DRenderer against a Box2D the user points at: nothing is vendored.
  set(GSDF_BOX2D_DIR "" CACHE PATH "A Box2D source tree (3.1+ or 2.4) for box2d_renderer_test")
  if(GSDF_BOX2D_DIR)
    if(EXISTS "${GSDF_BOX2D_DIR}/include/box2d/id.h")
      enable_language(C)
      file(GLOB _b2 "${GSDF_BOX2D_DIR}/src/*.c")
    else()
      file(GLOB_RECURSE _b2 "${GSDF_BOX2D_DIR}/src/*.cpp")
    endif()
    add_library(gsdf_box2d STATIC ${_b2})
    set_target_properties(gsdf_box2d PROPERTIES C_STANDARD 17)
    target_include_directories(gsdf_box2d PUBLIC "${GSDF_BOX2D_DIR}/include" PRIVATE "${GSDF_BOX2D_DIR}/src")
    add_executable(box2d_renderer_test tests/box2d_renderer_test.cpp)
    target_link_libraries(box2d_renderer_test PRIVATE gsdf_sdk gsdf_box2d)
    add_test(NAME box2d_renderer COMMAND box2d_renderer_test)
  endif()
  if(APPLE)
    # DynamicFft on vDSP (GSDF_FFT_ACCELERATE): the same suite, held to the
    # DFT's definition instead of the portable transform's bits.
    add_executable(fft_accelerate_test tests/fft_test.cpp)
    target_link_libraries(fft_accelerate_test PRIVATE gsdf_sdk Threads::Threads "-framework Accelerate")
    target_compile_definitions(fft_accelerate_test PRIVATE GSDF_FFT_ACCELERATE=1)
    add_test(NAME fft_accelerate COMMAND fft_accelerate_test)
    target_link_libraries(mac_host_test PRIVATE "-framework AppKit" objc)
    # Run on a Mac, in a GUI session: what the AU host, the workgroups, the
    # accessibility bridge and the input methods find there. Never run here.
    add_executable(mac_host_selftest tests/mac_host_selftest.cpp)
    target_link_libraries(mac_host_selftest PRIVATE gsdf_sdk "-framework AudioToolbox"
                          "-framework CoreAudio" "-framework CoreFoundation" "-framework AppKit" objc)
    add_test(NAME mac_host_selftest COMMAND mac_host_selftest)
    # An AU's input, filled in by the host or handed over in its own buffers.
    add_executable(au_input_test tests/au_input_test.cpp)
    target_link_libraries(au_input_test PRIVATE gsdf_sdk "-framework AudioToolbox"
                          "-framework CoreFoundation" "-framework AppKit" objc)
    add_test(NAME au_input COMMAND au_input_test)
    add_executable(mac_input_selftest tests/mac_input_selftest.cpp)
    target_link_libraries(mac_input_selftest PRIVATE gsdf_sdk)
  elseif(UNIX)
    target_link_libraries(mac_host_test PRIVATE dl)
  endif()
  # plugin_state loads a LADSPA gain built here, through the host it tests.
  add_library(ladspa_gain_plugin MODULE tests/ladspa_gain_plugin.cpp)
  # This and the raw-API fixtures further down link nothing of the SDK's, so
  # they do not get gsdf_sdk's C++17, and AppleClang's default is C++98: the
  # first macOS build stopped at the first constexpr. Each asks for it itself.
  target_compile_features(ladspa_gain_plugin PRIVATE cxx_std_17)
  target_include_directories(ladspa_gain_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  add_executable(plugin_state_test tests/plugin_state_test.cpp)
  target_link_libraries(plugin_state_test PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME plugin_state COMMAND plugin_state_test $<TARGET_FILE:ladspa_gain_plugin>)
  if(UNIX AND NOT APPLE)
    target_link_libraries(plugin_state_test PRIVATE dl)
  endif()
  if(WIN32)
    # windows.h first, min and max left as macros, then the SDK.
    add_executable(windows_minmax_test tests/windows_minmax_test.cpp)
    target_link_libraries(windows_minmax_test PRIVATE gsdf_sdk)
    add_test(NAME windows_minmax COMMAND windows_minmax_test)
    # And at /W4 /WX, because it is the one translation unit that holds many
    # of the headers at once. The examples' objects below reach only what they
    # include, and two headers can clash only together: crypto.h's Blowfish
    # table, a local kPi, hid audio.h's gsdf::kPi (C4459), and a project at
    # /W4 /WX that included both did not compile.
    if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(windows_minmax_test PRIVATE /W4 /WX)
    endif()
  endif()
  if(MSVC)
    # The macOS build of a plugin (every format, the Cocoa editor, au_view.h)
    # and of the standalone, compiled here on every build: macOS CI is not
    # running, and the headers that choose a platform take _WIN32 first, so
    # nothing else here reads their Mac halves. __APPLE__ defined, _WIN32
    # undefined, Apple's declarations from tests/au_shim. Compile-only; see
    # tests/mac_syntax_plugin.cpp for what it does and does not prove.
    # One target each: both define the plugin's exports, and a library made
    # of the two objects warned of the duplicates (LNK4006).
    foreach(_mac plugin standalone audio_io modules opengl app_infra app_windows mac_input mac_host showcase player auv3 auv3_host)
      add_library(gsdf_mac_syntax_${_mac} OBJECT tests/mac_syntax_${_mac}.cpp)
      target_compile_features(gsdf_mac_syntax_${_mac} PRIVATE cxx_std_17)
      target_include_directories(gsdf_mac_syntax_${_mac} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${GSDF_SDK_DIR}/third_party/clap/include"
        "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim" "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/win"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc")
      target_compile_definitions(gsdf_mac_syntax_${_mac} PRIVATE __APPLE__=1
        GSDF_APPLE_SYNTAX_CHECK=1 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
      # /bigobj: these link nothing, so they do not get gsdf_sdk's, and a
      # Debug build of the plugin, the standalone and the showcase passes
      # 65,279 sections (C1128 on CI's Windows-Debug job).
      target_compile_options(gsdf_mac_syntax_${_mac} PRIVATE /U_WIN32 /W4 /bigobj
        "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc/posix_compat.h")
    endforeach()
    # The same, read as iOS (GSDF_IOS_SYNTAX_CHECK): the AUv3 with its
    # UIKit editor peer, and the standalone as an iPhone app -- RemoteIO,
    # the audio session, the app delegate. Against the same shim, so with the
    # same limits: the iOS SDK itself is read by CI's iOS job.
    foreach(_ios auv3 standalone)
      add_library(gsdf_ios_syntax_${_ios} OBJECT tests/mac_syntax_${_ios}.cpp)
      target_compile_features(gsdf_ios_syntax_${_ios} PRIVATE cxx_std_17)
      target_include_directories(gsdf_ios_syntax_${_ios} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${GSDF_SDK_DIR}/third_party/clap/include"
        "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim" "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/win"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc")
      target_compile_definitions(gsdf_ios_syntax_${_ios} PRIVATE __APPLE__=1
        GSDF_APPLE_SYNTAX_CHECK=1 GSDF_IOS_SYNTAX_CHECK=1 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
      target_compile_options(gsdf_ios_syntax_${_ios} PRIVATE /U_WIN32 /W4 /bigobj
        "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc/posix_compat.h")
    endforeach()
    # The system layer's POSIX halves (sockets, spawn, mmap), read as macOS.
    add_library(gsdf_system_syntax OBJECT tests/system_syntax.cpp)
    target_compile_features(gsdf_system_syntax PRIVATE cxx_std_17)
    target_include_directories(gsdf_system_syntax PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/win" "${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc")
    target_compile_definitions(gsdf_system_syntax PRIVATE __APPLE__=1
      GSDF_APPLE_SYNTAX_CHECK=1 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    target_compile_options(gsdf_system_syntax PRIVATE /U_WIN32 /W4
      "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/au_shim/msvc/posix_compat.h")
  endif()

  add_executable(gsdf_sdk_tests tests/sdk_tests.cpp)
  target_link_libraries(gsdf_sdk_tests PRIVATE gsdf_sdk)
  # thread_pool.h uses std::thread, which on glibc needs pthread at LINK time
  # even though the header compiles without it. MSVC needs nothing.
  find_package(Threads REQUIRED)
  target_link_libraries(gsdf_sdk_tests PRIVATE Threads::Threads)
  target_compile_definitions(gsdf_sdk_tests
    PRIVATE GSDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
            GSDF_TEST_PROJECT_VERSION="${PROJECT_VERSION}")
  target_include_directories(gsdf_sdk_tests PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  if(APPLE)
    # The MIDI-output tests reach CoreMIDI (MIDIClientCreate and friends), and
    # the file dialog reaches AppKit through the Objective-C runtime. Neither
    # is dlopened the way the Linux backends are, so both must be LINKED.
    target_link_libraries(gsdf_sdk_tests PRIVATE
      "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit" objc)
  endif()
  # Run from an empty folder of its own: the suite fails when it finds a `gsdf-` entry in the directory it ran from
  # (litter), and the build folder holds the generated `gsdf-embedded`.
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sdk_tests_run")
  add_test(NAME sdk_tests COMMAND gsdf_sdk_tests
           WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sdk_tests_run")

  # ── Windows on Arm, parsed ─────────────────────────────────────────────────
  # No ARM64 CRT is installed on the box that develops this, so nothing here
  # can LINK for Windows on Arm -- and the denormal guard shipped GNU inline
  # assembly under _M_ARM64, which cl.exe rejects outright, for as long as
  # nothing compiled for that target. clang-cl parses for any architecture it
  # was built with, so whenever it IS the compiler (the build farm's, and the
  # Windows-clangcl CI job) every translation unit that reaches a
  # platform-specific line is parsed for aarch64-pc-windows-msvc as a test.
  # See tests/arm64_syntax.cmake for what that proves and what it cannot.
  if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"
     AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "[Aa][Rr][Mm]64")
    # The paths themselves, not the target's INTERFACE_INCLUDE_DIRECTORIES:
    # that property carries $<BUILD_INTERFACE:>/$<INSTALL_INTERFACE:> since the
    # SDK became installable, and add_test evaluates the install half to an
    # EMPTY list element -- a bare "/I" that clang-cl then feeds the NEXT
    # argument (the WebView2 include) as its directory. WebView2.h not found.
    set(_arm64_inc "${CMAKE_CURRENT_SOURCE_DIR}/include"
                   "${CMAKE_CURRENT_SOURCE_DIR}/third_party/clap/include")
    set(_arm64_defs "_CRT_SECURE_NO_WARNINGS")
    if(TARGET gsdf_webview2)
      get_target_property(_wv2_inc gsdf_webview2 INTERFACE_INCLUDE_DIRECTORIES)
      list(APPEND _arm64_inc ${_wv2_inc})
      list(APPEND _arm64_defs "GSDF_HAS_WEBVIEW2=1")
    endif()
    add_test(NAME windows_arm64_syntax
      COMMAND "${CMAKE_COMMAND}" "-DCXX=${CMAKE_CXX_COMPILER}"
              "-DSDK=${CMAKE_CURRENT_SOURCE_DIR}" "-DINCLUDES=${_arm64_inc}"
              "-DDEFS=${_arm64_defs}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64_syntax.cmake")
  endif()

  # Every parser that reads bytes it did not write, under mutation. The quick
  # pass here is seconds; scripts/sdk-sanitize.mjs runs the same binary at
  # depth under ASan+UBSan, which is where it found what it has found.
  add_executable(fuzz_parsers tests/fuzz_parsers.cpp)
  target_link_libraries(fuzz_parsers PRIVATE gsdf_sdk)
  target_compile_definitions(fuzz_parsers
    PRIVATE GSDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  target_include_directories(fuzz_parsers PRIVATE
    "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
  if(UNIX AND NOT APPLE)
    target_link_libraries(fuzz_parsers PRIVATE dl Threads::Threads)
  endif()
  # Every fuzzer runs a shorter walk in Debug, where it is twenty times
  # slower: the Debug suite is there for what only a debug build checks --
  # the STL's iterator checks, asserts -- not for depth. A fuzzer that hangs
  # fails at ten minutes (GSDF_FUZZ_TESTS below), not ctest's default
  # twenty-five.
  add_test(NAME fuzz_parsers COMMAND fuzz_parsers --iterations $<IF:$<CONFIG:Debug>,30,120>)
  # The state loader every format shares, fed damaged sessions through CLAP's
  # state extension with the ducker compiled in.
  add_executable(fuzz_state tests/fuzz_state.cpp)
  target_link_libraries(fuzz_state PRIVATE gsdf_sdk)
  # As every test with a plugin compiled in: the wrapper's backends dlopen and
  # its handovers start threads, and glibc before 2.34 keeps both apart.
  if(UNIX AND NOT APPLE)
    target_link_libraries(fuzz_state PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME fuzz_state COMMAND fuzz_state)
  # Every order of calls the CLAP specification allows, walked at random --
  # rates, block sizes down to zero, resets, flushes and state loads at any
  # point -- against three examples that between them have notes, a sidechain
  # and aux outputs.
  foreach(fx synth ducker splitter)
    add_executable(fuzz_calls_${fx} tests/fuzz_calls.cpp)
    target_link_libraries(fuzz_calls_${fx} PRIVATE gsdf_sdk)
    target_compile_definitions(fuzz_calls_${fx} PRIVATE
      GSDF_FUZZ_PLUGIN="${CMAKE_CURRENT_SOURCE_DIR}/examples/${fx}/plugin.cpp")
    if(UNIX AND NOT APPLE)
      target_link_libraries(fuzz_calls_${fx} PRIVATE dl Threads::Threads)
    endif()
    add_test(NAME fuzz_calls_${fx} COMMAND fuzz_calls_${fx} --steps $<IF:$<CONFIG:Debug>,2000,20000>)
  endforeach()
  # The native generic editor under random hands: mouse, wheel, keys and
  # resizes through the MouseRouter a window uses, every kind of row.
  add_executable(fuzz_ui tests/fuzz_ui.cpp)
  target_link_libraries(fuzz_ui PRIVATE gsdf_sdk)
  add_test(NAME fuzz_ui COMMAND fuzz_ui --steps $<IF:$<CONFIG:Debug>,1500,10000>)
  # ...and the rest of the toolkit: text fields, lists, tables, a tree, tabs,
  # a viewport, collapsible sections, range sliders and a keyboard together.
  add_executable(fuzz_widgets tests/fuzz_widgets.cpp)
  target_link_libraries(fuzz_widgets PRIVATE gsdf_sdk)
  # 2000 at least: it requires the events to have reached eight of its ten
  # kinds of callback, and 800 sometimes do not.
  add_test(NAME fuzz_widgets COMMAND fuzz_widgets --steps $<IF:$<CONFIG:Debug>,2000,4000>)
  # The drawing API fed what paint code computes when it goes wrong -- NaN,
  # infinities, 1e30, zero and negative sizes -- through every call, with a
  # watchdog for a call that never returns. Seconds here; the default 20000
  # frames, and scripts/sdk-sanitize.mjs, go deeper.
  add_executable(fuzz_graphics tests/fuzz_graphics.cpp)
  target_link_libraries(fuzz_graphics PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(fuzz_graphics PRIVATE Threads::Threads)
  endif()
  add_test(NAME fuzz_graphics COMMAND fuzz_graphics --steps $<IF:$<CONFIG:Debug>,300,1500>)

  # Area fuzzers: random input through each area's parsers and widgets.
  add_executable(fuzz_midi_osc tests/fuzz_midi_osc.cpp)
  target_link_libraries(fuzz_midi_osc PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_midi_osc COMMAND fuzz_midi_osc --cases $<IF:$<CONFIG:Debug>,4000,24000>)
  add_executable(fuzz_core_crypto tests/fuzz_core_crypto.cpp)
  target_link_libraries(fuzz_core_crypto PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_core_crypto COMMAND fuzz_core_crypto --iterations $<IF:$<CONFIG:Debug>,300,1500>)
  add_executable(fuzz_audio_io tests/fuzz_audio_io.cpp)
  target_link_libraries(fuzz_audio_io PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_audio_io COMMAND fuzz_audio_io)
  add_executable(fuzz_core_data tests/fuzz_core_data.cpp)
  target_link_libraries(fuzz_core_data PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_core_data COMMAND fuzz_core_data)
  add_executable(fuzz_plugin_state tests/fuzz_plugin_state.cpp)
  target_link_libraries(fuzz_plugin_state PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_plugin_state COMMAND fuzz_plugin_state)
  if(UNIX AND NOT APPLE)
    target_link_libraries(fuzz_plugin_state PRIVATE dl)
  endif()
  # User preset files from a folder anybody can write to: the container, the
  # header-only listing reader, imports (.vstpreset too), loads into a probe
  # plugin, and the file-name rules on arbitrary bytes.
  add_executable(fuzz_user_presets tests/fuzz_user_presets.cpp)
  target_link_libraries(fuzz_user_presets PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_user_presets COMMAND fuzz_user_presets)
  if(UNIX AND NOT APPLE)
    target_link_libraries(fuzz_user_presets PRIVATE dl)
  endif()
  add_executable(fuzz_gui_widgets tests/fuzz_gui_widgets.cpp)
  target_link_libraries(fuzz_gui_widgets PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_gui_widgets COMMAND fuzz_gui_widgets --steps $<IF:$<CONFIG:Debug>,2000,4000>)
  add_executable(fuzz_images tests/fuzz_images.cpp)
  target_link_libraries(fuzz_images PRIVATE gsdf_sdk Threads::Threads)
  target_compile_definitions(fuzz_images PRIVATE GSDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  add_test(NAME fuzz_images COMMAND fuzz_images --iterations $<IF:$<CONFIG:Debug>,20,60>)
  add_executable(fuzz_gui_infra tests/fuzz_gui_infra.cpp)
  target_link_libraries(fuzz_gui_infra PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_gui_infra COMMAND fuzz_gui_infra 20000)
  add_executable(fuzz_code_editor tests/fuzz_code_editor.cpp)
  target_link_libraries(fuzz_code_editor PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_code_editor COMMAND fuzz_code_editor --steps 20000 --seed 1)
  add_executable(fuzz_system tests/fuzz_system.cpp)
  target_link_libraries(fuzz_system PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_system COMMAND fuzz_system)
  add_executable(fuzz_modules tests/fuzz_modules.cpp)
  target_link_libraries(fuzz_modules PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_modules COMMAND fuzz_modules)
  add_executable(fuzz_javascript tests/fuzz_javascript.cpp)
  target_link_libraries(fuzz_javascript PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_javascript COMMAND fuzz_javascript)
  add_executable(fuzz_app_infra tests/fuzz_app_infra.cpp)
  target_link_libraries(fuzz_app_infra PRIVATE gsdf_sdk Threads::Threads)
  add_test(NAME fuzz_app_infra COMMAND fuzz_app_infra --iterations $<IF:$<CONFIG:Debug>,3000,20000>)

  # The wasm ABI's pooled instances, compiled natively: two handles in one
  # module, each with its own MIDI inlet and key, rendered out of order.
  add_executable(wasm_pool_test tests/wasm_pool_test.cpp)
  target_link_libraries(wasm_pool_test PRIVATE gsdf_sdk)
  add_test(NAME wasm_pool COMMAND wasm_pool_test)

  # The sampler example's sample handover, with a loading thread and a
  # rendering thread running against each other. Compiles the example's DSP
  # into the test (GSDF_EXAMPLE_DSP_ONLY), the way rt_safety_test does.
  add_executable(sampler_stress tests/sampler_stress_test.cpp)
  target_link_libraries(sampler_stress PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(sampler_stress PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME sampler_handover COMMAND sampler_stress 3)

  # The reverb example's impulse handover, the same way: state loads on one
  # thread while another renders.
  add_executable(reverb_stress tests/reverb_stress_test.cpp)
  target_link_libraries(reverb_stress PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(reverb_stress PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME reverb_handover COMMAND reverb_stress 3)

  # The two threads a plugin lives on, against each other: state loads,
  # preset loads, parameter reads, render-mode flips and interface edits on
  # the main thread while process() runs. The saturator is compiled INTO the
  # test, like rt_safety_test, so nothing hides behind a module boundary.
  # Three seconds here; scripts/sdk-sanitize.mjs runs it under TSan and ASan.
  # (One source: the test includes the example's plugin.cpp.)
  add_executable(concurrency_test tests/concurrency_test.cpp)
  target_link_libraries(concurrency_test PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(concurrency_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME concurrency_clap COMMAND concurrency_test 3)
  # A state loaded on the main thread while audio runs reaches a block whole
  # or not at all. One second, two threads.
  add_executable(state_race_test tests/state_race_test.cpp)
  target_link_libraries(state_race_test PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(state_race_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME state_race COMMAND state_race_test 1)

  # Loads a BUILT .clap the way a DAW does, so what is tested is the shipped
  # artifact rather than a second build of the same source.
  add_executable(clap_host_test tests/clap_host_test.cpp)
  target_link_libraries(clap_host_test PRIVATE gsdf_sdk)
  if(UNIX AND NOT APPLE)
    target_link_libraries(clap_host_test PRIVATE dl)
  endif()
  add_test(NAME clap_effect COMMAND clap_host_test $<TARGET_FILE:GsdfSaturator>
           --expect-web-editor)
  add_test(NAME clap_instrument COMMAND clap_host_test $<TARGET_FILE:GsdfSynth>
           --expect-native-editor --expect-poly-mod --expect-sample-accurate
           --expect-mod-matrix)
  add_test(NAME clap_sidechain COMMAND clap_host_test $<TARGET_FILE:GsdfDucker>
                                       --expect-sidechain)
  add_test(NAME clap_channels COMMAND clap_host_test $<TARGET_FILE:GsdfTrim>
                                      --expect-channels 1 8)
  add_test(NAME clap_aux_outs COMMAND clap_host_test $<TARGET_FILE:GsdfSplitter>
                                      --expect-aux-outs 2 --expect-linked-stereo)
  add_test(NAME clap_midi_out COMMAND clap_host_test $<TARGET_FILE:GsdfArp>
                                      --expect-midi-out)
  add_test(NAME clap_sampler COMMAND clap_host_test $<TARGET_FILE:GsdfSampler>)
  add_test(NAME clap_reverb COMMAND clap_host_test $<TARGET_FILE:GsdfReverb>)
  # The showcase's own editor, opened by a host in a real window: the native
  # editor with a plugin's content in it rather than the generic one.
  add_test(NAME clap_showcase COMMAND clap_host_test $<TARGET_FILE:GsdfShowcase> --expect-native-editor)
  # A 64-bit DSP that emits MIDI and moves its latency, tail and state -- the
  # four things the double-precision path used to skip, and no example both
  # speaks doubles and does.
  gsdf_add_clap(GsdfDoubleFixture SOURCES tests/double_fixture.cpp)
  add_test(NAME clap_64bit_parity COMMAND clap_host_test $<TARGET_FILE:GsdfDoubleFixture>
                                          --expect-midi-out --expect-64bit-parity)

  # ── Hosting ────────────────────────────────────────────────────────────────
  # gsdf/host.h pointed at our own build output: it scans, loads, drives and
  # round-trips state on every .clap the build produced.
  add_executable(host_test tests/host_test.cpp)
  target_link_libraries(host_test PRIVATE gsdf_sdk)
  target_include_directories(host_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  # The VST3 half of host.h compiles only where Steinberg's C API is reachable.
  target_include_directories(host_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3)
  # The folder that CONTAINS the plugins, which is NOT TARGET_FILE_DIR on
  # macOS: a .clap there is a BUNDLE, so that expression points INSIDE it
  # (X.clap/Contents/MacOS) and the scan sees one bare binary and no plugins
  # at all. It worked on Windows and Linux because a .clap is a plain file
  # there -- and those were the only platforms that ever ran these tests.
  if(CMAKE_CONFIGURATION_TYPES)
    set(GSDF_PLUGIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
  else()
    set(GSDF_PLUGIN_DIR "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  add_test(NAME hosting COMMAND host_test "${GSDF_PLUGIN_DIR}")
  # A preset root of its own: the CLAP build's presets are files now, the
  # user's folder among them, and a developer's own presets must not change
  # the lists three formats are compared on.
  set_tests_properties(hosting PROPERTIES ENVIRONMENT
                       "GSDF_PRESET_ROOT=${CMAKE_CURRENT_BINARY_DIR}/test-presets")
  # Two instances of every plugin built here, set differently and run
  # interleaved as two tracks are, each against itself alone: a static shared
  # between instances is one track's sound leaking into another's.
  add_executable(instances_test tests/instances_test.cpp)
  target_link_libraries(instances_test PRIVATE gsdf_sdk)
  gsdf_enable_hosting(instances_test)
  add_test(NAME instances COMMAND instances_test "${GSDF_PLUGIN_DIR}")
  # Every plugin built here, in every format, walked at random through every
  # order of calls the host allows: prepare and release at any rate, block
  # size and width, blocks with MIDI, resets, parameters, state, restarts.
  add_executable(fuzz_hosted tests/fuzz_hosted.cpp)
  target_link_libraries(fuzz_hosted PRIVATE gsdf_sdk)
  gsdf_enable_hosting(fuzz_hosted)
  add_test(NAME fuzz_hosted COMMAND fuzz_hosted "${GSDF_PLUGIN_DIR}" --steps $<IF:$<CONFIG:Debug>,300,3000>)
  # Every kind of MIDI a hosted VST3 emits, kept by the host.
  add_executable(vst3_host_midi_test tests/vst3_host_midi_test.cpp)
  target_link_libraries(vst3_host_midi_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_host_midi_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_host_midi_test PRIVATE dl)
  endif()
  add_test(NAME vst3_host_midi COMMAND vst3_host_midi_test "${GSDF_PLUGIN_DIR}")
  if(WIN32)
    # A web editor with no WebView2 runtime must fall back to the native one.
    add_executable(webview_fallback_test tests/webview_fallback_test.cpp)
    target_link_libraries(webview_fallback_test PRIVATE gsdf_sdk)
    target_include_directories(webview_fallback_test PRIVATE
      "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
    add_test(NAME webview_fallback COMMAND webview_fallback_test "${GSDF_PLUGIN_DIR}")

    # What a web editor's page may do on a real WebView2: stay put, open no
    # windows, and come up at all past what NavigateToString takes.
    add_executable(webview_page_test tests/webview_page_test.cpp)
    target_link_libraries(webview_page_test PRIVATE gsdf_sdk)
    add_test(NAME webview_page COMMAND webview_page_test)

    # A WASAPI stream whose device is unplugged reports it and stops, driven
    # through a fake client that fails the way an invalidated one does.
    add_executable(wasapi_lost_test tests/wasapi_lost_test.cpp)
    target_link_libraries(wasapi_lost_test PRIVATE gsdf_sdk)
    add_test(NAME wasapi_lost COMMAND wasapi_lost_test)
  endif()

  # What every built plugin EXPORTS, read from the binary: the entry points
  # its format needs and nothing else. Hidden visibility and -Bsymbolic are
  # flags, and a flag that stops being applied fails silently -- two plugins
  # in one host resolving each other's inline descriptor -- so the artifact is
  # read back rather than the flag trusted.
  add_executable(exports_test tests/exports_test.cpp)
  target_compile_features(exports_test PRIVATE cxx_std_17)
  add_test(NAME exported_symbols COMMAND exports_test "${GSDF_PLUGIN_DIR}")

  # The editor opened and closed until a leak would show. WebView2's COM
  # objects leaked on every open once, found by reading; this measures the
  # process's handles and private bytes across cycles instead.
  add_executable(editor_soak_test tests/editor_soak_test.cpp)
  target_link_libraries(editor_soak_test PRIVATE gsdf_sdk)
  target_include_directories(editor_soak_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  target_include_directories(editor_soak_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3)
  if(WIN32)
    target_link_libraries(editor_soak_test PRIVATE psapi)
    add_test(NAME editor_soak COMMAND editor_soak_test "${GSDF_PLUGIN_DIR}/GsdfGuiProbe.clap" 12)
  endif()

  # Render a file through a plugin with our own host: the reference half of
  # scripts/daw-render.mjs, which renders the same file in REAPER and compares.
  add_executable(render_tool tests/render_tool.cpp)
  target_link_libraries(render_tool PRIVATE gsdf_sdk)
  target_include_directories(render_tool PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  target_include_directories(render_tool PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3)

  # The plugin graph, built from our own plugins: a chain, a parallel split,
  # and the delay compensation that is the whole reason it is a graph.
  add_executable(graph_test tests/graph_test.cpp)
  target_link_libraries(graph_test PRIVATE gsdf_sdk)
  target_include_directories(graph_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  add_test(NAME graph COMMAND graph_test "${GSDF_PLUGIN_DIR}")
  set_tests_properties(hosting PROPERTIES DEPENDS "clap_effect")

  # ── Real-time safety ───────────────────────────────────────────────────────
  # One binary per plugin, each compiling that plugin's source into itself so
  # global operator new can count what the wrapper and the DSP allocate.
  gsdf_add_rt_test(rt_saturator SOURCES examples/saturator/plugin.cpp)
  gsdf_add_rt_test(rt_synth     SOURCES examples/synth/plugin.cpp)
  gsdf_add_rt_test(rt_ducker    SOURCES examples/ducker/plugin.cpp)
  gsdf_add_rt_test(rt_splitter  SOURCES examples/splitter/plugin.cpp)
  gsdf_add_rt_test(rt_arp       SOURCES examples/arp/plugin.cpp)
  gsdf_add_rt_test(rt_sampler   SOURCES examples/sampler/plugin.cpp)
  gsdf_add_rt_test(rt_reverb    SOURCES examples/reverb/plugin.cpp)
  # trim is the one example with a 64-bit path, so it is the one that makes the
  # audit's double-precision leg run at all; guiprobe is here because a fixture
  # that allocates on the audio thread would poison every GUI test that uses it.
  gsdf_add_rt_test(rt_trim      SOURCES examples/trim/plugin.cpp)
  gsdf_add_rt_test(rt_guiprobe  SOURCES examples/guiprobe/plugin.cpp)
  gsdf_add_rt_test(rt_showcase  SOURCES examples/showcase/plugin.cpp)
  foreach(rt saturator synth ducker splitter arp sampler reverb trim guiprobe showcase)
    add_test(NAME rt_safety_${rt} COMMAND rt_${rt})
  endforeach()

  # The VST3 wrapper compiled into a test, as above, so its Instance can be
  # read: the editor's load meter and scope must be fed, at the real rate.
  # The CLAP wrapper compiled into a test the same way, its Instance read
  # after driving it through the C API.
  add_executable(clap_wrapper_test tests/clap_wrapper_test.cpp)
  target_link_libraries(clap_wrapper_test PRIVATE gsdf_sdk)
  add_test(NAME clap_wrapper COMMAND clap_wrapper_test)
  add_executable(clap_preset_test tests/clap_preset_test.cpp)
  target_link_libraries(clap_preset_test PRIVATE gsdf_sdk)
  add_test(NAME clap_preset COMMAND clap_preset_test)
  add_executable(clap_notes_test tests/clap_notes_test.cpp)
  target_link_libraries(clap_notes_test PRIVATE gsdf_sdk)
  add_test(NAME clap_notes COMMAND clap_notes_test)

  add_executable(vst3_feeds_test tests/vst3_feeds_test.cpp)
  target_link_libraries(vst3_feeds_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_feeds_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  add_test(NAME vst3_feeds COMMAND vst3_feeds_test)
  # Note offsets, zero-sample calls and blocks past the promised maximum.
  add_executable(vst3_events_test tests/vst3_events_test.cpp)
  target_link_libraries(vst3_events_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_events_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  add_test(NAME vst3_events COMMAND vst3_events_test)
  # A DSP that reports its own state changes, in both precisions.
  add_executable(vst3_dirty_test tests/vst3_dirty_test.cpp)
  target_link_libraries(vst3_dirty_test PRIVATE gsdf_sdk Threads::Threads)
  target_include_directories(vst3_dirty_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  add_test(NAME vst3_dirty COMMAND vst3_dirty_test)
  # A host's start over in CLAP, VST3, LV2 and, on a Mac, AU and AUv3: with a reset() in the DSP, and without.
  foreach(_reset 1 0)
    set(_name host_reset_test)
    if(NOT _reset)
      set(_name host_no_reset_test)
    endif()
    add_executable(${_name} tests/host_reset_test.cpp)
    target_compile_definitions(${_name} PRIVATE GSDF_TEST_RESET=${_reset})
    target_link_libraries(${_name} PRIVATE gsdf_sdk)
    target_include_directories(${_name} PRIVATE "${GSDF_SDK_DIR}/third_party/vst3"
                               "${GSDF_SDK_DIR}/third_party/lv2/include")
    if(APPLE)
      target_link_libraries(${_name} PRIVATE "-framework AudioToolbox" "-framework AVFoundation"
                            "-framework CoreAudioKit" "-framework CoreMIDI" "-framework CoreFoundation"
                            "-framework WebKit" "-framework AppKit" objc)
    endif()
  endforeach()
  add_test(NAME host_reset COMMAND host_reset_test)
  add_test(NAME host_no_reset COMMAND host_no_reset_test)
  # A note effect emitting every kind of MIDI message.
  add_executable(vst3_midiout_test tests/vst3_midiout_test.cpp)
  target_link_libraries(vst3_midiout_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_midiout_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  add_test(NAME vst3_midiout COMMAND vst3_midiout_test)
  # A note-on's own tuning, in cents, reaching an expressive DSP.
  add_executable(vst3_tuning_test tests/vst3_tuning_test.cpp)
  target_link_libraries(vst3_tuning_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_tuning_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  add_test(NAME vst3_tuning COMMAND vst3_tuning_test)
  # The MIDI stack's portable half against the inputs a review broke it with.
  add_executable(midi_stack_test tests/midi_stack_test.cpp)
  target_link_libraries(midi_stack_test PRIVATE gsdf_sdk)
  # It opens the MIDI ports, so it needs the backends' libraries.
  if(APPLE)
    target_link_libraries(midi_stack_test PRIVATE
      "-framework CoreMIDI" "-framework CoreFoundation" objc)
  elseif(UNIX)
    target_link_libraries(midi_stack_test PRIVATE dl Threads::Threads)
  elseif(WIN32)
    target_link_libraries(midi_stack_test PRIVATE winmm)
  endif()
  add_test(NAME midi_stack COMMAND midi_stack_test)
  # PluginGraph against in-memory nodes whose latency the test moves.
  add_executable(graph_unit_test tests/graph_unit_test.cpp)
  target_link_libraries(graph_unit_test PRIVATE gsdf_sdk)
  target_include_directories(graph_unit_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include"
                                                    "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX)
    target_link_libraries(graph_unit_test PRIVATE dl)
  endif()
  add_test(NAME graph_unit COMMAND graph_unit_test)
  # The headers as a user's project includes them: all of <windows.h> first,
  # and plugin_cache.h with no VST3 SDK on the path (a CLAP-only host). Built
  # WITHOUT third_party/vst3 on purpose; it passes by compiling.
  add_executable(build_shapes_test tests/build_shapes_test.cpp)
  target_link_libraries(build_shapes_test PRIVATE gsdf_sdk)
  if(UNIX)
    target_link_libraries(build_shapes_test PRIVATE dl)
  endif()
  add_test(NAME build_shapes COMMAND build_shapes_test)

  # The SAME sources, built as VST3 and driven by a VST3 host. Normalised
  # parameters, COM refcounting and bus arrangements are where a wrapper goes
  # silently wrong, so each is asserted against the shipped artifact.
  gsdf_add_vst3(GsdfDuckerVST3 SOURCES examples/ducker/plugin.cpp)
  gsdf_add_vst3(GsdfTrimVST3 SOURCES examples/trim/plugin.cpp)
  gsdf_add_vst3(GsdfSplitterVST3 SOURCES examples/splitter/plugin.cpp)
  gsdf_add_vst3(GsdfArpVST3 SOURCES examples/arp/plugin.cpp)
  gsdf_add_vst3(GsdfSamplerVST3 SOURCES examples/sampler/plugin.cpp)
  gsdf_add_vst3(GsdfReverbVST3 SOURCES examples/reverb/plugin.cpp)

  # macOS only; built and auval-validated by the SDK workflow on a Mac.
  gsdf_add_au(GsdfDuckerAU SUBTYPE "Duk1" MANUFACTURER "Gsdf" VENDOR "GSDF" SOURCES examples/ducker/plugin.cpp)
  gsdf_add_au(GsdfTrimAU SUBTYPE "Trm1" MANUFACTURER "Gsdf" VENDOR "GSDF" SOURCES examples/trim/plugin.cpp)
  gsdf_add_au(GsdfSplitterAU SUBTYPE "Spl1" MANUFACTURER "Gsdf" VENDOR "GSDF" SOURCES examples/splitter/plugin.cpp)
  gsdf_add_au(GsdfArpAU SUBTYPE "Arp1" MANUFACTURER "Gsdf" VENDOR "GSDF" TYPE "aumu" SOURCES examples/arp/plugin.cpp)
  gsdf_add_au(GsdfSamplerAU SUBTYPE "Smp1" MANUFACTURER "Gsdf" VENDOR "GSDF" TYPE "aumu" SOURCES examples/sampler/plugin.cpp)
  gsdf_add_au(GsdfReverbAU SUBTYPE "Rvb1" MANUFACTURER "Gsdf" VENDOR "GSDF" TYPE "aufx" SOURCES examples/reverb/plugin.cpp)
  # The note effect as an AUv3: MIDI in, MIDI out through the host's block.
  gsdf_add_auv3(GsdfArpAUv3 SUBTYPE "Arp3" MANUFACTURER "Gsdf" VENDOR "GSDF" TYPE "aumu"
    SOURCES examples/arp/plugin.cpp)
  # The AUv3 wrapper driven in process as a host drives it (tests/
  # auv3_selftest.cpp): an effect, an instrument and a note effect. auval
  # checks the built extensions on CI's Mac as well, across the process
  # boundary these cannot reach.
  if(APPLE)
    foreach(_ex saturator synth arp)
      add_executable(auv3_selftest_${_ex} tests/auv3_selftest.cpp examples/${_ex}/plugin.cpp)
      target_link_libraries(auv3_selftest_${_ex} PRIVATE gsdf_sdk
        "-framework Foundation" "-framework AudioToolbox" "-framework AVFoundation"
        "-framework CoreAudioKit" "-framework CoreMIDI" "-framework CoreFoundation" "-framework WebKit" objc)
      if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        target_link_libraries(auv3_selftest_${_ex} PRIVATE "-framework UIKit")
      else()
        target_link_libraries(auv3_selftest_${_ex} PRIVATE "-framework AppKit")
      endif()
      target_compile_definitions(auv3_selftest_${_ex} PRIVATE GSDF_BUILD_AUV3=1)
    endforeach()
    add_test(NAME auv3_effect COMMAND auv3_selftest_saturator --effect --params 4 --presets 3 --subtype Sat9)
    add_test(NAME auv3_instrument COMMAND auv3_selftest_synth --instrument --params 22 --presets 0 --subtype Syn9)
    add_test(NAME auv3_midi_out COMMAND auv3_selftest_arp --instrument --midi-out --params 3 --subtype Arp9)
    # Freed memory scribbled over, here and (SIMCTL_CHILD_) in the simulator:
    # a unit read after it is freed then fails every time, where the Mac's
    # allocator once left a freed one readable and the test passed.
    set_tests_properties(auv3_effect auv3_instrument auv3_midi_out PROPERTIES
      ENVIRONMENT "MallocScribble=1;SIMCTL_CHILD_MallocScribble=1")
  endif()

  add_executable(vst3_host_test tests/vst3_host_test.cpp)
  target_link_libraries(vst3_host_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_host_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_host_test PRIVATE dl)
  endif()
  add_test(NAME vst3_effect COMMAND vst3_host_test $<TARGET_FILE:GsdfSaturatorVST3>)
  add_test(NAME vst3_instrument COMMAND vst3_host_test $<TARGET_FILE:GsdfSynthVST3>
                                        --expect-mpe --expect-pressure
           --expect-native-editor --expect-sample-accurate)
  add_test(NAME vst3_sidechain COMMAND vst3_host_test $<TARGET_FILE:GsdfDuckerVST3>
                                       --expect-sidechain)
  # Trim also carries the native-editor drag: its generic editor has no
  # parameter groups, so its first slider is at a place a test can find.
  add_test(NAME vst3_channels COMMAND vst3_host_test $<TARGET_FILE:GsdfTrimVST3>
                                      --expect-channels 1 8
                                      --expect-native-editor --drag-native-editor)
  add_test(NAME vst3_aux_outs COMMAND vst3_host_test $<TARGET_FILE:GsdfSplitterVST3>
                                      --expect-aux-outs 2)
  add_test(NAME vst3_midi_out COMMAND vst3_host_test $<TARGET_FILE:GsdfArpVST3>
                                      --expect-midi-out)
  add_test(NAME vst3_sampler COMMAND vst3_host_test $<TARGET_FILE:GsdfSamplerVST3>
                                     --expect-mpe)
  add_test(NAME vst3_reverb COMMAND vst3_host_test $<TARGET_FILE:GsdfReverbVST3>)
  add_test(NAME vst3_showcase COMMAND vst3_host_test $<TARGET_FILE:GsdfShowcaseVST3> --expect-native-editor)

  # gsdf/host.h gives back every VST3 reference it takes: a plugin counting
  # its own live DSPs reads 1 loaded and 0 unloaded. Built outside the scanned
  # folder, where exports_test and every scan hold plugins to the shipped
  # ones' rules.
  gsdf_add_vst3(GsdfLifetimeFixture SOURCES tests/lifetime_fixture.cpp)
  set_target_properties(GsdfLifetimeFixture PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(vst3_lifetime_test tests/vst3_lifetime_test.cpp)
  target_link_libraries(vst3_lifetime_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_lifetime_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_lifetime_test PRIVATE dl)
  endif()
  if(APPLE)
    set(_lifetime_fixture "$<TARGET_BUNDLE_DIR:GsdfLifetimeFixture>")
  else()
    set(_lifetime_fixture "$<TARGET_FILE:GsdfLifetimeFixture>")
  endif()
  add_test(NAME vst3_lifetime COMMAND vst3_lifetime_test "${_lifetime_fixture}")

  # A CLAP editor that reports itself destroyed, written against the raw API
  # because the SDK's wrapper never does: host.h must answer with destroy().
  add_library(GsdfGuiClosedFixture MODULE tests/gui_closed_fixture.cpp)
  target_compile_features(GsdfGuiClosedFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfGuiClosedFixture PRIVATE
    "${GSDF_SDK_DIR}/third_party/clap/include")
  set_target_properties(GsdfGuiClosedFixture PROPERTIES
    PREFIX "" SUFFIX ".clap"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(host_gui_closed_test tests/host_gui_closed_test.cpp)
  target_link_libraries(host_gui_closed_test PRIVATE gsdf_sdk)
  target_include_directories(host_gui_closed_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(host_gui_closed_test PRIVATE dl)
  endif()
  add_test(NAME host_gui_closed
           COMMAND host_gui_closed_test "$<TARGET_FILE:GsdfGuiClosedFixture>")

  # A CLAP plugin that counts flush() calls landing inside process(), against
  # the raw API: host.h must never make one while audio runs.
  add_library(GsdfFlushFixture MODULE tests/flush_fixture.cpp)
  target_compile_features(GsdfFlushFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfFlushFixture PRIVATE
    "${GSDF_SDK_DIR}/third_party/clap/include")
  set_target_properties(GsdfFlushFixture PROPERTIES
    PREFIX "" SUFFIX ".clap"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(host_flush_test tests/host_flush_test.cpp)
  target_link_libraries(host_flush_test PRIVATE gsdf_sdk)
  target_include_directories(host_flush_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(host_flush_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME host_flush
           COMMAND host_flush_test "$<TARGET_FILE:GsdfFlushFixture>")

  # Two CLAP plugins in one file, 250 and 4000 parameters, each reporting
  # every parameter every block: the host's id-to-position lookup must not
  # scale with the count.
  add_library(GsdfParamsFixture MODULE tests/params_fixture.cpp)
  target_compile_features(GsdfParamsFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfParamsFixture PRIVATE
    "${GSDF_SDK_DIR}/third_party/clap/include")
  set_target_properties(GsdfParamsFixture PROPERTIES
    PREFIX "" SUFFIX ".clap"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(host_params_test tests/host_params_test.cpp)
  target_link_libraries(host_params_test PRIVATE gsdf_sdk)
  target_include_directories(host_params_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(host_params_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME host_params
           COMMAND host_params_test "$<TARGET_FILE:GsdfParamsFixture>")

  # CLAP plugins with a sidechain, stereo-only and mono-only ports, each
  # counting every block whose buffers do not match what it declared.
  add_library(GsdfBusFixture MODULE tests/bus_fixture.cpp)
  target_compile_features(GsdfBusFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfBusFixture PRIVATE
    "${GSDF_SDK_DIR}/third_party/clap/include")
  set_target_properties(GsdfBusFixture PROPERTIES
    PREFIX "" SUFFIX ".clap"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(host_bus_test tests/host_bus_test.cpp)
  target_link_libraries(host_bus_test PRIVATE gsdf_sdk)
  target_include_directories(host_bus_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(host_bus_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME host_bus
           COMMAND host_bus_test "$<TARGET_FILE:GsdfBusFixture>")

  # A VST3 binary that is nothing but its module entry and exit, counting
  # both: host.h must call the exit once per entry that succeeded.
  add_library(GsdfModuleFixture MODULE tests/module_fixture.cpp)
  target_compile_features(GsdfModuleFixture PRIVATE cxx_std_17)
  set_target_properties(GsdfModuleFixture PROPERTIES
    PREFIX "" SUFFIX ".vst3"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  # A bare .vst3 file on every platform: describeFile() knows a VST3 by its
  # extension, and these were named .so on Linux, so the scan never entered
  # them there. Being .vst3, exported_symbols reads them as plugins, and on
  # Linux gcc exports the standard library's instantiations without a list.
  if(UNIX AND NOT APPLE)
    _gsdf_plugin_exports(GsdfModuleFixture GetPluginFactory ModuleEntry ModuleExit)
  endif()
  # A module that is unloaded while its licence is still being checked.
  add_library(GsdfLicenseUnloadFixture MODULE tests/license_unload_fixture.cpp)
  target_link_libraries(GsdfLicenseUnloadFixture PRIVATE gsdf_sdk Threads::Threads)
  set_target_properties(GsdfLicenseUnloadFixture PROPERTIES
    PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  add_executable(license_unload_test tests/license_unload_test.cpp)
  target_compile_features(license_unload_test PRIVATE cxx_std_17)
  target_link_libraries(license_unload_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  add_test(NAME license_unload
           COMMAND license_unload_test "$<TARGET_FILE:GsdfLicenseUnloadFixture>")
  # VST3 processors written against the C API -- one with a sidechain bus,
  # one that takes stereo only -- counting every block whose buses differ
  # from the arrangements they agreed to.
  add_library(GsdfVst3BusFixture MODULE tests/vst3_bus_fixture.cpp)
  target_compile_features(GsdfVst3BusFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfVst3BusFixture PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  set_target_properties(GsdfVst3BusFixture PROPERTIES
    PREFIX "" SUFFIX ".vst3"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  if(UNIX AND NOT APPLE)
    _gsdf_plugin_exports(GsdfVst3BusFixture GetPluginFactory ModuleEntry ModuleExit)
  endif()
  add_executable(vst3_bus_test tests/vst3_bus_test.cpp)
  target_link_libraries(vst3_bus_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_bus_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_bus_test PRIVATE dl)
  endif()
  add_test(NAME vst3_bus COMMAND vst3_bus_test "$<TARGET_FILE:GsdfVst3BusFixture>")

  # A VST3 plugin with a separate controller class, against the C API: the
  # controller's edits must reach the processor and the halves be connected.
  add_library(GsdfVst3SplitFixture MODULE tests/vst3_split_fixture.cpp)
  target_compile_features(GsdfVst3SplitFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfVst3SplitFixture PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  set_target_properties(GsdfVst3SplitFixture PROPERTIES
    PREFIX "" SUFFIX ".vst3"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
  if(UNIX AND NOT APPLE)
    _gsdf_plugin_exports(GsdfVst3SplitFixture GetPluginFactory ModuleEntry ModuleExit)
  endif()
  add_executable(vst3_split_test tests/vst3_split_test.cpp)
  target_link_libraries(vst3_split_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_split_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_split_test PRIVATE dl)
  endif()
  add_test(NAME vst3_split COMMAND vst3_split_test "$<TARGET_FILE:GsdfVst3SplitFixture>")

  add_executable(vst3_module_test tests/vst3_module_test.cpp)
  target_link_libraries(vst3_module_test PRIVATE gsdf_sdk)
  target_include_directories(vst3_module_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(vst3_module_test PRIVATE dl)
  endif()
  add_test(NAME vst3_module
           COMMAND vst3_module_test "$<TARGET_FILE:GsdfModuleFixture>")

  # A raw LV2 bundle with audio, CV and control ports that records the bundle
  # path it is given and any port left unconnected at run().
  set(_lv2_ports_bundle "${CMAKE_CURRENT_BINARY_DIR}/fixtures/GsdfPortsFixture.lv2")
  add_library(GsdfPortsFixture MODULE tests/lv2_ports_fixture.cpp)
  target_compile_features(GsdfPortsFixture PRIVATE cxx_std_17)
  target_include_directories(GsdfPortsFixture PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  set_target_properties(GsdfPortsFixture PROPERTIES
    PREFIX ""
    # A generator expression, so multi-config generators do not add a
    # per-configuration folder between the binary and its manifest.
    LIBRARY_OUTPUT_DIRECTORY "$<1:${_lv2_ports_bundle}>")
  # It sits in an LV2 bundle, so exported_symbols reads it as a plugin, and
  # gcc exported its std::vector<uint32_t> instantiations without the list.
  _gsdf_plugin_exports(GsdfPortsFixture lv2_descriptor lv2ui_descriptor)
  file(GENERATE OUTPUT "${_lv2_ports_bundle}/manifest.ttl" CONTENT
"@prefix lv2: <http://lv2plug.in/ns/lv2core#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .
<urn:gsdf:test:lv2-ports> a lv2:Plugin ;
  lv2:binary <$<TARGET_FILE_NAME:GsdfPortsFixture>> ;
  rdfs:seeAlso <ports.ttl> .
")
  file(WRITE "${_lv2_ports_bundle}/ports.ttl"
"@prefix lv2: <http://lv2plug.in/ns/lv2core#> .
@prefix doap: <http://usefulinc.com/ns/doap#> .
<urn:gsdf:test:lv2-ports> a lv2:Plugin ;
  doap:name \"GSDF LV2 Ports Fixture\" ;
  lv2:port [ a lv2:AudioPort , lv2:InputPort ; lv2:index 0 ; lv2:symbol \"in\" ; lv2:name \"In\" ] ,
    [ a lv2:AudioPort , lv2:OutputPort ; lv2:index 1 ; lv2:symbol \"out\" ; lv2:name \"Out\" ] ,
    [ a lv2:CVPort , lv2:InputPort ; lv2:index 2 ; lv2:symbol \"mod\" ; lv2:name \"Mod\" ] ,
    [ a lv2:CVPort , lv2:OutputPort ; lv2:index 3 ; lv2:symbol \"env\" ; lv2:name \"Env\" ] ,
    [ a lv2:ControlPort , lv2:InputPort ; lv2:index 4 ; lv2:symbol \"gain\" ; lv2:name \"Gain\" ;
      lv2:default 1.0 ; lv2:minimum 0.0 ; lv2:maximum 2.0 ] .
")
  add_executable(lv2_ports_test tests/lv2_ports_test.cpp)
  target_link_libraries(lv2_ports_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_ports_test PRIVATE
    "${GSDF_SDK_DIR}/third_party/lv2/include" "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(lv2_ports_test PRIVATE dl)
  endif()
  add_dependencies(lv2_ports_test GsdfPortsFixture)
  add_test(NAME lv2_ports COMMAND lv2_ports_test "${_lv2_ports_bundle}")

  # The standalone, judged by its own offline render: no device, no display,
  # so these run anywhere ctest does.
  gsdf_add_standalone(GsdfSaturatorApp SOURCES examples/saturator/plugin.cpp)
  gsdf_add_standalone(GsdfSynthApp SOURCES examples/synth/plugin.cpp)
  # The arpeggiator: the only example whose output is NOTES, and therefore the
  # only one that proves the standalone can play them anywhere.
  gsdf_add_standalone(GsdfArpApp SOURCES examples/arp/plugin.cpp)
  gsdf_enable_asio(GsdfSaturatorApp)
  gsdf_enable_asio(GsdfSynthApp)

  add_test(NAME standalone_effect COMMAND GsdfSaturatorApp --verify)
  add_test(NAME standalone_instrument COMMAND GsdfSynthApp --verify)
  add_test(NAME standalone_midi_out COMMAND GsdfArpApp --verify)
  gsdf_add_standalone(GsdfShowcaseApp SOURCES examples/showcase/plugin.cpp)
  add_test(NAME standalone_showcase COMMAND GsdfShowcaseApp --verify)
  # The showcase compiled into a test, as rt_safety does it: its DSP, its curve
  # compiler, and its editor rendered into a Bitmap and driven -- menus, the
  # ColourSelector, a drag, undo, presets -- with four lambdas for a host.
  add_executable(showcase_test tests/showcase_test.cpp)
  target_link_libraries(showcase_test PRIVATE gsdf_sdk)
  add_test(NAME showcase COMMAND showcase_test)
  # User presets: the file format and its damage, names for every filesystem,
  # the folder's operations, the showcase compiled in as a CLAP (and its VST3
  # wrapper, for the class id a .vstpreset carries) with its preset bar driven
  # headless, CLAP preset discovery and preset-load, and presets loaded while
  # audio runs with no allocation on the audio thread.
  add_executable(user_presets_test tests/user_presets_test.cpp)
  target_link_libraries(user_presets_test PRIVATE gsdf_sdk Threads::Threads)
  target_include_directories(user_presets_test PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  if(UNIX AND NOT APPLE)
    target_link_libraries(user_presets_test PRIVATE dl)
  endif()
  add_test(NAME user_presets COMMAND user_presets_test)
  # The player, headless: a null device, every sample checked, the window's
  # content drawn into a Bitmap.
  add_test(NAME player_verify
           COMMAND GsdfPlayer --verify "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/tonal.wav")
  add_test(NAME standalone_render_seconds
           COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:GsdfSaturatorApp>"
                   "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/render_seconds.wav"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/render_seconds.cmake")
  add_test(NAME standalone_options
           COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:GsdfSynthApp>"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/standalone_options.cmake")
  # The standalone's audio path on a fresh thread, as after a device switch,
  # under a counting operator new. The splitter has aux buses: the most scratch.
  add_executable(standalone_rt_test tests/standalone_rt_test.cpp)
  target_link_libraries(standalone_rt_test PRIVATE gsdf_sdk)
  if(WIN32)
    target_link_libraries(standalone_rt_test PRIVATE ole32 shell32)
  elseif(UNIX AND NOT APPLE)
    target_link_libraries(standalone_rt_test PRIVATE dl Threads::Threads)
  endif()
  add_test(NAME standalone_rt COMMAND standalone_rt_test)
  # The output guard: a probe that emits NaN or infinity on demand, compiled
  # with the CLAP, VST3 and LV2 wrappers and the standalone into one binary
  # under a counting operator new -- and again with guardOutput = false, when
  # the NaN has to come through untouched. Each in a directory of its own:
  # both capture stderr to a file and run --verify, which writes its own.
  foreach(_guard output_guard output_guard_off)
    add_executable(${_guard}_test tests/output_guard_test.cpp)
    target_link_libraries(${_guard}_test PRIVATE gsdf_sdk)
    target_include_directories(${_guard}_test PRIVATE
      "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
    if(WIN32)
      target_link_libraries(${_guard}_test PRIVATE ole32 shell32)
    elseif(UNIX AND NOT APPLE)
      target_link_libraries(${_guard}_test PRIVATE dl Threads::Threads)
    endif()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_guard}_run")
    add_test(NAME ${_guard} COMMAND ${_guard}_test
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_guard}_run")
  endforeach()
  target_compile_definitions(output_guard_off_test PRIVATE GSDF_TEST_GUARD_OFF=1)
  add_test(NAME standalone_unicode_path
           COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:GsdfSaturatorApp>"
                   "-DDIR=${CMAKE_CURRENT_BINARY_DIR}"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/render_unicode.cmake")

  # LV2, judged like every other format: the BUILT bundle, driven by a host.
  gsdf_add_lv2(GsdfDuckerLV2 SOURCES examples/ducker/plugin.cpp)
  gsdf_add_lv2(GsdfSplitterLV2 SOURCES examples/splitter/plugin.cpp)
  gsdf_add_lv2(GsdfArpLV2 SOURCES examples/arp/plugin.cpp)
  gsdf_add_lv2(GsdfSamplerLV2 SOURCES examples/sampler/plugin.cpp)
  gsdf_add_lv2(GsdfReverbLV2 SOURCES examples/reverb/plugin.cpp)
  # The probe as LV2 too: it is the one plugin that REPORTS what it was told,
  # which is the only way to prove lv2:freeWheeling reaches a DSP.
  gsdf_add_lv2(GsdfGuiProbeLV2 SOURCES examples/guiprobe/plugin.cpp)

  add_executable(lv2_host_test tests/lv2_host_test.cpp)
  target_link_libraries(lv2_host_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_host_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  if(UNIX AND NOT APPLE)
    target_link_libraries(lv2_host_test PRIVATE dl)
  endif()
  add_test(NAME lv2_effect
           COMMAND lv2_host_test "$<TARGET_FILE_DIR:GsdfSaturatorLV2>/GsdfSaturatorLV2.lv2")
  add_test(NAME lv2_showcase
           COMMAND lv2_host_test "$<TARGET_FILE_DIR:GsdfShowcaseLV2>/GsdfShowcaseLV2.lv2")
  add_test(NAME lv2_instrument
           COMMAND lv2_host_test "$<TARGET_FILE_DIR:GsdfSynthLV2>/GsdfSynthLV2.lv2")
  add_test(NAME lv2_sidechain COMMAND lv2_host_test
                                      $<TARGET_FILE_DIR:GsdfDuckerLV2>/GsdfDuckerLV2.lv2
                                      --expect-sidechain)
  add_test(NAME lv2_aux_outs COMMAND lv2_host_test
                                     $<TARGET_FILE_DIR:GsdfSplitterLV2>/GsdfSplitterLV2.lv2
                                     --expect-aux-outs 2)
  add_test(NAME lv2_midi_out COMMAND lv2_host_test
                                     $<TARGET_FILE_DIR:GsdfArpLV2>/GsdfArpLV2.lv2
                                     --expect-midi-out)
  # The LV2 interface, embedded in a real window and driven by a real message
  # loop -- the same shape as the CLAP and VST3 GUI bridge tests.
  add_executable(lv2_ui_test tests/lv2_ui_test.cpp)
  target_link_libraries(lv2_ui_test PRIVATE gsdf_sdk)
  add_test(NAME lv2_ui_bridge COMMAND lv2_ui_test
                                      $<TARGET_FILE_DIR:GsdfGuiProbeLV2>/GsdfGuiProbeLV2.lv2)

  add_test(NAME lv2_freewheel COMMAND lv2_host_test
                                      $<TARGET_FILE_DIR:GsdfGuiProbeLV2>/GsdfGuiProbeLV2.lv2
                                      --expect-probe)

  # Effects that are ONLY one width -- mono, and quad -- because every example
  # is stereo-capable and the port wiring had only ever run at two. At width
  # 1 the output port was mistaken for a right input and never connected.
  foreach(_w 1 4)
    gsdf_add_lv2(GsdfWidth${_w}LV2 SOURCES tests/width_fixture.cpp)
    target_compile_definitions(GsdfWidth${_w}LV2 PRIVATE GSDF_FIXTURE_WIDTH=${_w})
    target_compile_definitions(GsdfWidth${_w}LV2_ttlgen PRIVATE GSDF_FIXTURE_WIDTH=${_w})
    add_test(NAME lv2_width_${_w} COMMAND lv2_host_test
             "$<TARGET_FILE_DIR:GsdfWidth${_w}LV2>/GsdfWidth${_w}LV2.lv2" --expect-width ${_w})
  endforeach()

  # An EFFECT that reads MIDI -- a note gate -- must get a MIDI input in LV2
  # as it does in CLAP and VST3, or it never hears the note that opens it.
  gsdf_add_lv2(GsdfMidiGateLV2 SOURCES tests/midi_effect_fixture.cpp)
  # The LV2 worker against the host's thread, and two responses queued: the
  # wrapper compiled in, so the interface state it ends on can be read.
  add_executable(lv2_worker_test tests/lv2_worker_test.cpp)
  target_link_libraries(lv2_worker_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_worker_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  if(UNIX)
    target_link_libraries(lv2_worker_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME lv2_worker COMMAND lv2_worker_test)
  # The host's timeline into a DSP that takes the transport: time:Position.
  add_executable(lv2_transport_test tests/lv2_transport_test.cpp)
  target_link_libraries(lv2_transport_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_transport_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  add_test(NAME lv2_transport COMMAND lv2_transport_test)
  # Note times at and past the end of a run, sliced and not.
  add_executable(lv2_events_test tests/lv2_events_test.cpp)
  target_link_libraries(lv2_events_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_events_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  add_test(NAME lv2_events COMMAND lv2_events_test)
  # The bypass's dry path when the latency moves while running.
  add_executable(lv2_bypass_test tests/lv2_bypass_test.cpp)
  target_link_libraries(lv2_bypass_test PRIVATE gsdf_sdk)
  target_include_directories(lv2_bypass_test PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  add_test(NAME lv2_bypass COMMAND lv2_bypass_test)
  add_test(NAME lv2_midi_effect COMMAND lv2_host_test
           "$<TARGET_FILE_DIR:GsdfMidiGateLV2>/GsdfMidiGateLV2.lv2" --expect-midi-in)

  # The GUI probe's page drives a parameter on load, so this test fails unless
  # the ENTIRE bridge works: a silently blank webview passes every contract
  # check but not this one. Windows only for now: it is the only backend.
  if(GSDF_GUI AND WIN32)
    gsdf_add_clap(GsdfGuiProbe SOURCES examples/guiprobe/plugin.cpp)
    add_test(NAME clap_gui_bridge
             COMMAND clap_host_test $<TARGET_FILE:GsdfGuiProbe> --expect-bridge)

    # The same proof for VST3: the editor attaches to a real window, the page
    # drives a parameter, and the host hears about it through IComponentHandler.
    gsdf_add_vst3(GsdfGuiProbeVST3 SOURCES examples/guiprobe/plugin.cpp)
    add_test(NAME vst3_gui_bridge
             COMMAND vst3_host_test $<TARGET_FILE:GsdfGuiProbeVST3> --expect-bridge)

    # A page that is a FOLDER (gsdf_add_ui), through the whole helper:
    # gsdf_add_plugin's UI_DIR/UI_ENTRY, the generated tables, the
    # registration in the wrapper and WebView2 serving them. The page checks
    # its modules, its bytes and WebGL2 before it moves the parameter.
    gsdf_add_plugin(GsdfUiFolderProbe SOURCES tests/ui_folder_fixture.cpp
      CLAP GsdfUiFolderProbe FIXTURE
      UI_DIR tests/data/ui_folder UI_ENTRY index.html)
    add_test(NAME clap_ui_folder
             COMMAND clap_host_test $<TARGET_FILE:GsdfUiFolderProbe> --expect-web-editor
                     --expect-page-sets 0=0.777)

    # Photographs a built plugin's real interface. Not a ctest: it needs a
    # desktop session, and its output is for a human to look at.
    add_executable(gui_shot tests/gui_shot.cpp)
    target_link_libraries(gui_shot PRIVATE gsdf_sdk)

    # The webview resource-usage instrument. Like simd_bench it is NOT a
    # ctest: memory numbers on shared CI hardware are noise with a pass mark.
    # Run it by hand, before and after a change, against the built .claps:
    #   webview_bench Release/GsdfSaturator.clap Release/GsdfGuiProbe.clap 6
    add_executable(webview_bench tests/webview_bench.cpp)
    target_link_libraries(webview_bench PRIVATE gsdf_sdk psapi)
  endif()

  # The native UI's window, driven with real Win32 messages.
  #
  # A ctest, unlike gui_shot: it creates its window WITHOUT WS_VISIBLE and
  # posts its own input, so it needs no desktop session and nothing appears on
  # screen. Everything else about the native UI is arithmetic and lives in
  # sdk_tests; this is the part where only the operating system can say
  # whether it works -- and the first run proved it, by catching a release
  # order that cancelled every click before its mouse-up arrived.
  #
  # WIN32-guarded, and it has to be: it includes window_win32.h, which #errors
  # on anything else, and it links gdi32/user32/shell32. It sat outside the
  # guard above and so was declared on every platform -- which nothing noticed
  # while Linux CI was not running.
  if(WIN32)
    add_executable(native_window_test tests/native_window_test.cpp)
    target_link_libraries(native_window_test PRIVATE gsdf_sdk gdi32 user32 shell32)
    add_test(NAME native_window COMMAND native_window_test)
  endif()

  # ── Warning-clean at the level a seller's project may build at ────────────
  #
  # The SDK is headers compiled inside the USER's translation units, under the
  # user's warning flags. At /W4 the standalone used to emit 108 warnings --
  # 105 from the vendored codecs, 3 of the SDK's own -- so a project built
  # with /WX could not compile its standalone at all. These two objects are the
  # synth compiled as every plugin format and as a standalone, at /W4 /WX:
  # a warning anywhere in what they reach fails the build. MSVC proper only,
  # because that is the compiler this was measured against.
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_library(gsdf_w4_plugin OBJECT examples/synth/plugin.cpp)
    target_link_libraries(gsdf_w4_plugin PRIVATE gsdf_sdk)
    target_compile_definitions(gsdf_w4_plugin PRIVATE GSDF_BUILD_VST3=1 GSDF_BUILD_LV2=1)
    target_include_directories(gsdf_w4_plugin PRIVATE
      "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
    target_compile_options(gsdf_w4_plugin PRIVATE /W4 /WX)

    add_library(gsdf_w4_standalone OBJECT examples/synth/plugin.cpp)
    target_link_libraries(gsdf_w4_standalone PRIVATE gsdf_sdk)
    target_compile_definitions(gsdf_w4_standalone PRIVATE GSDF_BUILD_STANDALONE=1)
    target_compile_options(gsdf_w4_standalone PRIVATE /W4 /WX)

    # The two examples built from the newer pieces: the showcase as every
    # plugin format, and the player application.
    add_library(gsdf_w4_showcase OBJECT examples/showcase/plugin.cpp)
    target_link_libraries(gsdf_w4_showcase PRIVATE gsdf_sdk)
    target_compile_definitions(gsdf_w4_showcase PRIVATE GSDF_BUILD_VST3=1 GSDF_BUILD_LV2=1)
    target_include_directories(gsdf_w4_showcase PRIVATE
      "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
    target_compile_options(gsdf_w4_showcase PRIVATE /W4 /WX)
    add_library(gsdf_w4_player OBJECT examples/player/main.cpp)
    target_link_libraries(gsdf_w4_player PRIVATE gsdf_sdk)
    target_compile_options(gsdf_w4_player PRIVATE /W4 /WX)

    # And a HOST: host.h, the graph and the plugin cache, with VST3 and LV2
    # hosting compiled in. Neither object above reaches them.
    add_library(gsdf_w4_host OBJECT tests/host_w4.cpp)
    target_link_libraries(gsdf_w4_host PRIVATE gsdf_sdk)
    gsdf_enable_hosting(gsdf_w4_host)
    target_compile_options(gsdf_w4_host PRIVATE /W4 /WX)

    # The same at /sdl and without _CRT_SECURE_NO_WARNINGS, which the target
    # defines for its users and which hid the SDK's own C4996s from these.
    add_library(gsdf_sdl_plugin OBJECT tests/sdl_w4_test.cpp)
    target_link_libraries(gsdf_sdl_plugin PRIVATE gsdf_sdk)
    target_compile_definitions(gsdf_sdl_plugin PRIVATE GSDF_BUILD_VST3=1 GSDF_BUILD_LV2=1)
    target_include_directories(gsdf_sdl_plugin PRIVATE
      "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
    target_compile_options(gsdf_sdl_plugin PRIVATE /W4 /WX /sdl)

    add_library(gsdf_sdl_standalone OBJECT tests/sdl_w4_test.cpp)
    target_link_libraries(gsdf_sdl_standalone PRIVATE gsdf_sdk)
    target_compile_definitions(gsdf_sdl_standalone PRIVATE GSDF_BUILD_STANDALONE=1)
    target_compile_options(gsdf_sdl_standalone PRIVATE /W4 /WX /sdl)
  endif()

  # ── Tests that measure the machine, run alone ─────────────────────────────
  #
  # These count callbacks against the display, handles across editor opens,
  # reads against a writer flat out, and wait on real devices and WebView2
  # pages. Each waits for what it checks, but a run at ctest -j beside other
  # tests starved them of the CPU they were measuring and failed them while
  # alone they passed every time: RUN_SERIAL keeps ctest from starting
  # anything else beside them.
  foreach(_serial audio_sources gui_infra modules editor_soak lv2_ui_bridge wasapi_lost
                  licence_overlay webview_page webview_fallback)
    if(TEST ${_serial})
      set_tests_properties(${_serial} PROPERTIES RUN_SERIAL TRUE)
    endif()
  endforeach()

  # A time limit on every test above, from how long it was measured to take
  # (tests/test_durations.json; the rule and its measurements are in that file
  # and at gsdf_test_timeouts). A new test is added to the file with
  # tests/checks/measure_test_durations.py --only-missing.
  gsdf_test_timeouts(DURATIONS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_durations.json")
endif()

# The demo executable and the ASIO probe are SDK-internal, like the examples and
# tests above -- a plugin that add_subdirectory()'s the SDK must never build them
# (their sources aren't even vendored into an export). So they live under the
# same top-level guard: they exist only when the SDK is the project being built.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT GSDF_MOBILE)
  # The native UI, rendered to a file so a person can LOOK at it.
  #
  # Not a test and deliberately not one: every rule the widgets follow is
  # asserted in sdk_tests against pixels, and no assertion answers "does this
  # look like something a musician would open". That question needs eyes, and
  # eyes need an image.
  add_executable(gfx_demo tests/gfx_demo.cpp)
  target_link_libraries(gfx_demo PRIVATE gsdf_sdk)

  # ASIO, which only exists on Windows and only matters for the standalone.
  #
  # A ctest rather than a tool, and one that PASSES on a machine with no ASIO
  # drivers: enumerating zero of them is a correct answer, and a test that
  # failed there would fail on every CI runner and teach people to ignore it.
  if(WIN32)
    add_executable(asio_probe tests/asio_probe.cpp)
    target_link_libraries(asio_probe PRIVATE gsdf_sdk ole32)
    add_test(NAME asio_drivers COMMAND asio_probe)
  endif()
endif()

# ── Installing ───────────────────────────────────────────────────────────────
# Only when this is the top-level project: a consumer that add_subdirectory()s
# the SDK has its own install rules and should not inherit ours. What gets
# installed is what a header-only library is -- the headers, the vendored
# format headers, the CMake helpers -- plus an exported target, so that
#
#   find_package(GsdfSDK 2.0 REQUIRED)
#   target_link_libraries(myplugin PRIVATE GsdfSDK::gsdf_sdk)
#
# works from a build that never saw this source tree. Until now the only way
# to use the SDK was a git checkout beside your own code, which is how the
# build farm uses it and is not how a stranger expects a library to arrive.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)
  install(TARGETS gsdf_sdk EXPORT GsdfSDKTargets)
  install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
  install(DIRECTORY third_party/clap/include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
  # The helpers reach these as ${GSDF_SDK_DIR}/third_party/<x> and
  # ${GSDF_SDK_DIR}/cmake/<y>, so they are installed under those names.
  # install(DIRECTORY) keeps only a path's LAST component: listing
  # third_party/vst3 with DESTINATION share/GsdfSDK lands at
  # share/GsdfSDK/vst3, and the first consumer build could not find
  # vst3_c_api.h. The CLAP built, which is how it nearly shipped.
  install(DIRECTORY third_party/lv2 third_party/vst3
          DESTINATION "${CMAKE_INSTALL_DATADIR}/GsdfSDK/third_party")
  # The two codecs audiofile_codecs.h compiles in. Not under share/: they are
  # #included by a header, so they go where that header can find them --
  # beside it, which is the second of the two paths it tries. Left out, the
  # installed SDK built a .clap and failed on the first standalone.
  install(FILES third_party/minimp3.h third_party/stb_vorbis.c
          DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/gsdf/third_party")
  install(DIRECTORY cmake DESTINATION "${CMAKE_INSTALL_DATADIR}/GsdfSDK")
  install(DIRECTORY android DESTINATION "${CMAKE_INSTALL_DATADIR}/GsdfSDK")
  install(EXPORT GsdfSDKTargets
          NAMESPACE GsdfSDK::
          DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/GsdfSDK")
  # ARCH_INDEPENDENT: there is no binary in the package, so the pointer size
  # of whatever configured the install is no business of the project finding
  # it. Without it the version file recorded that size, and an SDK installed
  # from the usual 64-bit configure turned away a 32-bit project -- an x86
  # plugin, -A Win32 -- with "considered but not accepted: version: 1.0.0
  # (64bit)" and nothing else to go on.
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/GsdfSDKConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
    ARCH_INDEPENDENT)
  set(GSDF_DATA_DIR "${CMAKE_INSTALL_DATADIR}/GsdfSDK")
  configure_package_config_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GsdfSDKConfig.cmake.in"
                                "${CMAKE_CURRENT_BINARY_DIR}/GsdfSDKConfig.cmake"
                                INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/GsdfSDK"
                                PATH_VARS GSDF_DATA_DIR)
  # The licences travel with what they cover: the SDK's own, the notices for
  # what it vendors, and CLAP's MIT licence for the headers installed beside
  # ours. An installed prefix carried the CLAP headers and none of these.
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/../NOTICE"
                "${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.md"
          DESTINATION "${CMAKE_INSTALL_DATADIR}/GsdfSDK")
  install(FILES third_party/clap/LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/GsdfSDK/third_party/clap")
  install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/GsdfSDKConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/GsdfSDKConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/GsdfSDK")
endif()
