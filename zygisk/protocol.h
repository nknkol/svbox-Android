/* SPDX-License-Identifier: MIT */
/* Shared IPC protocol between libsvbox_zygisk.so and svbox-zygiskd. */
#pragma once

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#define SVBOX_ZYGISK_SOCK_PATH "/dev/socket/svbox_zygiskd"

enum SvboxZygiskReq : uint32_t {
    ZYGISK_REQ_GET_INFO = 1,
    ZYGISK_REQ_GET_MOD_DIR = 2,
    ZYGISK_REQ_CONNECT_COMPANION = 3,
    ZYGISK_REQ_PING = 4,
};

enum SvboxZygiskFlags : uint32_t {
    ZYGISK_FLAG_PROCESS_GRANTED_ROOT = (1u << 0),
    ZYGISK_FLAG_PROCESS_ON_DENYLIST  = (1u << 1),
    ZYGISK_FLAG_PROCESS_IS_MANAGER   = (1u << 30),
    ZYGISK_PRIVATE_FLAGS_MASK        = (1u << 30),
};

struct SvboxGetInfoReq {
    uint32_t op;
    int32_t  uid;
    uint32_t proc_len;
};

struct SvboxGetInfoResp {
    uint32_t info_flags;
    uint32_t mod_count;
};

struct SvboxModReq {
    uint32_t op;
    int32_t  mod_idx;
};

static inline bool zygisk_send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

static inline bool zygisk_recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = static_cast<uint8_t *>(buf);
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

static inline bool zygisk_send_fds_chunk(int sock, const int *fds, size_t count) {
    if (count == 0) return true;
    uint8_t dummy = static_cast<uint8_t>(count);
    struct iovec iov = { &dummy, 1 };
    std::vector<uint8_t> cbuf(CMSG_SPACE(sizeof(int) * count), 0);
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf.data();
    msg.msg_controllen = cbuf.size();
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int) * count);
    memcpy(CMSG_DATA(cmsg), fds, sizeof(int) * count);
    for (;;) {
        ssize_t n = sendmsg(sock, &msg, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        return n == 1;
    }
}

static inline bool zygisk_send_fds(int sock, const std::vector<int> &fds) {
    constexpr size_t kChunk = 16;
    for (size_t off = 0; off < fds.size(); off += kChunk) {
        size_t n = fds.size() - off;
        if (n > kChunk) n = kChunk;
        if (!zygisk_send_fds_chunk(sock, fds.data() + off, n)) return false;
    }
    return true;
}

static inline bool zygisk_recv_fds(int sock, size_t total, std::vector<int> &out) {
    out.clear();
    out.reserve(total);
    constexpr size_t kChunk = 16;
    while (out.size() < total) {
        size_t want = total - out.size();
        if (want > kChunk) want = kChunk;
        uint8_t dummy = 0;
        struct iovec iov = { &dummy, 1 };
        std::vector<uint8_t> cbuf(CMSG_SPACE(sizeof(int) * kChunk), 0);
        struct msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = cbuf.data();
        msg.msg_controllen = cbuf.size();
        ssize_t n = -1;
        do {
            n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        } while (n < 0 && errno == EINTR);
        if (n <= 0) {
            for (int fd : out) close(fd);
            out.clear();
            return false;
        }
        size_t got = 0;
        for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
                size_t nf = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                const int *rfds = reinterpret_cast<const int *>(CMSG_DATA(cmsg));
                for (size_t i = 0; i < nf; ++i) {
                    out.push_back(rfds[i]);
                    ++got;
                }
            }
        }
        if (got == 0) {
            for (int fd : out) close(fd);
            out.clear();
            return false;
        }
    }
    return out.size() == total;
}

static inline int zygisk_connect_daemon() {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sun{};
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, SVBOX_ZYGISK_SOCK_PATH, sizeof(sun.sun_path) - 1);
    if (connect(fd, reinterpret_cast<struct sockaddr *>(&sun), sizeof(sun)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}
