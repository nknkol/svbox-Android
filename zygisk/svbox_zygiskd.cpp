/* SPDX-License-Identifier: MIT */
/* svbox-zygiskd: Root-side companion & module loader daemon for SVBox no-ptrace Zygisk.
 *
 * Runs inside the Android container as UID 0 (Android bionic dynamic executable so it can
 * dlopen Zygisk modules' bionic arm64-v8a.so and execute zygisk_companion_entry(int fd)).
 * Queries SVBox KernelSU UAPI v7 for per-UID root/umount policy and delivers sealed memfd
 * module libraries + module directory FDs to zygote64 children over /dev/socket/svbox_zygiskd. */
#include "protocol.h"

#include <android/dlext.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#define DLOGI(...) do { __android_log_print(ANDROID_LOG_INFO, "SVBoxZygiskd", __VA_ARGS__); fprintf(stderr, "[zygiskd] " __VA_ARGS__); fprintf(stderr, "\n"); } while (0)
#define DLOGW(...) do { __android_log_print(ANDROID_LOG_WARN, "SVBoxZygiskd", __VA_ARGS__); fprintf(stderr, "[zygiskd WARN] " __VA_ARGS__); fprintf(stderr, "\n"); } while (0)
#define DLOGE(...) do { __android_log_print(ANDROID_LOG_ERROR, "SVBoxZygiskd", __VA_ARGS__); fprintf(stderr, "[zygiskd ERR] " __VA_ARGS__); fprintf(stderr, "\n"); } while (0)

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001u
#endif
#ifndef MFD_ALLOW_SEALING
#define MFD_ALLOW_SEALING 0x0002u
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_SEAL_SEAL   0x0001
#define F_SEAL_SHRINK 0x0002
#define F_SEAL_GROW   0x0004
#define F_SEAL_WRITE  0x0008
#endif

// KernelSU UAPI v7 ioctls
#define KSU_INSTALL_MAGIC1          0xDEADBEEFu
#define KSU_INSTALL_MAGIC2          0xCAFEBABEu
#define KSU_IOCTL_UID_GRANTED_ROOT  0xc0004b08u
#define KSU_IOCTL_UID_SHOULD_UMOUNT 0xc0004b09u
#define KSU_IOCTL_GET_MANAGER_APPID 0x80004b0au

struct ksu_uid_granted_root_cmd {
    uint32_t uid;
    uint8_t  granted;
};
struct ksu_uid_should_umount_cmd {
    uint32_t uid;
    uint8_t  should_umount;
};
struct ksu_get_manager_appid_cmd {
    uint32_t appid;
};

using CompanionFn = void (*)(int);

struct LoadedModule {
    std::string id;
    std::string dir_path;
    std::string so_path;
    int memfd = -1;
    void *dl_handle = nullptr;
    CompanionFn companion_fn = nullptr;
};

static int g_ksu_fd = -1;
static std::vector<LoadedModule> g_modules;

static bool file_exists(const std::string &p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0;
}

