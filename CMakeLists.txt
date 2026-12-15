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
add_subdirectory(deps/PhotoshopAPI EXCLUDE_FROM_ALL)

# Spike / debug CLI, no Node
add_executable(psd_cli tools/spike/main.cc)
target_link_libraries(psd_cli PRIVATE PhotoshopAPI)
