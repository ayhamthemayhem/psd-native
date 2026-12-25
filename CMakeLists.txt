cmake_minimum_required(VERSION 3.20)

# PhotoshopAPI's dependencies (OpenImageIO, Eigen, fmt, libdeflate, stduuid) come from the vcpkg
# checkout bundled in its submodule, driven by this repo's vcpkg.json (a superset of the
# submodule's manifest). The toolchain must be set before project(). See docs/photoshopapi-notes.md.
option(PSD_USE_VCPKG "Resolve PhotoshopAPI's dependencies with its bundled vcpkg" ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version (what CI tests on; see docs/photoshopapi-notes.md)")
if(PSD_USE_VCPKG AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI/thirdparty/vcpkg/scripts/buildsystems/vcpkg.cmake"
      CACHE FILEPATH "vcpkg toolchain")
  # Release-only static triplets (cmake/triplets): halves the dependency build time.
  set(VCPKG_OVERLAY_TRIPLETS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/triplets" CACHE STRING "")
  # Pinned port versions, in place of a baseline + overrides (cmake/vcpkg-ports/README.md).
  set(VCPKG_OVERLAY_PORTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/vcpkg-ports" CACHE STRING "")
  if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    execute_process(COMMAND uname -m OUTPUT_VARIABLE _psd_arch OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_psd_arch MATCHES "^(arm64|aarch64)$")
      set(_psd_arch arm64)
    else()
      set(_psd_arch x64)
    endif()
    if(CMAKE_HOST_APPLE)
      set(VCPKG_TARGET_TRIPLET "${_psd_arch}-osx-psd" CACHE STRING "")
    else()
      set(VCPKG_TARGET_TRIPLET "${_psd_arch}-linux-psd" CACHE STRING "")
    endif()
  endif()
endif()

project(psd_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# PhotoshopAPI: static library only. We already included the vcpkg toolchain above, so the
# submodule must not include it a second time.
set(PSAPI_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(PSAPI_USE_VCPKG OFF CACHE BOOL "" FORCE)
foreach(opt TESTS EXAMPLES BENCHMARKS DOCS PYTHON)
  set(PSAPI_BUILD_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(FMT_SYSTEM_HEADERS ON)

# Local patches to the submodule (see patches/README.md), applied in order, once. Each patch is a
# diff on top of the ones before it, and a later patch may change lines an earlier one added, so an
# earlier patch can stop reversing cleanly once a later one is in. So: the submodule has patches
# 1..m applied, where m is the last patch that reverses cleanly (0 if none); apply m+1..N.
find_package(Git REQUIRED)
file(GLOB PSD_PSAPI_PATCHES ${CMAKE_CURRENT_SOURCE_DIR}/patches/photoshopapi-*.patch)
list(SORT PSD_PSAPI_PATCHES)
list(LENGTH PSD_PSAPI_PATCHES psd_patch_count)
set(psd_patches_applied 0)
set(i ${psd_patch_count})
while(i GREATER 0)
  math(EXPR idx "${i} - 1")
  list(GET PSD_PSAPI_PATCHES ${idx} patch)
  execute_process(COMMAND ${GIT_EXECUTABLE} apply --reverse --check ${patch}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI
    RESULT_VARIABLE reverses OUTPUT_QUIET ERROR_QUIET)
  if(reverses EQUAL 0)
    set(psd_patches_applied ${i})
    break()
  endif()
  math(EXPR i "${i} - 1")
endwhile()
set(i 0)
foreach(patch IN LISTS PSD_PSAPI_PATCHES)
  math(EXPR i "${i} + 1")
  if(i GREATER psd_patches_applied)
    execute_process(COMMAND ${GIT_EXECUTABLE} apply ${patch}
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI
      RESULT_VARIABLE patch_result)
    if(NOT patch_result EQUAL 0)
      message(FATAL_ERROR "Couldn't apply ${patch} to deps/PhotoshopAPI (patches 1-${psd_patches_applied} look applied)")
    endif()
    message(STATUS "Applied ${patch}")
  endif()
endforeach()

# Sanitizers: set before PhotoshopAPI is added, so its parser is instrumented as well as our code.
# (vcpkg's prebuilt dependencies, such as OpenImageIO and libpng, are not.)
option(PSD_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
if(PSD_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

# GCC 12 (Debian bookworm, the Linux build image) has no <format>, which compressed-image uses;
# cmake/compat/format forwards std::format to fmt. Newer compilers use their own. It is also
# included into every C++ file, because several compressed-image headers call std::format without
# including <format> (newer standard libraries bring it in through <chrono> and others).
include(CheckIncludeFileCXX)
check_include_file_cxx(format PSD_HAVE_STD_FORMAT)
if(NOT PSD_HAVE_STD_FORMAT)
  include_directories(BEFORE SYSTEM ${CMAKE_CURRENT_SOURCE_DIR}/cmake/compat)
  string(APPEND CMAKE_CXX_FLAGS " -include ${CMAKE_CURRENT_SOURCE_DIR}/cmake/compat/format")
endif()

add_subdirectory(deps/PhotoshopAPI EXCLUDE_FROM_ALL)
# Its headers count as system headers for our targets, so our warning flags don't flag its code.
set_target_properties(PhotoshopAPI PROPERTIES SYSTEM TRUE)
# Its release number, for version(): set in its CMakeLists.txt (it has no version header).
get_directory_property(PSD_PHOTOSHOPAPI_VERSION DIRECTORY deps/PhotoshopAPI DEFINITION PhotoshopAPI_VERSION)
if(NOT PSD_PHOTOSHOPAPI_VERSION)
  message(FATAL_ERROR "Couldn't read PhotoshopAPI_VERSION from deps/PhotoshopAPI/CMakeLists.txt")
endif()

# Rendering core: plain C++, no Node. psd_document.cc is the only file that includes PhotoshopAPI.
add_library(psd_core STATIC
  src/psd_document.cc src/fit.cc src/composite.cc src/blend.cc src/image_io.cc src/pipeline.cc
  src/warp.cc src/errors.cc src/raw_psd.cc src/edit.cc)
target_include_directories(psd_core PUBLIC src)
target_link_libraries(psd_core PUBLIC PhotoshopAPI)
target_compile_definitions(psd_core PRIVATE PSD_PHOTOSHOPAPI_VERSION="${PSD_PHOTOSHOPAPI_VERSION}")
set(PSD_WARNINGS -Wall -Wextra)
target_compile_options(psd_core PRIVATE ${PSD_WARNINGS})

# Node addon. Only configured by cmake-js (`npm run build:native`), which passes the Node-API
# headers in CMAKE_JS_INC; a plain CMake build (build-spike/) makes the core, CLI and tests only.
if(CMAKE_JS_INC)
  execute_process(COMMAND node -p "require('node-addon-api').include"
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE NAPI_INC OUTPUT_STRIP_TRAILING_WHITESPACE)
  string(REPLACE "\"" "" NAPI_INC ${NAPI_INC})
  # version().addon comes from package.json, so there's one place to bump it.
  file(READ ${CMAKE_CURRENT_SOURCE_DIR}/package.json PSD_PACKAGE_JSON)
  string(JSON PSD_NATIVE_VERSION GET ${PSD_PACKAGE_JSON} version)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/package.json)

  add_library(psd_native SHARED src/addon.cc src/convert.cc src/inspect_worker.cc src/render_worker.cc src/document_object.cc ${CMAKE_JS_SRC})
  set_target_properties(psd_native PROPERTIES PREFIX "" SUFFIX ".node")
  target_include_directories(psd_native SYSTEM PRIVATE ${CMAKE_JS_INC} ${NAPI_INC})
  target_link_libraries(psd_native PRIVATE psd_core ${CMAKE_JS_LIB})
  # _ALL: node-addon-api turns any C++ exception a callback throws into a JS error, not only
  # Napi::Error, so none can escape into Node. SWALLOW_UNTHROWABLE: when the environment is shutting
  # down (a worker thread terminated mid-render) and the error can't be thrown into JS, drop it
  # instead of aborting the process (see also promise_worker.h).
  target_compile_definitions(psd_native PRIVATE NAPI_VERSION=9 NODE_ADDON_API_CPP_EXCEPTIONS
    NODE_ADDON_API_CPP_EXCEPTIONS_ALL NODE_API_SWALLOW_UNTHROWABLE_EXCEPTIONS
    PSD_NATIVE_VERSION="${PSD_NATIVE_VERSION}")
  target_compile_options(psd_native PRIVATE ${PSD_WARNINGS})
  # Export only the Node-API entry points; keep the static dependencies' symbols (libpng, zlib,
  # TIFF, OpenImageIO, ...) local, so they can't clash with other native modules such as sharp.
  if(APPLE)
    target_link_options(psd_native PRIVATE -undefined dynamic_lookup
      -Wl,-exported_symbol,_napi_register_module_v1 -Wl,-exported_symbol,_node_api_module_get_api_version_v1)
  else()
    target_link_options(psd_native PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/psd_native.map)
    set_property(TARGET psd_native APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/psd_native.map)
  endif()
endif()

# Spike / debug CLI, no Node
add_executable(psd_cli tools/spike/main.cc)
target_link_libraries(psd_cli PRIVATE psd_core)
target_compile_options(psd_cli PRIVATE ${PSD_WARNINGS})

# C++ core tests (doctest, bundled with PhotoshopAPI)
add_executable(psd_core_tests test/core/core_tests.cc)
target_link_libraries(psd_core_tests PRIVATE psd_core doctest)
target_compile_options(psd_core_tests PRIVATE ${PSD_WARNINGS})
