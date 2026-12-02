# CMake toolchain file for cross-compiling Android 14 (API 30 ABI) ARM32 (armeabi-v7a)
# guest GPU libraries on HarmonyOS PC using OHOS Clang + Android NDK r25c headers +
# OHOS ARMv7 softfp compiler-rt builtins + Android 14 32-bit Bionic runtime libraries.

set(CMAKE_SYSTEM_NAME Android)
set(CMAKE_SYSTEM_VERSION 30)
set(CMAKE_SYSTEM_PROCESSOR armv7-a)
set(SVBOX_GUEST_ARCH "arm32" CACHE STRING "Guest architecture (arm64 or arm32)" FORCE)

if(NOT DEFINED OHOS_CLT_DIR)
    if(DEFINED ENV{OHOS_CLT_DIR})
        set(OHOS_CLT_DIR "$ENV{OHOS_CLT_DIR}")
    else()
        set(OHOS_CLT_DIR "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0")
    endif()
endif()

if(NOT DEFINED ANDROID_NDK_SYSROOT_ROOT)
    get_filename_component(_THIS_DIR "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
    get_filename_component(_GPU_DIR "${_THIS_DIR}" DIRECTORY)
    set(ANDROID_NDK_SYSROOT_ROOT "${_GPU_DIR}/ndk_sysroot")
endif()

get_filename_component(_THIS_DIR "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(_GPU_DIR "${_THIS_DIR}" DIRECTORY)
get_filename_component(_REPO_DIR "${_GPU_DIR}" DIRECTORY)

set(_LLVM_BIN "${OHOS_CLT_DIR}/sdk/default/openharmony/native/llvm/bin")
set(_OHOS_ARM_RT "${OHOS_CLT_DIR}/sdk/default/openharmony/native/llvm/lib/clang/15.0.4/lib/arm-linux-ohos/a7_softfp_neon-vfpv4")
set(_SYSROOT "${ANDROID_NDK_SYSROOT_ROOT}/sysroot")
set(_RESDIR "${ANDROID_NDK_SYSROOT_ROOT}/clang_res/14.0.7")
set(SVBOX_ROOTFS32_DIR "${_REPO_DIR}/rootfs14_3264" CACHE PATH "Path to 32/64-bit Android 14 rootfs")
set(_BIONIC32 "${SVBOX_ROOTFS32_DIR}/system/apex/com.android.runtime/lib/bionic")

set(CMAKE_C_COMPILER "${_LLVM_BIN}/clang")
set(CMAKE_CXX_COMPILER "${_LLVM_BIN}/clang++")
set(CMAKE_AR "${_LLVM_BIN}/llvm-ar")
set(CMAKE_RANLIB "${_LLVM_BIN}/llvm-ranlib")
set(CMAKE_STRIP "${_LLVM_BIN}/llvm-strip")

set(CMAKE_SYSROOT "${_SYSROOT}")
set(CMAKE_C_COMPILER_TARGET armv7a-linux-androideabi30)
set(CMAKE_CXX_COMPILER_TARGET armv7a-linux-androideabi30)

set(_COMMON_FLAGS "--target=armv7a-linux-androideabi30 --sysroot=${_SYSROOT} -resource-dir=${_RESDIR} -march=armv7-a -mfloat-abi=softfp -mfpu=neon -fPIC")
set(CMAKE_C_FLAGS_INIT "${_COMMON_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_COMMON_FLAGS} -stdlib=libc++")

set(_LINK_FLAGS "--target=armv7a-linux-androideabi30 --sysroot=${_SYSROOT} -resource-dir=${_RESDIR} -march=armv7-a -mfloat-abi=softfp -mfpu=neon -fuse-ld=lld -nostdlib -Wl,--build-id=sha1")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_LINK_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_LINK_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_LINK_FLAGS}")

set(SVBOX_ARM32_CRTBEGIN "${_OHOS_ARM_RT}/clang_rt.crtbegin.o" CACHE FILEPATH "" FORCE)
set(SVBOX_ARM32_CRTEND "${_OHOS_ARM_RT}/clang_rt.crtend.o" CACHE FILEPATH "" FORCE)
set(SVBOX_ARM32_BUILTINS "${_OHOS_ARM_RT}/libclang_rt.builtins.a" CACHE FILEPATH "" FORCE)
set(SVBOX_ARM32_LIBC "${_BIONIC32}/libc.so" CACHE FILEPATH "" FORCE)
set(SVBOX_ARM32_LIBM "${_BIONIC32}/libm.so" CACHE FILEPATH "" FORCE)
set(SVBOX_ARM32_LIBDL "${_BIONIC32}/libdl.so" CACHE FILEPATH "" FORCE)

set(CMAKE_FIND_ROOT_PATH "${_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_C_COMPILER_WORKS 1)
set(CMAKE_CXX_COMPILER_WORKS 1)
