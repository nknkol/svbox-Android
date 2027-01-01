/* SPDX-License-Identifier: MIT */
/* Minimal zero-VNDK vendor libcutils.so shim for Android 15+ sphal namespace.
 * Links strictly against LLNDK libc.so (zero VNDK/libbase/libc++ dependency). */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

extern int __system_property_get(const char *name, char *value);

#define ASHMEM_NAME_LEN 256
#define __ASHMEMIOC 0x77
#define ASHMEM_SET_NAME _IOW(__ASHMEMIOC, 1, char[ASHMEM_NAME_LEN])
#define ASHMEM_SET_SIZE _IOW(__ASHMEMIOC, 3, size_t)
#define ASHMEM_GET_SIZE _IO(__ASHMEMIOC, 4)
#define ASHMEM_SET_PROT_MASK _IOW(__ASHMEMIOC, 5, unsigned long)

struct ashmem_pin {
    uint32_t offset;
    uint32_t len;
};
#define ASHMEM_PIN _IOW(__ASHMEMIOC, 7, struct ashmem_pin)
#define ASHMEM_UNPIN _IOW(__ASHMEMIOC, 8, struct ashmem_pin)

typedef struct native_handle {
    int version;
    int numFds;
    int numInts;
    int data[0];
} native_handle_t;

__attribute__((visibility("default")))
int property_get(const char *key, char *value, const char *default_value)
{
    if (!key || !value) return 0;
    int len = __system_property_get(key, value);
    if (len > 0) return len;
    if (default_value) {
        size_t dlen = strlen(default_value);
        if (dlen >= 92) dlen = 91;
        memcpy(value, default_value, dlen);
        value[dlen] = '\0';
        return (int)dlen;
    }
    value[0] = '\0';
    return 0;
}

__attribute__((visibility("default")))
int32_t property_get_int32(const char *key, int32_t default_value)
{
    char buf[96];
    if (property_get(key, buf, "") <= 0) return default_value;
    char *end = NULL;
    long v = strtol(buf, &end, 0);
    return (end && end != buf && *end == '\0') ? (int32_t)v : default_value;
}

__attribute__((visibility("default")))
int64_t property_get_int64(const char *key, int64_t default_value)
{
    char buf[96];
    if (property_get(key, buf, "") <= 0) return default_value;
    char *end = NULL;
    long long v = strtoll(buf, &end, 0);
    return (end && end != buf && *end == '\0') ? (int64_t)v : default_value;
}

__attribute__((visibility("default")))
int8_t property_get_bool(const char *key, int8_t default_value)
{
    char buf[96];
    if (property_get(key, buf, "") <= 0) return default_value;
    if (!strcmp(buf, "1") || !strcmp(buf, "y") || !strcmp(buf, "yes") ||
        !strcmp(buf, "on") || !strcmp(buf, "true")) return 1;
    if (!strcmp(buf, "0") || !strcmp(buf, "n") || !strcmp(buf, "no") ||
        !strcmp(buf, "off") || !strcmp(buf, "false")) return 0;
    return default_value;
}

