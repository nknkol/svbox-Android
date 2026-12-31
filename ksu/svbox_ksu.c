/* SPDX-License-Identifier: MIT */
/* svbox-ksu: Lightweight built-in KernelSU-compatible `su` binary, module
 * overlay mounter, and root policy management CLI for SVBox Android.
 *
 * When official KernelSU Manager installs /data/adb/ksud, svbox sucompat
 * automatically prefers /data/adb/ksud; otherwise svbox sucompat dispatches
 * /system/bin/su and /system/xbin/su here. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define KSU_INSTALL_MAGIC1 0xDEADBEEFu
#define KSU_INSTALL_MAGIC2 0xCAFEBABEu

#define KSU_APP_PROFILE_VER  4u
#define KSU_MAX_PACKAGE_NAME 256u
#define KSU_MAX_GROUPS       32u
#define KSU_SELINUX_DOMAIN   64u
#define KSU_NOBODY_UID       9999u

#define KSU_NS_INHERITED  0
#define KSU_NS_GLOBAL     1
#define KSU_NS_INDIVIDUAL 2

#define KSU_EVENT_POST_FS_DATA   1u
#define KSU_EVENT_BOOT_COMPLETED 2u
#define KSU_EVENT_MODULE_MOUNTED 3u
#define KSU_EVENT_SERVICES       4u

#define KSU_FEATURE_SU_COMPAT         0u
#define KSU_FEATURE_KERNEL_UMOUNT     1u
#define KSU_FEATURE_ADB_ROOT          3u
#define KSU_FEATURE_SELINUX_HIDE      4u
#define KSU_FEATURE_SHELL_SU_ADB_ONLY 6u

#define KSU_UMOUNT_WIPE 0u
#define KSU_UMOUNT_ADD  1u
#define KSU_UMOUNT_DEL  2u

#define KSU_IOCTL_GRANT_ROOT              0x00004b01u
#define KSU_IOCTL_GET_INFO                0x80104b02u
#define KSU_IOCTL_REPORT_EVENT            0x40004b03u
#define KSU_IOCTL_NEW_GET_ALLOW_LIST      0xc0044b06u
#define KSU_IOCTL_UID_GRANTED_ROOT        0xc0004b08u
#define KSU_IOCTL_UID_SHOULD_UMOUNT       0xc0004b09u
#define KSU_IOCTL_GET_MANAGER_APPID       0x80004b0au
#define KSU_IOCTL_GET_APP_PROFILE         0xc0004b0bu
#define KSU_IOCTL_SET_APP_PROFILE         0x40004b0cu
#define KSU_IOCTL_GET_FEATURE             0xc0004b0du
#define KSU_IOCTL_SET_FEATURE             0x40004b0eu
#define KSU_IOCTL_ADD_TRY_UMOUNT          0x40004b12u
#define KSU_IOCTL_DISABLE_ESCAPE_TO_ROOT  0x00004b15u

struct ksu_get_info_cmd {
    uint32_t version, flags, features, uapi_version;
};

struct ksu_report_event_cmd {
    uint32_t event;
};

struct ksu_root_profile {
    int32_t  uid;
    int32_t  gid;
    uint32_t groups_count;
    int32_t  groups[KSU_MAX_GROUPS];
    struct {
        uint64_t effective;
        uint64_t permitted;
        uint64_t inheritable;
    } capabilities;
    char     selinux_domain[KSU_SELINUX_DOMAIN];
    int32_t  namespaces;
    uint64_t flags;
};

struct ksu_non_root_profile {
    uint8_t umount_modules;
};

struct ksu_app_profile {
    uint32_t version;
    char     key[KSU_MAX_PACKAGE_NAME];
    int32_t  curr_uid;
    uint8_t  allow_su;
    union {
        struct {
            uint8_t use_default;
            char    template_name[KSU_MAX_PACKAGE_NAME];
            struct ksu_root_profile profile;
        } rp_config;
        struct {
            uint8_t use_default;
            struct ksu_non_root_profile profile;
        } nrp_config;
    };
};

struct ksu_get_manager_appid_cmd { uint32_t appid; };
struct ksu_get_feature_cmd { uint32_t feature_id; uint64_t value; uint8_t supported; };
struct ksu_set_feature_cmd { uint32_t feature_id; uint64_t value; };
struct ksu_add_try_umount_cmd { uint64_t arg; uint32_t flags; uint8_t mode; };

static int g_ksu_fd = -1;

static int scan_inherited_ksu_fd(void)
{
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    struct dirent *de;
    char lp[64], tgt[128];
    int found = -1;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char *ep = NULL;
        long fdn = strtol(de->d_name, &ep, 10);
        if (!ep || *ep || fdn < 0 || fdn > INT_MAX) continue;
        snprintf(lp, sizeof(lp), "/proc/self/fd/%ld", fdn);
        ssize_t n = readlink(lp, tgt, sizeof(tgt) - 1);
        if (n <= 0) continue;
        tgt[n] = '\0';
        if (strcmp(tgt, "anon_inode:[ksu_driver_su]") == 0) {
            found = (int)fdn;
            break;
        }
        if (strcmp(tgt, "anon_inode:[ksu_driver]") == 0 && found < 0)
            found = (int)fdn;
    }
    closedir(d);
    if (found >= 0) {
        int fl = fcntl(found, F_GETFD);
        if (fl >= 0) fcntl(found, F_SETFD, fl | FD_CLOEXEC);
    }
    return found;
}

static int get_ksu_fd(void)
{
    if (g_ksu_fd >= 0) return g_ksu_fd;
    int fd = scan_inherited_ksu_fd();
    if (fd < 0) {
        int out_fd = -1;
        syscall(SYS_reboot, KSU_INSTALL_MAGIC1, KSU_INSTALL_MAGIC2, 0, &out_fd);
        fd = out_fd;
    }
    g_ksu_fd = fd;
    return fd;
}

static int switch_global_mnt_ns(void)
{
    char cwd[PATH_MAX];
    int have_cwd = (getcwd(cwd, sizeof(cwd)) != NULL);
    int fd = open("/proc/1/ns/mnt", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = (int)syscall(SYS_setns, fd, CLONE_NEWNS);
    close(fd);
    if (rc == 0 && have_cwd)
        (void)chdir(cwd);
    return rc;
}

static void prepend_ksu_bin_to_path(void)
{
    const char *dir = "/data/adb/ksu/bin";
    const char *cur = getenv("PATH");
    if (cur && strstr(cur, dir)) return;
    char buf[4096];
    if (cur && cur[0])
        snprintf(buf, sizeof(buf), "%s:%s", dir, cur);
    else
        snprintf(buf, sizeof(buf), "%s:/product/bin:/apex/com.android.runtime/bin:/system/bin:/vendor/bin", dir);
    setenv("PATH", buf, 1);
}

static int parse_uid_or_user(const char *s, uint32_t *uid_out, char *pkg_out, size_t pkg_cap)
{
    if (!s || !s[0]) return -1;
    if (pkg_out && pkg_cap) pkg_out[0] = '\0';

    /* Check pure decimal UID first */
    int all_digits = 1;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) { all_digits = 0; break; }
    }
    if (all_digits) {
        *uid_out = (uint32_t)strtoul(s, NULL, 10);
        /* Try reverse-lookup package name from /data/system/packages.list */
        if (pkg_out && pkg_cap) {
            FILE *fp = fopen("/data/system/packages.list", "r");
            if (fp) {
                char line[512];
                while (fgets(line, sizeof(line), fp)) {
                    char pkg[256];
                    unsigned u = 0;
                    if (sscanf(line, "%255s %u", pkg, &u) == 2 && u == *uid_out) {
                        strncpy(pkg_out, pkg, pkg_cap - 1);
                        pkg_out[pkg_cap - 1] = '\0';
                        break;
                    }
                }
                fclose(fp);
            }
            if (!pkg_out[0])
                snprintf(pkg_out, pkg_cap, "uid_%u", *uid_out);
        }
        return 0;
    }

    if (strcmp(s, "root") == 0) { *uid_out = 0; return 0; }
    if (strcmp(s, "system") == 0) { *uid_out = 1000; return 0; }
    if (strcmp(s, "shell") == 0) { *uid_out = 2000; return 0; }
    if (strncmp(s, "u0_a", 4) == 0 && isdigit((unsigned char)s[4])) {
        *uid_out = 10000u + (uint32_t)strtoul(s + 4, NULL, 10);
        return 0;
    }

    /* Package name lookup in /data/system/packages.list */
    FILE *fp = fopen("/data/system/packages.list", "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            char pkg[256];
            unsigned u = 0;
            if (sscanf(line, "%255s %u", pkg, &u) == 2 && strcmp(pkg, s) == 0) {
                fclose(fp);
                *uid_out = u;
                if (pkg_out && pkg_cap) {
                    strncpy(pkg_out, pkg, pkg_cap - 1);
                    pkg_out[pkg_cap - 1] = '\0';
                }
                return 0;
            }
        }
        fclose(fp);
    }
    return -1;
}

