/* SPDX-License-Identifier: MIT */
#include "../hap/entry/src/main/cpp/gsi_extractor.h"

#include <chrono>
#include <cstdio>
#include <iostream>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: %s <gsi_file> <out_image_dir>\n", argv[0]);
        return 1;
    }
    std::string src = argv[1];
    std::string outDir = argv[2];
    std::cout << "Classify: " << svbox::ClassifyFirmwareFile(src) << "\n";

    auto t0 = std::chrono::steady_clock::now();
    svbox::GsiMetadata meta;
    std::string err;
    int lastPct = -1;
    bool ok = svbox::ExtractGsiImage(
        src, outDir, meta, err,
        [&](const svbox::GsiProgress& p) {
            if (p.percent != lastPct) {
                lastPct = p.percent;
                std::cout << "[" << p.percent << "%] (" << p.stage << ") " << p.detail << "\n";
            }
        });
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - t0).count();
    if (!ok) {
        std::cerr << "FAILED (" << ms << " ms): " << err << "\n";
        return 2;
    }
    std::cout << "SUCCESS (" << ms << " ms)\n" << meta.ToJson();
    return 0;
}
