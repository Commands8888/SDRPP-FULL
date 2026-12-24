#include <utils/gzip.h>
#include <algorithm>

#include <limits>
#include <zlib.h>

namespace gzip {
    bool isGzip(const void* data, size_t len) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        return len >= 2 && bytes[0] == 0x1f && bytes[1] == 0x8b;
    }

    bool gunzip(const void* data, size_t len, std::string& out, size_t maxOut) {
        out.clear();
        if ((!data && len != 0) || len > (size_t)std::numeric_limits<uInt>::max()) { return false; }

        z_stream stream{};
        if (inflateInit2(&stream, 32 + MAX_WBITS) != Z_OK) { return false; }
        stream.next_in = const_cast<Bytef*>(static_cast<const Bytef*>(data));
        stream.avail_in = (uInt)len;

        char chunk[16384];
        int result = Z_OK;
        while (result != Z_STREAM_END) {
            stream.next_out = reinterpret_cast<Bytef*>(chunk);
            stream.avail_out = (uInt)sizeof(chunk);
            result = inflate(&stream, Z_NO_FLUSH);
            if (result != Z_OK && result != Z_STREAM_END) { break; }

            const size_t produced = sizeof(chunk) - stream.avail_out;
            if (produced > maxOut - (std::min)(out.size(), maxOut)) {
                result = Z_MEM_ERROR;
                break;
            }
            out.append(chunk, produced);

            if (result == Z_OK && stream.avail_in == 0 && stream.avail_out != 0) {
                result = Z_DATA_ERROR;
                break;
            }
        }
        inflateEnd(&stream);
        if (result != Z_STREAM_END) {
            out.clear();
            return false;
        }
        return true;
    }
}
