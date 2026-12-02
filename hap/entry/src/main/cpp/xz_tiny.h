#pragma once

#include <cstddef>
#include <cstdint>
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

} // namespace svbox
