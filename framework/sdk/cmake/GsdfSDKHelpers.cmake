# GSDF SDK: the gsdf_add_* helpers.
#
# One file, included from two places: the SDK's own CMakeLists.txt when the
# framework is built from its source tree, and GsdfSDKConfig.cmake when it
# arrives through find_package() from an installed prefix. The functions do not
# know which; they reach the format headers and the plist template through
# GSDF_SDK_DIR, which each includer sets to wherever those files are.
#
# Nothing in here may refer to CMAKE_CURRENT_SOURCE_DIR: from a Config file
# that is the CONSUMER's directory, and a helper that reads it would compile a
# stranger's tree looking for our plist template.

# ── Tuning controls (<gsdf/tuning.h>, <gsdf/tuning_controls.h>) ───────────
# With -DGSDF_TUNING_CONTROLS=ON every plugin target gsdf_add_plugin makes (the
# shared object of CLAP, VST3, AU and LV2, and AUv3's and AAX's own compiles),
# gsdf_add_standalone's app and gsdf_add_rt_test's audit is compiled with
#   GSDF_TUNING_CONTROLS=1
#   GSDF_TUNING_DIR="<folder of the first source>/tuning"   (kept.txt goes there)
# and nothing else changes: the build type, the optimisation and NDEBUG are the
# ones the build already has, so a Release tuning build plays and costs what the
# release does. A plugin that names its table (#define GSDF_TUNING_TABLE kTuning)
# then shows one host parameter per row; one that does not is unaffected. OFF
# (the default) defines nothing at all.
function(_gsdf_tuning_controls TARGET FIRST_SOURCE)
  if(NOT GSDF_TUNING_CONTROLS OR NOT TARGET ${TARGET})
    return()
  endif()
  # Relative sources are the caller's, the directory gsdf_add_* is called from.
  get_filename_component(_src "${FIRST_SOURCE}" ABSOLUTE)
  get_filename_component(_dir "${_src}" DIRECTORY)
  _gsdf_tuning_controls_dir(${TARGET} "${_dir}/tuning")
endfunction()

# The same, with the folder for kept.txt named outright (a test points it at its
# own build folder instead of the source tree).
function(_gsdf_tuning_controls_dir TARGET DIR)
  target_compile_definitions(${TARGET} PRIVATE GSDF_TUNING_CONTROLS=1 "GSDF_TUNING_DIR=\"${DIR}\"")
  message(STATUS "GSDF tuning controls: ${TARGET} (kept.txt in ${DIR})")
endfunction()

# ── gsdf_add_clap(<target> SOURCES a.cpp [b.cpp ...]) ──────────────────────
# A CLAP is a plain shared library with a .clap extension exporting clap_entry.
# That is the whole format: no framework runtime, no code generation step.
# ── The export table, decided by the linker rather than left to visibility ──
#
# -fvisibility=hidden hides OUR symbols. It does not hide libstdc++'s: the
# standard library marks its own templates default-visibility, so every plugin
# built with gcc still exported std::vector<float>::_M_fill_assign and the
# typeinfo of shared_ptr's control block -- tests/exports_test.cpp read them
# back out of every Linux binary. Two plugins in one host resolving each
# other's instantiations is harmless until one of them was built against a
# different libstdc++, and then it is not. A version script (a symbol list on
# macOS) makes the format's entry points the ONLY exports.
#
# EACH TARGET GETS ITS OWN LIST, and that is not tidiness. One shared list
# naming every format's entry points was written here on the belief that "a
# name in the list that a binary does not define is simply ignored". That is
# true of Apple's linker -- which is why macOS CI stayed green -- and FALSE of
# the cctools ld64 the osxcross cross-builder uses, where a listed name the
# object file does not define is a hard error:
#
#   Undefined symbols for architecture arm64:
#     "_GetPluginFactory", referenced from:
#        -exported_symbol[s_list] command line option
#
# So the first macOS build the farm ever ran failed to LINK the CLAP and the
# VST3 of a plugin that had compiled cleanly. A list must name exactly what
# its target defines, and the caller passes them because the caller is the
# format helper that knows. (The GNU version script does tolerate absent
# names, but there is no reason for the two branches to mean different
# things.) The file is per-target too: several formats share one binary dir.
function(_gsdf_plugin_exports TARGET)
  if(NOT ARGN)
    message(FATAL_ERROR "_gsdf_plugin_exports(${TARGET}): name the entry points")
  endif()
  if(APPLE)
    set(_list "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}_exports.txt")
    set(_txt "")
    foreach(_s IN LISTS ARGN)
      string(APPEND _txt "_${_s}\n")
    endforeach()
    file(WRITE "${_list}" "${_txt}")
    target_link_options(${TARGET} PRIVATE "-Wl,-exported_symbols_list,${_list}")
  elseif(UNIX)
    set(_map "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}_exports.map")
    string(JOIN "; " _globals ${ARGN})
    file(WRITE "${_map}" "{ global: ${_globals}; local: *; };\n")
    target_link_options(${TARGET} PRIVATE "-Wl,--version-script=${_map}")
  endif()
endfunction()

# ── One compile, several bundles ─────────────────────────────────────────────
# Each gsdf_add_<format>() compiles the plugin source again: the wrappers
# are templates over the DSP, so every format is a full instantiation of the
# same ~25 seconds. Measured on the build farm, a translation unit holding
# CLAP+VST3+AU costs 12% more than one holding a single format -- so
# compiling ONCE with every format defined and linking that object into each
# bundle costs a third of three compiles, and that CPU is what a queue of
# builds competes for. A module built this way carries the other formats'
# code -- on Linux and macOS unexported and unreachable behind the same export
# list the single-format helper writes; on Windows, where there is no list,
# exported too (a .clap also answering GetPluginFactory, which no CLAP host
# asks for). The helpers take OBJECTS <object-library> in
# place of SOURCES for it; gsdf_add_plugin() below is the front door.
function(_gsdf_module_from TARGET SOURCES OBJECTS HELPER)
  if(OBJECTS AND SOURCES)
    message(FATAL_ERROR "${HELPER}(${TARGET}): SOURCES and OBJECTS are alternatives, not both")
  elseif(OBJECTS)
    if(NOT TARGET ${OBJECTS})
      message(FATAL_ERROR "${HELPER}(${TARGET}): OBJECTS names no target: ${OBJECTS}")
    endif()
    # A module with no sources of its own: the code and the usage
    # requirements (the SDK, the AU frameworks) both come from the object
    # library. Sourceless, so the linker language has to be said.
    add_library(${TARGET} MODULE)
    target_link_libraries(${TARGET} PRIVATE ${OBJECTS})
    set_target_properties(${TARGET} PROPERTIES LINKER_LANGUAGE CXX)
  elseif(SOURCES)
    add_library(${TARGET} MODULE ${SOURCES})
  else()
    message(FATAL_ERROR "${HELPER}(${TARGET}): SOURCES is required")
  endif()
endfunction()