static int run_su_mode(int argc, char **argv)
{
    int kfd = get_ksu_fd();
    if (geteuid() != 0) {
        if (kfd < 0 || ioctl(kfd, KSU_IOCTL_GRANT_ROOT, 0) != 0) {
            fprintf(stderr, "su: Permission denied\n");
            return 1;
        }
    }

    const char *shell = "/system/bin/sh";
    int is_login = 0;
    int mount_master = 0;
    int no_new_privs = 0;
    uint32_t target_uid = 0;
    uint32_t target_gid = 0;
    int has_gid = 0;
    uint32_t supp_gids[32];
    int n_supp = 0;
    char *cmd_str = NULL;
    char *cmd_buf = NULL;
    int exec_idx = -1;

    int i = 1;
    while (i < argc) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("KernelSU (SVBox)\nUsage: su [options] [-] [user [argument...]]\n");
            return 0;
        }
        if (strcmp(a, "-v") == 0 || strcmp(a, "--version") == 0) {
            printf("3.0.0:KernelSU\n");
            return 0;
        }
        if (strcmp(a, "-V") == 0) {
            printf("32600\n");
            return 0;
        }
        if (strcmp(a, "-") == 0 || strcmp(a, "-l") == 0 || strcmp(a, "--login") == 0) {
            is_login = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-M") == 0 || strcmp(a, "-mm") == 0 || strcmp(a, "--mount-master") == 0) {
            mount_master = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-p") == 0 || strcmp(a, "--preserve-environment") == 0 ||
            strcmp(a, "-W") == 0 || strcmp(a, "--no-wrapper") == 0) {
            i++;
            continue;
        }
        if (strcmp(a, "--ksu-no-new-privs") == 0) {
            no_new_privs = 1;
            i++;
            continue;
        }
        if ((strcmp(a, "-s") == 0 || strcmp(a, "--shell") == 0) && i + 1 < argc) {
            shell = argv[i + 1];
            i += 2;
            continue;
        }
        if ((strcmp(a, "-Z") == 0 || strcmp(a, "--context") == 0 || strcmp(a, "-cn") == 0) && i + 1 < argc) {
            i += 2;
            continue;
        }
        if ((strcmp(a, "-g") == 0 || strcmp(a, "--group") == 0) && i + 1 < argc) {
            target_gid = (uint32_t)strtoul(argv[i + 1], NULL, 10);
            has_gid = 1;
            i += 2;
            continue;
        }
        if ((strcmp(a, "-G") == 0 || strcmp(a, "--supp-group") == 0) && i + 1 < argc) {
            if (n_supp < 32)
                supp_gids[n_supp++] = (uint32_t)strtoul(argv[i + 1], NULL, 10);
            i += 2;
            continue;
        }
        if (strcmp(a, "-c") == 0 || strcmp(a, "--command") == 0) {
            i++;
            if (i < argc) {
                size_t total = 1;
                for (int j = i; j < argc; j++) total += strlen(argv[j]) + 1;
                cmd_buf = (char *)malloc(total);
                if (!cmd_buf) return 1;
                cmd_buf[0] = '\0';
                for (int j = i; j < argc; j++) {
                    if (j > i) strcat(cmd_buf, " ");
                    strcat(cmd_buf, argv[j]);
                }
                cmd_str = cmd_buf;
            }
            break;
        }
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (a[0] == '-' && a[1] != '\0') {
            i++;
            continue;
        }
        /* Positional: user [command args...] */
        uint32_t parsed_u = 0;
        if (parse_uid_or_user(a, &parsed_u, NULL, 0) == 0) {
            target_uid = parsed_u;
            if (!has_gid) target_gid = parsed_u;
            i++;
            if (i < argc) {
                if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--command") == 0) {
                    continue;
                }
                exec_idx = i;
            }
        } else {
            exec_idx = i;
        }
        break;
    }

    if (no_new_privs && kfd >= 0)
        (void)ioctl(kfd, KSU_IOCTL_DISABLE_ESCAPE_TO_ROOT, 0);

    if (mount_master)
        (void)switch_global_mnt_ns();

    if (n_supp > 0 && !has_gid)
        target_gid = supp_gids[0];

    if (target_uid != 0 || target_gid != 0 || n_supp > 0) {
        if (n_supp > 0)
            (void)setgroups((size_t)n_supp, supp_gids);
        else if (target_gid != 0) {
            gid_t g = (gid_t)target_gid;
            (void)setgroups(1, &g);
        }
        if (setresgid(target_gid, target_gid, target_gid) != 0 ||
            setresuid(target_uid, target_uid, target_uid) != 0) {
            fprintf(stderr, "su: failed to switch identity to %u:%u: %s\n",
                    target_uid, target_gid, strerror(errno));
            free(cmd_buf);
            return 1;
        }
    } else {
        prepend_ksu_bin_to_path();
    }

    if (exec_idx >= 0) {
        execvp(argv[exec_idx], &argv[exec_idx]);
        fprintf(stderr, "su: exec %s failed: %s\n", argv[exec_idx], strerror(errno));
        free(cmd_buf);
        return 127;
    }

    if (cmd_str) {
        char *sh_argv[] = { (char *)(is_login ? "-sh" : "sh"), "-c", cmd_str, NULL };
        execv(shell, sh_argv);
        fprintf(stderr, "su: exec %s failed: %s\n", shell, strerror(errno));
        free(cmd_buf);
        return 127;
    }

    char *sh_argv[] = { (char *)(is_login ? "-sh" : "sh"), NULL };
    execv(shell, sh_argv);
    fprintf(stderr, "su: exec %s failed: %s\n", shell, strerror(errno));
    return 127;
}

