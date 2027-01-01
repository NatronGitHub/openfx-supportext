// A text as supportext_gpu_kernels() embeds one (OFX::GPUEmbedded, doc/gpu-layer.md Section 5), made at run time: a
// deflate stream of one stored block (RFC 1951, Section 3.2.4), for the tests' sources that no build step could embed
#ifndef gpu_embedded_h
#define gpu_embedded_h

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "ofxsGPUKernelSource.h"

namespace SxGPU {
class StoredText
{
public:
    explicit StoredText(const std::string& text) // at most 65535 bytes
    {
        const unsigned int n = static_cast<unsigned int>( text.size() );
        std::string s("\1"); // the last block, stored
        for (unsigned int v : { n, ~n }) {
            s += static_cast<char>(v & 255);
            s += static_cast<char>( (v >> 8) & 255 );
        }
        s += text;
        _words.resize( (s.size() + 7) / 8 );
        std::memcpy( _words.data(), s.data(), s.size() );
        unsigned int crc = 0xffffffffu; // (RFC 1952, one bit at a time: not the layer's code)
        for (char c : text) {
            crc ^= static_cast<unsigned char>(c);
            for (int k = 0; k < 8; ++k) {
                crc = (crc >> 1) ^ ( (crc & 1) ? 0xedb88320u : 0u );
            }
        }
        _embedded = { _words.data(), s.size(), text.size(), ~crc };
    }

    StoredText(const StoredText&) = delete; // (_embedded points into _words)
    StoredText& operator=(const StoredText&) = delete;

    const OFX::GPUEmbedded& embedded() const { return _embedded; }

private:
    std::vector<unsigned long long> _words;
    OFX::GPUEmbedded _embedded{};
};
} // namespace SxGPU

#endif
