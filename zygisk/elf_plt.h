/* SPDX-License-Identifier: MIT */
/* Self-contained AArch64 Android ELF GOT/PLT hooker (DT_JMPREL + DT_RELA + DT_ANDROID_RELA APS2). */
#pragma once

#include <stdint.h>
#include <sys/types.h>
#include <string>
#include <vector>

namespace svbox_plt {

struct MapInfo {
    uintptr_t start = 0;
    uintptr_t end = 0;
    int perms = 0;
    bool is_private = false;
    uintptr_t offset = 0;
    dev_t dev = 0;
    ino_t inode = 0;
    std::string path;

    static std::vector<MapInfo> Scan(const char *pid = "self");
};

bool RegisterHook(dev_t dev, ino_t inode, const std::string &symbol, void *callback, void **backup);
bool CommitHook();

} // namespace svbox_plt
