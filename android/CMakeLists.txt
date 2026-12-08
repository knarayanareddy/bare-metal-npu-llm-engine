# s23 spike build (Android NDK or host).
#
#   cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28     # device build (build_spike.sh)
#   cmake -B build-host -S . && cmake --build build-host             # host LOCAL_REFERENCE build
#
# Targets:
#   s23_spike   CLI spike (android/app/src/main/cpp/s23_spike.cpp) -- the deployable probe
#   s23_jni     JNI bridge shared library (future app integration)
#
# IDL contract (see ../hexagon/skel/s23.idl): the qaic-generated s23.h / s23_stub.c /
# s23_skel.c are the ABI. Generated files live ONLY in the build tree -- never in git.
#
#   Android targets compile and link the GENERATED CPU stub (s23_stub.c) + libcdsprpc.so.
#     They NEVER compile the DSP implementation (s23_impl.c) or the generated skel.
#   Host targets compile s23_impl.c in-process (LOCAL_REFERENCE backend) for CI tests.
#
# Device builds remain UNVERIFIED until run on hardware (../DEVICE_READINESS.md).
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
  # S23_FASTRPC_MODE: "generated-idl" (the device default -- needs the licensed Hexagon
  # SDK for libcdsprpc.so + qaic) or "local-reference" (AArch64 in-process dispatch, NO
  # FastRPC -- lets ordinary CI prove "Android built" without pretending device readiness).
  set(S23_FASTRPC_MODE "$ENV{S23_FASTRPC_MODE}")
  if(NOT S23_FASTRPC_MODE)
    set(S23_FASTRPC_MODE "generated-idl")
  endif()
  if(S23_FASTRPC_MODE STREQUAL "generated-idl")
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

  # ---- IDL generation (the single source of truth: ../hexagon/skel/s23.idl) ----
  # QAIC_EXECUTABLE: path to the qaic compiler (Hexagon SDK's qaic, or one built from
  # https://github.com/qualcomm/QAIC). The custom command below fails the configure when
  # it is missing -- a device build without the generated stub is not evidence of anything.
  set(QAIC_EXECUTABLE "$ENV{QAIC_EXECUTABLE}" CACHE FILEPATH "qaic (IDL compiler)")
  if(NOT QAIC_EXECUTABLE)
    message(FATAL_ERROR "QAIC_EXECUTABLE is not set. Point it at the qaic binary "
                        "(Hexagon SDK tools/qaic, or built from github.com/qualcomm/QAIC). "
                        "The device build compiles the GENERATED s23_stub.c; it will not "
                        "fall back to a hand-written ABI.")
  endif()
  set(S23_IDL ${REPO_ROOT}/hexagon/skel/s23.idl)
  set(S23_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
  set(S23_GEN_STUB ${S23_GEN}/s23_stub.c)
  # IDL include dir: AEEStdDef.idl + remote.idl (SDK layouts vary; search the known spots)
  set(S23_IDL_INC "")
  foreach(d ${HEXAGON_SDK_ROOT}/incs ${HEXAGON_SDK_ROOT}/ipc/fastrpc/incs ${HEXAGON_SDK_ROOT}/ipc/fastrpc/idl)
    if(EXISTS ${d}/AEEStdDef.idl AND EXISTS ${d}/remote.idl)
      set(S23_IDL_INC ${d})
      break()
    endif()
  endforeach()
  if(NOT S23_IDL_INC)
    message(FATAL_ERROR "AEEStdDef.idl / remote.idl not found under ${HEXAGON_SDK_ROOT} "
                        "(checked incs/, ipc/fastrpc/incs/, ipc/fastrpc/idl/)")
  endif()
  add_custom_command(
      OUTPUT ${S23_GEN}/s23.h ${S23_GEN}/s23_stub.c ${S23_GEN}/s23_skel.c
      COMMAND ${CMAKE_COMMAND} -E make_directory ${S23_GEN}
      COMMAND ${QAIC_EXECUTABLE} -mdll -o ${S23_GEN} -I ${S23_IDL_INC} ${S23_IDL}
      DEPENDS ${S23_IDL} ${S23_IDL_INC}/AEEStdDef.idl ${S23_IDL_INC}/remote.idl
              ${QAIC_EXECUTABLE}
      COMMENT "qaic: generating s23.h / s23_stub.c / s23_skel.c from s23.idl"
      VERBATIM)
  add_custom_target(s23_idl_gen DEPENDS ${S23_GEN}/s23.h ${S23_GEN}/s23_stub.c ${S23_GEN}/s23_skel.c)
  list(APPEND S23_COMMON_INCS ${S23_GEN})
  list(APPEND S23_COMMON_DEFS S23_USE_GENERATED_HEADER)
  set(S23_RPC_SOURCES ${S23_GEN_STUB})
  else()
    message(STATUS "S23_FASTRPC_MODE=${S23_FASTRPC_MODE}: AArch64 local-reference build "
                   "(no FastRPC) -- NOT device evidence")
    list(APPEND S23_COMMON_DEFS S23_HOST_TEST)
    set(S23_RPC_SOURCES ${REPO_ROOT}/hexagon/skel/s23_impl.c
                        ${REPO_ROOT}/hexagon/kernels/s23_kernel_select.c)
    add_custom_target(s23_idl_gen)
  endif()
else()
  list(APPEND S23_COMMON_DEFS S23_HOST_TEST)
  set(S23_RPC_SOURCES ${REPO_ROOT}/hexagon/skel/s23_impl.c
                      ${REPO_ROOT}/hexagon/kernels/s23_kernel_select.c)
  add_custom_target(s23_idl_gen)   # host LOCAL_REFERENCE build: nothing to generate
endif()

# --- s23_spike: CLI probe ------------------------------------------------------
add_executable(s23_spike
    app/src/main/cpp/s23_spike.cpp
    app/src/main/cpp/rpcmem_buffer.c
    ${S23_RPC_SOURCES})
add_dependencies(s23_spike s23_idl_gen)
target_include_directories(s23_spike PRIVATE ${S23_COMMON_INCS})
target_compile_definitions(s23_spike PRIVATE ${S23_COMMON_DEFS})
target_link_libraries(s23_spike PRIVATE m)
if(ANDROID AND S23_FASTRPC_MODE STREQUAL "generated-idl")
  target_link_libraries(s23_spike PRIVATE ${CDSPRPC_LIB})   # the FastRPC runtime (SDK)
endif()

# --- s23_jni: Android bridge ---------------------------------------------------
add_library(s23_jni SHARED
    app/src/main/cpp/s23_jni.cpp
    app/src/main/cpp/rpcmem_buffer.c
    ${S23_RPC_SOURCES})
add_dependencies(s23_jni s23_idl_gen)
target_include_directories(s23_jni PRIVATE ${S23_COMMON_INCS})
target_compile_definitions(s23_jni PRIVATE ${S23_COMMON_DEFS})
target_link_libraries(s23_jni PRIVATE m log)
if(ANDROID AND S23_FASTRPC_MODE STREQUAL "generated-idl")
  target_link_libraries(s23_jni PRIVATE ${CDSPRPC_LIB})   # the FastRPC runtime (SDK)
endif()
