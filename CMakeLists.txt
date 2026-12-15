cmake_minimum_required(VERSION 3.20)

# PhotoshopAPI's dependencies (OpenImageIO, Eigen, fmt, libdeflate, stduuid) come from the vcpkg
# checkout bundled in its submodule, driven by this repo's vcpkg.json (a superset of the
# submodule's manifest). The toolchain must be set before project(). See docs/photoshopapi-notes.md.
option(PSD_USE_VCPKG "Resolve PhotoshopAPI's dependencies with its bundled vcpkg" ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.5" CACHE STRING "Minimum macOS version")
if(PSD_USE_VCPKG AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI/thirdparty/vcpkg/scripts/buildsystems/vcpkg.cmake"
      CACHE FILEPATH "vcpkg toolchain")
  # Release-only static triplets (cmake/triplets): halves the dependency build time.
  set(VCPKG_OVERLAY_TRIPLETS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/triplets" CACHE STRING "")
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

# Local patches to the submodule (see patches/README.md). Applied once, idempotently.
find_package(Git REQUIRED)
file(GLOB PSD_PSAPI_PATCHES ${CMAKE_CURRENT_SOURCE_DIR}/patches/photoshopapi-*.patch)
foreach(patch IN LISTS PSD_PSAPI_PATCHES)
  execute_process(COMMAND ${GIT_EXECUTABLE} apply --reverse --check ${patch}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI
    RESULT_VARIABLE already_applied OUTPUT_QUIET ERROR_QUIET)
  if(NOT already_applied EQUAL 0)
    execute_process(COMMAND ${GIT_EXECUTABLE} apply ${patch}
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/PhotoshopAPI
      RESULT_VARIABLE patch_result)
    if(NOT patch_result EQUAL 0)
      message(FATAL_ERROR "Couldn't apply ${patch} to deps/PhotoshopAPI")
    endif()
    message(STATUS "Applied ${patch}")
  endif()
endforeach()

add_subdirectory(deps/PhotoshopAPI EXCLUDE_FROM_ALL)
# Its headers count as system headers for our targets, so our warning flags don't flag its code.
set_target_properties(PhotoshopAPI PROPERTIES SYSTEM TRUE)

# Sanitizers must be set before any of our targets are created
option(PSD_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
if(PSD_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Rendering core: plain C++, no Node. psd_document.cc is the only file that includes PhotoshopAPI.
add_library(psd_core STATIC
  src/psd_document.cc src/fit.cc src/composite.cc src/blend.cc src/image_io.cc src/pipeline.cc
  src/warp.cc)
target_include_directories(psd_core PUBLIC src)
target_link_libraries(psd_core PUBLIC PhotoshopAPI)
set(PSD_WARNINGS -Wall -Wextra)
target_compile_options(psd_core PRIVATE ${PSD_WARNINGS})

# Spike / debug CLI, no Node
add_executable(psd_cli tools/spike/main.cc)
target_link_libraries(psd_cli PRIVATE psd_core)
target_compile_options(psd_cli PRIVATE ${PSD_WARNINGS})

# C++ core tests (doctest, bundled with PhotoshopAPI)
add_executable(psd_core_tests test/core/core_tests.cc)
target_link_libraries(psd_core_tests PRIVATE psd_core doctest)
target_compile_options(psd_core_tests PRIVATE ${PSD_WARNINGS})
