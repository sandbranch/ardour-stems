cmake_minimum_required(VERSION 3.20)
project(ardour-stems VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
if(WIN32)
  # From vcpkg (see .github/workflows/build.yml), which ships Eigen 5, so take
  # Eigen 3.4.0 itself: it is headers only.
  find_package(SndFile CONFIG REQUIRED)
  find_package(SampleRate CONFIG REQUIRED)
  set(SNDFILE_TARGET SndFile::sndfile)
  set(SAMPLERATE_TARGET SampleRate::samplerate)
  FetchContent_Declare(eigen
    URL https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz
    URL_HASH SHA256=8586084f71f9bde545ee7fa6d00288b264a2b7ac3607b974e54d13e7162c1c72
    SOURCE_SUBDIR do-not-build   # download only
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(eigen)
  add_library(eigen_headers INTERFACE)
  target_include_directories(eigen_headers INTERFACE ${eigen_SOURCE_DIR})
  add_library(Eigen3::Eigen ALIAS eigen_headers)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
  pkg_check_modules(SAMPLERATE REQUIRED IMPORTED_TARGET samplerate)
  set(SNDFILE_TARGET PkgConfig::SNDFILE)
  set(SAMPLERATE_TARGET PkgConfig::SAMPLERATE)
  find_package(Eigen3 3.4 REQUIRED NO_MODULE)
endif()
find_package(Threads REQUIRED)

# ONNX Runtime, one of three ways:
#  - default: Microsoft's prebuilt CPU release, downloaded and installed privately
#    next to the program (x86_64 and aarch64 Linux, arm64 macOS, x64 Windows);
#  - ONNXRUNTIME_ROOT: another install of that layout (include/ and lib/);
#  - USE_SYSTEM_ONNXRUNTIME: the distribution's package (Debian/Ubuntu:
#    libonnxruntime-dev), found through its CMake config.
option(USE_SYSTEM_ONNXRUNTIME "Use the system ONNX Runtime package" OFF)
set(ONNXRUNTIME_ROOT "" CACHE PATH "Existing ONNX Runtime install to use instead of downloading")

if(USE_SYSTEM_ONNXRUNTIME)
  find_package(onnxruntime REQUIRED)
  get_target_property(ORT_INCLUDE onnxruntime::onnxruntime INTERFACE_INCLUDE_DIRECTORIES)
  find_path(ORT_HEADER_DIR onnxruntime_cxx_api.h PATHS ${ORT_INCLUDE} PATH_SUFFIXES onnxruntime REQUIRED NO_DEFAULT_PATH)
  set(ORT_TARGET onnxruntime::onnxruntime)
else()
  if(NOT ONNXRUNTIME_ROOT)
    set(ORT_EXT tgz)
    if(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
      set(ORT_ARCH win-x64)
      set(ORT_EXT zip)
      set(ORT_SHA256 c6ba983baf5681af108599675d2a89c2d145512d02de28aed0bff177cd0ba949)
    elseif(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
      set(ORT_ARCH osx-arm64)
      set(ORT_SHA256 6ebb5062a934537c352937821f9fe9718e7de1a2db1122a93dd363ffd53a7012)
    elseif(APPLE)
      message(FATAL_ERROR "Microsoft publishes ONNX Runtime 1.30 for arm64 Macs only; "
                          "set ONNXRUNTIME_ROOT to another install")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
      set(ORT_ARCH linux-x64)
      set(ORT_SHA256 a5ed5a3cac51fbb2e90da632ae43d19212faaa20e76484e62bcb7c23ddb3b3fd)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
      set(ORT_ARCH linux-aarch64)
      set(ORT_SHA256 e16a27a8ed330bbc698df7330b0cf56e722f354e3bcc92118682c74ef3c3e3da)
    else()
      message(FATAL_ERROR "No ONNX Runtime download for ${CMAKE_SYSTEM_PROCESSOR}; "
                          "set ONNXRUNTIME_ROOT or USE_SYSTEM_ONNXRUNTIME")
    endif()
    FetchContent_Declare(onnxruntime
      URL https://github.com/microsoft/onnxruntime/releases/download/v1.30.0/onnxruntime-${ORT_ARCH}-1.30.0.${ORT_EXT}
      URL_HASH SHA256=${ORT_SHA256}
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(onnxruntime)
    set(ONNXRUNTIME_ROOT ${onnxruntime_SOURCE_DIR})
  endif()
  set(ORT_HEADER_DIR ${ONNXRUNTIME_ROOT}/include)
  add_library(onnxruntime SHARED IMPORTED)
  if(WIN32)
    set_target_properties(onnxruntime PROPERTIES
      IMPORTED_LOCATION ${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll
      IMPORTED_IMPLIB ${ONNXRUNTIME_ROOT}/lib/onnxruntime.lib
      INTERFACE_INCLUDE_DIRECTORIES ${ORT_HEADER_DIR})
  else()
    set_target_properties(onnxruntime PROPERTIES
      IMPORTED_LOCATION ${ONNXRUNTIME_ROOT}/lib/libonnxruntime${CMAKE_SHARED_LIBRARY_SUFFIX}
      INTERFACE_INCLUDE_DIRECTORIES ${ORT_HEADER_DIR})
  endif()
  set(ORT_TARGET onnxruntime)
endif()

# demucs.onnx includes <onnxruntime/core/session/...>, the ONNX Runtime source-tree
# layout. Installed packages ship those headers flat, so map one onto the other.
set(ORT_SHIM ${CMAKE_BINARY_DIR}/ort-shim)
file(MAKE_DIRECTORY ${ORT_SHIM}/onnxruntime/core)
if(WIN32)
  # Symbolic links need extra rights on Windows; copy the headers instead.
  file(COPY ${ORT_HEADER_DIR}/ DESTINATION ${ORT_SHIM}/onnxruntime/core/session)
else()
  file(REMOVE ${ORT_SHIM}/onnxruntime/core/session)
  file(CREATE_LINK ${ORT_HEADER_DIR} ${ORT_SHIM}/onnxruntime/core/session SYMBOLIC)
endif()

# demucs.onnx inference library (upstream sources, unmodified).
set(DEMUCS_ONNX ${CMAKE_SOURCE_DIR}/third_party/demucs.onnx)
file(GLOB DEMUCS_ONNX_SOURCES ${DEMUCS_ONNX}/src/*.cpp)
add_library(demucsonnx STATIC ${DEMUCS_ONNX_SOURCES})
target_include_directories(demucsonnx PUBLIC ${DEMUCS_ONNX}/src)
target_include_directories(demucsonnx PUBLIC ${ORT_SHIM})
target_link_libraries(demucsonnx PUBLIC ${ORT_TARGET} Eigen3::Eigen)
if(MSVC)
  target_compile_options(demucsonnx PRIVATE /w /utf-8)   # upstream code; its warnings are not ours to fix here
  target_compile_definitions(demucsonnx PUBLIC _USE_MATH_DEFINES NOMINMAX)
else()
  target_compile_options(demucsonnx PRIVATE -w)
endif()

set(STEMS_SOURCES src/main.cpp src/status.cpp src/fetch.cpp src/sha256.cpp)
if(WIN32)
  list(APPEND STEMS_SOURCES src/windows.manifest)   # UTF-8 code page
endif()
add_executable(ardour-stems ${STEMS_SOURCES})
set(STEMS_TARGETS ardour-stems)
if(WIN32)
  # Ardour starts programs with a console window on Windows; this build has
  # none and is the one the Ardour script uses. ardour-stems.exe stays the
  # command-line program.
  add_executable(ardour-stemsw WIN32 ${STEMS_SOURCES})
  target_compile_definitions(ardour-stemsw PRIVATE ARDOUR_STEMS_WINDOWLESS)
  target_link_options(ardour-stemsw PRIVATE /ENTRY:mainCRTStartup)
  list(APPEND STEMS_TARGETS ardour-stemsw)
endif()
foreach(t ${STEMS_TARGETS})
  target_link_libraries(${t} PRIVATE demucsonnx ${SNDFILE_TARGET} ${SAMPLERATE_TARGET} Threads::Threads)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W3 /utf-8)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra)
  endif()
endforeach()
if(NOT USE_SYSTEM_ONNXRUNTIME AND NOT WIN32)
  # Find the private libonnxruntime next to the binary (installed layout) or in the build tree.
  if(APPLE)
    set(ORIGIN_DIR "@loader_path")
  else()
    set(ORIGIN_DIR "$ORIGIN")
  endif()
  set_target_properties(ardour-stems PROPERTIES
    BUILD_RPATH "${ONNXRUNTIME_ROOT}/lib"
    INSTALL_RPATH "${ORIGIN_DIR}/../lib/ardour-stems")  # fixed dir: Debian's LIBDIR is lib/<triplet>
endif()

include(GNUInstallDirs)
install(TARGETS ${STEMS_TARGETS} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(WIN32 AND NOT USE_SYSTEM_ONNXRUNTIME)
  # Windows finds DLLs next to the program.
  file(GLOB ORT_DLLS ${ONNXRUNTIME_ROOT}/lib/*.dll)
  install(FILES ${ORT_DLLS} DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${ONNXRUNTIME_ROOT}/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR}/onnxruntime OPTIONAL)
  install(FILES ${ONNXRUNTIME_ROOT}/ThirdPartyNotices.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/onnxruntime OPTIONAL)
elseif(NOT USE_SYSTEM_ONNXRUNTIME)
  if(APPLE)
    file(GLOB ORT_LIBS ${ONNXRUNTIME_ROOT}/lib/libonnxruntime.*.dylib)
  else()
    file(GLOB ORT_LIBS ${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so.*)
  endif()
  install(FILES ${ORT_LIBS} DESTINATION lib/ardour-stems)
  # Its MIT licence and the Apache-2.0 parts inside it require these notices
  # to travel with every copy of the library.
  install(FILES ${ONNXRUNTIME_ROOT}/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR}/onnxruntime OPTIONAL)
  install(FILES ${ONNXRUNTIME_ROOT}/ThirdPartyNotices.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/onnxruntime OPTIONAL)
endif()
install(FILES LICENSE NOTICE.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES third_party/demucs.onnx/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR}/demucs.onnx)
install(FILES lua/ardour_stems.lua DESTINATION ${CMAKE_INSTALL_DATADIR}/ardour-stems)
# The models without weights (scripts/make-weightless-model.py); the action
# downloads the weights from the Demucs author on first use.
install(FILES models/htdemucs.onnx models/htdemucs.weights models/htdemucs_6s.onnx models/htdemucs_6s.weights DESTINATION ${CMAKE_INSTALL_DATADIR}/ardour-stems)
# Complete models made locally by scripts/make-model.sh are installed only on
# request: the action prefers them, so installing one by accident would hide
# the normal download path. Copied (not linked) so the install survives the
# build tree being moved or cleaned.
option(INSTALL_LOCAL_MODELS "Also install the complete .ort models from scripts/make-model.sh" OFF)
if(INSTALL_LOCAL_MODELS)
  install(FILES ${CMAKE_BINARY_DIR}/models/htdemucs.ort ${CMAKE_BINARY_DIR}/models/htdemucs_6s.ort
    DESTINATION ${CMAKE_INSTALL_DATADIR}/ardour-stems OPTIONAL)
endif()
