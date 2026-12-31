/* SPDX-License-Identifier: MIT */
/* Binary-compatible Zygisk API v1-v5 & Android NativeBridge ABI definitions. */
#pragma once

#include <jni.h>
#include <stdint.h>
#include <sys/types.h>

#define SVBOX_ZYGISK_MAX_API_VERSION 5

namespace zygisk {
enum Option : int {
    FORCE_DENYLIST_UNMOUNT = 0,
    DLCLOSE_MODULE_LIBRARY = 1,
};

enum StateFlag : uint32_t {
    PROCESS_GRANTED_ROOT = (1u << 0),
    PROCESS_ON_DENYLIST  = (1u << 1),
};
} // namespace zygisk

struct NativeBridgeRuntimeCallbacks {
    const char *(*getMethodShorty)(JNIEnv *env, jmethodID mid);
    uint32_t (*getNativeMethodCount)(JNIEnv *env, jclass clazz);
    uint32_t (*getNativeMethods)(JNIEnv *env, jclass clazz, JNINativeMethod *methods,
                                 uint32_t method_count);
};

struct NativeBridgeCallbacks {
    uint32_t version;
    void *padding[5];
    bool (*isCompatibleWith)(uint32_t);
};

static_assert(offsetof(NativeBridgeCallbacks, isCompatibleWith) == 48,
              "NativeBridgeCallbacks::isCompatibleWith must be at offset 48 on LP64");

struct ZygiskModule;
union ApiTable;

struct AppSpecializeArgs_v3 {
    jint &uid;
    jint &gid;
    jintArray &gids;
    jint &runtime_flags;
    jobjectArray &rlimits;
    jint &mount_external;
    jstring &se_info;
    jstring &nice_name;
    jstring &instruction_set;
    jstring &app_data_dir;

    jintArray *fds_to_ignore = nullptr;
    jboolean *is_child_zygote = nullptr;
    jboolean *is_top_app = nullptr;
    jobjectArray *pkg_data_info_list = nullptr;
    jobjectArray *whitelisted_data_info_list = nullptr;
    jboolean *mount_data_dirs = nullptr;
    jboolean *mount_storage_dirs = nullptr;

    AppSpecializeArgs_v3(
        jint &uid, jint &gid, jintArray &gids, jint &runtime_flags,
        jobjectArray &rlimits, jint &mount_external, jstring &se_info, jstring &nice_name,
        jstring &instruction_set, jstring &app_data_dir)
        : uid(uid), gid(gid), gids(gids), runtime_flags(runtime_flags), rlimits(rlimits),
          mount_external(mount_external), se_info(se_info), nice_name(nice_name),
          instruction_set(instruction_set), app_data_dir(app_data_dir) {}
};

struct AppSpecializeArgs_v5 : public AppSpecializeArgs_v3 {
    jboolean *mount_sysprop_overrides = nullptr;

    AppSpecializeArgs_v5(
        jint &uid, jint &gid, jintArray &gids, jint &runtime_flags,
        jobjectArray &rlimits, jint &mount_external, jstring &se_info, jstring &nice_name,
        jstring &instruction_set, jstring &app_data_dir)
        : AppSpecializeArgs_v3(uid, gid, gids, runtime_flags, rlimits, mount_external,
                               se_info, nice_name, instruction_set, app_data_dir) {}
};

struct AppSpecializeArgs_v1 {
    jint &uid;
    jint &gid;
    jintArray &gids;
    jint &runtime_flags;
    jint &mount_external;
    jstring &se_info;
    jstring &nice_name;
    jstring &instruction_set;
    jstring &app_data_dir;

    jboolean *const is_child_zygote;
    jboolean *const is_top_app;
    jobjectArray *const pkg_data_info_list;
    jobjectArray *const whitelisted_data_info_list;
    jboolean *const mount_data_dirs;
    jboolean *const mount_storage_dirs;

    explicit AppSpecializeArgs_v1(const AppSpecializeArgs_v5 *a)
        : uid(a->uid), gid(a->gid), gids(a->gids), runtime_flags(a->runtime_flags),
          mount_external(a->mount_external), se_info(a->se_info), nice_name(a->nice_name),
          instruction_set(a->instruction_set), app_data_dir(a->app_data_dir),
          is_child_zygote(a->is_child_zygote), is_top_app(a->is_top_app),
          pkg_data_info_list(a->pkg_data_info_list),
          whitelisted_data_info_list(a->whitelisted_data_info_list),
          mount_data_dirs(a->mount_data_dirs), mount_storage_dirs(a->mount_storage_dirs) {}
};

struct ServerSpecializeArgs_v1 {
    jint &uid;
    jint &gid;
    jintArray &gids;
    jint &runtime_flags;
    jlong &permitted_capabilities;
    jlong &effective_capabilities;

    ServerSpecializeArgs_v1(
        jint &uid, jint &gid, jintArray &gids, jint &runtime_flags,
        jlong &permitted_capabilities, jlong &effective_capabilities)
        : uid(uid), gid(gid), gids(gids), runtime_flags(runtime_flags),
          permitted_capabilities(permitted_capabilities),
          effective_capabilities(effective_capabilities) {}
};

struct module_abi_v1 {
    long api_version;
    void *impl;
    void (*preAppSpecialize)(void *, void *);
    void (*postAppSpecialize)(void *, const void *);
    void (*preServerSpecialize)(void *, void *);
    void (*postServerSpecialize)(void *, const void *);
};

struct api_abi_base {
    ZygiskModule *impl;
    bool (*registerModule)(ApiTable *, long *);
};

struct api_abi_v1 : public api_abi_base {
    void (*hookJniNativeMethods)(JNIEnv *, const char *, JNINativeMethod *, int);
    void (*pltHookRegister)(const char *, const char *, void *, void **);
    void (*pltHookExclude)(const char *, const char *);
    bool (*pltHookCommit)();
    int (*connectCompanion)(ZygiskModule *);
    void (*setOption)(ZygiskModule *, zygisk::Option);
};

struct api_abi_v2 : public api_abi_v1 {
    int (*getModuleDir)(ZygiskModule *);
    uint32_t (*getFlags)(ZygiskModule *);
};

struct api_abi_v4 : public api_abi_base {
    void (*hookJniNativeMethods)(JNIEnv *, const char *, JNINativeMethod *, int);
    void (*pltHookRegister)(dev_t, ino_t, const char *, void *, void **);
    bool (*exemptFd)(int);
    bool (*pltHookCommit)();
    int (*connectCompanion)(ZygiskModule *);
    void (*setOption)(ZygiskModule *, zygisk::Option);
    int (*getModuleDir)(ZygiskModule *);
    uint32_t (*getFlags)(ZygiskModule *);
};

union ApiTable {
    api_abi_base base;
    api_abi_v1 v1;
    api_abi_v2 v2;
    api_abi_v4 v4;
};

static_assert(sizeof(api_abi_v4) == 10 * sizeof(void *), "api_abi_v4 ABI size");
