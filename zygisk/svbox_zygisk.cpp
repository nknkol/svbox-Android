/* SPDX-License-Identifier: MIT */
/* libsvbox_zygisk.so: Built-in no-ptrace Zygisk API v1-v5 runtime for SVBox Android 14.
 *
 * Loaded inside zygote64 via ro.dalvik.vm.native.bridge=libsvbox_zygisk.so with zero
 * ptrace usage. In non-zygote app_process64 invocations (wm_agent/am/pm/cmd), exits
 * immediately from NativeBridgeItf.isCompatibleWith without hooking anything. */
#include "elf_plt.h"
#include "protocol.h"
#include "zygisk_abi.h"

#include <android/dlext.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <unwind.h>

#include <list>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#define ZLOGI(...) __android_log_print(ANDROID_LOG_INFO, "SVBoxZygisk", __VA_ARGS__)
#define ZLOGW(...) __android_log_print(ANDROID_LOG_WARN, "SVBoxZygisk", __VA_ARGS__)
#define ZLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SVBoxZygisk", __VA_ARGS__)

namespace {

constexpr const char *kZygoteInit = "com.android.internal.os.ZygoteInit";
constexpr const char *kZygote     = "com/android/internal/os/Zygote";
constexpr const char *kForkApp    = "nativeForkAndSpecialize";
constexpr const char *kSpecApp    = "nativeSpecializeAppProcess";
constexpr const char *kForkServer = "nativeForkSystemServer";

enum CtxFlags : uint32_t {
    CTX_POST_SPECIALIZE          = (1u << 0),
    CTX_APP_FORK_AND_SPECIALIZE  = (1u << 1),
    CTX_APP_SPECIALIZE           = (1u << 2),
    CTX_SERVER_FORK_SPECIALIZE   = (1u << 3),
    CTX_DO_REVERT_UNMOUNT        = (1u << 4),
    CTX_SKIP_CLOSE_LOG_PIPE      = (1u << 5),
};

static bool ends_with(const std::string &s, const char *suffix) {
    size_t slen = strlen(suffix);
    return s.size() >= slen && s.compare(s.size() - slen, slen, suffix) == 0;
}

static bool is_zygote_process() {
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    for (ssize_t i = 0; i < n; ) {
        const char *arg = buf + i;
        if (strcmp(arg, "--zygote") == 0 || strstr(arg, "zygote64") != nullptr) {
            return true;
        }
        i += static_cast<ssize_t>(strlen(arg)) + 1;
    }
    return false;
}

static void revert_ksu_mounts() {
    FILE *fp = fopen("/proc/self/mounts", "r");
    if (!fp) return;
    std::vector<std::string> targets;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char src[256] = {}, dst[512] = {}, fstype[64] = {};
        if (sscanf(line, "%255s %511s %63s", src, dst, fstype) == 3) {
            if (strcmp(src, "KSU") == 0) {
                targets.emplace_back(dst);
            }
        }
    }
    fclose(fp);
    for (auto it = targets.rbegin(); it != targets.rend(); ++it) {
        (void)umount2(it->c_str(), MNT_DETACH);
    }
}

struct ZygiskContext;
struct HookContext;

static ZygiskContext *g_ctx = nullptr;
static HookContext *g_hook = nullptr;

static void hook_jni_api(JNIEnv *env, const char *clz, JNINativeMethod *methods, int numMethods);

} // namespace

struct ZygiskModule {
    ZygiskModule(int idx, void *handle, void *entry_ptr)
        : id_(idx), handle_(handle), entry_fn_(reinterpret_cast<void (*)(void *, void *)>(entry_ptr)) {
        memset(&api_, 0, sizeof(api_));
        api_.base.impl = this;
        api_.base.registerModule = &ZygiskModule::RegisterModuleImpl;
    }

    void onLoad(JNIEnv *env) {
        if (entry_fn_) entry_fn_(&api_, env);
    }

    bool valid() const {
        if (!mod_ver_) return false;
        long v = *mod_ver_;
        if (v < 1 || v > SVBOX_ZYGISK_MAX_API_VERSION) return false;
        const auto *m = reinterpret_cast<const module_abi_v1 *>(mod_ver_);
        return m->impl && m->preAppSpecialize && m->postAppSpecialize &&
               m->preServerSpecialize && m->postServerSpecialize;
    }

    void preAppSpecialize(AppSpecializeArgs_v5 *args) const {
        const auto *m = reinterpret_cast<const module_abi_v1 *>(mod_ver_);
        if (*mod_ver_ <= 2) {
            AppSpecializeArgs_v1 a1(args);
            m->preAppSpecialize(m->impl, &a1);
        } else {
            m->preAppSpecialize(m->impl, args);
        }
    }

    void postAppSpecialize(const AppSpecializeArgs_v5 *args) const {
        const auto *m = reinterpret_cast<const module_abi_v1 *>(mod_ver_);
        if (*mod_ver_ <= 2) {
            AppSpecializeArgs_v1 a1(args);
            m->postAppSpecialize(m->impl, &a1);
        } else {
            m->postAppSpecialize(m->impl, args);
        }
    }

    void preServerSpecialize(ServerSpecializeArgs_v1 *args) const {
        const auto *m = reinterpret_cast<const module_abi_v1 *>(mod_ver_);
        m->preServerSpecialize(m->impl, args);
    }

    void postServerSpecialize(const ServerSpecializeArgs_v1 *args) const {
        const auto *m = reinterpret_cast<const module_abi_v1 *>(mod_ver_);
        m->postServerSpecialize(m->impl, args);
    }

