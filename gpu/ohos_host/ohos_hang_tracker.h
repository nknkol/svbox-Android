#pragma once

#include <atomic>
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

void svbox_hang_watchdog_start(void);
void svbox_hang_watchdog_stop(void);

void svbox_hang_thread_set_info(const char* name, uint64_t puid);
void svbox_hang_thread_unregister(void);

void svbox_hang_enter(const char* dec, uint32_t opcode);
void svbox_hang_leave(void);
void svbox_hang_set_op(uint32_t opcode);
void svbox_hang_set_stage(const char* stage);

void svbox_hang_lock_acquired(int lockId, const char* site);
void svbox_hang_lock_released(int lockId);

void svbox_hang_record_gl(const char* kind, uint32_t prog, uint32_t fbo,
                          uint32_t a, uint32_t b, uint32_t c);
uint32_t svbox_hang_dump_thread_history(const char* reason);
size_t svbox_hang_collect_gl_progs(uint32_t* outProgs, size_t maxProgs);

#ifdef __cplusplus
}

namespace svbox_hang {

enum LockId : int {
    kGraphicsDriverLock = 0,
    kFrameBufferLock = 1,
    kGrallocSyncLock = 2,
};

struct Scope {
    explicit Scope(const char* dec, uint32_t opcode = 0) {
        svbox_hang_enter(dec, opcode);
    }
    ~Scope() {
        svbox_hang_leave();
    }
};

struct StageScope {
    explicit StageScope(const char* stage) {
        svbox_hang_set_stage(stage);
    }
    ~StageScope() {
        svbox_hang_set_stage(nullptr);
    }
};

struct LockOwnerScope {
    int id;
    LockOwnerScope(int lockId, const char* site) : id(lockId) {
        svbox_hang_lock_acquired(id, site);
    }
    ~LockOwnerScope() {
        svbox_hang_lock_released(id);
    }
};

}  // namespace svbox_hang
#endif