static int file_exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static int is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_reg(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

struct mod_target {
    char guest[256];
    int  is_dir_overlay;
    char layers[6][256];
    int  layer_count;
};

static int is_skipped_mount_module(const char *id)
{
    if (!id || !id[0]) return 1;
    if (strcmp(id, "svbox_meta") == 0 || strcmp(id, "svbox_zygisk") == 0)
        return 1;
    if (strcmp(id, "zygisksu") == 0 || strcmp(id, "rezygisk") == 0 ||
        strcmp(id, "neozygisk") == 0) {
        fprintf(stderr, "svbox-ksu: skipping conflicting ptrace-based Zygisk loader '%s' (SVBox built-in Zygisk is active)\n", id);
        return 1;
    }
    return 0;
}

static int cmd_mount_modules(void)
{
    const char *mod_root = "/data/adb/modules";
    DIR *d = opendir(mod_root);
    if (!d) return 0;

    char *mods[64];
    int nmods = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && nmods < 64) {
        if (de->d_name[0] == '.') continue;
        if (is_skipped_mount_module(de->d_name)) continue;
        char mpath[512], marker[544];
        snprintf(mpath, sizeof(mpath), "%s/%s", mod_root, de->d_name);
        if (!is_dir(mpath)) continue;
        snprintf(marker, sizeof(marker), "%s/disable", mpath);
        if (file_exists(marker)) continue;
        snprintf(marker, sizeof(marker), "%s/remove", mpath);
        if (file_exists(marker)) continue;
        snprintf(marker, sizeof(marker), "%s/skip_mount", mpath);
        if (file_exists(marker)) continue;
        mods[nmods++] = strdup(de->d_name);
    }
    closedir(d);
    if (nmods == 0) return 0;
    qsort(mods, (size_t)nmods, sizeof(mods[0]), cmp_str);

    struct mod_target targets[64];
    int ntargets = 0;
    const char *parts[] = { "system", "vendor", "product", "system_ext" };

    for (int m = 0; m < nmods; m++) {
        for (size_t pi = 0; pi < sizeof(parts) / sizeof(parts[0]); pi++) {
            char pdir[512];
            snprintf(pdir, sizeof(pdir), "%s/%s/%s", mod_root, mods[m], parts[pi]);
            if (!is_dir(pdir)) continue;

            DIR *pd = opendir(pdir);
            if (!pd) continue;
            struct dirent *pde;
            while ((pde = readdir(pd)) != NULL) {
                if (pde->d_name[0] == '.') continue;
                /* Skip /system/vendor, /system/product, /system/system_ext symlinks if present
                 * as separate partition dirs; handle them under their real partition target. */
                char src[512], gtarget[256];
                snprintf(src, sizeof(src), "%s/%s", pdir, pde->d_name);
                if (strcmp(parts[pi], "system") == 0 &&
                    (strcmp(pde->d_name, "vendor") == 0 ||
                     strcmp(pde->d_name, "product") == 0 ||
                     strcmp(pde->d_name, "system_ext") == 0)) {
                    snprintf(gtarget, sizeof(gtarget), "/%s", pde->d_name);
                } else {
                    snprintf(gtarget, sizeof(gtarget), "/%s/%s", parts[pi], pde->d_name);
                }
                int src_dir = is_dir(src);
                int src_reg = !src_dir && is_reg(src);
                if (!src_dir && !src_reg) continue;

                int idx = -1;
                for (int t = 0; t < ntargets; t++) {
                    if (strcmp(targets[t].guest, gtarget) == 0) {
                        idx = t;
                        break;
                    }
                }
                if (idx < 0) {
                    if (ntargets >= 64) continue;
                    idx = ntargets++;
                    memset(&targets[idx], 0, sizeof(targets[idx]));
                    strncpy(targets[idx].guest, gtarget, sizeof(targets[idx].guest) - 1);
                    targets[idx].is_dir_overlay = src_dir;
                }
                if (targets[idx].layer_count < 6) {
                    strncpy(targets[idx].layers[targets[idx].layer_count], src,
                            sizeof(targets[idx].layers[0]) - 1);
                    targets[idx].layer_count++;
                }
            }
            closedir(pd);
        }
    }

    int kfd = get_ksu_fd();
    int mounted_any = 0;
    for (int t = 0; t < ntargets; t++) {
        int mrc = -1;
        if (targets[t].is_dir_overlay) {
            if (is_dir(targets[t].guest)) {
                char opts[2048] = "lowerdir=";
                for (int l = 0; l < targets[t].layer_count; l++) {
                    if (l > 0) strncat(opts, ":", sizeof(opts) - strlen(opts) - 1);
                    strncat(opts, targets[t].layers[l], sizeof(opts) - strlen(opts) - 1);
                }
                strncat(opts, ":", sizeof(opts) - strlen(opts) - 1);
                strncat(opts, targets[t].guest, sizeof(opts) - strlen(opts) - 1);
                mrc = mount("KSU", targets[t].guest, "overlay", MS_RDONLY, opts);
            } else {
                mrc = mount(targets[t].layers[0], targets[t].guest, NULL, MS_BIND | MS_RDONLY, NULL);
            }
        } else if (file_exists(targets[t].guest)) {
            mrc = mount(targets[t].layers[0], targets[t].guest, NULL, MS_BIND | MS_RDONLY, NULL);
        }
        if (mrc == 0) {
            mounted_any = 1;
            if (kfd >= 0) {
                struct ksu_add_try_umount_cmd ucmd = {
                    .arg = (uint64_t)(uintptr_t)targets[t].guest,
                    .flags = MNT_DETACH,
                    .mode = KSU_UMOUNT_ADD
                };
                (void)ioctl(kfd, KSU_IOCTL_ADD_TRY_UMOUNT, &ucmd);
            }
            /* /etc is bind-mounted separately from /system/etc in SVBox; mirror
             * /system/etc overlays onto /etc and register /etc for kernel_umount. */
            if (strcmp(targets[t].guest, "/system/etc") == 0 && targets[t].is_dir_overlay && is_dir("/etc")) {
                char etc_opts[2048] = "lowerdir=";
                for (int l = 0; l < targets[t].layer_count; l++) {
                    if (l > 0) strncat(etc_opts, ":", sizeof(etc_opts) - strlen(etc_opts) - 1);
                    strncat(etc_opts, targets[t].layers[l], sizeof(etc_opts) - strlen(etc_opts) - 1);
                }
                strncat(etc_opts, ":/etc", sizeof(etc_opts) - strlen(etc_opts) - 1);
                if (mount("KSU", "/etc", "overlay", MS_RDONLY, etc_opts) == 0 && kfd >= 0) {
                    struct ksu_add_try_umount_cmd eucmd = {
                        .arg = (uint64_t)(uintptr_t)"/etc",
                        .flags = MNT_DETACH,
                        .mode = KSU_UMOUNT_ADD
                    };
                    (void)ioctl(kfd, KSU_IOCTL_ADD_TRY_UMOUNT, &eucmd);
                }
            }
        }
    }

    if (mounted_any && kfd >= 0) {
        struct ksu_report_event_cmd ev = { .event = KSU_EVENT_MODULE_MOUNTED };
        (void)ioctl(kfd, KSU_IOCTL_REPORT_EVENT, &ev);
    }

    for (int m = 0; m < nmods; m++) free(mods[m]);
    return 0;
}