    int connectCompanion() const {
        int fd = zygisk_connect_daemon();
        if (fd < 0) return -1;
        SvboxModReq req{ ZYGISK_REQ_CONNECT_COMPANION, id_ };
        if (!zygisk_send_all(fd, &req, sizeof(req))) {
            close(fd);
            return -1;
        }
        uint8_t ok = 0;
        if (!zygisk_recv_all(fd, &ok, 1) || ok == 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    int getModuleDir() const {
        int fd = zygisk_connect_daemon();
        if (fd < 0) return -1;
        SvboxModReq req{ ZYGISK_REQ_GET_MOD_DIR, id_ };
        if (!zygisk_send_all(fd, &req, sizeof(req))) {
            close(fd);
            return -1;
        }
        uint8_t ok = 0;
        if (!zygisk_recv_all(fd, &ok, 1) || ok == 0) {
            close(fd);
            return -1;
        }
        std::vector<int> fds;
        if (!zygisk_recv_fds(fd, 1, fds) || fds.empty()) {
            close(fd);
            return -1;
        }
        close(fd);
        return fds[0];
    }

    void setOption(zygisk::Option opt);
    static uint32_t getFlags();

    void tryUnload() const {
        if (unload_ && handle_) {
            dlclose(handle_);
        }
    }

    void clearApi() {
        memset(&api_, 0, sizeof(api_));
    }

    static bool RegisterModuleImpl(ApiTable *api, long *module_abi);

private:
    int id_;
    bool unload_ = false;
    void *handle_ = nullptr;
    void (*entry_fn_)(void *, void *) = nullptr;
    ApiTable api_{};
    long *mod_ver_ = nullptr;
};

namespace {

static size_t get_fd_max() {
    rlimit r{ 32768, 32768 };
    if (getrlimit(RLIMIT_NOFILE, &r) == 0 && r.rlim_max > 0 && r.rlim_max <= 65536) {
        return static_cast<size_t>(r.rlim_max);
    }
    return 32768;
}

static int sigmask_one(int how, int signum) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, signum);
    return sigprocmask(how, &set, nullptr);
}

static int (*old_fork)(void) = nullptr;
static int (*old_unshare)(int) = nullptr;
static char *(*old_strdup)(const char *) = nullptr;
static int (*old_dlclose)(void *) = nullptr;
static void (*old_android_log_close)(void) = nullptr;
static int (*old_pthread_attr_destroy)(void *) = nullptr;

struct ZygiskContext {
    JNIEnv *env;
    union {
        void *ptr;
        AppSpecializeArgs_v5 *app;
        ServerSpecializeArgs_v1 *server;
    } args;

    const char *process = nullptr;
    std::list<ZygiskModule> modules;
    int pid = -1;
    uint32_t flags = 0;
    uint32_t info_flags = 0;
    std::vector<bool> allowed_fds;
    std::vector<int> exempted_fds;

    struct RegexHook {
        regex_t re;
        std::string symbol;
        void *callback;
        void **backup;
    };
    struct RegexIgnore {
        regex_t re;
        std::string symbol;
    };
    pthread_mutex_t regex_lock = PTHREAD_MUTEX_INITIALIZER;
    std::vector<RegexHook> regex_hooks;
    std::vector<RegexIgnore> regex_ignores;

    ZygiskContext(JNIEnv *e, void *a)
        : env(e), args{ a }, allowed_fds(get_fd_max(), false) {
        g_ctx = this;
    }

    ~ZygiskContext();

    bool is_child() const { return pid <= 0; }
    bool can_exempt_fd() const {
        return (flags & CTX_APP_FORK_AND_SPECIALIZE) && args.app && args.app->fds_to_ignore;
    }

    bool exempt_fd(int fd) {
        if ((flags & CTX_POST_SPECIALIZE) || (flags & CTX_SKIP_CLOSE_LOG_PIPE)) return true;
        if (!can_exempt_fd()) return false;
        exempted_fds.push_back(fd);
        return true;
    }

    void plt_hook_register_regex(const char *regex, const char *symbol, void *fn, void **backup) {
        if (!regex || !symbol || !fn) return;
        regex_t re{};
        if (regcomp(&re, regex, REG_NOSUB) != 0) return;
        pthread_mutex_lock(&regex_lock);
        regex_hooks.push_back(RegexHook{ re, symbol, fn, backup });
        pthread_mutex_unlock(&regex_lock);
    }

    void plt_hook_exclude_regex(const char *regex, const char *symbol) {
        if (!regex) return;
        regex_t re{};
        if (regcomp(&re, regex, REG_NOSUB) != 0) return;
        pthread_mutex_lock(&regex_lock);
        regex_ignores.push_back(RegexIgnore{ re, symbol ? symbol : "" });
        pthread_mutex_unlock(&regex_lock);
    }

    bool plt_hook_commit_regex() {
        pthread_mutex_lock(&regex_lock);
        if (!regex_hooks.empty()) {
            const auto maps = svbox_plt::MapInfo::Scan();
            for (const auto &m : maps) {
                if (m.offset != 0 || !m.is_private || !(m.perms & PROT_READ) || m.path.empty())
                    continue;
                for (const auto &rh : regex_hooks) {
                    if (regexec(&rh.re, m.path.c_str(), 0, nullptr, 0) != 0) continue;
                    bool ignored = false;
                    for (const auto &ig : regex_ignores) {
                        if (regexec(&ig.re, m.path.c_str(), 0, nullptr, 0) != 0) continue;
                        if (ig.symbol.empty() || ig.symbol == rh.symbol) {
                            ignored = true;
                            break;
                        }
                    }
                    if (!ignored) {
                        svbox_plt::RegisterHook(m.dev, m.inode, rh.symbol, rh.callback, rh.backup);
                    }
                }
            }
            for (auto &rh : regex_hooks) regfree(&rh.re);
            for (auto &ig : regex_ignores) regfree(&ig.re);
            regex_hooks.clear();
            regex_ignores.clear();
        }
        pthread_mutex_unlock(&regex_lock);
        return svbox_plt::CommitHook();
    }

    void fork_pre() {
        sigmask_one(SIG_BLOCK, SIGCHLD);
        pid = old_fork();
        if (!is_child()) return;

        DIR *d = opendir("/proc/self/fd");
        if (d) {
            int dfd = dirfd(d);
            struct dirent *de = nullptr;
            while ((de = readdir(d)) != nullptr) {
                if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
                int fd = atoi(de->d_name);
                if (fd >= 0 && static_cast<size_t>(fd) < allowed_fds.size()) {
                    allowed_fds[static_cast<size_t>(fd)] = true;
                }
            }
            if (dfd >= 0 && static_cast<size_t>(dfd) < allowed_fds.size()) {
                allowed_fds[static_cast<size_t>(dfd)] = false;
            }
            closedir(d);
        }
    }

