/* SPDX-License-Identifier: MIT */
/* Shared binary IPC protocol between Android 14 Camera Provider HAL
 * (svbox-camera-service) and HarmonyOS Camera Kit host bridge (CameraBridge).
 *
 * Transport: AF_UNIX SOCK_STREAM (/ipc/camera.sock) + SCM_RIGHTS shared memfd
 * for zero-socket-copy NV21 preview frames and JPEG still captures. */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SVBOX_CAM_MAGIC       0x4D414353u /* "SCAM" */
#define SVBOX_CAM_VERSION     1u

/* Facing values (matching Android ANDROID_LENS_FACING_*) */
#define SVBOX_CAM_FACING_FRONT    0u
#define SVBOX_CAM_FACING_BACK     1u
#define SVBOX_CAM_FACING_EXTERNAL 2u

/* Pixel formats stored in shared memfd slots (tightly packed, stride == width) */
#define SVBOX_CAM_FMT_NV21    1u /* Y (w*h) + interleaved VU (w*h/2) */
#define SVBOX_CAM_FMT_NV12    2u /* Y (w*h) + interleaved UV (w*h/2) */
#define SVBOX_CAM_FMT_JPEG    3u /* Baseline JPEG bytes */

/* Shared frame ring geometry (sparse anonymous file: only touched pages use RAM) */
#define SVBOX_CAM_RING_SLOTS  4u
#define SVBOX_CAM_JPEG_SLOT   3u /* Dedicated slot for JPEG still capture */
#define SVBOX_CAM_LIVE_SLOTS  3u /* Slots 0..2 rotate for live NV21 frames */
#define SVBOX_CAM_SLOT_BYTES  (8u * 1024u * 1024u) /* 8 MiB/slot */
#define SVBOX_CAM_SHM_BYTES   (SVBOX_CAM_RING_SLOTS * SVBOX_CAM_SLOT_BYTES)

#define SVBOX_CAM_MAX_CAMERAS 4u
#define SVBOX_CAM_MAX_SIZES   6u

/* Commands */
#define SVBOX_CAM_CMD_LIST      1u
#define SVBOX_CAM_CMD_OPEN      2u
#define SVBOX_CAM_CMD_GET_FRAME 3u
#define SVBOX_CAM_CMD_GET_JPEG  4u
#define SVBOX_CAM_CMD_CLOSE     5u

typedef struct SvboxCamReq {
    uint32_t magic;
    uint32_t cmd;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
    uint32_t arg3;
} SvboxCamReq;

typedef struct SvboxCamInfo {
    uint32_t camera_idx;
    uint32_t facing;       /* SVBOX_CAM_FACING_* */
    uint32_t orientation;  /* Sensor orientation: 0, 90, 180, 270 */
    uint32_t native_w;
    uint32_t native_h;
    uint32_t num_sizes;
    uint32_t widths[SVBOX_CAM_MAX_SIZES];
    uint32_t heights[SVBOX_CAM_MAX_SIZES];
    char     name[32];
} SvboxCamInfo;

typedef struct SvboxCamResp {
    uint32_t magic;
    int32_t  status;       /* 0 = OK, < 0 = negative errno */
    uint32_t count;        /* LIST: camera count; OPEN/GET_FRAME/GET_JPEG: slot_idx */
    uint32_t width;
    uint32_t height;
    uint32_t pixfmt;       /* SVBOX_CAM_FMT_* */
    uint32_t data_bytes;   /* Valid byte length in slot (or shm_bytes for OPEN) */
    uint32_t seq;          /* Monotonic frame sequence number */
    uint32_t is_real;      /* 1 = live OH_Camera hardware, 0 = synthetic fallback */
    uint32_t perm_denied;  /* 1 = ohos.permission.CAMERA denied */
    int64_t  timestamp_ns; /* CLOCK_BOOTTIME / CLOCK_MONOTONIC frame timestamp */
} SvboxCamResp;

#ifdef __cplusplus
}
#endif