static int cmd_info(void)
{
    int kfd = get_ksu_fd();
    if (kfd < 0) {
        fprintf(stderr, "KernelSU driver unavailable\n");
        return 1;
    }
    struct ksu_get_info_cmd info = {0};
    if (ioctl(kfd, KSU_IOCTL_GET_INFO, &info) != 0) {
        perror("KSU_IOCTL_GET_INFO");
        return 1;
    }
    struct ksu_get_manager_appid_cmd ma = { .appid = 0xffffffffu };
    (void)ioctl(kfd, KSU_IOCTL_GET_MANAGER_APPID, &ma);
    struct ksu_get_feature_cmd f_su = { .feature_id = KSU_FEATURE_SU_COMPAT };
    struct ksu_get_feature_cmd f_um = { .feature_id = KSU_FEATURE_KERNEL_UMOUNT };
    (void)ioctl(kfd, KSU_IOCTL_GET_FEATURE, &f_su);
    (void)ioctl(kfd, KSU_IOCTL_GET_FEATURE, &f_um);
    struct { uint16_t count, total; } al = { 0, 0 };
    (void)ioctl(kfd, KSU_IOCTL_NEW_GET_ALLOW_LIST, &al);
    printf("version=%u uapi=%u flags=0x%x manager_appid=%d su_compat=%llu kernel_umount=%llu allow_count=%u\n",
           info.version, info.uapi_version, info.flags, (int)ma.appid,
           (unsigned long long)f_su.value, (unsigned long long)f_um.value, al.total);
    return 0;
}