    void fork_post() {
        sigmask_one(SIG_UNBLOCK, SIGCHLD);
    }

    void sanitize_fds() {
        if (!is_child()) return;

        if (can_exempt_fd() && !exempted_fds.empty()) {
            auto append_fds = [&](int old_len) -> jintArray {
                jintArray arr = env->NewIntArray(static_cast<jsize>(old_len + exempted_fds.size()));
                if (!arr) return nullptr;
                env->SetIntArrayRegion(arr, old_len, static_cast<jsize>(exempted_fds.size()),
                                       exempted_fds.data());
                for (int fd : exempted_fds) {
                    if (fd >= 0 && static_cast<size_t>(fd) < allowed_fds.size()) {
                        allowed_fds[static_cast<size_t>(fd)] = true;
                    }
                }
                *args.app->fds_to_ignore = arr;
                return arr;
            };

            if (jintArray existing = *args.app->fds_to_ignore) {
                jint *elems = env->GetIntArrayElements(existing, nullptr);
                jsize len = env->GetArrayLength(existing);
                for (jsize i = 0; i < len; ++i) {
                    int fd = elems[i];
                    if (fd >= 0 && static_cast<size_t>(fd) < allowed_fds.size()) {
                        allowed_fds[static_cast<size_t>(fd)] = true;
                    }
                }
                if (jintArray fresh = append_fds(len)) {
                    env->SetIntArrayRegion(fresh, 0, len, elems);
                }
                env->ReleaseIntArrayElements(existing, elems, JNI_ABORT);
            } else {
                append_fds(0);
            }
        }

        DIR *d = opendir("/proc/self/fd");
        if (d) {
            int dfd = dirfd(d);
            struct dirent *de = nullptr;
            while ((de = readdir(d)) != nullptr) {
                if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
                int fd = atoi(de->d_name);
                if (fd == dfd) continue;
                if (fd < 0 || static_cast<size_t>(fd) >= allowed_fds.size() ||
                    !allowed_fds[static_cast<size_t>(fd)]) {
                    close(fd);
                }
            }
            closedir(d);
        }
    }

    void fetch_and_run_modules_pre(int uid) {
        int appid = uid % 100000;
        if (appid >= 90000 && appid <= 99999) {
            // Isolated sandboxed process (e.g. WebView/renderer): skip module loading cleanly.
            return;
        }
        int sock = zygisk_connect_daemon();
        if (sock < 0) return;

        const char *pname = process ? process : "";
        uint32_t plen = static_cast<uint32_t>(strlen(pname));
        SvboxGetInfoReq req{ ZYGISK_REQ_GET_INFO, uid, plen };
        if (!zygisk_send_all(sock, &req, sizeof(req)) ||
            (plen > 0 && !zygisk_send_all(sock, pname, plen))) {
            close(sock);
            return;
        }
        SvboxGetInfoResp resp{};
        if (!zygisk_recv_all(sock, &resp, sizeof(resp))) {
            close(sock);
            return;
        }
        info_flags = resp.info_flags;

        std::vector<int> mod_fds;
        if (resp.mod_count > 0) {
            if (!zygisk_recv_fds(sock, resp.mod_count, mod_fds)) {
                close(sock);
                return;
            }
        }
        close(sock);

        for (size_t i = 0; i < mod_fds.size(); ++i) {
            int mfd = mod_fds[i];
            if (mfd < 0) continue;
            struct stat st{};
            if (fstat(mfd, &st) != 0 || !S_ISREG(st.st_mode)) {
                close(mfd);
                continue;
            }
            (void)lseek(mfd, 0, SEEK_SET);
            android_dlextinfo ext{};
            ext.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
            ext.library_fd = mfd;

            char vname[64];
            snprintf(vname, sizeof(vname), "/jit-cache-svbox-%zu.so", i);
            void *h = android_dlopen_ext(vname, RTLD_LAZY, &ext);
            if (!h) {
                snprintf(vname, sizeof(vname), "/system/lib64/libsvbox_zmod_%zu.so", i);
                h = android_dlopen_ext(vname, RTLD_LAZY, &ext);
            }
            close(mfd);
            if (!h) {
                if (flags & CTX_SERVER_FORK_SPECIALIZE) {
                    ZLOGW("dlopen module[%zu] failed: %s", i, dlerror());
                }
                continue;
            }
            void *entry = dlsym(h, "zygisk_module_entry");
            if (!entry) {
                dlclose(h);
                continue;
            }
            modules.emplace_back(static_cast<int>(i), h, entry);
        }

        for (auto it = modules.begin(); it != modules.end(); ) {
            it->onLoad(env);
            if (it->valid()) {
                ++it;
            } else {
                it = modules.erase(it);
            }
        }

        for (auto &m : modules) {
            if (flags & CTX_APP_SPECIALIZE) {
                m.preAppSpecialize(args.app);
            } else if (flags & CTX_SERVER_FORK_SPECIALIZE) {
                m.preServerSpecialize(args.server);
            }
        }
    }

    void run_modules_post() {
        flags |= CTX_POST_SPECIALIZE;
        for (const auto &m : modules) {
            if (flags & CTX_APP_SPECIALIZE) {
                m.postAppSpecialize(args.app);
            } else if (flags & CTX_SERVER_FORK_SPECIALIZE) {
                m.postServerSpecialize(args.server);
            }
            m.tryUnload();
        }
    }

    void nativeForkAndSpecialize_pre() {
        process = args.app->nice_name ? env->GetStringUTFChars(args.app->nice_name, nullptr) : nullptr;
        flags |= CTX_APP_FORK_AND_SPECIALIZE | CTX_APP_SPECIALIZE;
        fork_pre();
        if (is_child()) {
            fetch_and_run_modules_pre(args.app->uid);
        }
        sanitize_fds();
    }