function(gsdf_add_clap TARGET)
  cmake_parse_arguments(ARG "" "OBJECTS" "SOURCES" ${ARGN})
  _gsdf_module_from(${TARGET} "${ARG_SOURCES}" "${ARG_OBJECTS}" gsdf_add_clap)
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
  set_target_properties(${TARGET} PROPERTIES
    PREFIX ""
    SUFFIX ".clap"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

  if(APPLE)
    # macOS wants a bundle; the host looks for Contents/MacOS/<name>.
    set_target_properties(${TARGET} PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION "clap"
      MACOSX_BUNDLE_BUNDLE_NAME "${TARGET}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "dev.gsdf.${TARGET}")
    _gsdf_plugin_exports(${TARGET} clap_entry)
    # GSDF patch 0002: the CLAP bundle was the one macOS bundle left unsigned; macOS skips or
    # refuses an unsigned bundle exactly as described at _gsdf_adhoc_sign.
    _gsdf_adhoc_sign(${TARGET})
  elseif(UNIX)
    # -Bsymbolic keeps our symbols ours when several plugins share a host process.
    target_link_options(${TARGET} PRIVATE -Wl,-Bsymbolic)
    _gsdf_plugin_exports(${TARGET} clap_entry)
  endif()
endfunction()

# ── gsdf_use_test_host(<target>) ───────────────────────────────────────────
# The in-process CLAP test host (<gsdf/testing/clap_test_host.h>): compile the
# plugin's source and this into ONE executable and a test can drive the plugin
# the way a host does, with its allocator in plain view -- which gsdf::host::
# ClapPlugin, loading a built .clap, cannot. Defined once per project.
function(gsdf_use_test_host TARGET)
  set(_src "${GSDF_SDK_DIR}/tests/host/clap_test_host.cpp")
  if(NOT EXISTS "${_src}")
    message(FATAL_ERROR "gsdf_use_test_host(${TARGET}): the test host lives in the SDK's "
                        "test sources (tests/host/clap_test_host.cpp), which only a source "
                        "checkout of the SDK has")
  endif()
  target_sources(${TARGET} PRIVATE "${_src}")
  if(EXISTS "${GSDF_SDK_DIR}/third_party/clap/include")
    target_include_directories(${TARGET} PRIVATE "${GSDF_SDK_DIR}/third_party/clap/include")
  endif()
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
endfunction()

# ── gsdf_use_rtguard(<target>) ─────────────────────────────────────────────
# The audio-thread guard (<gsdf/testing/rtguard.h>): counts malloc, free, lock
# and file calls one thread makes while armed. macOS only, by dyld interposing.
# It is a SHARED library on purpose: dyld applies an interpose tuple only from
# a loaded image other than the one holding the function it replaces, so the
# tuples cannot sit in the executable they must intercept.
# A MACRO, not a function: the guard is C and a plugin project enables CXX
# alone, and enable_language() sets its compiler variables in the scope it runs
# in. In a function that is the function's, and the target, which belongs to the
# caller's directory, stops at "CMAKE_C_COMPILE_OBJECT not set". gsdf_add_rt_test
# is a macro for the same reason.
macro(gsdf_use_rtguard TARGET)
  if(NOT APPLE)
    message(FATAL_ERROR "gsdf_use_rtguard(${TARGET}): the audio-thread guard exists for "
                        "macOS only (it interposes malloc, free, locks and file calls with "
                        "dyld); elsewhere only operator new is counted")
  endif()
  if(NOT TARGET gsdf_rtguard)
    set(_c "${GSDF_SDK_DIR}/tests/rtguard/mac/rtguard.c")
    if(NOT EXISTS "${_c}")
      message(FATAL_ERROR "gsdf_use_rtguard(${TARGET}): the guard lives in the SDK's test "
                          "sources (tests/rtguard/mac/rtguard.c), which only a source "
                          "checkout of the SDK has")
    endif()
    enable_language(C)
    add_library(gsdf_rtguard SHARED "${_c}")
    target_link_libraries(gsdf_rtguard PRIVATE gsdf_sdk)
    set_target_properties(gsdf_rtguard PROPERTIES C_STANDARD 11 C_VISIBILITY_PRESET default)
  endif()
  target_link_libraries(${TARGET} PRIVATE gsdf_rtguard)
endmacro()

# ── gsdf_add_rt_test(<target> SOURCES a.cpp) ───────────────────────────────
# The real-time safety audit. Unlike the other host tests this does NOT load a
# built artifact: it compiles the plugin's own source into the test binary, so
# that replacing global operator new sees the wrapper's and the DSP's
# allocations. A test that dlopen'd the plugin would see neither -- the module
# brings its own allocator -- and would pass while proving nothing.
# On macOS it also links the guard (gsdf_use_rtguard), so malloc, free, locks
# and file calls on the audio thread are counted too. Optional arguments of the
# binary: --rates <a,b,...> and --blocks <a,b,...> replace the built-in grid.
macro(gsdf_add_rt_test TARGET)
  cmake_parse_arguments(ARG "" "" "SOURCES" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gsdf_add_rt_test(${TARGET}): SOURCES is required")
  endif()
  # Through GSDF_SDK_DIR, like every other path in this file. A bare
  # tests/rt_safety_test.cpp resolves against the CALLER's directory -- the
  # rule at the top of this file -- and a consumer got "cannot find source"
  # for a file of ours. The suite is not installed, so say that instead.
  set(_rt "${GSDF_SDK_DIR}/tests/rt_safety_test.cpp")
  if(NOT EXISTS "${_rt}")
    message(FATAL_ERROR "gsdf_add_rt_test(${TARGET}): the real-time audit lives in the "
                        "SDK's own test suite (tests/rt_safety_test.cpp), which only a source "
                        "checkout of the SDK has")
  endif()
  add_executable(${TARGET} "${_rt}" ${ARG_SOURCES})
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
  _gsdf_link_core(${TARGET})
  # A tuning build audits the plugin as the tuning build runs it.
  list(GET ARG_SOURCES 0 _first)
  _gsdf_tuning_controls(${TARGET} "${_first}")
  if(APPLE)
    gsdf_use_rtguard(${TARGET})
    target_compile_definitions(${TARGET} PRIVATE GSDF_RTGUARD=1)
  endif()
  # The GUI compiles in as it does for a real plugin, but is never created:
  # a window is main-thread work by contract and is not what is measured here.
endmacro()

# ── gsdf_add_vst3(<target> SOURCES a.cpp [...]) ────────────────────────────
# A VST3 is a shared library exporting GetPluginFactory, shipped inside a bundle
# directory whose layout the host scans. The SAME sources as the CLAP target,
# with GSDF_BUILD_VST3 defined: one DSP, two formats, no drift.
function(gsdf_add_vst3 TARGET)
  cmake_parse_arguments(ARG "" "OBJECTS" "SOURCES" ${ARGN})
  _gsdf_module_from(${TARGET} "${ARG_SOURCES}" "${ARG_OBJECTS}" gsdf_add_vst3)
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_VST3=1)
  target_include_directories(${TARGET} PRIVATE
    "${GSDF_SDK_DIR}/third_party/vst3")
  set_target_properties(${TARGET} PROPERTIES
    PREFIX ""
    SUFFIX ".vst3"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

  # The bundle layout hosts actually scan. Windows and Linux use an architecture
  # folder; macOS uses a real bundle with an Info.plist.
  # The folder name is the TARGET architecture, and the VST3 spec spells each
  # one: x86_64-win / arm64-win / x86-win, x86_64-linux / aarch64-linux / ...
  # A hardcoded x86_64 built on an ARM box lands the binary in a folder the
  # host never scans -- installed, correct, and invisible.
  if(APPLE)
    set(_arch "MacOS")
  else()
    _gsdf_vst3_arch(_arch)
  endif()

  if(APPLE)
    set_target_properties(${TARGET} PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION "vst3"
      MACOSX_BUNDLE_BUNDLE_NAME "${TARGET}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "dev.gsdf.${TARGET}")
    _gsdf_plugin_exports(${TARGET} clap_entry GetPluginFactory bundleEntry bundleExit)
    _gsdf_adhoc_sign(${TARGET})
  else()
    if(UNIX)
      target_link_options(${TARGET} PRIVATE -Wl,-Bsymbolic)
      _gsdf_plugin_exports(${TARGET} clap_entry GetPluginFactory ModuleEntry ModuleExit)
    endif()
    # The bundle a host scans: vst3/<target>.vst3/Contents/<arch>/<binary>,
    # in a folder of its own beside the raw module, so it can be copied into a
    # VST3 folder as it is. Beside the module it cannot be called <target>.vst3
    # -- that is the module's own name -- which is why the first layout below
    # was <target>.vst3.bundle and had to be renamed by hand; it is still
    # assembled, for the tools that know it by that name. The binary inside is
    # <target>.vst3 on Windows and <target>.so on Linux, as the VST3 module
    # format names them; it was .vst3 on both.
    if(UNIX)
      set(_inner "${TARGET}.so")
    else()
      set(_inner "${TARGET}.vst3")
    endif()
    set(_bundle "$<TARGET_FILE_DIR:${TARGET}>/${TARGET}.vst3.bundle/Contents/${_arch}")
    set(_scanned "$<TARGET_FILE_DIR:${TARGET}>/vst3/${TARGET}.vst3/Contents/${_arch}")
    add_custom_command(TARGET ${TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_bundle}"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${TARGET}>" "${_bundle}/${TARGET}.vst3"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_scanned}"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${TARGET}>" "${_scanned}/${_inner}"
      COMMENT "Assembling the ${TARGET} VST3 bundle")
  endif()
endfunction()

# ── _gsdf_vst3_arch(<out-var>) ─────────────────────────────────────────────
# The VST3 bundle's Contents/<arch> folder for a Windows or Linux build, from
# the processor CMake is actually compiling for (which under cross-compilation
# is not the machine's). Names per the VST3 SDK's "plug-in format structure".
function(_gsdf_vst3_arch OUT)
  string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _p)
  if(WIN32)
    # On Windows CMAKE_SYSTEM_PROCESSOR is the HOST's unless a toolchain file
    # says otherwise: a Visual Studio build with -A Win32 or -A ARM64, or one
    # from an x86 developer prompt, reports AMD64, and a 32-bit plugin went
    # into Contents/x86_64-win -- where a 64-bit host fails to load it and a
    # 32-bit one, looking in x86-win, finds nothing. The compiler knows what
    # it targets (MSVC and clang-cl say x64, X86, ARM64, ARM64EC); failing
    # that the generator's platform, and then the pointer size.
    foreach(_v CMAKE_CXX_COMPILER_ARCHITECTURE_ID MSVC_CXX_ARCHITECTURE_ID CMAKE_GENERATOR_PLATFORM)
      if(NOT "${${_v}}" STREQUAL "")
        string(TOLOWER "${${_v}}" _p)
        break()
      endif()
    endforeach()
    if(CMAKE_SIZEOF_VOID_P EQUAL 4 AND _p MATCHES "^(amd64|x86_64|x64)$")
      set(_p "x86")
    endif()
    if(_p MATCHES "^(arm64|aarch64)$")
      set(_a "arm64-win")
    elseif(_p MATCHES "^(arm64ec)$")
      set(_a "arm64ec-win")
    elseif(_p MATCHES "^(x86|i[3-6]86|win32)$")
      set(_a "x86-win")
    else()
      set(_a "x86_64-win")
    endif()
  else()
    if(_p MATCHES "^(aarch64|arm64)$")
      set(_a "aarch64-linux")
    elseif(_p MATCHES "^arm")
      set(_a "armv7l-linux")
    elseif(_p MATCHES "^(i[3-6]86|x86)$")
      set(_a "i386-linux")
    else()
      set(_a "x86_64-linux")
    endif()
  endif()
  set(${OUT} "${_a}" PARENT_SCOPE)
endfunction()

# ── _gsdf_adhoc_sign(<target>) ─────────────────────────────────────────────
# An AD-HOC code signature on a macOS BUNDLE. The linker already signs the
# Mach-O on Apple Silicon, but that is not the same seal: macOS validates the
# BUNDLE, and a bundle with no Contents/_CodeSignature is skipped in SILENCE.
# From the outside that is indistinguishable from a broken plugin -- the
# .component sits installed in ~/Library/Audio/Plug-Ins/Components, `auval -a`
# never lists it, and asking for it by type/subtype/manufacturer answers -50
# (paramErr) on the name and the version. That is the exact failure the first
# macOS CI run reported, with a correct Info.plist and a correct binary.
#
# `--sign -` is the ad-hoc identity: no certificate, no Apple account, no
# network, and enough for the registrar and for a host on the build machine.
# Shipping to OTHER people still needs a Developer ID signature and
# notarisation -- this replaces neither.
function(_gsdf_adhoc_sign TARGET)
  if(NOT APPLE)
    return()
  endif()
  # codesign ships with macOS and exists nowhere else. Cross-building for
  # Darwin from Linux (builder/darwin) reached this POST_BUILD step and died
  # on `codesign: No such file or directory` -- make Error 127, which reports
  # a target that had linked perfectly as a build failure. On that path the
  # signature comes from rcodesign after the build (builder/worker.mjs), so
  # the absence is expected: say so out loud and step aside.
  find_program(GSDF_CODESIGN codesign)
  if(NOT GSDF_CODESIGN)
    message(STATUS "GSDF: no codesign on this machine (cross build) -- "
                   "${TARGET} is left for the builder to ad-hoc sign")
    return()
  endif()
  add_custom_command(TARGET ${TARGET} POST_BUILD
    COMMAND "${GSDF_CODESIGN}" --force --sign - --timestamp=none
            "$<TARGET_BUNDLE_DIR:${TARGET}>"
    COMMENT "Ad-hoc signing the ${TARGET} bundle")
endfunction()

# ── gsdf_add_au(<target> SOURCES a.cpp [...]) ──────────────────────────────
# An Audio Unit is a macOS bundle whose Info.plist advertises the component in
# an AudioComponents array; the host reads that array to find the factory
# function. Same sources again, with GSDF_BUILD_AU defined.
#
# Built and auval-validated by the SDK workflow (.github/workflows/sdk.yml) on
# a macOS runner since 2026-09-01. Written without a Mac to compile on, and the
# first green run was the START of the work: see the au_wrapper.h banner.
# Text for an Info.plist, which is XML: a VENDOR of "Smith & Sons" written
# as it was made the file malformed, and a component whose plist cannot be
# read is never registered.
function(_gsdf_xml_escape OUT TEXT)
  string(REPLACE "&" "&amp;" TEXT "${TEXT}")
  string(REPLACE "<" "&lt;" TEXT "${TEXT}")
  string(REPLACE ">" "&gt;" TEXT "${TEXT}")
  set(${OUT} "${TEXT}" PARENT_SCOPE)
endfunction()

function(gsdf_add_au TARGET)
  # An AUv2 is a Mac bundle a host dlopens; iOS loads only AUv3.
  if(NOT APPLE OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    return()
  endif()
  cmake_parse_arguments(ARG "" "SUBTYPE;MANUFACTURER;TYPE;VERSION;OBJECTS;NAME;VENDOR;BUNDLE_ID" "SOURCES" ${ARGN})
  # The version goes into the plist twice: as the strings a person reads and
  # as the packed integer (major<<16 | minor<<8 | patch) in the
  # AudioComponents entry, which is the one the registrar CACHES BY. It was a
  # literal 1.0.0 / 65536 for every plugin, so a rebuilt update kept the old
  # registration and Logic could go on loading the previous binary.
  if(NOT ARG_VERSION)
    set(ARG_VERSION "1.0.0")
  endif()
  if(NOT ARG_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "gsdf_add_au(${TARGET}): VERSION must be major.minor.patch, got '${ARG_VERSION}'")
  endif()
  string(REPLACE "." ";" _ver "${ARG_VERSION}")
  list(GET _ver 0 _vmaj)
  list(GET _ver 1 _vmin)
  list(GET _ver 2 _vpat)
  math(EXPR GSDF_AU_VERSION_INT "${_vmaj} * 65536 + ${_vmin} * 256 + ${_vpat}")
  set(GSDF_AU_VERSION "${ARG_VERSION}")
  # The identity a host registers the component under, and shows. Every
  # default is GSDF's own, so a plugin that leaves them out is filed as one
  # of ours, and two of them installed together collide on Gsd1/Gsdf: said
  # here rather than discovered in a user's plug-in manager.
  set(_missing)
  foreach(_k SUBTYPE MANUFACTURER VENDOR)
    if(NOT ARG_${_k})
      list(APPEND _missing ${_k})
    endif()
  endforeach()
  if(_missing)
    string(REPLACE ";" ", " _missing "${_missing}")
    message(WARNING "gsdf_add_au(${TARGET}): no ${_missing} given, so this AU registers with "
                    "GSDF's defaults (subtype Gsd1, manufacturer Gsdf, shown as \"GSDF: ...\"), "
                    "which every AU built without them shares. Pass your own four-character "
                    "SUBTYPE and MANUFACTURER codes and your VENDOR name.")
  endif()
  if(NOT ARG_SUBTYPE)
    set(ARG_SUBTYPE "Gsd1")
  endif()
  if(NOT ARG_MANUFACTURER)
    set(ARG_MANUFACTURER "Gsdf")
  endif()
  if(NOT ARG_VENDOR)
    set(ARG_VENDOR "GSDF")
  endif()
  # What a host lists: "<VENDOR>: <NAME>". NAME defaults to the target's name.
  if(NOT ARG_NAME)
    set(ARG_NAME "${TARGET}")
  endif()
  if(NOT ARG_BUNDLE_ID)
    set(ARG_BUNDLE_ID "dev.gsdf.${TARGET}")
  endif()
  # aufx = effect, aumu = instrument. Hosts file the two in different menus,
  # so an instrument declared as an effect is simply never found by a player.
  if(NOT ARG_TYPE)
    set(ARG_TYPE "aufx")
  endif()

  _gsdf_module_from(${TARGET} "${ARG_SOURCES}" "${ARG_OBJECTS}" gsdf_add_au)
  # CoreMIDI is here for the MIDI-OUTPUT path: au_wrapper.h builds a
  # MIDIPacketList for a plugin that produces MIDI (the arp example does), and
  # MIDIPacketListInit/Add are real symbols in that framework, not macros.
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk
    "-framework AudioToolbox" "-framework AudioUnit" "-framework CoreAudio"
    "-framework CoreFoundation" "-framework CoreMIDI")
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_AU=1)
  set_target_properties(${TARGET} PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION "component"
    XCODE_ATTRIBUTE_WRAPPER_EXTENSION "component"
    MACOSX_BUNDLE_BUNDLE_NAME "${TARGET}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_BUNDLE_ID}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist")

  # The AudioComponents entry IS the registration: a host that cannot read it
  # never discovers the plugin, however correct the code is.
  _gsdf_xml_escape(GSDF_AU_NAME "${TARGET}")
  _gsdf_xml_escape(GSDF_AU_SUBTYPE "${ARG_SUBTYPE}")
  _gsdf_xml_escape(GSDF_AU_MANUFACTURER "${ARG_MANUFACTURER}")
  _gsdf_xml_escape(GSDF_AU_TYPE "${ARG_TYPE}")
  _gsdf_xml_escape(GSDF_AU_VENDOR "${ARG_VENDOR}")
  _gsdf_xml_escape(GSDF_AU_DISPLAY_NAME "${ARG_NAME}")
  _gsdf_xml_escape(GSDF_AU_BUNDLE_ID "${ARG_BUNDLE_ID}")
  configure_file("${GSDF_SDK_DIR}/cmake/AudioUnit-Info.plist.in"
                 "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist" @ONLY)

  # The factory the plist names, and clap_entry because the same source defines
  # it. Every other format had an export list and the AU did not, so a bundle
  # exported every non-inline symbol it had -- the cross-plugin collision that
  # list exists to prevent, on the format a host loads many of at once.
  _gsdf_plugin_exports(${TARGET} clap_entry GsdfAUFactory)
  # Without this the component is installed and never registered -- see
  # _gsdf_adhoc_sign for what that looks like in an auval log.
  _gsdf_adhoc_sign(${TARGET})
endfunction()

# ── _gsdf_android_app(<target> SOURCES ... [NAME n] [BUNDLE_ID id] [VERSION v]) ──
# A plugin's standalone as an Android app: lib<target>.so, the activity
# (standalone_android.h, GSDF_ANDROID_ACTIVITY), packaged into <target>.apk
# with the Android SDK's own tools and no Gradle:
#
#   aapt2      the manifest, compiled against the platform's android.jar
#   javac, d8  the SDK's Java helper (sdk/android/java: MIDI devices and the
#              plugin's page, what the framework answers through callbacks)
#              into classes.dex
#   (zip)      the library added under lib/<abi>/, every entry STORED, by the
#              JDK's jar -- Android wants native code and resources.arsc
#              uncompressed so it can map them where they lie
#   zipalign   those entries aligned to 16 KB pages (Android 15's page size)
#   apksigner  signed with the debug key: ~/.android/debug.keystore when
#              Android Studio made one, else one made here
#
# What it needs is what an Android developer has: the SDK (found beside the
# NDK, or ANDROID_HOME), its build-tools and a platform, and a JDK (JAVA_HOME,
# or Android Studio's). Missing any, the library still builds and the APK
# step says what it lacked. <target>Install puts the APK on the attached
# device or emulator and starts it. Shipping needs your own signing key in
# place of the debug one.
function(_gsdf_android_app TARGET)
  cmake_parse_arguments(ARG "" "NAME;BUNDLE_ID;VERSION" "SOURCES" ${ARGN})
  set(_lib ${TARGET}Activity)
  add_library(${_lib} SHARED ${ARG_SOURCES})
  target_link_libraries(${_lib} PRIVATE gsdf_sdk)
  target_compile_definitions(${_lib} PRIVATE GSDF_BUILD_STANDALONE=1 GSDF_STANDALONE_NO_MAIN=1
                                             GSDF_ANDROID_ACTIVITY=1)
  # lib<target>.so, the name the manifest's android.app.lib_name gives.
  set_target_properties(${_lib} PROPERTIES OUTPUT_NAME "${TARGET}")

  if(NOT ARG_NAME)
    set(ARG_NAME "${TARGET}")
  endif()
  if(NOT ARG_VERSION)
    set(ARG_VERSION "1.0.0")
  endif()
  if(NOT ARG_BUNDLE_ID)
    string(TOLOWER "dev.gsdf.${TARGET}" ARG_BUNDLE_ID)
  endif()
  string(REPLACE "." ";" _ver "${ARG_VERSION}")
  list(LENGTH _ver _n)
  set(_code 1)
  if(_n EQUAL 3)
    list(GET _ver 0 _vmaj)
    list(GET _ver 1 _vmin)
    list(GET _ver 2 _vpat)
    math(EXPR _code "${_vmaj} * 10000 + ${_vmin} * 100 + ${_vpat}")
    if(_code LESS 1)
      set(_code 1)
    endif()
  endif()

  # ── The Android SDK and a JDK ──
  set(_sdk "")
  foreach(_candidate "$ENV{ANDROID_HOME}" "$ENV{ANDROID_SDK_ROOT}" "${ANDROID_NDK}/../..")
    if(_candidate AND EXISTS "${_candidate}/platforms")
      get_filename_component(_sdk "${_candidate}" ABSOLUTE)
      break()
    endif()
  endforeach()
  set(_bt "")
  if(_sdk)
    file(GLOB _bts LIST_DIRECTORIES true "${_sdk}/build-tools/*")
    list(SORT _bts COMPARE NATURAL ORDER DESCENDING)
    foreach(_d ${_bts})
      if(EXISTS "${_d}/zipalign" OR EXISTS "${_d}/zipalign.exe")
        set(_bt "${_d}")
        break()
      endif()
    endforeach()
    file(GLOB _jars "${_sdk}/platforms/android-*/android.jar")
    list(SORT _jars COMPARE NATURAL ORDER DESCENDING)
    list(GET _jars 0 _androidJar)
  endif()
  set(_jdkHints "$ENV{JAVA_HOME}/bin" "C:/Program Files/Android/Android Studio/jbr/bin"
                "/Applications/Android Studio.app/Contents/jbr/Contents/Home/bin")
  find_program(GSDF_JAR jar HINTS ${_jdkHints})
  find_program(GSDF_JAVAC javac HINTS ${_jdkHints})
  find_program(GSDF_KEYTOOL keytool HINTS ${_jdkHints})
  if(NOT _sdk OR NOT _bt OR NOT _androidJar OR NOT GSDF_JAR OR NOT GSDF_KEYTOOL OR NOT GSDF_JAVAC)
    message(STATUS "gsdf_add_standalone(${TARGET}): the APK is not packaged -- it needs the Android SDK "
                   "(build-tools and a platform; set ANDROID_HOME) and a JDK (set JAVA_HOME). "
                   "lib${TARGET}.so is built.")
    return()
  endif()
  get_filename_component(_javaBin "${GSDF_JAR}" DIRECTORY)
  get_filename_component(_javaHome "${_javaBin}" DIRECTORY)
  set(_exe "")
  set(_bat "")
  if(CMAKE_HOST_WIN32)
    set(_exe ".exe")
    set(_bat ".bat")
  endif()
  string(REGEX MATCH "android-([0-9]+)" _m "${_androidJar}")
  set(_platformLevel "${CMAKE_MATCH_1}")

  # ── The manifest ──
  set(_dir "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-apk")
  set(GSDF_ANDROID_PACKAGE "${ARG_BUNDLE_ID}")
  set(GSDF_ANDROID_VERSION "${ARG_VERSION}")
  set(GSDF_ANDROID_VERSION_CODE "${_code}")
  set(GSDF_ANDROID_MIN_SDK 28)
  if(ANDROID_PLATFORM_LEVEL AND ANDROID_PLATFORM_LEVEL GREATER 28)
    set(GSDF_ANDROID_MIN_SDK ${ANDROID_PLATFORM_LEVEL})
  endif()
  set(GSDF_ANDROID_TARGET_SDK "${_platformLevel}")
  _gsdf_xml_escape(GSDF_ANDROID_LABEL "${ARG_NAME}")
  set(GSDF_ANDROID_LIB "${TARGET}")
  set(GSDF_ANDROID_PERMISSIONS
      "  <uses-permission android:name=\"android.permission.RECORD_AUDIO\" />\n  <uses-permission android:name=\"android.permission.MODIFY_AUDIO_SETTINGS\" />")
  configure_file("${GSDF_SDK_DIR}/cmake/AndroidManifest.xml.in" "${_dir}/AndroidManifest.xml" @ONLY)

  # ── The key: Android Studio's debug key if there is one, else ours ──
  set(_home "$ENV{HOME}")
  if(CMAKE_HOST_WIN32 AND NOT _home)
    set(_home "$ENV{USERPROFILE}")
  endif()
  if(EXISTS "${_home}/.android/debug.keystore")
    set(_keystore "${_home}/.android/debug.keystore")
  else()
    set(_keystore "${CMAKE_BINARY_DIR}/gsdf-debug.keystore")
    if(NOT EXISTS "${_keystore}")
      execute_process(COMMAND "${GSDF_KEYTOOL}" -genkeypair -keystore "${_keystore}" -storepass android
                              -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000
                              -dname "CN=Android Debug,O=Android,C=US"
                      OUTPUT_QUIET ERROR_QUIET)
    endif()
  endif()

  # The Java helper, once per app: javac against the platform, d8 to dex.
  set(_java "${GSDF_SDK_DIR}/android/java/dev/gsdf/sdk/GsdfBridge.java")
  set(_dex "${_dir}/dex/classes.dex")
  add_custom_command(OUTPUT "${_dex}"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${_dir}/classes"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_dir}/classes" "${_dir}/dex"
    COMMAND "${GSDF_JAVAC}" --release 11 -Xlint:-options -nowarn -cp "${_androidJar}" -d "${_dir}/classes" "${_java}"
    COMMAND ${CMAKE_COMMAND} -E chdir "${_dir}/classes" "${GSDF_JAR}" cf "${_dir}/classes.jar" .
    COMMAND ${CMAKE_COMMAND} -E env "JAVA_HOME=${_javaHome}"
            "${_bt}/d8${_bat}" --release --min-api ${GSDF_ANDROID_MIN_SDK} --lib "${_androidJar}"
            --output "${_dir}/dex" "${_dir}/classes.jar"
    DEPENDS "${_java}"
    COMMENT "Compiling the SDK's Java helper for ${TARGET}"
    VERBATIM)

  set(_apk "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}.apk")
  add_custom_command(OUTPUT "${_apk}"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${_dir}/stage"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_dir}/stage/lib/${ANDROID_ABI}"
    COMMAND "${_bt}/aapt2${_exe}" link -o "${_dir}/base.apk" --manifest "${_dir}/AndroidManifest.xml"
            -I "${_androidJar}" --min-sdk-version ${GSDF_ANDROID_MIN_SDK}
            --target-sdk-version ${GSDF_ANDROID_TARGET_SDK}
    COMMAND ${CMAKE_COMMAND} -E chdir "${_dir}/stage" ${CMAKE_COMMAND} -E tar xf "${_dir}/base.apk"
    COMMAND ${CMAKE_COMMAND} -E copy "${_dex}" "${_dir}/stage/classes.dex"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${_lib}>" "${_dir}/stage/lib/${ANDROID_ABI}/"
    # Without the debug information: a device has no use for it, and it is
    # most of the library's size. The built one keeps it, for a debugger.
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "${_dir}/stage/lib/${ANDROID_ABI}/$<TARGET_FILE_NAME:${_lib}>"
    COMMAND ${CMAKE_COMMAND} -E remove -f "${_dir}/unaligned.apk" "${_dir}/aligned.apk"
    COMMAND "${GSDF_JAR}" cf0M "${_dir}/unaligned.apk" -C "${_dir}/stage" .
    COMMAND "${_bt}/zipalign${_exe}" -f -P 16 4 "${_dir}/unaligned.apk" "${_dir}/aligned.apk"
    COMMAND ${CMAKE_COMMAND} -E env "JAVA_HOME=${_javaHome}"
            "${_bt}/apksigner${_bat}" sign --ks "${_keystore}" --ks-pass pass:android --key-pass pass:android
            --ks-key-alias androiddebugkey --out "${_apk}" "${_dir}/aligned.apk"
    DEPENDS ${_lib} "${_dir}/AndroidManifest.xml" "${_dex}"
    COMMENT "Packaging ${TARGET}.apk"
    VERBATIM)
  add_custom_target(${TARGET}Apk ALL DEPENDS "${_apk}")

  find_program(GSDF_ADB adb HINTS "${_sdk}/platform-tools")
  if(GSDF_ADB)
    add_custom_target(${TARGET}Install
      COMMAND "${GSDF_ADB}" install -r "${_apk}"
      COMMAND "${GSDF_ADB}" shell am start -n "${ARG_BUNDLE_ID}/android.app.NativeActivity"
      DEPENDS ${TARGET}Apk
      COMMENT "Installing and starting ${TARGET}.apk"
      VERBATIM)
  endif()
endfunction()

# The platform an iOS bundle says it is for, as Xcode writes it: what the
# simulator and a device each check when the app is installed.
function(_gsdf_ios_platform out)
  if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    set(${out} "iPhoneSimulator" PARENT_SCOPE)
  else()
    set(${out} "iPhoneOS" PARENT_SCOPE)
  endif()
endfunction()

# ── _gsdf_ios_app(<target> SOURCES ... [NAME n] [BUNDLE_ID id] [VERSION v] [MIN_IOS 15.0]) ──
# A plugin's standalone as an iPhone and iPad app: <target>.app, the same
# binary as every standalone (standalone.h's main, so `--verify` runs it
# offline in a simulator) whose interactive mode is UIKit's
# (standalone_ios.h). Signed ad hoc, which a simulator runs; a device needs
# your team's signature (CODE_SIGN_IDENTITY and a provisioning profile in
# Xcode, or codesign before installing). An AUv3 names this app as its
# CONTAINER and is embedded in its PlugIns.
function(_gsdf_ios_app TARGET)
  cmake_parse_arguments(ARG "" "NAME;BUNDLE_ID;VERSION;MIN_IOS" "SOURCES" ${ARGN})
  if(NOT ARG_NAME)
    set(ARG_NAME "${TARGET}")
  endif()
  if(NOT ARG_VERSION)
    set(ARG_VERSION "1.0.0")
  endif()
  if(NOT ARG_BUNDLE_ID)
    string(TOLOWER "dev.gsdf.${TARGET}" ARG_BUNDLE_ID)
  endif()
  if(NOT ARG_MIN_IOS)
    set(ARG_MIN_IOS "15.0")
  endif()
  add_executable(${TARGET} MACOSX_BUNDLE ${ARG_SOURCES})
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk
    "-framework UIKit" "-framework Foundation" "-framework CoreGraphics" "-framework QuartzCore"
    "-framework AVFoundation" "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreMIDI"
    "-framework CoreFoundation" "-framework WebKit" "-framework CoreAudioKit" objc)
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_STANDALONE=1)
  set(GSDF_IOS_EXECUTABLE "${TARGET}")
  _gsdf_xml_escape(GSDF_IOS_DISPLAY_NAME "${ARG_NAME}")
  _gsdf_xml_escape(GSDF_IOS_BUNDLE_ID "${ARG_BUNDLE_ID}")
  set(GSDF_IOS_VERSION "${ARG_VERSION}")
  set(GSDF_IOS_MIN "${ARG_MIN_IOS}")
  _gsdf_ios_platform(GSDF_IOS_PLATFORM)
  _gsdf_xml_escape(GSDF_IOS_MIC_USAGE
    "${ARG_NAME} processes what the microphone hears, while the sound goes to headphones.")
  configure_file("${GSDF_SDK_DIR}/cmake/iOS-App-Info.plist.in"
                 "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist" @ONLY)
  set_target_properties(${TARGET} PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_BUNDLE_ID}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${ARG_BUNDLE_ID}")
  # Ad hoc, as every Apple bundle here: what a simulator accepts. Re-signed
  # by gsdf_add_auv3 after it embeds an extension.
  find_program(GSDF_CODESIGN codesign)
  if(GSDF_CODESIGN)
    add_custom_command(TARGET ${TARGET} POST_BUILD
      COMMAND "${GSDF_CODESIGN}" --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:${TARGET}>"
      COMMENT "Ad-hoc signing ${TARGET}.app")
  endif()
