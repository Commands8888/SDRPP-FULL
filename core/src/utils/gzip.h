#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace gzip {
    bool isGzip(const void* data, size_t len);
    // Inflate a gzip or zlib stream. False on malformed, truncated or
    // oversized input; out is cleared on failure.
    bool gunzip(const void* data, size_t len, std::string& out, size_t maxOut = 4 * 1024 * 1024);
}