    void nativeForkAndSpecialize_post() {
        if (is_child()) {
            run_modules_post();
            if (info_flags & ZYGISK_FLAG_PROCESS_IS_MANAGER) {
                setenv("ZYGISK_ENABLED", "1", 1);
            }
        }
        if (process && args.app->nice_name) {
            env->ReleaseStringUTFChars(args.app->nice_name, process);
            process = nullptr;
        }
        fork_post();
    }

    void nativeSpecializeAppProcess_pre() {
        process = args.app->nice_name ? env->GetStringUTFChars(args.app->nice_name, nullptr) : nullptr;
        flags |= CTX_APP_SPECIALIZE | CTX_SKIP_CLOSE_LOG_PIPE;
        fetch_and_run_modules_pre(args.app->uid);
    }

    void nativeSpecializeAppProcess_post() {
        run_modules_post();
        if (info_flags & ZYGISK_FLAG_PROCESS_IS_MANAGER) {
            setenv("ZYGISK_ENABLED", "1", 1);
        }
        if (process && args.app->nice_name) {
            env->ReleaseStringUTFChars(args.app->nice_name, process);
            process = nullptr;
        }
    }

    void nativeForkSystemServer_pre() {
        flags |= CTX_SERVER_FORK_SPECIALIZE;
        process = "system_server";
        fork_pre();
        if (is_child()) {
            fetch_and_run_modules_pre(1000);
        }
        sanitize_fds();
    }

