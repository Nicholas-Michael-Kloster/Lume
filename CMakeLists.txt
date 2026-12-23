cmake_minimum_required(VERSION 3.20)
project(Lume VERSION 2.0.0 DESCRIPTION "Lume 2.0 C++20 & CUDA Neural Voice Reader and 5-Band Equalizer Studio" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(LUME_ENABLE_CUDA "Enable NVIDIA CUDA GPU DSP kernels when nvcc is available" ON)
option(LUME_BUILD_GUI "Build Lume X11 + Cairo/Pango desktop studio GUI" ON)
option(LUME_BUILD_TESTS "Build Lume C++20 & CUDA kernel unit test suite" ON)

include(CheckLanguage)
include(CheckCXXCompilerFlag)

set(LUME_CUDA_ENABLED FALSE)
if(LUME_ENABLE_CUDA)
  check_language(CUDA)
  if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    set(CMAKE_CUDA_STANDARD 20)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
      set(CMAKE_CUDA_ARCHITECTURES "75;80;86;89;90")
    endif()
    find_package(CUDAToolkit QUIET)
    set(LUME_CUDA_ENABLED TRUE)
    message(STATUS "Lume CUDA GPU acceleration: ENABLED (${CMAKE_CUDA_COMPILER})")
  else()
    message(STATUS "Lume CUDA compiler (nvcc) not detected on host; building C++20 AVX2/SIMD fallback with unified __host__/__device__ kernel parity")
  endif()
endif()

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(PkgConfig REQUIRED)

pkg_check_modules(PORTAUDIO REQUIRED IMPORTED_TARGET portaudio-2.0)
pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
pkg_check_modules(LIBXML2 REQUIRED IMPORTED_TARGET libxml-2.0)

set(LUME_SIMD_FLAGS "")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  check_cxx_compiler_flag("-mavx2" COMPILER_SUPPORTS_AVX2)
  check_cxx_compiler_flag("-mfma" COMPILER_SUPPORTS_FMA)
  if(COMPILER_SUPPORTS_AVX2)
    list(APPEND LUME_SIMD_FLAGS "-mavx2")
  endif()
  if(COMPILER_SUPPORTS_FMA)
    list(APPEND LUME_SIMD_FLAGS "-mfma")
  endif()
endif()

set(LUME_CORE_SOURCES
  src/json.cpp
  src/profiles.cpp
  src/dsp.cpp
  src/cuda_dispatch.cpp
  src/tts.cpp
  src/audio_engine.cpp
  src/book_loader.cpp
  src/header.cpp
)

if(LUME_CUDA_ENABLED)
  list(APPEND LUME_CORE_SOURCES src/cuda/lume_dsp_cuda.cu)
endif()

add_library(lume_core STATIC ${LUME_CORE_SOURCES})
target_include_directories(lume_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/src/cuda
)
target_compile_options(lume_core PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic ${LUME_SIMD_FLAGS}>
  $<$<COMPILE_LANGUAGE:CUDA>:-O3 --use_fast_math>
)
target_compile_definitions(lume_core PUBLIC
  LUME_VERSION_STRING="${PROJECT_VERSION}"
  LUME_DEFAULT_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  $<$<BOOL:${LUME_CUDA_ENABLED}>:LUME_HAS_CUDA=1>
)
target_link_libraries(lume_core PUBLIC
  Threads::Threads
  OpenSSL::SSL
  OpenSSL::Crypto
  ZLIB::ZLIB
  PkgConfig::PORTAUDIO
  PkgConfig::LIBZIP
  PkgConfig::LIBXML2
  ${CMAKE_DL_LIBS}
)
if(LUME_CUDA_ENABLED AND TARGET CUDA::cudart)
  target_link_libraries(lume_core PUBLIC CUDA::cudart)
endif()

add_executable(lume src/main_cli.cpp)
target_compile_options(lume PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(lume PRIVATE lume_core)

add_executable(lume-header src/main_header.cpp)
target_compile_options(lume-header PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(lume-header PRIVATE lume_core)

if(LUME_BUILD_GUI)
  if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    add_executable(lume-gui src/main_gui.cpp)
    target_compile_options(lume-gui PRIVATE -Wall -Wextra -Wpedantic)
    target_include_directories(lume-gui PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(lume-gui PRIVATE lume_core ${X11_LIBRARIES} ${CMAKE_DL_LIBS})
  endif()
endif()

if(LUME_BUILD_TESTS)
  enable_testing()
  add_executable(lume-tests tests/test_lume_cpp.cpp)
  target_compile_options(lume-tests PRIVATE -Wall -Wextra -Wpedantic ${LUME_SIMD_FLAGS})
  target_link_libraries(lume-tests PRIVATE lume_core)
  add_test(NAME LumeCppAndCudaKernelSuite COMMAND lume-tests)
endif()

install(TARGETS lume lume-header RUNTIME DESTINATION bin)
if(TARGET lume-gui)
  install(TARGETS lume-gui RUNTIME DESTINATION bin)
endif()
install(FILES voice_profiles.json python/lume_local_tts.py README.md LICENSE DESTINATION share/lume)
install(DIRECTORY assets DESTINATION share/lume)