__attribute__((visibility("default")))
int ashmem_create_region(const char *name, size_t size)
{
    int fd = open("/dev/ashmem", O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        if (name && name[0]) {
            char buf[ASHMEM_NAME_LEN];
            memset(buf, 0, sizeof(buf));
            strncpy(buf, name, sizeof(buf) - 1);
            (void)ioctl(fd, ASHMEM_SET_NAME, buf);
        }
        if (ioctl(fd, ASHMEM_SET_SIZE, size) == 0) {
            return fd;
        }
        close(fd);
    }
    fd = (int)syscall(__NR_memfd_create, (name && name[0]) ? name : "ashmem", 1u /* MFD_CLOEXEC */);
    if (fd < 0) return -1;
    if (size > 0 && ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

__attribute__((visibility("default")))
int ashmem_valid(int fd)
{
    return fd >= 0 ? 1 : 0;
}

__attribute__((visibility("default")))
int ashmem_set_prot_region(int fd, int prot)
{
    if (fd < 0) return -1;
    int rc = ioctl(fd, ASHMEM_SET_PROT_MASK, (unsigned long)prot);
    return (rc == 0 || errno == ENOTTY || errno == EINVAL) ? 0 : rc;
}

__attribute__((visibility("default")))
int ashmem_pin_region(int fd, size_t offset, size_t len)
{
    struct ashmem_pin pin = { (uint32_t)offset, (uint32_t)len };
    int rc = ioctl(fd, ASHMEM_PIN, &pin);
    return (rc >= 0 || errno == ENOTTY) ? 0 : rc;
}

__attribute__((visibility("default")))
int ashmem_unpin_region(int fd, size_t offset, size_t len)
{
    struct ashmem_pin pin = { (uint32_t)offset, (uint32_t)len };
    int rc = ioctl(fd, ASHMEM_UNPIN, &pin);
    return (rc >= 0 || errno == ENOTTY) ? 0 : rc;
}

__attribute__((visibility("default")))
int ashmem_get_size_region(int fd)
{
    int sz = ioctl(fd, ASHMEM_GET_SIZE, NULL);
    if (sz >= 0) return sz;
    off_t end = lseek(fd, 0, SEEK_END);
    return end >= 0 ? (int)end : -1;
}

__attribute__((visibility("default")))
int32_t atrace_is_ready = 1;

__attribute__((visibility("default")))
uint64_t atrace_enabled_tags = 0;

__attribute__((visibility("default")))
void atrace_setup(void) {}

__attribute__((visibility("default")))
void atrace_init(void) {}

__attribute__((visibility("default")))
void atrace_update_tags(void) {}

__attribute__((visibility("default")))
uint64_t atrace_get_enabled_tags(void) { return 0; }

__attribute__((visibility("default")))
void atrace_begin_body(const char *name) { (void)name; }

__attribute__((visibility("default")))
void atrace_end_body(void) {}

__attribute__((visibility("default")))
void atrace_async_begin_body(const char *name, int32_t cookie) { (void)name; (void)cookie; }

__attribute__((visibility("default")))
void atrace_async_end_body(const char *name, int32_t cookie) { (void)name; (void)cookie; }

__attribute__((visibility("default")))
void atrace_int_body(const char *name, int32_t value) { (void)name; (void)value; }

__attribute__((visibility("default")))
void atrace_int64_body(const char *name, int64_t value) { (void)name; (void)value; }

__attribute__((visibility("default")))
int socket_network_client_timeout(const char *host, int port, int type, int timeout, int *getaddrinfo_error)
{
    (void)timeout;
    if (getaddrinfo_error) *getaddrinfo_error = 0;
    if (!host || port < 0 || port > 65535) return -1;
    char port_str[16];
    int n = 0;
    int p = port;
    if (p == 0) {
        port_str[n++] = '0';
    } else {
        char rev[16];
        int rn = 0;
        while (p > 0 && rn < 15) { rev[rn++] = (char)('0' + (p % 10)); p /= 10; }
        while (rn > 0) port_str[n++] = rev[--rn];
    }
    port_str[n] = '\0';

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = type;
    struct addrinfo *res = NULL;
    int gai = getaddrinfo(host, port_str, &hints, &res);
    if (gai != 0) {
        if (getaddrinfo_error) *getaddrinfo_error = gai;
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

__attribute__((visibility("default")))
int socket_network_client(const char *host, int port, int type)
{
    return socket_network_client_timeout(host, port, type, 0, NULL);
}

__attribute__((visibility("default")))
native_handle_t *native_handle_init(char *storage, int numFds, int numInts)
{
    if (!storage || numFds < 0 || numInts < 0) return NULL;
    native_handle_t *h = (native_handle_t *)storage;
    h->version = (int)sizeof(native_handle_t);
    h->numFds = numFds;
    h->numInts = numInts;
    return h;
}

__attribute__((visibility("default")))
native_handle_t *native_handle_create(int numFds, int numInts)
{
    if (numFds < 0 || numInts < 0 || numFds > 1024 || numInts > 1024) return NULL;
    size_t sz = sizeof(native_handle_t) + (size_t)(numFds + numInts) * sizeof(int);
    native_handle_t *h = (native_handle_t *)malloc(sz);
    if (!h) return NULL;
    h->version = (int)sizeof(native_handle_t);
    h->numFds = numFds;
    h->numInts = numInts;
    return h;
}

__attribute__((visibility("default")))
native_handle_t *native_handle_clone(const native_handle_t *handle)
{
    if (!handle) return NULL;
    native_handle_t *clone = native_handle_create(handle->numFds, handle->numInts);
    if (!clone) return NULL;
    for (int i = 0; i < handle->numFds; i++) {
        clone->data[i] = dup(handle->data[i]);
        if (clone->data[i] < 0) {
            clone->numFds = i;
            for (int j = 0; j < i; j++) close(clone->data[j]);
            free(clone);
            return NULL;
        }
    }
    if (handle->numInts > 0) {
        memcpy(&clone->data[handle->numFds], &handle->data[handle->numFds],
               (size_t)handle->numInts * sizeof(int));
    }
    return clone;
}

__attribute__((visibility("default")))
int native_handle_close(const native_handle_t *h)
{
    if (!h || h->version != (int)sizeof(native_handle_t)) return -EINVAL;
    for (int i = 0; i < h->numFds; i++) {
        if (h->data[i] >= 0) close(h->data[i]);
    }
    return 0;
}

__attribute__((visibility("default")))
int native_handle_delete(native_handle_t *h)
{
    if (!h) return 0;
    if (h->version != (int)sizeof(native_handle_t)) return -EINVAL;
    free(h);
    return 0;
}