    void nativeForkSystemServer_post() {
        if (is_child()) {
            run_modules_post();
        }
        fork_post();
    }
};

// ---------------- Zygote JNI trampoline hooks (Android 14 / 13 / 15 signatures) ----------------

static void *g_orig_fork_app[4] = {};
static void *g_orig_spec_app[3] = {};
static void *g_orig_fork_srv[1] = {};

// Android 11-14 (r): (II[II[[IILjava/lang/String;Ljava/lang/String;[I[IZLjava/lang/String;Ljava/lang/String;Z[Ljava/lang/String;[Ljava/lang/String;ZZ)I
static jint hook_fork_app_r(
    JNIEnv *env, jclass clazz, jint uid, jint gid, jintArray gids, jint runtime_flags,
    jobjectArray rlimits, jint mount_external, jstring se_info, jstring nice_name,
    jintArray fds_to_close, jintArray fds_to_ignore, jboolean is_child_zygote,
    jstring instruction_set, jstring app_data_dir, jboolean is_top_app,
    jobjectArray pkg_data_info_list, jobjectArray whitelisted_data_info_list,
    jboolean mount_data_dirs, jboolean mount_storage_dirs) {
    AppSpecializeArgs_v5 args(uid, gid, gids, runtime_flags, rlimits, mount_external,
                              se_info, nice_name, instruction_set, app_data_dir);
    args.fds_to_ignore = &fds_to_ignore;
    args.is_child_zygote = &is_child_zygote;
    args.is_top_app = &is_top_app;
    args.pkg_data_info_list = &pkg_data_info_list;
    args.whitelisted_data_info_list = &whitelisted_data_info_list;
    args.mount_data_dirs = &mount_data_dirs;
    args.mount_storage_dirs = &mount_storage_dirs;
    ZygiskContext ctx(env, &args);
    ctx.nativeForkAndSpecialize_pre();
    using Fn = jint (*)(JNIEnv *, jclass, jint, jint, jintArray, jint, jobjectArray, jint,
                        jstring, jstring, jintArray, jintArray, jboolean, jstring, jstring,
                        jboolean, jobjectArray, jobjectArray, jboolean, jboolean);
    reinterpret_cast<Fn>(g_orig_fork_app[0])(
        env, clazz, uid, gid, gids, runtime_flags, rlimits, mount_external, se_info, nice_name,
        fds_to_close, fds_to_ignore, is_child_zygote, instruction_set, app_data_dir, is_top_app,
        pkg_data_info_list, whitelisted_data_info_list, mount_data_dirs, mount_storage_dirs);
    ctx.nativeForkAndSpecialize_post();
    return ctx.pid;
}

// Android 14 QPR/15 (u): extra trailing mount_sysprop_overrides (ZZZ)
static jint hook_fork_app_u(
    JNIEnv *env, jclass clazz, jint uid, jint gid, jintArray gids, jint runtime_flags,
    jobjectArray rlimits, jint mount_external, jstring se_info, jstring nice_name,
    jintArray fds_to_close, jintArray fds_to_ignore, jboolean is_child_zygote,
    jstring instruction_set, jstring app_data_dir, jboolean is_top_app,
    jobjectArray pkg_data_info_list, jobjectArray whitelisted_data_info_list,
    jboolean mount_data_dirs, jboolean mount_storage_dirs, jboolean mount_sysprop_overrides) {
    AppSpecializeArgs_v5 args(uid, gid, gids, runtime_flags, rlimits, mount_external,
                              se_info, nice_name, instruction_set, app_data_dir);
    args.fds_to_ignore = &fds_to_ignore;
    args.is_child_zygote = &is_child_zygote;
    args.is_top_app = &is_top_app;
    args.pkg_data_info_list = &pkg_data_info_list;
    args.whitelisted_data_info_list = &whitelisted_data_info_list;
    args.mount_data_dirs = &mount_data_dirs;
    args.mount_storage_dirs = &mount_storage_dirs;
    args.mount_sysprop_overrides = &mount_sysprop_overrides;
    ZygiskContext ctx(env, &args);
    ctx.nativeForkAndSpecialize_pre();
    using Fn = jint (*)(JNIEnv *, jclass, jint, jint, jintArray, jint, jobjectArray, jint,
                        jstring, jstring, jintArray, jintArray, jboolean, jstring, jstring,
                        jboolean, jobjectArray, jobjectArray, jboolean, jboolean, jboolean);
    reinterpret_cast<Fn>(g_orig_fork_app[1])(
        env, clazz, uid, gid, gids, runtime_flags, rlimits, mount_external, se_info, nice_name,
        fds_to_close, fds_to_ignore, is_child_zygote, instruction_set, app_data_dir, is_top_app,
        pkg_data_info_list, whitelisted_data_info_list, mount_data_dirs, mount_storage_dirs,
        mount_sysprop_overrides);
    ctx.nativeForkAndSpecialize_post();
    return ctx.pid;
}

// Android 11-14 (r): nativeSpecializeAppProcess
static void hook_spec_app_r(
    JNIEnv *env, jclass clazz, jint uid, jint gid, jintArray gids, jint runtime_flags,
    jobjectArray rlimits, jint mount_external, jstring se_info, jstring nice_name,
    jboolean is_child_zygote, jstring instruction_set, jstring app_data_dir, jboolean is_top_app,
    jobjectArray pkg_data_info_list, jobjectArray whitelisted_data_info_list,
    jboolean mount_data_dirs, jboolean mount_storage_dirs) {
    AppSpecializeArgs_v5 args(uid, gid, gids, runtime_flags, rlimits, mount_external,
                              se_info, nice_name, instruction_set, app_data_dir);
    args.is_child_zygote = &is_child_zygote;
    args.is_top_app = &is_top_app;
    args.pkg_data_info_list = &pkg_data_info_list;
    args.whitelisted_data_info_list = &whitelisted_data_info_list;
    args.mount_data_dirs = &mount_data_dirs;
    args.mount_storage_dirs = &mount_storage_dirs;
    ZygiskContext ctx(env, &args);
    ctx.nativeSpecializeAppProcess_pre();
    using Fn = void (*)(JNIEnv *, jclass, jint, jint, jintArray, jint, jobjectArray, jint,
                        jstring, jstring, jboolean, jstring, jstring, jboolean,
                        jobjectArray, jobjectArray, jboolean, jboolean);
    reinterpret_cast<Fn>(g_orig_spec_app[0])(
        env, clazz, uid, gid, gids, runtime_flags, rlimits, mount_external, se_info, nice_name,
        is_child_zygote, instruction_set, app_data_dir, is_top_app,
        pkg_data_info_list, whitelisted_data_info_list, mount_data_dirs, mount_storage_dirs);
    ctx.nativeSpecializeAppProcess_post();
}

// Android 14 QPR/15 (u): nativeSpecializeAppProcess
static void hook_spec_app_u(
    JNIEnv *env, jclass clazz, jint uid, jint gid, jintArray gids, jint runtime_flags,
    jobjectArray rlimits, jint mount_external, jstring se_info, jstring nice_name,
    jboolean is_child_zygote, jstring instruction_set, jstring app_data_dir, jboolean is_top_app,
    jobjectArray pkg_data_info_list, jobjectArray whitelisted_data_info_list,
    jboolean mount_data_dirs, jboolean mount_storage_dirs, jboolean mount_sysprop_overrides) {
    AppSpecializeArgs_v5 args(uid, gid, gids, runtime_flags, rlimits, mount_external,
                              se_info, nice_name, instruction_set, app_data_dir);
    args.is_child_zygote = &is_child_zygote;
    args.is_top_app = &is_top_app;
    args.pkg_data_info_list = &pkg_data_info_list;
    args.whitelisted_data_info_list = &whitelisted_data_info_list;
    args.mount_data_dirs = &mount_data_dirs;
    args.mount_storage_dirs = &mount_storage_dirs;
    args.mount_sysprop_overrides = &mount_sysprop_overrides;
    ZygiskContext ctx(env, &args);
    ctx.nativeSpecializeAppProcess_pre();
    using Fn = void (*)(JNIEnv *, jclass, jint, jint, jintArray, jint, jobjectArray, jint,
                        jstring, jstring, jboolean, jstring, jstring, jboolean,
                        jobjectArray, jobjectArray, jboolean, jboolean, jboolean);
    reinterpret_cast<Fn>(g_orig_spec_app[1])(
        env, clazz, uid, gid, gids, runtime_flags, rlimits, mount_external, se_info, nice_name,
        is_child_zygote, instruction_set, app_data_dir, is_top_app,
        pkg_data_info_list, whitelisted_data_info_list, mount_data_dirs, mount_storage_dirs,
        mount_sysprop_overrides);
    ctx.nativeSpecializeAppProcess_post();
}

// nativeForkSystemServer: (II[II[[IJJ)I
static jint hook_fork_server(
    JNIEnv *env, jclass clazz, jint uid, jint gid, jintArray gids, jint runtime_flags,
    jobjectArray rlimits, jlong permitted_capabilities, jlong effective_capabilities) {
    ServerSpecializeArgs_v1 args(uid, gid, gids, runtime_flags,
                                 permitted_capabilities, effective_capabilities);
    ZygiskContext ctx(env, &args);
    ctx.nativeForkSystemServer_pre();
    using Fn = jint (*)(JNIEnv *, jclass, jint, jint, jintArray, jint, jobjectArray, jlong, jlong);
    reinterpret_cast<Fn>(g_orig_fork_srv[0])(
        env, clazz, uid, gid, gids, runtime_flags, rlimits,
        permitted_capabilities, effective_capabilities);
    ctx.nativeForkSystemServer_post();
    return ctx.pid;
}

// ---------------- HookContext ----------------

struct HookContext {
    std::vector<std::tuple<dev_t, ino_t, std::string, void **>> plt_backup;
    const NativeBridgeRuntimeCallbacks *runtime_callbacks = nullptr;
    void *self_handle = nullptr;
    bool should_unmap = false;
    bool jni_hooked = false;

    JNINativeMethod fork_app_methods[2] = {
        {
            kForkApp,
            "(II[II[[IILjava/lang/String;Ljava/lang/String;[I[IZLjava/lang/String;Ljava/lang/String;Z[Ljava/lang/String;[Ljava/lang/String;ZZ)I",
            reinterpret_cast<void *>(&hook_fork_app_r)
        },
        {
            kForkApp,
            "(II[II[[IILjava/lang/String;Ljava/lang/String;[I[IZLjava/lang/String;Ljava/lang/String;Z[Ljava/lang/String;[Ljava/lang/String;ZZZ)I",
            reinterpret_cast<void *>(&hook_fork_app_u)
        },
    };
    JNINativeMethod spec_app_methods[2] = {
        {
            kSpecApp,
            "(II[II[[IILjava/lang/String;Ljava/lang/String;ZLjava/lang/String;Ljava/lang/String;Z[Ljava/lang/String;[Ljava/lang/String;ZZ)V",
            reinterpret_cast<void *>(&hook_spec_app_r)
        },
        {
            kSpecApp,
            "(II[II[[IILjava/lang/String;Ljava/lang/String;ZLjava/lang/String;Ljava/lang/String;Z[Ljava/lang/String;[Ljava/lang/String;ZZZ)V",
            reinterpret_cast<void *>(&hook_spec_app_u)
        },
    };
    JNINativeMethod fork_srv_methods[1] = {
        {
            kForkServer,
            "(II[II[[IJJ)I",
            reinterpret_cast<void *>(&hook_fork_server)
        },
    };

