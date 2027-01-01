/* SPDX-License-Identifier: MIT */
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace svbox {

struct GsiMetadata {
    int sdkInt = 0;
    std::string release;
    std::string buildId;
    std::string fingerprint;
    std::string securityPatch;
    std::string abiList;
    std::string sourceFormat; // "gsi_ext4" | "gsi_erofs" | "redroid_tar"
    std::string layout;       // "ab_sar" | "a_only"
    bool has32Bit = false;
    bool hasVendor = false;
    bool hasVndkCurrent = false;
    bool hasGms = false;
    int apexCount = 0;
    int filesExtracted = 0;
    int symlinksCreated = 0;
    int symlinksMaterialized = 0;
    int pageSizeKb = 4;       // 4 or 16
    uint64_t imageBytes = 0;

    std::string ToJson() const;
};

struct GsiProgress {
    int percent = 0;          // 0..100
    std::string stage;        // "probe" | "unpack_archive" | "extract_fs" | "extract_apex" | "finalize"
    std::string detail;
};

// Extract an Android GSI (.img, .img.xz, .img.gz, .zip containing system.img)
// into `outImageDir/rootfs`, expand all /system/apex/*.{apex,capex}, normalize
// A/B vs A-only layout, inspect build.prop metadata, and write `image_meta.json`
// and `.ready` in `outImageDir`.
bool ExtractGsiImage(const std::string& srcPath,
                     const std::string& outImageDir,
                     GsiMetadata& metaOut,
                     std::string& errOut,
                     const std::function<void(const GsiProgress&)>& onProgress = nullptr,
                     const std::atomic<bool>* cancelFlag = nullptr);

// Introspect an already-extracted Android rootfs directory (works for both GSI
// and Redroid rootfs trees) without modifying any files.
bool IntrospectRootfs(const std::string& rootfsDir,
                      GsiMetadata& metaOut,
                      std::string& errOut);

// Quick magic-byte classification of a candidate firmware file.
// Returns: "gsi_img" | "gsi_sparse" | "gsi_xz" | "gsi_zip" | "gsi_gz" | "tar_gz" | "tar" | "unknown"
std::string ClassifyFirmwareFile(const std::string& filePath);

} // namespace svbox