static bool is_reg_file(const std::string &p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static bool is_dir(const std::string &p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_skipped_module(const std::string &id) {
    return id == "svbox_meta" || id == "svbox_zygisk" ||
           id == "zygisksu" || id == "rezygisk" || id == "neozygisk";
}

static int create_sealed_memfd_from_file(const std::string &path) {
    int src = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (src < 0) return -1;

    int mfd = static_cast<int>(syscall(SYS_memfd_create, "svbox-zmod",
                                       MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (mfd < 0) {
        mfd = static_cast<int>(syscall(SYS_memfd_create, "svbox-zmod", MFD_CLOEXEC));
    }
    bool is_memfd = (mfd >= 0);
    if (mfd < 0) {
        char tmpl[64];
        snprintf(tmpl, sizeof(tmpl), "/dev/.svbox_zmod_%d_XXXXXX", getpid());
        mfd = mkstemp(tmpl);
        if (mfd >= 0) {
            (void)fcntl(mfd, F_SETFD, FD_CLOEXEC);
            (void)unlink(tmpl);
        }
    }
    if (mfd < 0) {
        close(src);
        return -1;
    }

    uint8_t buf[32768];
    for (;;) {
        ssize_t nr = read(src, buf, sizeof(buf));
        if (nr < 0) {
            if (errno == EINTR) continue;
            close(src);
            close(mfd);
            return -1;
        }
        if (nr == 0) break;
        ssize_t off = 0;
        while (off < nr) {
            ssize_t nw = write(mfd, buf + off, static_cast<size_t>(nr - off));
            if (nw < 0) {
                if (errno == EINTR) continue;
                close(src);
                close(mfd);
                return -1;
            }
            off += nw;
        }
    }
    close(src);
    (void)lseek(mfd, 0, SEEK_SET);
    if (is_memfd) {
        (void)fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    }
    return mfd;
}

static void init_ksu_fd() {
    int out_fd = -1;
    if (syscall(SYS_reboot, KSU_INSTALL_MAGIC1, KSU_INSTALL_MAGIC2, 0, &out_fd) == 0 && out_fd >= 0) {
        g_ksu_fd = out_fd;
        DLOGI("Connected to SVBox KernelSU UAPI v7 driver (fd=%d)", g_ksu_fd);
    } else {
        DLOGW("KernelSU driver unavailable (errno=%d); proceeding with default flags", errno);
    }
}

static uint32_t query_uid_flags(int32_t uid) {
    uint32_t flags = 0;
    if (g_ksu_fd < 0 || uid < 0) return flags;

    ksu_uid_granted_root_cmd gr{ static_cast<uint32_t>(uid), 0 };
    if (ioctl(g_ksu_fd, KSU_IOCTL_UID_GRANTED_ROOT, &gr) == 0 && gr.granted) {
        flags |= ZYGISK_FLAG_PROCESS_GRANTED_ROOT;
    }

    ksu_uid_should_umount_cmd um{ static_cast<uint32_t>(uid), 0 };
    if (ioctl(g_ksu_fd, KSU_IOCTL_UID_SHOULD_UMOUNT, &um) == 0 && um.should_umount) {
        flags |= ZYGISK_FLAG_PROCESS_ON_DENYLIST;
    }

    ksu_get_manager_appid_cmd ma{ 0xffffffffu };
    if (ioctl(g_ksu_fd, KSU_IOCTL_GET_MANAGER_APPID, &ma) == 0 &&
        ma.appid != 0xffffffffu &&
        (static_cast<uint32_t>(uid) % 100000u) == ma.appid) {
        flags |= ZYGISK_FLAG_PROCESS_IS_MANAGER;
    }
    return flags;
}

static void scan_modules() {
    const std::string root = "/data/adb/modules";
    DIR *d = opendir(root.c_str());
    if (!d) {
        DLOGI("No %s directory yet; 0 Zygisk modules loaded", root.c_str());
        return;
    }

    std::vector<std::string> ids;
    struct dirent *de = nullptr;
    while ((de = readdir(d)) != nullptr) {
        if (de->d_name[0] == '.') continue;
        ids.emplace_back(de->d_name);
    }
    closedir(d);
    std::sort(ids.begin(), ids.end());

    for (const auto &id : ids) {
        if (is_skipped_module(id)) {
            if (id == "zygisksu" || id == "rezygisk" || id == "neozygisk") {
                DLOGW("Skipping conflicting ptrace-based Zygisk loader '%s'", id.c_str());
            }
            continue;
        }
        std::string mdir = root + "/" + id;
        if (!is_dir(mdir)) continue;
        if (file_exists(mdir + "/disable") || file_exists(mdir + "/remove")) continue;

        std::string so = mdir + "/zygisk/arm64-v8a.so";
        if (!is_reg_file(so)) continue;

        int mfd = create_sealed_memfd_from_file(so);
        if (mfd < 0) {
            DLOGW("Failed to stage memfd for %s: %s", so.c_str(), strerror(errno));
            continue;
        }

        LoadedModule lm;
        lm.id = id;
        lm.dir_path = mdir;
        lm.so_path = so;
        lm.memfd = mfd;

        // Load into svbox-zygiskd to check for zygisk_companion_entry
        android_dlextinfo ext{};
        ext.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
        ext.library_fd = mfd;
        char vname[64];
        snprintf(vname, sizeof(vname), "/jit-cache-comp-%zu.so", g_modules.size());
        void *h = android_dlopen_ext(vname, RTLD_LAZY, &ext);
        if (!h) {
            snprintf(vname, sizeof(vname), "/system/lib64/libsvbox_comp_%zu.so", g_modules.size());
            h = android_dlopen_ext(vname, RTLD_LAZY, &ext);
        }
        if (h) {
            lm.dl_handle = h;
            lm.companion_fn = reinterpret_cast<CompanionFn>(dlsym(h, "zygisk_companion_entry"));
        } else {
            DLOGW("Companion dlopen failed for %s: %s", id.c_str(), dlerror());
        }

        DLOGI("Loaded Zygisk module[%zu] '%s' (companion=%s)",
              g_modules.size(), id.c_str(), lm.companion_fn ? "yes" : "no");
        g_modules.push_back(std::move(lm));
    }
    DLOGI("Zygisk module scan complete: %zu module(s) active", g_modules.size());
}

struct CompanionTask {
    int client_fd;
    CompanionFn fn;
};

static void *companion_thread_main(void *arg) {
    auto *task = static_cast<CompanionTask *>(arg);
    int fd = task->client_fd;
    CompanionFn fn = task->fn;
    delete task;

    struct stat s1{}, s2{};
    if (fstat(fd, &s1) == 0) {
        fn(fd);
        if (fstat(fd, &s2) == 0 && s1.st_dev == s2.st_dev && s1.st_ino == s2.st_ino) {
            close(fd);
        }
    } else {
        close(fd);
    }
    return nullptr;
}

static void handle_client(int cfd) {
    uint32_t op = 0;
    if (!zygisk_recv_all(cfd, &op, sizeof(op))) {
        close(cfd);
        return;
    }

    if (op == ZYGISK_REQ_PING) {
        uint8_t ok = 1;
        (void)zygisk_send_all(cfd, &ok, 1);
        close(cfd);
        return;
    }

    if (op == ZYGISK_REQ_GET_INFO) {
        int32_t uid = 0;
        uint32_t plen = 0;
        if (!zygisk_recv_all(cfd, &uid, sizeof(uid)) ||
            !zygisk_recv_all(cfd, &plen, sizeof(plen)) ||
            plen > 4096) {
            close(cfd);
            return;
        }
        std::string proc(plen, '\0');
        if (plen > 0 && !zygisk_recv_all(cfd, proc.data(), plen)) {
            close(cfd);
            return;
        }
        SvboxGetInfoResp resp{};
        resp.info_flags = query_uid_flags(uid);
        resp.mod_count = static_cast<uint32_t>(g_modules.size());
        DLOGI("REQ_GET_INFO uid=%d proc=%s flags=0x%x mods=%u",
              uid, proc.c_str(), resp.info_flags, resp.mod_count);
        if (!zygisk_send_all(cfd, &resp, sizeof(resp))) {
            close(cfd);
            return;
        }
        if (!g_modules.empty()) {
            std::vector<int> fds;
            fds.reserve(g_modules.size());
            for (const auto &m : g_modules) {
                (void)lseek(m.memfd, 0, SEEK_SET);
                fds.push_back(m.memfd);
            }
            (void)zygisk_send_fds(cfd, fds);
        }
        close(cfd);
        return;
    }

    if (op == ZYGISK_REQ_GET_MOD_DIR) {
        int32_t idx = -1;
        if (!zygisk_recv_all(cfd, &idx, sizeof(idx))) {
            close(cfd);
            return;
        }
        int dfd = -1;
        if (idx >= 0 && static_cast<size_t>(idx) < g_modules.size()) {
            dfd = open(g_modules[static_cast<size_t>(idx)].dir_path.c_str(),
                       O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        }
        uint8_t ok = (dfd >= 0) ? 1 : 0;
        if (zygisk_send_all(cfd, &ok, 1) && dfd >= 0) {
            DLOGI("REQ_GET_MOD_DIR idx=%d -> ok", idx);
            std::vector<int> one{ dfd };
            (void)zygisk_send_fds(cfd, one);
        }
        if (dfd >= 0) close(dfd);
        close(cfd);
        return;
    }

    if (op == ZYGISK_REQ_CONNECT_COMPANION) {
        int32_t idx = -1;
        if (!zygisk_recv_all(cfd, &idx, sizeof(idx))) {
            close(cfd);
            return;
        }
        CompanionFn fn = nullptr;
        if (idx >= 0 && static_cast<size_t>(idx) < g_modules.size()) {
            fn = g_modules[static_cast<size_t>(idx)].companion_fn;
        }
        if (!fn) {
            uint8_t ok = 0;
            (void)zygisk_send_all(cfd, &ok, 1);
            close(cfd);
            return;
        }
        DLOGI("REQ_CONNECT_COMPANION idx=%d -> spawning root thread", idx);
        uint8_t ok = 1;
        if (!zygisk_send_all(cfd, &ok, 1)) {
            close(cfd);
            return;
        }
        // Clear CLOEXEC? Keep CLOEXEC on daemon side; thread uses fd directly.
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
        auto *task = new CompanionTask{ cfd, fn };
        pthread_t tid{};
        if (pthread_create(&tid, &attr, &companion_thread_main, task) != 0) {
            delete task;
            close(cfd);
        }
        pthread_attr_destroy(&attr);
        return;
    }

    close(cfd);
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    umask(0077);

    init_ksu_fd();
    scan_modules();

    (void)mkdir("/dev/socket", 0755);
    unlink(SVBOX_ZYGISK_SOCK_PATH);

    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) {
        DLOGE("socket() failed: %s", strerror(errno));
        return 1;
    }
    struct sockaddr_un sun{};
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, SVBOX_ZYGISK_SOCK_PATH, sizeof(sun.sun_path) - 1);
    if (bind(sfd, reinterpret_cast<struct sockaddr *>(&sun), sizeof(sun)) != 0) {
        DLOGE("bind(%s) failed: %s", SVBOX_ZYGISK_SOCK_PATH, strerror(errno));
        close(sfd);
        return 1;
    }
    chmod(SVBOX_ZYGISK_SOCK_PATH, 0600);
    if (listen(sfd, 64) != 0) {
        DLOGE("listen() failed: %s", strerror(errno));
        close(sfd);
        return 1;
    }

    DLOGI("Listening on %s (pid=%d, uid=%u)", SVBOX_ZYGISK_SOCK_PATH, getpid(), getuid());
    for (;;) {
        int cfd = accept4(sfd, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            DLOGE("accept4 failed: %s", strerror(errno));
            usleep(10000);
            continue;
        }
        handle_client(cfd);
    }
    return 0;
}