    void register_plt(dev_t dev, ino_t ino, const char *sym, void *new_fn, void **old_fn) {
        if (dev == 0 || ino == 0) return;
        if (svbox_plt::RegisterHook(dev, ino, sym, new_fn, old_fn)) {
            plt_backup.emplace_back(dev, ino, sym, old_fn);
        }
    }

    void hook_plt();
    void hook_unloader();
    void restore_plt_hook();
    void post_native_bridge_load(void *handle);
    void hook_zygote_jni();
    void restore_zygote_hook(JNIEnv *env);

    std::vector<JNINativeMethod> get_jni_methods(JNIEnv *env, jclass clazz) const {
        if (!runtime_callbacks) return {};
        uint32_t total = runtime_callbacks->getNativeMethodCount(env, clazz);
        std::vector<JNINativeMethod> out(total);
        if (total > 0) {
            runtime_callbacks->getNativeMethods(env, clazz, out.data(), total);
        }
        return out;
    }

    static void register_jni_raw(JNIEnv *env, jclass clazz, JNINativeMethod *methods, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (!methods[i].fnPtr) continue;
            if (env->RegisterNatives(clazz, &methods[i], 1) == JNI_ERR ||
                env->ExceptionCheck() == JNI_TRUE) {
                env->ExceptionClear();
                methods[i].fnPtr = nullptr;
            }
        }
    }

    int hook_jni_methods_clazz(JNIEnv *env, jclass clazz, JNINativeMethod *methods, size_t n) const {
        if (!runtime_callbacks || !env || !clazz || !methods || n == 0) return 0;
        auto old_methods = get_jni_methods(env, clazz);
        register_jni_raw(env, clazz, methods, n);
        auto new_methods = get_jni_methods(env, clazz);

        int hooked = 0;
        for (size_t i = 0; i < n; ++i) {
            if (!methods[i].fnPtr) continue;
            bool matched = false;
            for (const auto &nm : new_methods) {
                if (nm.fnPtr == methods[i].fnPtr) {
                    for (const auto &om : old_methods) {
                        if (om.name && nm.name && strcmp(om.name, nm.name) == 0 &&
                            om.signature && nm.signature && strcmp(om.signature, nm.signature) == 0) {
                            methods[i].fnPtr = om.fnPtr;
                            ++hooked;
                            matched = true;
                            break;
                        }
                    }
                }
                if (matched) break;
            }
        }
        return hooked;
    }

    void hook_jni_methods_name(JNIEnv *env, const char *clz, JNINativeMethod *methods, int num) const {
        if (!methods || num <= 0) return;
        jclass clazz = nullptr;
        if (!runtime_callbacks || !env || !clz || !(clazz = env->FindClass(clz))) {
            if (env && env->ExceptionCheck()) env->ExceptionClear();
            for (int i = 0; i < num; ++i) methods[i].fnPtr = nullptr;
            return;
        }
        hook_jni_methods_clazz(env, clazz, methods, static_cast<size_t>(num));
        env->DeleteLocalRef(clazz);
    }
};

// ---------------- PLT Hook Implementations ----------------

static char *new_strdup(const char *str) {
    if (str && strstr(str, kZygoteInit) && g_hook) {
        g_hook->hook_zygote_jni();
    }
    return old_strdup(str);
}

static int new_fork(void) {
    if (g_ctx && g_ctx->pid >= 0) {
        return g_ctx->pid;
    }
    return old_fork();
}

static int new_unshare(int flags) {
    int res = old_unshare(flags);
    if (g_ctx && (flags & CLONE_NEWNS) != 0 && res == 0) {
        if (g_ctx->flags & CTX_DO_REVERT_UNMOUNT) {
            revert_ksu_mounts();
        }
        errno = 0;
    }
    return res;
}

static void new_android_log_close(void) {
    old_android_log_close();
}

static int new_dlclose(void *handle) {
    if (g_hook && !g_hook->self_handle) {
        g_hook->post_native_bridge_load(handle);
    }
    return 0;
}

static int new_pthread_attr_destroy(void *target) {
    int res = old_pthread_attr_destroy(target);
    if (static_cast<pid_t>(syscall(SYS_gettid)) != getpid()) {
        return res;
    }
    HookContext *hk = g_hook;
    if (!hk) return res;
    if (hk->should_unmap) {
        hk->restore_plt_hook();
        if (hk->should_unmap && hk->self_handle) {
            void *self_handle = hk->self_handle;
            g_hook = nullptr;
            delete hk;
            int (*dlclose_fn)(void *) = &dlclose;
            [[clang::musttail]] return dlclose_fn(self_handle);
        }
    }
    g_hook = nullptr;
    delete hk;
    return res;
}