static int cmd_set_allow(const char *who, int allow, const char *ns_arg)
{
    int kfd = get_ksu_fd();
    if (kfd < 0) { fprintf(stderr, "KernelSU driver unavailable\n"); return 1; }
    uint32_t uid = 0;
    char pkg[256] = {0};
    if (parse_uid_or_user(who, &uid, pkg, sizeof(pkg)) != 0) {
        fprintf(stderr, "Unknown uid/package: %s\n", who);
        return 1;
    }
    struct ksu_app_profile prof;
    memset(&prof, 0, sizeof(prof));
    prof.version = KSU_APP_PROFILE_VER;
    strncpy(prof.key, pkg[0] ? pkg : who, sizeof(prof.key) - 1);
    prof.curr_uid = (int32_t)uid;
    prof.allow_su = allow ? 1u : 0u;
    if (allow) {
        if (ns_arg && strcmp(ns_arg, "inherited") != 0) {
            prof.rp_config.use_default = 0;
            prof.rp_config.profile.uid = 0;
            prof.rp_config.profile.gid = 0;
            prof.rp_config.profile.groups_count = 1;
            prof.rp_config.profile.groups[0] = 0;
            prof.rp_config.profile.capabilities.effective = (1ull << 41) - 1ull;
            prof.rp_config.profile.capabilities.permitted = (1ull << 41) - 1ull;
            strcpy(prof.rp_config.profile.selinux_domain, "u:r:ksu:s0");
            if (strcmp(ns_arg, "global") == 0)
                prof.rp_config.profile.namespaces = KSU_NS_GLOBAL;
            else if (strcmp(ns_arg, "individual") == 0 || strcmp(ns_arg, "isolated") == 0)
                prof.rp_config.profile.namespaces = KSU_NS_INDIVIDUAL;
            else
                prof.rp_config.profile.namespaces = KSU_NS_INHERITED;
        } else {
            prof.rp_config.use_default = 1;
        }
    } else {
        prof.nrp_config.use_default = 1;
        prof.nrp_config.profile.umount_modules = 1;
    }
    if (ioctl(kfd, KSU_IOCTL_SET_APP_PROFILE, &prof) != 0) {
        perror("KSU_IOCTL_SET_APP_PROFILE");
        return 1;
    }
    printf("%s uid=%u (%s)\n", allow ? "ALLOWED" : "DENIED", uid, prof.key);
    return 0;
}

