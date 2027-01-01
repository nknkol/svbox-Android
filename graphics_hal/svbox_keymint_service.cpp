/* SPDX-License-Identifier: MIT */
/* svbox-keymint-service: Lightweight freestanding ARM64 AIDL KeyMint V3 host
 * for Android 14+ GSIs. Dynamically loads the GSI's own /system/lib64/libkeymint.so
 * (PureSoftKeymaster + BoringSSL) and registers:
 *   android.hardware.security.keymint.IKeyMintDevice/default
 *
 * Linked solely against Bionic libc.so + libdl.so (-nostdlib) so it has zero
 * STL or VNDK ABI coupling and works across Android 14-17 GSIs.
 */

#include <stddef.h>
#include <stdint.h>

extern "C" {
void* dlopen(const char* filename, int flags);
void* dlsym(void* handle, const char* symbol);
const char* dlerror(void);
}

#define RTLD_NOW_    0x0002
#define RTLD_GLOBAL_ 0x0100

#define NR_write      64
#define NR_exit_group 94
#define NR_nanosleep  101

static inline long sys6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory");
    return x0;
}

static size_t cstrlen(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static void log_str(const char* s) {
    if (!s) return;
    sys6(NR_write, 2, reinterpret_cast<long>(s), static_cast<long>(cstrlen(s)), 0, 0, 0);
}

static void log_i64(int64_t v) {
    char buf[32];
    int pos = 0;
    uint64_t u;
    if (v < 0) {
        buf[pos++] = '-';
        u = static_cast<uint64_t>(-(v + 1)) + 1ULL;
    } else {
        u = static_cast<uint64_t>(v);
    }
    char rev[24];
    int r = 0;
    do { rev[r++] = static_cast<char>('0' + (u % 10ULL)); u /= 10ULL; } while (u);
    while (r > 0) buf[pos++] = rev[--r];
    sys6(NR_write, 2, reinterpret_cast<long>(buf), pos, 0, 0, 0);
}

static void sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct { int64_t sec; int64_t nsec; } req = { ms / 1000LL, (ms % 1000LL) * 1000000LL };
    sys6(NR_nanosleep, reinterpret_cast<long>(&req), 0, 0, 0, 0, 0);
}

struct AIBinder;

/* Non-trivial destructors ensure AAPCS64 indirect-result (x8) return ABI,
 * matching std::shared_ptr<T> and ndk::SpAIBinder byte-for-byte. */
struct SharedPtrAbi {
    void* ptr = nullptr;
    void* ctrl = nullptr;
    SharedPtrAbi() = default;
    SharedPtrAbi(const SharedPtrAbi&) = delete;
    ~SharedPtrAbi() {}
};

struct SpAIBinderAbi {
    AIBinder* ptr = nullptr;
    SpAIBinderAbi() = default;
    SpAIBinderAbi(const SpAIBinderAbi&) = delete;
    ~SpAIBinderAbi() {}
};