static const NativeBridgeRuntimeCallbacks *find_runtime_callbacks(_Unwind_Context *ctx) {
    const auto maps = svbox_plt::MapInfo::Scan();
    std::vector<std::pair<uintptr_t, uintptr_t>> data_ranges;
    std::vector<std::pair<uintptr_t, uintptr_t>> exec_ranges;
    for (const auto &m : maps) {
        if (!ends_with(m.path, "/libart.so")) continue;
        if (m.perms & PROT_EXEC) {
            exec_ranges.emplace_back(m.start, m.end);
        } else if (m.perms & PROT_READ) {
            data_ranges.emplace_back(m.start, m.end);
        }
    }
    auto in_ranges = [](uintptr_t p, const std::vector<std::pair<uintptr_t, uintptr_t>> &rs) {
        for (const auto &r : rs) {
            if (p >= r.first && p < r.second) return true;
        }
        return false;
    };

    // On AArch64, LoadNativeBridge saves arg1 (NativeBridgeRuntimeCallbacks*) into x19..x28.
    for (int reg = 19; reg <= 28; ++reg) {
        uintptr_t val = static_cast<uintptr_t>(_Unwind_GetGR(ctx, reg));
        if ((val & 7u) != 0) continue;
        if (!in_ranges(val, data_ranges)) continue;
        const auto *cbs = reinterpret_cast<const NativeBridgeRuntimeCallbacks *>(val);
        uintptr_t f0 = reinterpret_cast<uintptr_t>(cbs->getMethodShorty);
        uintptr_t f1 = reinterpret_cast<uintptr_t>(cbs->getNativeMethodCount);
        uintptr_t f2 = reinterpret_cast<uintptr_t>(cbs->getNativeMethods);
        if (in_ranges(f0, exec_ranges) && in_ranges(f1, exec_ranges) && in_ranges(f2, exec_ranges)) {
            return cbs;
        }
    }
    return nullptr;
}

void HookContext::post_native_bridge_load(void *handle) {
    self_handle = handle;
    struct TraceArg {
        const NativeBridgeRuntimeCallbacks *callbacks = nullptr;
    } arg{};

    _Unwind_Backtrace(
        [](_Unwind_Context *ctx, void *user) -> _Unwind_Reason_Code {
            uintptr_t ip = _Unwind_GetRegionStart(ctx);
            if (!ip) ip = _Unwind_GetIP(ctx);
            void *fp = reinterpret_cast<void *>(ip);
            Dl_info info{};
            if (fp && dladdr(fp, &info) && info.dli_fname &&
                ends_with(info.dli_fname, "/libnativebridge.so")) {
                auto *ta = reinterpret_cast<TraceArg *>(user);
                ta->callbacks = find_runtime_callbacks(ctx);
                if (ta->callbacks) return _URC_END_OF_STACK;
            }
            return _URC_NO_REASON;
        },
        &arg);

    runtime_callbacks = arg.callbacks;
    if (runtime_callbacks) {
        ZLOGI("Captured ART NativeBridgeRuntimeCallbacks=%p (self=%p)", runtime_callbacks, self_handle);
    } else {
        ZLOGE("Failed to locate NativeBridgeRuntimeCallbacks from LoadNativeBridge stack!");
    }
}

void HookContext::hook_plt() {
    dev_t rt_dev = 0, nb_dev = 0;
    ino_t rt_ino = 0, nb_ino = 0;
    for (const auto &m : svbox_plt::MapInfo::Scan()) {
        if (ends_with(m.path, "/libandroid_runtime.so")) {
            rt_dev = m.dev;
            rt_ino = m.inode;
        } else if (ends_with(m.path, "/libnativebridge.so")) {
            nb_dev = m.dev;
            nb_ino = m.inode;
        }
    }

    register_plt(nb_dev, nb_ino, "dlclose",
                 reinterpret_cast<void *>(&new_dlclose),
                 reinterpret_cast<void **>(&old_dlclose));
    register_plt(rt_dev, rt_ino, "fork",
                 reinterpret_cast<void *>(&new_fork),
                 reinterpret_cast<void **>(&old_fork));
    register_plt(rt_dev, rt_ino, "unshare",
                 reinterpret_cast<void *>(&new_unshare),
                 reinterpret_cast<void **>(&old_unshare));
    register_plt(rt_dev, rt_ino, "strdup",
                 reinterpret_cast<void *>(&new_strdup),
                 reinterpret_cast<void **>(&old_strdup));
    register_plt(rt_dev, rt_ino, "__android_log_close",
                 reinterpret_cast<void *>(&new_android_log_close),
                 reinterpret_cast<void **>(&old_android_log_close));

    if (!svbox_plt::CommitHook()) {
        ZLOGE("Initial PLT commit failed");
    }

    std::vector<std::tuple<dev_t, ino_t, std::string, void **>> kept;
    for (auto &t : plt_backup) {
        if (*std::get<3>(t) != nullptr) {
            kept.push_back(std::move(t));
        }
    }
    plt_backup.swap(kept);
    ZLOGI("Installed %zu bootstrap PLT hooks in zygote64", plt_backup.size());
}

void HookContext::hook_unloader() {
    dev_t art_dev = 0;
    ino_t art_ino = 0;
    for (const auto &m : svbox_plt::MapInfo::Scan()) {
        if (ends_with(m.path, "/libart.so")) {
            art_dev = m.dev;
            art_ino = m.inode;
            break;
        }
    }
    register_plt(art_dev, art_ino, "pthread_attr_destroy",
                 reinterpret_cast<void *>(&new_pthread_attr_destroy),
                 reinterpret_cast<void **>(&old_pthread_attr_destroy));
    (void)svbox_plt::CommitHook();
}

void HookContext::restore_plt_hook() {
    for (const auto &t : plt_backup) {
        void *orig = *std::get<3>(t);
        if (!orig) continue;
        if (!svbox_plt::RegisterHook(std::get<0>(t), std::get<1>(t), std::get<2>(t), orig, nullptr)) {
            should_unmap = false;
        }
    }
    if (!svbox_plt::CommitHook()) {
        should_unmap = false;
    }
}

