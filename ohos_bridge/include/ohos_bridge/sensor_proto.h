/* SPDX-License-Identifier: MIT */
/* Binary IPC protocol between HarmonyOS host SensorBridge (/ipc/sensors.sock)
 * and Android 14 guest svbox-sensors-service (ISensors/default AIDL V2 HAL). */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SVBOX_SENS_MAGIC 0x53454E53u /* 'SENS' */

/* Guest -> Host commands */
#define SVBOX_SENS_CMD_ACTIVATE 1u
#define SVBOX_SENS_CMD_BATCH    2u

/* Host -> Guest message kinds */
#define SVBOX_SENS_KIND_SAMPLE  1u
#define SVBOX_SENS_KIND_STATUS  2u

/* Android HAL sensor handles exposed by svbox-sensors-service */
#define SVBOX_SENS_HANDLE_ACCEL        1
#define SVBOX_SENS_HANDLE_MAG          2
#define SVBOX_SENS_HANDLE_GYRO         3
#define SVBOX_SENS_HANDLE_LIGHT        4
#define SVBOX_SENS_HANDLE_PROXIMITY    5
#define SVBOX_SENS_HANDLE_GRAVITY      6
#define SVBOX_SENS_HANDLE_LINEAR_ACCEL 7
#define SVBOX_SENS_HANDLE_GAME_ROT_VEC 8
#define SVBOX_SENS_HANDLE_MAX          8

typedef struct SvboxSensorCmd {
    uint32_t magic;      /* SVBOX_SENS_MAGIC */
    uint16_t cmd;        /* SVBOX_SENS_CMD_* */
    uint16_t reserved;
    int32_t  handle;     /* 1..8, or 0 for reset-all on ACTIVATE(enabled=0) */
    int32_t  enabled;    /* 0/1 for ACTIVATE */
    int64_t  period_ns;  /* desired sampling period in ns */
} SvboxSensorCmd;

typedef struct SvboxSensorSample {
    uint32_t magic;        /* SVBOX_SENS_MAGIC */
    uint16_t kind;         /* SVBOX_SENS_KIND_* */
    uint16_t accuracy;     /* 0..3 */
    int32_t  handle;       /* 1..8 for SAMPLE; hardware availability bitmask for STATUS */
    int32_t  flags;        /* reserved */
    int64_t  timestamp_ns; /* boottime ns */
    float    v[4];         /* x, y, z, w (or scalar in v[0]) */
} SvboxSensorSample;

#ifdef __cplusplus
}
#endif
