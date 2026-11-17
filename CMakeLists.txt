cmake_minimum_required(VERSION 3.20)
project(ardour-stems VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
pkg_check_modules(SAMPLERATE REQUIRED IMPORTED_TARGET samplerate)
find_package(Eigen3 3.4 REQUIRED NO_MODULE)
find_package(Threads REQUIRED)

# ONNX Runtime: Microsoft's prebuilt CPU release, unless ONNXRUNTIME_ROOT points
# at another install (it must contain include/ and lib/).
set(ONNXRUNTIME_ROOT "" CACHE PATH "Existing ONNX Runtime install to use instead of downloading")
if(NOT ONNXRUNTIME_ROOT)
  include(FetchContent)
  FetchContent_Declare(onnxruntime
    URL https://github.com/microsoft/onnxruntime/releases/download/v1.30.0/onnxruntime-linux-x64-1.30.0.tgz
    URL_HASH SHA256=a5ed5a3cac51fbb2e90da632ae43d19212faaa20e76484e62bcb7c23ddb3b3fd
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(onnxruntime)
  set(ONNXRUNTIME_ROOT ${onnxruntime_SOURCE_DIR})
endif()

# demucs.onnx includes <onnxruntime/core/session/...>, the ONNX Runtime source-tree
# layout. Release packages ship those headers flat in include/, so map one onto the other.
set(ORT_SHIM ${CMAKE_BINARY_DIR}/ort-shim)
file(MAKE_DIRECTORY ${ORT_SHIM}/onnxruntime/core)
file(CREATE_LINK ${ONNXRUNTIME_ROOT}/include ${ORT_SHIM}/onnxruntime/core/session SYMBOLIC)

add_library(onnxruntime SHARED IMPORTED)
set_target_properties(onnxruntime PROPERTIES
  IMPORTED_LOCATION ${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so
  INTERFACE_INCLUDE_DIRECTORIES "${ONNXRUNTIME_ROOT}/include;${ORT_SHIM}")

# demucs.onnx inference library (upstream sources, unmodified).
set(DEMUCS_ONNX ${CMAKE_SOURCE_DIR}/third_party/demucs.onnx)
file(GLOB DEMUCS_ONNX_SOURCES ${DEMUCS_ONNX}/src/*.cpp)
add_library(demucsonnx STATIC ${DEMUCS_ONNX_SOURCES})
target_include_directories(demucsonnx PUBLIC ${DEMUCS_ONNX}/src)
target_link_libraries(demucsonnx PUBLIC onnxruntime Eigen3::Eigen)
target_compile_options(demucsonnx PRIVATE -w)   # upstream code; its warnings are not ours to fix here

add_executable(ardour-stems src/main.cpp)
target_link_libraries(ardour-stems PRIVATE demucsonnx PkgConfig::SNDFILE PkgConfig::SAMPLERATE Threads::Threads)
target_compile_options(ardour-stems PRIVATE -Wall -Wextra)
# Find libonnxruntime next to the binary (installed layout) or in the build tree.
set_target_properties(ardour-stems PROPERTIES
  BUILD_RPATH "${ONNXRUNTIME_ROOT}/lib"
  INSTALL_RPATH "$ORIGIN/../lib/ardour-stems")  # fixed dir: Debian's LIBDIR is lib/<triplet>

include(GNUInstallDirs)
install(TARGETS ardour-stems RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so.1 ${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so.1.30.0
  DESTINATION lib/ardour-stems)
install(FILES lua/ardour_stems.lua DESTINATION ${CMAKE_INSTALL_DATADIR}/ardour-stems)
# Models made by scripts/make-model.sh, copied (not linked) so the install
# survives the build tree being moved or cleaned. Run that script first.
install(FILES ${CMAKE_BINARY_DIR}/models/htdemucs.ort ${CMAKE_BINARY_DIR}/models/htdemucs_6s.ort
  DESTINATION ${CMAKE_INSTALL_DATADIR}/ardour-stems OPTIONAL)