endfunction()

# ── gsdf_add_standalone(<target> SOURCES a.cpp [...] [NAME n] [BUNDLE_ID id] [VERSION v] [UI_DIR d [UI_ENTRY f]]) ──
# A runnable app from the same plugin source: window + webview faceplate + OS
# audio. Also the CI-friendly offline modes (--verify / --render out.wav),
# which need no audio device and no display.
#
# On Android, <target> is that program for an adb shell (it renders, verifies
# and plays), and the app is <target>.apk beside it: see _gsdf_android_app.
# On iOS, <target>.app is both: see _gsdf_ios_app. NAME, BUNDLE_ID and
# VERSION are the app's label, package and version there, and are not used
# on the desktop. UI_DIR (and UI_ENTRY) is gsdf_add_ui() on the app.
function(gsdf_add_standalone TARGET)
  cmake_parse_arguments(ARG "" "NAME;BUNDLE_ID;VERSION;UI_DIR;UI_ENTRY" "SOURCES" ${ARGN})
  set(_ui_args)
  if(ARG_UI_DIR)
    set(_ui_args DIR "${ARG_UI_DIR}")
    if(ARG_UI_ENTRY)
      list(APPEND _ui_args ENTRY "${ARG_UI_ENTRY}")
    endif()
  endif()
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gsdf_add_standalone(${TARGET}): SOURCES is required")
  endif()

  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    _gsdf_ios_app(${TARGET} ${ARGN})
    if(_ui_args AND TARGET ${TARGET})
      gsdf_add_ui(${TARGET} ${_ui_args})
    endif()
    return()
  endif()

  add_executable(${TARGET} ${ARG_SOURCES})
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
  _gsdf_link_core(${TARGET})
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_STANDALONE=1)
  list(GET ARG_SOURCES 0 _first)
  _gsdf_tuning_controls(${TARGET} "${_first}")
  if(_ui_args)
    gsdf_add_ui(${TARGET} ${_ui_args})
  endif()

  if(WIN32)
    # A console app on purpose: the offline modes print their verdicts, and an
    # interactive run simply also has a console. WASAPI needs COM; shell32
    # splits the UTF-16 command line, because argv is not UTF-8 on Windows.
    target_link_libraries(${TARGET} PRIVATE ole32 shell32)
  elseif(APPLE)
    # CoreMIDI for the live MIDI in/out devices the standalone opens; the
    # Linux equivalent (ALSA) is dlopened, which is why only this platform
    # needs the framework named here.
    target_link_libraries(${TARGET} PRIVATE
      "-framework AudioToolbox" "-framework AudioUnit" "-framework CoreAudio"
      "-framework CoreMIDI" "-framework Cocoa" objc)
  elseif(UNIX)
    # ALSA and GTK are dlopened; only dl and threads are linked.
    find_package(Threads REQUIRED)
    target_link_libraries(${TARGET} PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  endif()
  if(ANDROID)
    set(_app_args)
    foreach(_k NAME BUNDLE_ID VERSION)
      if(ARG_${_k})
        list(APPEND _app_args ${_k} "${ARG_${_k}}")
      endif()
    endforeach()
    _gsdf_android_app(${TARGET} SOURCES ${ARG_SOURCES} ${_app_args})
  endif()
endfunction()

# ── gsdf_add_lv2(<target> SOURCES a.cpp [...]) ─────────────────────────────
# An LV2 bundle: <target>.lv2/ holding the binary plus manifest.ttl and
# plugin.ttl. The TTLs are GENERATED by a companion executable built from the
# same source, so the metadata can never disagree with connect_port(), which
# in a real host is a crash, not a warning.
function(gsdf_add_lv2 TARGET)
  # No LV2 host runs on Android, and its UI half is X11's: skipped, as AU is
  # skipped off Apple, so one CMakeLists builds there too.
  if(ANDROID)
    return()
  endif()
  cmake_parse_arguments(ARG "" "OBJECTS" "SOURCES" ${ARGN})

  set(_bundle "$<TARGET_FILE_DIR:${TARGET}>/${TARGET}.lv2")

  _gsdf_module_from(${TARGET} "${ARG_SOURCES}" "${ARG_OBJECTS}" gsdf_add_lv2)
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk)
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_LV2=1)
  target_include_directories(${TARGET} PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  set_target_properties(${TARGET} PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  if(UNIX AND NOT APPLE)
    target_link_options(${TARGET} PRIVATE -Wl,-Bsymbolic)
    _gsdf_plugin_exports(${TARGET} clap_entry lv2_descriptor lv2ui_descriptor)
  endif()

  if(ARG_OBJECTS)
    # The generator is a main() plus the object every format shares -- see
    # gsdf_lv2_ttlgen_main in lv2_wrapper.h. Compiling the whole plugin a
    # second time to print two text files was the costliest way to do it.
    add_executable(${TARGET}_ttlgen "${GSDF_SDK_DIR}/cmake/lv2_ttlgen_main.cpp")
    target_link_libraries(${TARGET}_ttlgen PRIVATE ${ARG_OBJECTS})
  else()
    add_executable(${TARGET}_ttlgen ${ARG_SOURCES})
    target_link_libraries(${TARGET}_ttlgen PRIVATE gsdf_sdk)
    target_compile_definitions(${TARGET}_ttlgen PRIVATE GSDF_BUILD_LV2=1 GSDF_LV2_TTLGEN=1)
    target_include_directories(${TARGET}_ttlgen PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  endif()

  add_custom_command(TARGET ${TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_bundle}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${TARGET}>"
            "${_bundle}/$<TARGET_FILE_NAME:${TARGET}>"
    COMMENT "Assembling the ${TARGET}.lv2 bundle")
  # The generator writes into the folder it is run IN, named ".", and is never
  # handed the folder's path. On Windows a program's argv arrives in the ANSI
  # code page, so a project under C:\Users\José reached the generator as
  # "Jos\xE9" -- not UTF-8, which is what the SDK's file calls read -- and the
  # build failed on "cannot write .../manifest.ttl", taking every format and
  # the app down with it. The working directory reaches it intact, whatever
  # the path is written in. A separate command, as it needs the folder the
  # one above makes.
  add_custom_command(TARGET ${TARGET} POST_BUILD
    COMMAND ${TARGET}_ttlgen . "$<TARGET_FILE_NAME:${TARGET}>"
    WORKING_DIRECTORY "${_bundle}"
    COMMENT "Writing the ${TARGET}.lv2 metadata")
  add_dependencies(${TARGET} ${TARGET}_ttlgen)
endfunction()

# ── gsdf_add_ui(<target> DIR <folder> [ENTRY index.html]) ──────────────────
# Compiles a folder into <target> and serves it to the web editor at the
# page's own origin (gsdf/ui_assets.h): the page's scripts, ES modules,
# images, fonts, HDRIs, models and wasm load by relative URL, the way they do
# from a web server -- `import * as THREE from "./three.module.min.js"`, a
# loader fetching "studio.hdr". With ENTRY the page itself comes from the
# folder too, and GSDF_UI_HTML is not needed; ENTRY must sit at the top of
# the folder, because the page is served at the root and its relative URLs
# resolve from there.
#
# DIR is relative to the CMakeLists.txt that calls this. The folder is read
# at BUILD time (cmake/GsdfEmbedUi.cmake), so editing a file in it rebuilds
# the plugin; adding a file is picked up by the next configure, which the
# build triggers itself (CONFIGURE_DEPENDS). Call it on every target that
# opens the editor: gsdf_add_plugin() and gsdf_add_standalone() do it for
# their own targets when handed UI_DIR.
function(gsdf_add_ui TARGET)
  cmake_parse_arguments(ARG "" "DIR;ENTRY" "" ${ARGN})
  if(NOT TARGET ${TARGET})
    message(FATAL_ERROR "gsdf_add_ui(${TARGET}): no such target")
  endif()
  if(NOT ARG_DIR)
    message(FATAL_ERROR "gsdf_add_ui(${TARGET}): DIR is required")
  endif()
  get_filename_component(_dir "${ARG_DIR}" ABSOLUTE)
  if(NOT IS_DIRECTORY "${_dir}")
    message(FATAL_ERROR "gsdf_add_ui(${TARGET}): ${_dir} is not a folder")
  endif()
  if(ARG_ENTRY MATCHES "[/\\\\]")
    message(FATAL_ERROR "gsdf_add_ui(${TARGET}): ENTRY ${ARG_ENTRY} must be a file at the top of the folder")
  endif()
  if(ARG_ENTRY AND NOT EXISTS "${_dir}/${ARG_ENTRY}")
    message(FATAL_ERROR "gsdf_add_ui(${TARGET}): ENTRY ${ARG_ENTRY} is not in ${_dir}")
  endif()
  file(GLOB_RECURSE _deps CONFIGURE_DEPENDS "${_dir}/*")
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/gsdf_ui/${TARGET}/gsdf_ui_assets.h")
  add_custom_command(OUTPUT "${_out}"
    COMMAND "${CMAKE_COMMAND}" "-DDIR=${_dir}" "-DOUT=${_out}" "-DENTRY=${ARG_ENTRY}"
            -P "${GSDF_SDK_DIR}/cmake/GsdfEmbedUi.cmake"
    DEPENDS ${_deps} "${GSDF_SDK_DIR}/cmake/GsdfEmbedUi.cmake" "${GSDF_SDK_DIR}/cmake/GsdfEmbedLiteral.cmake"
    COMMENT "Embedding the ${TARGET} interface from ${ARG_DIR}"
    VERBATIM)
  target_sources(${TARGET} PRIVATE "${_out}")
  target_compile_definitions(${TARGET} PRIVATE "GSDF_UI_ASSETS_HEADER=\"${_out}\"")
endfunction()

# ── gsdf_embed_files(<out var> NAME <c identifier> FILES <files...>) ───────
# Compiles files into the binary, for a font, a table or any data a plugin carries. At CONFIGURE time it writes
# ${CMAKE_BINARY_DIR}/gsdf-embedded/<NAME>.cpp, each file as \xNN literal pieces of 3000 bytes (the writer of
# gsdf_add_ui, cmake/GsdfEmbedLiteral.cmake, with its MSVC reason) and a table of gsdf::EmbeddedFile
# (<gsdf/embedded_file.h>), and puts that path in <out var> to add to any target's sources. The code looks a file up by its file name:
#
#   const gsdf::EmbeddedFile* NAME(const char* fileName);   // null when there is no such file
#
# which the caller declares (the .cpp defines it in the global namespace). Each input is a configure dependency, so an
# edit reconfigures and rewrites the .cpp; one that is unchanged leaves the .cpp alone, so nothing recompiles.
# Two inputs with one file name are an error: the name is the key.
include("${CMAKE_CURRENT_LIST_DIR}/GsdfEmbedLiteral.cmake")
function(gsdf_embed_files OUT)
  cmake_parse_arguments(ARG "" "NAME" "FILES" ${ARGN})
  if(NOT ARG_NAME OR NOT ARG_NAME MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
    message(FATAL_ERROR "gsdf_embed_files: NAME must be a C identifier")
  endif()
  if(NOT ARG_FILES)
    message(FATAL_ERROR "gsdf_embed_files(${ARG_NAME}): FILES is required")
  endif()
  set(_body "// Generated by gsdf_embed_files(${ARG_NAME}). Do not edit: it is rewritten when an input changes.\n#include <gsdf/embedded_file.h>\n\n#include <cstring>\n\nconst gsdf::EmbeddedFile* ${ARG_NAME}(const char* fileName);\n\nnamespace {\n")
  set(_table "")
  set(_names "")
  set(_i 0)
  foreach(_f IN LISTS ARG_FILES)
    get_filename_component(_path "${_f}" ABSOLUTE)
    if(NOT EXISTS "${_path}" OR IS_DIRECTORY "${_path}")
      message(FATAL_ERROR "gsdf_embed_files(${ARG_NAME}): ${_path} is not a file")
    endif()
    get_filename_component(_name "${_path}" NAME)
    if(_name IN_LIST _names)
      message(FATAL_ERROR "gsdf_embed_files(${ARG_NAME}): two files are named ${_name}")
    endif()
    list(APPEND _names "${_name}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_path}")
    _gsdf_file_pieces(_pieces _bytes "${_path}")
    _gsdf_c_literal(_lit "${_name}")
    string(APPEND _body "// ${_name}: ${_bytes} bytes\nconst char d${_i}[] =\n${_pieces};\n")
    string(APPEND _table "    {${_lit}, (const unsigned char*) d${_i}, ${_bytes}u},\n")
    math(EXPR _i "${_i} + 1")
  endforeach()
  string(APPEND _body "\nconst gsdf::EmbeddedFile kFiles[] = {\n${_table}};\n\n}  // namespace\n\n")
  string(APPEND _body "const gsdf::EmbeddedFile* ${ARG_NAME}(const char* fileName) {\n  if (!fileName) return nullptr;\n  for (const gsdf::EmbeddedFile& f : kFiles)\n    if (std::strcmp(f.name, fileName) == 0) return &f;\n  return nullptr;\n}\n")
  set(_out "${CMAKE_BINARY_DIR}/gsdf-embedded/${ARG_NAME}.cpp")
  file(WRITE "${_out}.tmp" "${_body}")
  file(COPY_FILE "${_out}.tmp" "${_out}" ONLY_IF_DIFFERENT)
  file(REMOVE "${_out}.tmp")
  set(${OUT} "${_out}" PARENT_SCOPE)
endfunction()

# ── The private core ───────────────────────────────────────────────────────
# A plugin maker's private core (CORE-BLUEPRINT.md) reaches plugin.cpp as headers, and the SDK never names it. The core
# folder is GSDF_CORE_DIR when set; else the "path" of the JSON file
# $ENV{GSDF_CORE_FILE}, or $ENV{HOME}/.claude/gsdf/core.json, which is where `gsdf core set` writes (bin/gsdf
# CORE_FILE). That file is a configure dependency, so a new registration reconfigures the next build. A missing file is
# not one (a missing configure dependency would rerun the configure on every build): a first registration needs one
# fresh configure.
#
# The folder holds gsdf-core.cmake, which defines the INTERFACE target gsdf_core (its include folders).
# gsdf_add_plugin, gsdf_add_standalone and gsdf_add_rt_test link gsdf_core. A folder without gsdf-core.cmake, or one
# whose gsdf-core.cmake defines no gsdf_core, stops the configure naming the file. No core: nothing changes. Resolved
# once per build (a GLOBAL property), wherever this file is included from.
# Skipped in script mode (`cmake -P`, CMAKE_SCRIPT_MODE_FILE set): a script builds no targets, and the core's
# add_library is not scriptable there (tests/au_plist_check.cmake includes this file that way).
get_property(_gsdf_core_resolved GLOBAL PROPERTY GSDF_CORE_RESOLVED SET)
if(NOT _gsdf_core_resolved AND NOT CMAKE_SCRIPT_MODE_FILE)
  set_property(GLOBAL PROPERTY GSDF_CORE_RESOLVED TRUE)
  set(_gsdf_core_dir "")
  if(DEFINED GSDF_CORE_DIR AND NOT GSDF_CORE_DIR STREQUAL "")
    set(_gsdf_core_dir "${GSDF_CORE_DIR}")
  else()
    if(DEFINED ENV{GSDF_CORE_FILE} AND NOT "$ENV{GSDF_CORE_FILE}" STREQUAL "")
      set(_gsdf_core_file "$ENV{GSDF_CORE_FILE}")
    else()
      set(_gsdf_core_file "$ENV{HOME}/.claude/gsdf/core.json")
    endif()
    if(EXISTS "${_gsdf_core_file}" AND NOT IS_DIRECTORY "${_gsdf_core_file}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gsdf_core_file}")
      file(READ "${_gsdf_core_file}" _gsdf_core_json)
      string(JSON _gsdf_core_dir ERROR_VARIABLE _gsdf_core_err GET "${_gsdf_core_json}" path)
      if(_gsdf_core_err)
        message(FATAL_ERROR "the private core: ${_gsdf_core_file} has no \"path\" (${_gsdf_core_err})")
      endif()
    endif()
  endif()
  if(NOT _gsdf_core_dir STREQUAL "")
    get_filename_component(_gsdf_core_dir "${_gsdf_core_dir}" ABSOLUTE)
    set(_gsdf_core_cmake "${_gsdf_core_dir}/gsdf-core.cmake")
    if(NOT EXISTS "${_gsdf_core_cmake}")
      message(FATAL_ERROR "the private core: ${_gsdf_core_cmake} is not there (a core folder holds gsdf-core.cmake, "
                          "which defines the INTERFACE target gsdf_core)")
    endif()
    include("${_gsdf_core_cmake}")
    if(NOT TARGET gsdf_core)
      message(FATAL_ERROR "the private core: ${_gsdf_core_cmake} defines no gsdf_core target")
    endif()
  endif()
endif()

# The core's include folders on a target that compiles a plugin's source; nothing without a core.
function(_gsdf_link_core TARGET)
  if(TARGET gsdf_core)
    target_link_libraries(${TARGET} PUBLIC gsdf_core)
  endif()
endfunction()

# ── gsdf_test_timeouts(DURATIONS <json>) ─────────────────────────────────────
#
#   gsdf_test_timeouts(DURATIONS "${CMAKE_CURRENT_SOURCE_DIR}/test_durations.json")
#
# Put a TIMEOUT on every test registered in the calling directory, from how long
# the test was MEASURED to take, so a test that hangs stops at a few times its
# own run and not at ctest's default (25 minutes) or an hour a machine allows.
# Call it last in the directory, after every add_test.
#
# The file is measured/rule/seconds, written by
# tests/checks/measure_test_durations.py from ctest's own CTestCostData.txt:
#   {"measured": {...}, "rule": {"factor": 5, "round_up_to": 10, ...},
#    "seconds": {"<test>": <average seconds>, ...}}
# and the rule lives there once, with the measurements that justify its factor:
#   TIMEOUT = measured seconds x factor, rounded up to the next multiple of
#   round_up_to (so never below round_up_to).
# A new test: build, run ctest, then
#   measure_test_durations.py --build-dir <build> --out <json> --only-missing
# which adds it and leaves every measured test's limit where it was. A test
# with no measured value gets no TIMEOUT (and a status line naming it); the
# check that lists the build's tests (check_test_timeouts.py) then fails on it.
function(gsdf_test_timeouts)
  cmake_parse_arguments(ARG "" "DURATIONS" "" ${ARGN})
  if(NOT ARG_DURATIONS OR NOT EXISTS "${ARG_DURATIONS}")
    message(FATAL_ERROR "gsdf_test_timeouts: DURATIONS must be a measured durations file, got '${ARG_DURATIONS}'")
  endif()
  get_filename_component(ARG_DURATIONS "${ARG_DURATIONS}" ABSOLUTE)
  # Reconfigure when the measurements change. Once per file for the whole project, by its normalised path: several directories
  # read one file (one as ../x.json), and Ninja refuses a build.ninja that lists the same file as an output of its re-run rule twice.
  get_property(_known GLOBAL PROPERTY GSDF_TEST_DURATION_FILES)
  if(NOT "${ARG_DURATIONS}" IN_LIST _known)
    set_property(GLOBAL APPEND PROPERTY GSDF_TEST_DURATION_FILES "${ARG_DURATIONS}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ARG_DURATIONS}")
  endif()
  file(READ "${ARG_DURATIONS}" _json)
  string(JSON _factor GET "${_json}" rule factor)
  string(JSON _step GET "${_json}" rule round_up_to)
  # CMake's math() is integer only: work in milliseconds.
  math(EXPR _step_ms "${_step} * 1000")
  get_property(_tests DIRECTORY PROPERTY TESTS)
  foreach(_t IN LISTS _tests)
    string(JSON _sec ERROR_VARIABLE _err GET "${_json}" seconds "${_t}")
    if(_err)
      message(STATUS "gsdf_test_timeouts: ${_t} not measured")
      continue()
    endif()
    if(NOT _sec MATCHES "^([0-9]+)(\\.([0-9]*))?$")
      message(FATAL_ERROR "gsdf_test_timeouts: ${_t}: '${_sec}' in ${ARG_DURATIONS} is not a plain number of seconds")
    endif()
    set(_whole "${CMAKE_MATCH_1}")
    set(_frac "${CMAKE_MATCH_3}000")
    string(SUBSTRING "${_frac}" 0 3 _frac)
    # A leading 0 would read as octal in math().
    string(REGEX REPLACE "^0+([0-9])" "\\1" _frac "${_frac}")
    math(EXPR _ms "${_whole} * 1000 + ${_frac}")
    math(EXPR _limit_ms "${_ms} * ${_factor}")
    math(EXPR _limit "((${_limit_ms} + ${_step_ms} - 1) / ${_step_ms}) * ${_step}")
    if(_limit LESS _step)
      set(_limit ${_step})
    endif()
    set_tests_properties(${_t} PROPERTIES TIMEOUT ${_limit})
  endforeach()
endfunction()

# ── The product manifest ─────────────────────────────────────────────────────
# What gsdf_add_plugin() ships, written where a tool can read it:
# <build>/gsdf-products-<config>.json. Each bundle is recorded as
# plugin|target|format|<where the build puts it> in the global property
# GSDF_PRODUCT_BUNDLES; the file is written once, when the top-level
# CMakeLists has been read (cmake_language(DEFER), CMake 3.19; the SDK needs
# 3.21), so a plugin added later in the project is in it, and with
# file(GENERATE) so a multi-config generator gets one file per configuration.
# A target that was skipped (AAX without Avid's SDK, AU off macOS) is not recorded.
function(_gsdf_write_products)
  get_property(_bundles GLOBAL PROPERTY GSDF_PRODUCT_BUNDLES)
  set(_json "{\n  \"format\": 1,\n  \"products\": [")
  set(_sep "")
  foreach(_b IN LISTS _bundles)
    string(REPLACE "|" ";" _f "${_b}")
    list(GET _f 0 _plugin)
    list(GET _f 1 _target)
    list(GET _f 2 _format)
    list(GET _f 3 _path)
    string(APPEND _json "${_sep}\n    {\"plugin\": \"${_plugin}\", \"target\": \"${_target}\", "
                        "\"format\": \"${_format}\", \"path\": \"${_path}\"}")
    set(_sep ",")
  endforeach()
  string(APPEND _json "\n  ]\n}\n")
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/gsdf-products-$<CONFIG>.json" CONTENT "${_json}")
endfunction()

# _gsdf_record_product(<fixture> <plugin> <target> <format>): the bundle the
# format helper made, unless the plugin is a FIXTURE or the target was skipped.
function(_gsdf_record_product FIXTURE PLUGIN TARGET_NAME FORMAT)
  if(FIXTURE OR NOT TARGET ${TARGET_NAME})
    return()
  endif()
  # Where each helper puts the bundle a host scans (see gsdf_add_clap, _vst3,
  # _au, _lv2, _auv3, _aax): a bundle directory on Apple, else the module
  # itself (CLAP), the vst3/<target>.vst3 and aax/<target>.aaxplugin folders
  # the helpers assemble beside it, or the <target>.lv2 folder.
  if(APPLE AND NOT FORMAT STREQUAL "lv2")
    set(_path "$<TARGET_BUNDLE_DIR:${TARGET_NAME}>")
  elseif(FORMAT STREQUAL "vst3")
    set(_path "$<TARGET_FILE_DIR:${TARGET_NAME}>/vst3/${TARGET_NAME}.vst3")
  elseif(FORMAT STREQUAL "aax")
    set(_path "$<TARGET_FILE_DIR:${TARGET_NAME}>/aax/${TARGET_NAME}.aaxplugin")
  elseif(FORMAT STREQUAL "lv2")
    set(_path "$<TARGET_FILE_DIR:${TARGET_NAME}>/${TARGET_NAME}.lv2")
  else()
    set(_path "$<TARGET_FILE:${TARGET_NAME}>")
  endif()
  set_property(GLOBAL APPEND PROPERTY GSDF_PRODUCT_BUNDLES "${PLUGIN}|${TARGET_NAME}|${FORMAT}|${_path}")
  get_property(_deferred GLOBAL PROPERTY GSDF_PRODUCTS_WRITE_DEFERRED)
  if(NOT _deferred)
    set_property(GLOBAL PROPERTY GSDF_PRODUCTS_WRITE_DEFERRED TRUE)
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _gsdf_write_products)
  endif()
endfunction()

# ── gsdf_add_plugin(<name> SOURCES a.cpp [CLAP <t>] [VST3 <t>] [AU <t>] [AUV3 <t>] [LV2 <t>] [AAX <t>]) ──
#
#   gsdf_add_plugin(MyPlugin SOURCES plugin.cpp
#     CLAP MyPlugin  VST3 MyPluginVST3  AU MyPluginAU  AUV3 MyPluginAUv3  LV2 MyPluginLV2  AAX MyPluginAAX
#     AU_SUBTYPE "Mypl" AU_MANUFACTURER "Manu" AU_TYPE aufx  AUV3_SUBTYPE "Myp3"  VERSION 1.2.0
#     [AUV3_CONTAINER MyPluginApp])
#     AU_VENDOR "My Company" AU_NAME "My Plugin" AU_BUNDLE_ID com.mycompany.myplugin
#     AAX_MANUFACTURER "Manu" AAX_PRODUCT "Mypl"
#     [UI_DIR ui UI_ENTRY index.html] [FIXTURE])
#
# FIXTURE: a plugin your tests build, never shipped. `gsdf kit validate` and
# `gsdf kit install` skip it. Every other plugin's bundles are recorded in
# <build>/gsdf-products-<config>.json (one file per configuration), which is
# what those two read: {"format": 1, "products": [{"plugin", "target",
# "format": "clap|vst3|au|auv3|lv2|aax", "path": <absolute path of the bundle>}]}.
#
# One compile of the source, then one bundle per format named, each the same
# artifact the single-format helper would have produced under that name. AU
# is skipped off macOS as gsdf_add_au() is; LV2 builds wherever it is
# named, so a Linux-only LV2 is the caller's if(). The standalone is not here
# on purpose: it is an executable with a main loop of its own, and its object
# cannot be a module's.
#
# AAX is the exception to the one compile: it is compiled on its own by
# gsdf_add_aax(), against the developer's copy of Avid's SDK. In the shared
# object, the AAX code would make every other bundle need Avid's library to
# link. Without GSDF_AAX_SDK_ROOT it is skipped, as gsdf_add_aax() says.
# AUv3 is the other: gsdf_add_auv3() compiles it on its own, as an app
# extension linking AVFoundation, CoreAudioKit and WebKit, which no host
# loading the other formats should pay for. It takes the AU_* identity, with
# AUV3_SUBTYPE for its own code (a product shipping AUv2 and AUv3 needs two,
# or a Mac host sees one component twice); Apple platforms only.
#
# UI_DIR (and UI_ENTRY) is gsdf_add_ui() on each of those compiles: the
# shared object, and AUv3's and AAX's own.
function(gsdf_add_plugin NAME)
  cmake_parse_arguments(ARG "FIXTURE" "CLAP;VST3;AU;AUV3;LV2;AAX;AU_SUBTYPE;AU_MANUFACTURER;AU_TYPE;AU_VENDOR;AU_NAME;AU_BUNDLE_ID;AUV3_SUBTYPE;AUV3_CONTAINER;AAX_MANUFACTURER;AAX_PRODUCT;VERSION;UI_DIR;UI_ENTRY"
                        "SOURCES" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gsdf_add_plugin(${NAME}): SOURCES is required")
  endif()
  set(_ui_args)
  if(ARG_UI_DIR)
    set(_ui_args DIR "${ARG_UI_DIR}")
    if(ARG_UI_ENTRY)
      list(APPEND _ui_args ENTRY "${ARG_UI_ENTRY}")
    endif()
  elseif(ARG_UI_ENTRY)
    message(FATAL_ERROR "gsdf_add_plugin(${NAME}): UI_ENTRY needs UI_DIR")
  endif()
  if(NOT (ARG_CLAP OR ARG_VST3 OR ARG_AU OR ARG_AUV3 OR ARG_LV2 OR ARG_AAX))
    message(FATAL_ERROR "gsdf_add_plugin(${NAME}): name at least one format target (CLAP/VST3/AU/AUV3/LV2/AAX)")
  endif()
  # Tuning controls (GSDF_TUNING_CONTROLS) put kept.txt in a folder beside the plugin's first source.
  list(GET ARG_SOURCES 0 _first_source)
  # A phone builds what a phone runs. iOS loads AUv3 alone, in its app;
  # Android loads no plugin format at all (the app is gsdf_add_standalone's).
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR ANDROID)
    foreach(_k CLAP VST3 AU LV2 AAX)
      set(ARG_${_k} "")
    endforeach()
    if(ANDROID)
      set(ARG_AUV3 "")
    endif()
    if(NOT ARG_AUV3)
      return()
    endif()
  endif()
  if(ARG_AUV3 AND APPLE)
    set(_auv3_args)
    foreach(_k MANUFACTURER TYPE VENDOR NAME BUNDLE_ID)
      if(ARG_AU_${_k})
        list(APPEND _auv3_args ${_k} "${ARG_AU_${_k}}")
      endif()
    endforeach()
    if(ARG_AUV3_SUBTYPE)
      list(APPEND _auv3_args SUBTYPE "${ARG_AUV3_SUBTYPE}")
    elseif(ARG_AU_SUBTYPE)
      list(APPEND _auv3_args SUBTYPE "${ARG_AU_SUBTYPE}")
    endif()
    if(ARG_VERSION)
      list(APPEND _auv3_args VERSION "${ARG_VERSION}")
    endif()
    # The app it ships in, on iOS, where it is the plugin's own app. On the
    # Mac the standalone is a plain program, and a small app is made instead.
    if(ARG_AUV3_CONTAINER AND CMAKE_SYSTEM_NAME STREQUAL "iOS")
      list(APPEND _auv3_args CONTAINER ${ARG_AUV3_CONTAINER})
    endif()
    gsdf_add_auv3(${ARG_AUV3} SOURCES ${ARG_SOURCES} ${_auv3_args})
    _gsdf_tuning_controls(${ARG_AUV3} "${_first_source}")
    if(_ui_args AND TARGET ${ARG_AUV3})
      gsdf_add_ui(${ARG_AUV3} ${_ui_args})
    endif()
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_AUV3} auv3)
  endif()
  if(ARG_AAX)
    set(_aax_args)
    foreach(_k MANUFACTURER PRODUCT)
      if(ARG_AAX_${_k})
        list(APPEND _aax_args ${_k} "${ARG_AAX_${_k}}")
      endif()
    endforeach()
    if(ARG_VERSION)
      list(APPEND _aax_args VERSION "${ARG_VERSION}")
    endif()
    gsdf_add_aax(${ARG_AAX} SOURCES ${ARG_SOURCES} ${_aax_args})
    _gsdf_tuning_controls(${ARG_AAX} "${_first_source}")
    if(_ui_args AND TARGET ${ARG_AAX})
      gsdf_add_ui(${ARG_AAX} ${_ui_args})
    endif()
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_AAX} aax)
  endif()
  if(NOT (ARG_CLAP OR ARG_VST3 OR ARG_AU OR ARG_LV2))
    return()
  endif()
  if(ARG_AU AND NOT APPLE)
    set(ARG_AU "")
  endif()
  if(ARG_LV2 AND ANDROID)
    set(ARG_LV2 "")
  endif()

  set(_obj ${NAME}_objects)
  add_library(${_obj} OBJECT ${ARG_SOURCES})
  target_link_libraries(${_obj} PUBLIC gsdf_sdk)
  _gsdf_link_core(${_obj})
  if(_ui_args)
    gsdf_add_ui(${_obj} ${_ui_args})
  endif()
  _gsdf_tuning_controls(${_obj} "${_first_source}")
  # The properties a module would have had, on the object that goes into one.
  set_target_properties(${_obj} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  if(ARG_VST3)
    target_compile_definitions(${_obj} PRIVATE GSDF_BUILD_VST3=1)
    target_include_directories(${_obj} PRIVATE "${GSDF_SDK_DIR}/third_party/vst3")
  endif()
  if(ARG_LV2)
    target_compile_definitions(${_obj} PRIVATE GSDF_BUILD_LV2=1)
    target_include_directories(${_obj} PRIVATE "${GSDF_SDK_DIR}/third_party/lv2/include")
  endif()
  if(ARG_AU)
    target_compile_definitions(${_obj} PRIVATE GSDF_BUILD_AU=1)
    # PUBLIC: every module built from this object holds the AU code, so every
    # one of them resolves these at link time, not only the .component.
    target_link_libraries(${_obj} PUBLIC
      "-framework AudioToolbox" "-framework AudioUnit" "-framework CoreAudio"
      "-framework CoreFoundation" "-framework CoreMIDI")
  endif()

  if(ARG_CLAP)
    gsdf_add_clap(${ARG_CLAP} OBJECTS ${_obj})
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_CLAP} clap)
  endif()
  if(ARG_VST3)
    gsdf_add_vst3(${ARG_VST3} OBJECTS ${_obj})
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_VST3} vst3)
  endif()
  if(ARG_AU)
    set(_au_args)
    foreach(_k SUBTYPE MANUFACTURER TYPE VENDOR NAME BUNDLE_ID)
      if(ARG_AU_${_k})
        list(APPEND _au_args ${_k} "${ARG_AU_${_k}}")
      endif()
    endforeach()
    if(ARG_VERSION)
      list(APPEND _au_args VERSION "${ARG_VERSION}")
    endif()
    gsdf_add_au(${ARG_AU} OBJECTS ${_obj} ${_au_args})
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_AU} au)
  endif()
  if(ARG_LV2)
    gsdf_add_lv2(${ARG_LV2} OBJECTS ${_obj})
    _gsdf_record_product("${ARG_FIXTURE}" ${NAME} ${ARG_LV2} lv2)
  endif()