extern "C" int main_entry() {
    log_str("svbox-keymint: starting software AIDL KeyMint service\n");

    void* hBinder = dlopen("libbinder_ndk.so", RTLD_NOW_ | RTLD_GLOBAL_);
    if (!hBinder) hBinder = dlopen("/system/lib64/libbinder_ndk.so", RTLD_NOW_ | RTLD_GLOBAL_);
    if (!hBinder) {
        log_str("svbox-keymint: dlopen(libbinder_ndk.so) failed\n");
        return 1;
    }

    auto setMaxThreads = reinterpret_cast<void (*)(uint32_t)>(
        dlsym(hBinder, "ABinderProcess_setThreadPoolMaxThreadCount"));
    auto startPool = reinterpret_cast<void (*)()>(
        dlsym(hBinder, "ABinderProcess_startThreadPool"));
    auto joinPool = reinterpret_cast<void (*)()>(
        dlsym(hBinder, "ABinderProcess_joinThreadPool"));
    auto addService = reinterpret_cast<int32_t (*)(AIBinder*, const char*)>(
        dlsym(hBinder, "AServiceManager_addService"));
    if (!setMaxThreads || !startPool || !joinPool || !addService) {
        log_str("svbox-keymint: missing libbinder_ndk symbols\n");
        return 2;
    }

    static const char* const kKmLibs[] = {
        "/system/lib64/libkeymint.so",
        "/system/lib64/libkeymint_fake_latest.so",
        "libkeymint.so",
        "libkeymint_fake_latest.so",
    };
    void* hKm = nullptr;
    for (size_t i = 0; i < sizeof(kKmLibs) / sizeof(kKmLibs[0]); ++i) {
        hKm = dlopen(kKmLibs[i], RTLD_NOW_ | RTLD_GLOBAL_);
        if (hKm) break;
    }
    if (!hKm) {
        log_str("svbox-keymint: dlopen(libkeymint*.so) failed: ");
        const char* err = dlerror();
        log_str(err ? err : "unknown");
        log_str("\n");
        return 3;
    }

    using FnCreateKm = SharedPtrAbi (*)(int32_t);
    using FnCreateBinder = SpAIBinderAbi (*)(void*);

    auto fnCreateKm = reinterpret_cast<FnCreateKm>(dlsym(
        hKm, "_ZN4aidl7android8hardware8security7keymint19CreateKeyMintDeviceENS3_13SecurityLevelE"));
    auto fnCreateBinder = reinterpret_cast<FnCreateBinder>(dlsym(
        hKm, "_ZN4aidl7android8hardware8security7keymint15BnKeyMintDevice12createBinderEv"));
    if (!fnCreateBinder) {
        static const char* const kNdkLibs[] = {
            "/system/lib64/android.hardware.security.keymint-V7-ndk.so",
            "/system/lib64/android.hardware.security.keymint-V6-ndk.so",
            "/system/lib64/android.hardware.security.keymint-V5-ndk.so",
            "/system/lib64/android.hardware.security.keymint-V4-ndk.so",
            "/system/lib64/android.hardware.security.keymint-V3-ndk.so",
        };
        for (size_t i = 0; i < sizeof(kNdkLibs) / sizeof(kNdkLibs[0]) && !fnCreateBinder; ++i) {
            void* hNdk = dlopen(kNdkLibs[i], RTLD_NOW_);
            if (hNdk) {
                fnCreateBinder = reinterpret_cast<FnCreateBinder>(dlsym(
                    hNdk, "_ZN4aidl7android8hardware8security7keymint15BnKeyMintDevice12createBinderEv"));
            }
        }
    }
    if (!fnCreateKm || !fnCreateBinder) {
        log_str("svbox-keymint: missing CreateKeyMintDevice or createBinder symbol\n");
        return 4;
    }

    setMaxThreads(4);
    startPool();
    log_str("svbox-keymint: pool started, creating KeyMintDevice...\n");

    SharedPtrAbi kmSp = fnCreateKm(1 /* SecurityLevel::TRUSTED_ENVIRONMENT */);
    log_str("svbox-keymint: created ptr=");
    log_i64(reinterpret_cast<int64_t>(kmSp.ptr));
    log_str("\n");
    if (!kmSp.ptr) {
        log_str("svbox-keymint: CreateKeyMintDevice returned null\n");
        return 5;
    }

    SpAIBinderAbi kmBinder = fnCreateBinder(kmSp.ptr);
    log_str("svbox-keymint: binder ptr=");
    log_i64(reinterpret_cast<int64_t>(kmBinder.ptr));
    log_str("\n");
    if (!kmBinder.ptr) {
        log_str("svbox-keymint: createBinder returned null\n");
        return 6;
    }

    static constexpr char kKmInst[] = "android.hardware.security.keymint.IKeyMintDevice/default";
    int32_t st = -1;
    for (int attempt = 0; attempt < 50; ++attempt) {
        st = addService(kmBinder.ptr, kKmInst);
        if (st == 0) break;
        sleep_ms(100);
    }
    if (st != 0) {
        log_str("svbox-keymint: addService failed st=");
        log_i64(st);
        log_str("\n");
        return 7;
    }

    log_str("svbox-keymint: registered ");
    log_str(kKmInst);
    log_str("\n");
    joinPool();
    return 0;
}

extern "C" void _start() {
    int rc = main_entry();
    sys6(NR_exit_group, rc, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