static int cmd_list(void)
{
    int kfd = get_ksu_fd();
    if (kfd < 0) { fprintf(stderr, "KernelSU driver unavailable\n"); return 1; }
    struct {
        uint16_t count, total;
        uint32_t uids[128];
    } al;
    memset(&al, 0, sizeof(al));
    al.count = 128;
    if (ioctl(kfd, KSU_IOCTL_NEW_GET_ALLOW_LIST, &al) != 0) {
        perror("KSU_IOCTL_NEW_GET_ALLOW_LIST");
        return 1;
    }
    for (uint16_t i = 0; i < al.count; i++) {
        struct ksu_app_profile prof;
        memset(&prof, 0, sizeof(prof));
        prof.version = KSU_APP_PROFILE_VER;
        prof.curr_uid = (int32_t)al.uids[i];
        if (ioctl(kfd, KSU_IOCTL_GET_APP_PROFILE, &prof) == 0)
            printf("%u\t%s\n", al.uids[i], prof.key);
        else
            printf("%u\n", al.uids[i]);
    }
    return 0;
}

static int cmd_module_list(void)
{
    DIR *d = opendir("/data/adb/modules");
    if (!d) { printf("[]\n"); return 0; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char p[512], dis[544];
        snprintf(p, sizeof(p), "/data/adb/modules/%s", de->d_name);
        if (!is_dir(p)) continue;
        snprintf(dis, sizeof(dis), "%s/disable", p);
        printf("%s\t%s\n", de->d_name, file_exists(dis) ? "disabled" : "enabled");
    }
    closedir(d);
    return 0;
}