void HookContext::hook_zygote_jni() {
    if (jni_hooked || !runtime_callbacks) return;

    using GetVMsFn = jint (*)(JavaVM **, jsize, jsize *);
    auto get_vms = reinterpret_cast<GetVMsFn>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
    if (!get_vms) {
        for (const auto &m : svbox_plt::MapInfo::Scan()) {
            if (!ends_with(m.path, "/libnativehelper.so") && !ends_with(m.path, "/libart.so"))
                continue;
            void *h = dlopen(m.path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
            if (!h) h = dlopen(m.path.c_str(), RTLD_LAZY);
            if (h) {
                get_vms = reinterpret_cast<GetVMsFn>(dlsym(h, "JNI_GetCreatedJavaVMs"));
                dlclose(h);
                if (get_vms) break;
            }
        }
    }
    if (!get_vms) {
        ZLOGE("JNI_GetCreatedJavaVMs not found");
        return;
    }

    JavaVM *vm = nullptr;
    jsize n = 0;
    if (get_vms(&vm, 1, &n) != JNI_OK || !vm) return;
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK || !env) return;

    bool pushed = (env->PushLocalFrame(64) == JNI_OK);
    jclass clazz = env->FindClass(kZygote);
    if (!clazz) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (pushed) env->PopLocalFrame(nullptr);
        return;
    }

    int hf = hook_jni_methods_clazz(env, clazz, fork_app_methods, 2);
    int hs = hook_jni_methods_clazz(env, clazz, spec_app_methods, 2);
    int hv = hook_jni_methods_clazz(env, clazz, fork_srv_methods, 1);

    for (int i = 0; i < 2; ++i) g_orig_fork_app[i] = fork_app_methods[i].fnPtr;
    for (int i = 0; i < 2; ++i) g_orig_spec_app[i] = spec_app_methods[i].fnPtr;
    g_orig_fork_srv[0] = fork_srv_methods[0].fnPtr;

    if (hf > 0 && hv > 0) {
        jni_hooked = true;
        ZLOGI("Hooked Zygote JNI methods (forkApp=%d specApp=%d forkServer=%d)", hf, hs, hv);
    } else {
        ZLOGE("Incomplete Zygote JNI hook (forkApp=%d specApp=%d forkServer=%d); restoring", hf, hs, hv);
        restore_zygote_hook(env);
    }

    if (pushed) env->PopLocalFrame(nullptr);
}

void HookContext::restore_zygote_hook(JNIEnv *env) {
    if (!env) return;
    bool pushed = (env->PushLocalFrame(16) == JNI_OK);
    jclass clazz = env->FindClass(kZygote);
    if (clazz) {
        register_jni_raw(env, clazz, fork_app_methods, 2);
        register_jni_raw(env, clazz, spec_app_methods, 2);
        register_jni_raw(env, clazz, fork_srv_methods, 1);
    } else if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    if (pushed) env->PopLocalFrame(nullptr);
}

ZygiskContext::~ZygiskContext() {
    g_ctx = nullptr;
    if (!is_child()) return;

    for (auto &m : modules) {
        m.clearApi();
    }
    if (g_hook) {
        g_hook->should_unmap = true;
        g_hook->restore_zygote_hook(env);
        g_hook->hook_unloader();
    }
}

static void hook_jni_api(JNIEnv *env, const char *clz, JNINativeMethod *methods, int numMethods) {
    if (g_hook) {
        g_hook->hook_jni_methods_name(env, clz, methods, numMethods);
    }
}

} // namespace

// ---------------- ZygiskModule API table bindings ----------------

void ZygiskModule::setOption(zygisk::Option opt) {
    if (!g_ctx) return;
    switch (opt) {
        case zygisk::FORCE_DENYLIST_UNMOUNT:
            g_ctx->flags |= CTX_DO_REVERT_UNMOUNT;
            break;
        case zygisk::DLCLOSE_MODULE_LIBRARY:
            unload_ = true;
            break;
    }
}

uint32_t ZygiskModule::getFlags() {
    return g_ctx ? (g_ctx->info_flags & ~ZYGISK_PRIVATE_FLAGS_MASK) : 0;
}

bool ZygiskModule::RegisterModuleImpl(ApiTable *api, long *module_abi) {
    if (!api || !module_abi) return false;
    long ver = *module_abi;
    if (ver < 1 || ver > SVBOX_ZYGISK_MAX_API_VERSION) return false;

    api->base.impl->mod_ver_ = module_abi;

    if (ver >= 1) {
        api->v1.hookJniNativeMethods = hook_jni_api;
        api->v1.pltHookRegister = [](const char *re, const char *sym, void *fn, void **bak) {
            if (g_ctx) g_ctx->plt_hook_register_regex(re, sym, fn, bak);
        };
        api->v1.pltHookExclude = [](const char *re, const char *sym) {
            if (g_ctx) g_ctx->plt_hook_exclude_regex(re, sym);
        };
        api->v1.pltHookCommit = []() -> bool {
            return g_ctx && g_ctx->plt_hook_commit_regex();
        };
        api->v1.connectCompanion = [](ZygiskModule *m) -> int {
            return m ? m->connectCompanion() : -1;
        };
        api->v1.setOption = [](ZygiskModule *m, zygisk::Option opt) {
            if (m) m->setOption(opt);
        };
    }
    if (ver >= 2) {
        api->v2.getModuleDir = [](ZygiskModule *m) -> int {
            return m ? m->getModuleDir() : -1;
        };
        api->v2.getFlags = [](ZygiskModule *) -> uint32_t {
            return ZygiskModule::getFlags();
        };
    }
    if (ver >= 4) {
        api->v4.pltHookRegister = [](dev_t dev, ino_t ino, const char *sym, void *fn, void **bak) {
            if (dev && ino && sym && fn) {
                svbox_plt::RegisterHook(dev, ino, sym, fn, bak);
            }
        };
        api->v4.exemptFd = [](int fd) -> bool {
            return g_ctx && g_ctx->exempt_fd(fd);
        };
        api->v4.pltHookCommit = []() -> bool {
            return svbox_plt::CommitHook();
        };
    }
    return true;
}

// ---------------- NativeBridge Entrypoint ----------------

static bool svbox_nb_is_compatible(uint32_t /*version*/) {
    if (!is_zygote_process()) {
        return false;
    }
    ZLOGI("Initializing SVBox no-ptrace Zygisk in zygote64 (pid=%d)", getpid());
    g_hook = new HookContext();
    g_hook->hook_plt();
    return false;
}

extern "C" __attribute__((visibility("default"), used))
NativeBridgeCallbacks NativeBridgeItf = {
    .version = 2,
    .padding = {},
    .isCompatibleWith = &svbox_nb_is_compatible,
};
