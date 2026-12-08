# s23 spike build (Android NDK or host).
#
#   cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28     # device build (build_spike.sh)
#   cmake -B build-host -S . && cmake --build build-host             # host local-dispatch build
#
# Targets:
#   s23_spike   CLI spike (android/app/src/main/cpp/s23_spike.cpp) -- the deployable probe
#   s23_jni     JNI bridge shared library (future app integration)
#
# Android builds link libcdsprpc.so from the Hexagon SDK ($HEXAGON_SDK_ROOT) and define
# S23_HAVE_FASTRPC/S23_HAVE_RPCMEM; host builds compile the skel dispatch in-process and
# are the CI-verifiable path. Device builds remain UNVERIFIED until run on hardware.
cmake_minimum_required(VERSION 3.22)
project(s23_spike C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(S23_COMMON_DEFS "")
set(S23_COMMON_INCS
    ${REPO_ROOT}/hexagon/skel
    ${REPO_ROOT}/hexagon/kernels
    ${CMAKE_CURRENT_SOURCE_DIR}/app/src/main/cpp)

if(ANDROID)
  if(NOT DEFINED ENV{HEXAGON_SDK_ROOT})
    message(FATAL_ERROR "HEXAGON_SDK_ROOT is not set. The device build needs the Hexagon SDK "
                        "(libcdsprpc.so + headers). See ../DEVICE_READINESS.md.")
  endif()
  set(HEXAGON_SDK_ROOT "$ENV{HEXAGON_SDK_ROOT}")
  find_library(CDSPRPC_LIB cdsprpc
      PATHS ${HEXAGON_SDK_ROOT}/runtime/aarch64_ANDROID_pic/adb
            ${HEXAGON_SDK_ROOT}/libs/aarch64_ANDROID
      NO_DEFAULT_PATH)
  if(NOT CDSPRPC_LIB)
    message(FATAL_ERROR "libcdsprpc.so not found under ${HEXAGON_SDK_ROOT}/runtime or /libs "
                        "(checked aarch64_ANDROID_pic/adb and libs/aarch64_ANDROID)")
  endif()
  list(APPEND S23_COMMON_DEFS S23_HAVE_FASTRPC S23_HAVE_RPCMEM)
  list(APPEND S23_COMMON_INCS ${HEXAGON_SDK_ROOT}/incs)
else()
  list(APPEND S23_COMMON_DEFS S23_HOST_TEST)
endif()

# --- s23_spike: CLI probe ------------------------------------------------------
add_executable(s23_spike
    app/src/main/cpp/s23_spike.cpp
    ${REPO_ROOT}/hexagon/skel/s23_skel.c)
target_include_directories(s23_spike PRIVATE ${S23_COMMON_INCS})
target_compile_definitions(s23_spike PRIVATE ${S23_COMMON_DEFS})
target_link_libraries(s23_spike PRIVATE m)
if(ANDROID)
  target_link_libraries(s23_spike PRIVATE ${CDSPRPC_LIB})
endif()

# --- s23_jni: Android bridge ---------------------------------------------------
add_library(s23_jni SHARED
    app/src/main/cpp/s23_jni.cpp
    ${REPO_ROOT}/hexagon/skel/s23_skel.c)
target_include_directories(s23_jni PRIVATE ${S23_COMMON_INCS})
target_compile_definitions(s23_jni PRIVATE ${S23_COMMON_DEFS})
target_link_libraries(s23_jni PRIVATE m log)
if(ANDROID)
  target_link_libraries(s23_jni PRIVATE ${CDSPRPC_LIB})
endif()
