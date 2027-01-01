#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace svbox {

// Self-contained, zero-dependency XZ (LZMA2) decompressor.
// Returns true on success and fills `out`; returns false and sets `err` on failure.
bool DecompressXz(const uint8_t* src,
                  size_t srcLen,
                  std::vector<uint8_t>& out,
                  std::string& err,
                  size_t maxOutBytes = 64u * 1024u * 1024u);

// Streaming file-to-file XZ (LZMA2) decompressor for multi-GB GSI images (.img.xz).
// Uses a bounded ring-buffer dictionary (<= 128 MiB) so peak memory stays small.
bool DecompressXzFile(const std::string& inPath,
                      const std::string& outPath,
                      std::string& err,
                      const std::function<void(uint64_t inDone, uint64_t inTotal)>& onProgress = nullptr,
                      const std::function<bool()>& shouldCancel = nullptr,
                      uint64_t maxOutBytes = 16ull * 1024ull * 1024ull * 1024ull);

} // namespace svbox
