# SPDX-License-Identifier: Apache-2.0
# gsdf_add_plugin() records the bundles it makes in <build>/gsdf-products-<config>.json,
# and leaves out a plugin made with FIXTURE. `gsdf kit validate` and `gsdf kit install` read
# that file to tell the plugins a project ships from the plugins its tests build; a name list
# in a tool would have to be kept by hand, the build knows.
#
# A scratch project with two plugins from one source: "Shipped" in every format the host
# builds, and "Helper" with FIXTURE. After the build the manifest must be JSON, must list
# exactly Shipped's bundles, each present on disk, and must not name Helper.
#
#   cmake -DSDK=<sdk dir> -DWORK=<scratch dir> -DCONFIG=<Release> -DGEN=<generator>
#         [-DPLATFORM=<x64>] [-DTOOLSET=<ClangCL>] -P products_manifest.cmake

foreach(arg SDK WORK CONFIG GEN)
  if(NOT DEFINED ${arg})
    message(FATAL_ERROR "products_manifest.cmake needs -D${arg}=...")
  endif()
endforeach()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# Where the manifest's formats come from: the formats Shipped asks for below.
if(APPLE)
  set(shippedFormats "CLAP ShippedClap VST3 ShippedVST3 AU ShippedAU")
  set(expectFormats "clap;vst3;au")
else()
  set(shippedFormats "CLAP ShippedClap VST3 ShippedVST3")
  set(expectFormats "clap;vst3")
endif()

file(WRITE "${WORK}/CMakeLists.txt" "cmake_minimum_required(VERSION 3.21)
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE ${CONFIG} CACHE STRING \"\")
endif()
project(Manifest VERSION 1.0.0 LANGUAGES CXX)
add_subdirectory(\"${SDK}\" gsdf-sdk EXCLUDE_FROM_ALL)
set(src \"${SDK}/examples/trim/plugin.cpp\")
gsdf_add_plugin(Shipped SOURCES \${src} ${shippedFormats}
  AU_TYPE aufx AU_SUBTYPE \"Shp1\" AU_MANUFACTURER \"Tstr\" AU_VENDOR \"Test\"
  AU_NAME \"Shipped\" AU_BUNDLE_ID dev.gsdf.test.shipped VERSION 1.0.0)
gsdf_add_plugin(Helper SOURCES \${src} CLAP HelperClap VST3 HelperVST3 FIXTURE)
")
set(configure "${CMAKE_COMMAND}" -S "${WORK}" -B "${WORK}/build" -G "${GEN}" -DGSDF_GUI=OFF)
if(PLATFORM)
  list(APPEND configure -A "${PLATFORM}")
endif()
if(TOOLSET)
  list(APPEND configure -T "${TOOLSET}")
endif()
execute_process(COMMAND ${configure} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "configuring the scratch project failed (${rc}):\n${out}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK}/build" --config "${CONFIG}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "building the scratch project failed (${rc}):\n${out}")
endif()

set(manifest "${WORK}/build/gsdf-products-${CONFIG}.json")
if(NOT EXISTS "${manifest}")
  message(FATAL_ERROR "gsdf_add_plugin wrote no ${manifest}")
endif()
file(READ "${manifest}" json)
string(JSON format ERROR_VARIABLE err GET "${json}" format)
if(err OR NOT format STREQUAL "1")
  message(FATAL_ERROR "the manifest is not JSON with \"format\": 1 (${err}):\n${json}")
endif()
string(JSON count LENGTH "${json}" products)
list(LENGTH expectFormats want)
if(NOT count EQUAL want)
  message(FATAL_ERROR "the manifest lists ${count} products, Shipped makes ${want} (${expectFormats}):\n${json}")
endif()
set(seen "")
math(EXPR last "${count} - 1")
foreach(i RANGE ${last})
  string(JSON plugin GET "${json}" products ${i} plugin)
  string(JSON target GET "${json}" products ${i} target)
  string(JSON fmt GET "${json}" products ${i} format)
  string(JSON path GET "${json}" products ${i} path)
  if(NOT plugin STREQUAL "Shipped" OR target MATCHES "Helper")
    message(FATAL_ERROR "the manifest names ${plugin}/${target}, a FIXTURE or a stranger:\n${json}")
  endif()
  if(NOT IS_ABSOLUTE "${path}")
    message(FATAL_ERROR "the ${fmt} path is not absolute: ${path}")
  endif()
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "the manifest names ${path} (${fmt}) and the build did not make it")
  endif()
  list(APPEND seen "${fmt}")
endforeach()
list(SORT seen)
set(sortedWant ${expectFormats})
list(SORT sortedWant)
if(NOT seen STREQUAL sortedWant)
  message(FATAL_ERROR "the manifest has the formats ${seen}, Shipped makes ${sortedWant}")
endif()
if(json MATCHES "Helper")
  message(FATAL_ERROR "the FIXTURE plugin Helper is in the manifest:\n${json}")
endif()
message(STATUS "the manifest lists Shipped's ${count} bundles, all present, and not the FIXTURE Helper")