endfunction()

# ── gsdf_add_aax(<target> SOURCES a.cpp [...] MANUFACTURER Manu [PRODUCT Prod]) ──
# An AAX Native plugin for Pro Tools: a module named <target>.aaxplugin, in the
# bundle Pro Tools scans. Same sources again, with GSDF_BUILD_AAX defined.
#
# Built against the developer's OWN copy of Avid's AAX SDK, which this
# repository does not carry: Avid distributes it to registered AAX developers,
# under their licence or the GPLv3. Set GSDF_AAX_SDK_ROOT to the unpacked SDK
# (the folder holding Interfaces/ and Libs/). Without it the target is skipped,
# loudly, and nothing else in the build changes.
#
# MANUFACTURER is the developer's four-character code and PRODUCT this plugin's;
# PRODUCT may be left out, and is then derived from the descriptor's id. Pro
# Tools files the plugin, and every session saves it, under these codes, so
# they are chosen once. Shipping an AAX also needs Avid's approval and a PACE
# signature on every build (wraptool); a developer build of Pro Tools loads
# unsigned plugins, which is how a build is tested before that.
#
# The AAX library is compiled here from the SDK's sources rather than through
# the SDK's own CMake project, which, added to someone else's build, takes over
# its install prefix and adds install rules for Avid's targets.
function(_gsdf_aax_library)
  if(TARGET gsdf_aax_library)
    return()
  endif()
  set(_sdk "${GSDF_AAX_SDK_ROOT}")
  file(GLOB _sources "${_sdk}/Libs/AAXLibrary/source/*.cpp")
  if(APPLE)
    list(APPEND _sources "${_sdk}/Libs/AAXLibrary/source/AAX_CAutoreleasePool.OSX.mm")
  endif()
  list(APPEND _sources "${_sdk}/Interfaces/ACF/CACFClassFactory.cpp")
  add_library(gsdf_aax_library STATIC ${_sources})
  target_include_directories(gsdf_aax_library PUBLIC
    "${_sdk}/Interfaces" "${_sdk}/Interfaces/ACF" "${_sdk}/Libs/AAXLibrary/include")
  target_compile_features(gsdf_aax_library PUBLIC cxx_std_17)
  set_target_properties(gsdf_aax_library PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(MSVC)
    # Avid's sources, Avid's warnings: not ours to fix or to fail on.
    target_compile_options(gsdf_aax_library PRIVATE /W0)
  else()
    target_compile_options(gsdf_aax_library PRIVATE -w)
    target_compile_options(gsdf_aax_library PUBLIC -Wno-multichar)
  endif()
  if(APPLE)
    target_link_libraries(gsdf_aax_library PUBLIC "-framework Cocoa")
  endif()
endfunction()

function(gsdf_add_aax TARGET)
  if(NOT (WIN32 OR APPLE))
    message(STATUS "gsdf_add_aax(${TARGET}): SKIPPED: AAX is for Pro Tools, which runs on "
                   "Windows and macOS")
    return()
  endif()
  if(NOT DEFINED GSDF_AAX_SDK_ROOT OR NOT EXISTS "${GSDF_AAX_SDK_ROOT}/Interfaces/AAX.h")
    message(STATUS "gsdf_add_aax(${TARGET}): SKIPPED: no AAX SDK. Avid gives it to registered "
                   "AAX developers (developer.avid.com/aax); set GSDF_AAX_SDK_ROOT to the "
                   "unpacked folder, the one holding Interfaces/ and Libs/")
    return()
  endif()
  cmake_parse_arguments(ARG "" "MANUFACTURER;PRODUCT;VERSION;BUNDLE_ID" "SOURCES" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gsdf_add_aax(${TARGET}): SOURCES is required")
  endif()
  if(NOT ARG_MANUFACTURER)
    message(WARNING "gsdf_add_aax(${TARGET}): no MANUFACTURER given, so this AAX registers "
                    "under GSDF's code (Gsdf), which every AAX built without one shares. "
                    "Pass your own four-character MANUFACTURER code.")
    set(ARG_MANUFACTURER "Gsdf")
  endif()
  foreach(_k MANUFACTURER PRODUCT)
    if(ARG_${_k} AND NOT ARG_${_k} MATCHES "^[A-Za-z0-9 ]...$")
      message(FATAL_ERROR "gsdf_add_aax(${TARGET}): ${_k} is four letters or digits, "
                          "got '${ARG_${_k}}'")
    endif()
  endforeach()
  if(NOT ARG_VERSION)
    set(ARG_VERSION "1.0.0")
  endif()
  if(NOT ARG_BUNDLE_ID)
    set(ARG_BUNDLE_ID "dev.gsdf.${TARGET}")
  endif()

  _gsdf_aax_library()
  add_library(${TARGET} MODULE ${ARG_SOURCES} "${GSDF_AAX_SDK_ROOT}/Interfaces/AAX_Exports.cpp")
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk gsdf_aax_library)
  target_compile_definitions(${TARGET} PRIVATE
    GSDF_BUILD_AAX=1
    "GSDF_AAX_MANUFACTURER=\"${ARG_MANUFACTURER}\""
    "GSDF_AAX_PRODUCT=\"${ARG_PRODUCT}\"")
  set_target_properties(${TARGET} PROPERTIES
    PREFIX ""
    SUFFIX ".aaxplugin"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

  if(APPLE)
    set(MACOSX_BUNDLE_INFO_STRING "${ARG_VERSION}")
    set_target_properties(${TARGET} PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION "aaxplugin"
      MACOSX_BUNDLE_BUNDLE_NAME "${TARGET}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_BUNDLE_ID}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${ARG_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${ARG_VERSION}"
      MACOSX_BUNDLE_INFO_STRING "${ARG_VERSION}"
      # Avid's template: package type TDMw, signature PTul -- what Pro Tools
      # looks for in a plug-in bundle.
      MACOSX_BUNDLE_INFO_PLIST "${GSDF_AAX_SDK_ROOT}/cmake/Info.plist.in")
    add_custom_command(TARGET ${TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E echo_append "TDMwPTul" > "$<TARGET_BUNDLE_DIR:${TARGET}>/Contents/PkgInfo"
      COMMENT "Writing the ${TARGET} AAX PkgInfo")
    _gsdf_plugin_exports(${TARGET} clap_entry ACFRegisterPlugin ACFRegisterComponent
      ACFGetClassFactory ACFCanUnloadNow ACFStartup ACFShutdown ACFGetSDKVersion)
    _gsdf_adhoc_sign(${TARGET})
  else()
    # The bundle Pro Tools scans: aax/<target>.aaxplugin/Contents/x64/<binary>,
    # in a folder of its own beside the module (which already has that name),
    # ready to copy into C:\Program Files\Common Files\Avid\Audio\Plug-Ins.
    set(_bundle "$<TARGET_FILE_DIR:${TARGET}>/aax/${TARGET}.aaxplugin")
    add_custom_command(TARGET ${TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_bundle}/Contents/x64"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_bundle}/Contents/Resources"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${TARGET}>"
              "${_bundle}/Contents/x64/${TARGET}.aaxplugin"
      COMMENT "Assembling the ${TARGET} AAX bundle")
  endif()
endfunction()

# ── VST2 ─────────────────────────────────────────────────────────────────────
# There is no VST2 target and there must not be one. Steinberg ENDED VST2
# licensing in October 2018: the SDK is no longer distributed, and no plugin
# licensed after that date may legally ship in VST2 form. Frameworks that
# "support VST2" support it only for holders of the pre-2018 SDK.
#
# This is a legal wall, not a missing feature, and it is encoded here so that
# nobody adds it later mistaking its absence for an oversight. Every host that
# still loads VST2 also loads VST3 or CLAP.
function(gsdf_add_vst2 TARGET)
  message(FATAL_ERROR
          "gsdf_add_vst2(${TARGET}): VST2 is deliberately unsupported. Steinberg ended "
          "VST2 licensing in October 2018 and no longer distributes the SDK, so a plugin "
          "licensed after that date cannot legally ship as VST2. Use VST3 or CLAP.")
endfunction()

# ── gsdf_add_auv3(<target> SOURCES a.cpp [...] SUBTYPE Abcd MANUFACTURER Manu [...]) ──
# An Audio Unit v3: the plugin as an APP EXTENSION (<target>.appex) inside the
# application that ships it, which is the only kind of plugin iOS loads and
# the only kind the Mac App Store takes. Mac hosts load it beside AUv2.
#
#   gsdf_add_auv3(MyPluginAUv3 SOURCES plugin.cpp
#     SUBTYPE "Mypl" MANUFACTURER "Manu" TYPE aufx VENDOR "My Company"
#     NAME "My Plugin" BUNDLE_ID com.mycompany.myplugin VERSION 1.2.0
#     [CONTAINER MyPluginApp])
#
# The plugin is compiled on its own here, with GSDF_BUILD_AUV3 (formats.h
# then includes auv3_wrapper.h): AUv3 links AVFoundation, CoreAudioKit and
# WebKit, which no other format should drag into a host. The identity is the
# AUv2 helper's -- the same four-character codes, the same version integer the
# registrar caches by -- and a product shipping both formats gives each its
# own SUBTYPE, or a host sees one component twice.
#
# The extension goes inside CONTAINER, an app target of the caller's, or
# else inside a small app built here (<target>Container, named <target>.app):
# on macOS one alert saying the plugin is installed. On iOS the app is the
# plugin's own (CONTAINER, required there). The extension is signed AD HOC
# with the sandbox entitlement an Audio Unit extension needs, then the app
# around it; shipping to other people needs a Developer ID (macOS) or a
# provisioning profile (iOS) instead, which this does not replace.
function(gsdf_add_auv3 TARGET)
  if(NOT APPLE)
    return()
  endif()
  cmake_parse_arguments(ARG "" "SUBTYPE;MANUFACTURER;TYPE;VERSION;NAME;VENDOR;BUNDLE_ID;CONTAINER;MIN_MACOS;MIN_IOS"
                        "SOURCES" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gsdf_add_auv3(${TARGET}): SOURCES is required -- the extension compiles the plugin "
                        "on its own, with GSDF_BUILD_AUV3")
  endif()
  if(NOT ARG_VERSION)
    set(ARG_VERSION "1.0.0")
  endif()
  if(NOT ARG_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "gsdf_add_auv3(${TARGET}): VERSION must be major.minor.patch, got '${ARG_VERSION}'")
  endif()
  string(REPLACE "." ";" _ver "${ARG_VERSION}")
  list(GET _ver 0 _vmaj)
  list(GET _ver 1 _vmin)
  list(GET _ver 2 _vpat)
  math(EXPR GSDF_AUV3_VERSION_INT "${_vmaj} * 65536 + ${_vmin} * 256 + ${_vpat}")
  set(GSDF_AUV3_VERSION "${ARG_VERSION}")
  set(_missing)
  foreach(_k SUBTYPE MANUFACTURER VENDOR)
    if(NOT ARG_${_k})
      list(APPEND _missing ${_k})
    endif()
  endforeach()
  if(_missing)
    string(REPLACE ";" ", " _missing "${_missing}")
    message(WARNING "gsdf_add_auv3(${TARGET}): no ${_missing} given, so this AUv3 registers with "
                    "GSDF's defaults (subtype Gsd3, manufacturer Gsdf), which every AUv3 built without "
                    "them shares. Pass your own four-character SUBTYPE and MANUFACTURER and your VENDOR.")
  endif()
  if(NOT ARG_SUBTYPE)
    set(ARG_SUBTYPE "Gsd3")
  endif()
  if(NOT ARG_MANUFACTURER)
    set(ARG_MANUFACTURER "Gsdf")
  endif()
  if(NOT ARG_VENDOR)
    set(ARG_VENDOR "GSDF")
  endif()
  if(NOT ARG_NAME)
    set(ARG_NAME "${TARGET}")
  endif()
  if(NOT ARG_BUNDLE_ID)
    set(ARG_BUNDLE_ID "dev.gsdf.${TARGET}")
  endif()
  if(NOT ARG_TYPE)
    set(ARG_TYPE "aufx")
  endif()
  if(NOT ARG_MIN_MACOS)
    set(ARG_MIN_MACOS "11.0")
  endif()
  if(NOT ARG_MIN_IOS)
    set(ARG_MIN_IOS "15.0")
  endif()
  foreach(_k SUBTYPE MANUFACTURER)
    string(LENGTH "${ARG_${_k}}" _len)
    if(NOT _len EQUAL 4)
      message(FATAL_ERROR "gsdf_add_auv3(${TARGET}): ${_k} must be exactly four characters, got '${ARG_${_k}}'")
    endif()
  endforeach()
  # What hosts sort the plugin under: the tags Apple's own units carry.
  if(ARG_TYPE STREQUAL "aumu")
    set(_tag "Synthesizer")
  elseif(ARG_TYPE STREQUAL "aumi")
    set(_tag "MIDI")
  else()
    set(_tag "Effects")
  endif()
  # The principal class the plist names. Fixed when the plist is written, so
  # it carries the codes and the target: two different products loaded in one
  # process (a Mac host loading extensions in process) never share one.
  string(MAKE_C_IDENTIFIER "GsdfAUv3_${ARG_MANUFACTURER}${ARG_SUBTYPE}_${TARGET}" _factory)

  set(_ios FALSE)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(_ios TRUE)
  endif()

  # ── The extension ──
  add_executable(${TARGET} MACOSX_BUNDLE ${ARG_SOURCES})
  target_link_libraries(${TARGET} PRIVATE gsdf_sdk
    "-framework Foundation" "-framework AudioToolbox" "-framework AVFoundation"
    "-framework CoreAudioKit" "-framework CoreMIDI" "-framework CoreFoundation" "-framework WebKit" objc)
  if(_ios)
    target_link_libraries(${TARGET} PRIVATE "-framework UIKit" "-framework CoreGraphics")
  else()
    target_link_libraries(${TARGET} PRIVATE "-framework AppKit" "-framework CoreAudio" "-framework AudioUnit")
  endif()
  target_compile_definitions(${TARGET} PRIVATE GSDF_BUILD_AUV3=1
    "GSDF_AUV3_FACTORY_CLASS=\"${_factory}\"")
  # An extension's entry point is NSExtensionMain, which instantiates the
  # principal class; -fapplication-extension holds the binary to the APIs an
  # extension may call.
  target_compile_options(${TARGET} PRIVATE -fapplication-extension)
  target_link_options(${TARGET} PRIVATE -fapplication-extension "LINKER:-e,_NSExtensionMain")
  set(_appex_id "${ARG_BUNDLE_ID}.auv3")
  set(GSDF_AUV3_EXECUTABLE "${TARGET}")
  _gsdf_xml_escape(GSDF_AUV3_DISPLAY_NAME "${ARG_NAME}")
  _gsdf_xml_escape(GSDF_AUV3_VENDOR "${ARG_VENDOR}")
  _gsdf_xml_escape(GSDF_AUV3_BUNDLE_ID "${_appex_id}")
  _gsdf_xml_escape(GSDF_AUV3_TYPE "${ARG_TYPE}")
  _gsdf_xml_escape(GSDF_AUV3_SUBTYPE "${ARG_SUBTYPE}")
  _gsdf_xml_escape(GSDF_AUV3_MANUFACTURER "${ARG_MANUFACTURER}")
  set(GSDF_AUV3_FACTORY_CLASS "${_factory}")
  set(GSDF_AUV3_TAG "${_tag}")
  if(_ios)
    _gsdf_ios_platform(_platform)
    set(GSDF_AUV3_PLATFORM_KEYS
        "  <key>MinimumOSVersion</key>\n  <string>${ARG_MIN_IOS}</string>\n  <key>CFBundleSupportedPlatforms</key>\n  <array>\n    <string>${_platform}</string>\n  </array>\n  <key>UIDeviceFamily</key>\n  <array>\n    <integer>1</integer>\n    <integer>2</integer>\n  </array>")
  else()
    set(GSDF_AUV3_PLATFORM_KEYS "  <key>LSMinimumSystemVersion</key>\n  <string>${ARG_MIN_MACOS}</string>")
  endif()
  configure_file("${GSDF_SDK_DIR}/cmake/AUv3-Info.plist.in"
                 "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist" @ONLY)
  set_target_properties(${TARGET} PROPERTIES
    BUNDLE_EXTENSION "appex"
    XCODE_PRODUCT_TYPE "com.apple.product-type.app-extension"
    MACOSX_BUNDLE_GUI_IDENTIFIER "${_appex_id}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}-Info.plist")

  # ── The app it ships in ──
  if(ARG_CONTAINER)
    set(_container ${ARG_CONTAINER})
  elseif(_ios)
    message(FATAL_ERROR "gsdf_add_auv3(${TARGET}): on iOS the extension ships inside the plugin's app; "
                        "pass CONTAINER <target> naming a gsdf_add_standalone() target")
  else()
    set(_container ${TARGET}Container)
    add_executable(${_container} MACOSX_BUNDLE "${GSDF_SDK_DIR}/cmake/auv3_container_main.cpp")
    target_compile_features(${_container} PRIVATE cxx_std_17)
    target_link_libraries(${_container} PRIVATE "-framework AppKit" "-framework Foundation" objc)
    target_compile_definitions(${_container} PRIVATE "GSDF_AUV3_CONTAINER_TITLE=\"${ARG_NAME}\"")
    set(GSDF_AUV3_CONTAINER_EXECUTABLE "${TARGET}")
    _gsdf_xml_escape(GSDF_AUV3_CONTAINER_ID "${ARG_BUNDLE_ID}")
    set(GSDF_AUV3_MIN_MACOS "${ARG_MIN_MACOS}")
    configure_file("${GSDF_SDK_DIR}/cmake/AUv3-Container-Info.plist.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/${_container}-Info.plist" @ONLY)
    set_target_properties(${_container} PROPERTIES
      OUTPUT_NAME "${TARGET}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_BUNDLE_ID}"
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${_container}-Info.plist")
  endif()
  add_dependencies(${_container} ${TARGET})
  if(_ios)
    set(_plugins "$<TARGET_BUNDLE_DIR:${_container}>/PlugIns")
  else()
    set(_plugins "$<TARGET_BUNDLE_DIR:${_container}>/Contents/PlugIns")
  endif()

  # Signed inside out: the extension with its entitlement, copied into the
  # app, then the app around it. A cross build with no codesign leaves both
  # to its own signer, as _gsdf_adhoc_sign does.
  find_program(GSDF_CODESIGN codesign)
  if(GSDF_CODESIGN)
    add_custom_command(TARGET ${TARGET} POST_BUILD
      COMMAND "${GSDF_CODESIGN}" --force --sign - --timestamp=none
              --entitlements "${GSDF_SDK_DIR}/cmake/AUv3.entitlements" "$<TARGET_BUNDLE_DIR:${TARGET}>"
      COMMENT "Ad-hoc signing the ${TARGET} extension")
  else()
    message(STATUS "GSDF: no codesign on this machine (cross build) -- ${TARGET} is left for the builder to sign")
  endif()
  add_custom_command(TARGET ${_container} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${_plugins}/${TARGET}.appex"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_plugins}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:${TARGET}>" "${_plugins}/${TARGET}.appex"
    COMMENT "Embedding ${TARGET}.appex in ${_container}")
  if(GSDF_CODESIGN)
    add_custom_command(TARGET ${_container} POST_BUILD
      COMMAND "${GSDF_CODESIGN}" --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:${_container}>"
      COMMENT "Ad-hoc signing ${_container} around its extension")
  endif()
endfunction()

# ── ARA (Audio Random Access) ────────────────────────────────────────────────
# Celemony's ARA SDK is APACHE 2.0: permissive, and compatible with everything
# this SDK stands for. So unlike AAX, ARA is not blocked by anyone's lawyers:
# it is simply a large API that only earns its keep for a plugin that reads and
# writes the host's TIMELINE (Melodyne's category: pitch correction, stem
# separation, transcription). A saturator or a synth has nothing to say to it.
#
# The reason it is a hook rather than an implementation is verification, not
# licensing: an ARA plugin can only be proven inside an ARA host (Studio One,
# Logic, Cakewalk), and shipping thousands of lines nobody can run is how the
# two macOS bugs in this SDK's history got written. Implement it when there is
# a plugin type that needs it AND a host to prove it in.
function(gsdf_add_ara TARGET)
  if(NOT DEFINED GSDF_ARA_SDK_ROOT OR NOT EXISTS "${GSDF_ARA_SDK_ROOT}")
    message(STATUS "gsdf_add_ara(${TARGET}): SKIPPED: the ARA SDK (Apache 2.0, "
                   "github.com/Celemony/ARA_SDK) is not present. It matters only for "
                   "timeline-aware plugins; set GSDF_ARA_SDK_ROOT when building one.")
    return()
  endif()
  message(FATAL_ERROR "gsdf_add_ara(${TARGET}): GSDF_ARA_SDK_ROOT is set but the ARA "
                      "binding is not implemented yet. Implement it against the SDK, and "
                      "prove it in a real ARA host before shipping.")
endfunction()

# ── gsdf_enable_hosting(<target>) ──────────────────────────────────────────
# A program that LOADS plugins with gsdf/host.h -- CLAP, VST3 and LV2, scanned,
# cached and run in a graph. CLAP hosting needs nothing more than gsdf_sdk;
# VST3 and LV2 hosting are compiled in only where their C headers can be found
# (host.h asks __has_include), and gsdf_sdk does not put them on the path, so
# a program that linked it alone hosted CLAP and quietly found no VST3 or LV2
# plugin at all. This adds both, from the source tree or an installed SDK, and
# the loader library host.h opens modules with.
function(gsdf_enable_hosting TARGET)
  target_include_directories(${TARGET} PRIVATE
    "${GSDF_SDK_DIR}/third_party/vst3" "${GSDF_SDK_DIR}/third_party/lv2/include")
  if(UNIX)
    target_link_libraries(${TARGET} PRIVATE ${CMAKE_DL_LIBS})
  endif()
endfunction()

# ── ASIO ─────────────────────────────────────────────────────────────────────
# Built in, and has been since audio_asio.h: the standalone talks to ASIO
# drivers through the COM vtable it declares itself, without Steinberg's SDK
# (see that header for what it contains and why). Every Windows standalone
# offers ASIO next to WASAPI already, so there is nothing to enable.
#
# Kept so projects that call it still configure. It used to say ASIO was
# absent and WASAPI the only output -- false since audio_asio.h landed -- and
# to FAIL the configure if GSDF_ASIO_SDK_ROOT was set, claiming the backend
# "is not implemented yet".
function(gsdf_enable_asio TARGET)
  if(NOT WIN32)
    return()
  endif()
  message(STATUS "gsdf_enable_asio(${TARGET}): nothing to do -- ASIO is built into every "
                 "Windows standalone (gsdf/audio_asio.h), no Steinberg SDK needed")
endfunction()