int main(int argc, char **argv)
{
    const char *prog = argc > 0 ? argv[0] : "svbox-ksu";
    const char *base = strrchr(prog, '/');
    base = base ? base + 1 : prog;

    if (strcmp(base, "su") == 0)
        return run_su_mode(argc, argv);

    if (argc < 2) {
        printf("svbox-ksu: info | allow <uid|pkg> [ns] | deny <uid|pkg> | list | mount-modules | module list | feature <name> [0|1] | try-umount <add|del|wipe> [path] | report-event <ev> | debug su [-g]\n");
        return 0;
    }

    if (strcmp(argv[1], "info") == 0) return cmd_info();
    if (strcmp(argv[1], "list") == 0) return cmd_list();
    if (strcmp(argv[1], "mount-modules") == 0) return cmd_mount_modules();
    if (strcmp(argv[1], "allow") == 0 && argc >= 3)
        return cmd_set_allow(argv[2], 1, argc >= 4 ? argv[3] : NULL);
    if (strcmp(argv[1], "deny") == 0 && argc >= 3)
        return cmd_set_allow(argv[2], 0, NULL);
    if (strcmp(argv[1], "module") == 0 && argc >= 3 && strcmp(argv[2], "list") == 0)
        return cmd_module_list();
    if (strcmp(argv[1], "debug") == 0 && argc >= 3 && strcmp(argv[2], "su") == 0) {
        int global = (argc >= 4 && strcmp(argv[3], "-g") == 0);
        char *av[4] = { "su", global ? "-M" : NULL, NULL, NULL };
        return run_su_mode(global ? 2 : 1, av);
    }
    if (strcmp(argv[1], "report-event") == 0 && argc >= 3) {
        int kfd = get_ksu_fd();
        if (kfd < 0) return 1;
        struct ksu_report_event_cmd ev = {0};
        if (strcmp(argv[2], "post-fs-data") == 0) ev.event = KSU_EVENT_POST_FS_DATA;
        else if (strcmp(argv[2], "boot-completed") == 0) ev.event = KSU_EVENT_BOOT_COMPLETED;
        else if (strcmp(argv[2], "module-mounted") == 0) ev.event = KSU_EVENT_MODULE_MOUNTED;
        else if (strcmp(argv[2], "services") == 0) ev.event = KSU_EVENT_SERVICES;
        else return 1;
        return ioctl(kfd, KSU_IOCTL_REPORT_EVENT, &ev) < 0 ? 1 : 0;
    }
    if (strcmp(argv[1], "try-umount") == 0 && argc >= 3) {
        int kfd = get_ksu_fd();
        if (kfd < 0) return 1;
        struct ksu_add_try_umount_cmd c = {0};
        if (strcmp(argv[2], "wipe") == 0) c.mode = KSU_UMOUNT_WIPE;
        else if (strcmp(argv[2], "add") == 0 && argc >= 4) { c.mode = KSU_UMOUNT_ADD; c.arg = (uint64_t)(uintptr_t)argv[3]; c.flags = MNT_DETACH; }
        else if (strcmp(argv[2], "del") == 0 && argc >= 4) { c.mode = KSU_UMOUNT_DEL; c.arg = (uint64_t)(uintptr_t)argv[3]; }
        else return 1;
        return ioctl(kfd, KSU_IOCTL_ADD_TRY_UMOUNT, &c) == 0 ? 0 : 1;
    }
    if (strcmp(argv[1], "feature") == 0 && argc >= 3) {
        int kfd = get_ksu_fd();
        if (kfd < 0) return 1;
        uint32_t fid = 0xffffffffu;
        if (strcmp(argv[2], "su_compat") == 0) fid = KSU_FEATURE_SU_COMPAT;
        else if (strcmp(argv[2], "kernel_umount") == 0) fid = KSU_FEATURE_KERNEL_UMOUNT;
        else if (strcmp(argv[2], "adb_root") == 0) fid = KSU_FEATURE_ADB_ROOT;
        else if (strcmp(argv[2], "selinux_hide") == 0) fid = KSU_FEATURE_SELINUX_HIDE;
        if (fid == 0xffffffffu) return 1;
        if (argc >= 4) {
            struct ksu_set_feature_cmd sc = { .feature_id = fid, .value = strtoull(argv[3], NULL, 10) };
            return ioctl(kfd, KSU_IOCTL_SET_FEATURE, &sc) == 0 ? 0 : 1;
        }
        struct ksu_get_feature_cmd gc = { .feature_id = fid };
        if (ioctl(kfd, KSU_IOCTL_GET_FEATURE, &gc) != 0) return 1;
        printf("%s=%llu (supported=%u)\n", argv[2], (unsigned long long)gc.value, gc.supported);
        return 0;
    }
    if (strcmp(argv[1], "umount") == 0 && argc >= 4) {
        int kfd = get_ksu_fd();
        if (kfd < 0) return 1;
        struct ksu_app_profile prof;
        memset(&prof, 0, sizeof(prof));
        prof.version = KSU_APP_PROFILE_VER;
        if (strcmp(argv[2], "default") == 0) {
            strcpy(prof.key, "$");
            prof.curr_uid = (int32_t)KSU_NOBODY_UID;
        } else {
            uint32_t uid = 0;
            char pkg[256] = {0};
            if (parse_uid_or_user(argv[2], &uid, pkg, sizeof(pkg)) != 0) return 1;
            strncpy(prof.key, pkg[0] ? pkg : argv[2], sizeof(prof.key) - 1);
            prof.curr_uid = (int32_t)uid;
        }
        prof.allow_su = 0;
        prof.nrp_config.use_default = 0;
        prof.nrp_config.profile.umount_modules = atoi(argv[3]) ? 1u : 0u;
        return ioctl(kfd, KSU_IOCTL_SET_APP_PROFILE, &prof) == 0 ? 0 : 1;
    }
    return 1;
}
