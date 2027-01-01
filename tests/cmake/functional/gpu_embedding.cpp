// functional_gpu_embedding: what supportext_gpu_kernels() embeds (cmake/SupportExtGPUKernels.cmake, doc/gpu-layer.md
// Section 5) decompresses to the files it was made from, byte for byte, and damaged data never does: it is refused,
// without a crash (the sanitizers' builds check the reads and writes). CMakeLists.txt makes the files of SX_EMBED_DIR
// and runs the script on them: sizes around those of a word and of deflate's stored blocks, one byte (a block of
// deflate's fixed codes), long repeats past deflate's window of 32 kB, and data that doesn't compress.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "SxCheck.h"
#include "gpu_embedded.h"

using SxCheck::check;

#define SX_EMBED(n) namespace OFX { namespace GPUKernels { extern const ::OFX::GPUKernelSource sxEmbed ## n; } }
SX_EMBED(0)
SX_EMBED(1)
SX_EMBED(2)
SX_EMBED(3)

namespace {
struct Case
{
    std::string name;
    OFX::GPUEmbedded embedded;
    std::string bytes;
};

std::string
fileBytes(const std::string& name)
{
    std::ifstream f(std::string(SX_EMBED_DIR "/") + name, std::ios::binary);

    return std::string( std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() );
}

// e decompresses to bytes, or is refused: never anything else
bool
refused(const OFX::GPUEmbedded& e,
        const std::string& bytes,
        const std::string& what)
{
    std::string got;
    if ( !OFX::GPUDetail::decompress(e, &got) ) {
        return true;
    }
    if (got != bytes) {
        check(false, what + ": damaged data accepted");
    }

    return false;
}

void
checkDamage(const Case& c)
{
    const OFX::GPUEmbedded& e = c.embedded;
    const std::size_t step = e.compressedSize / 100 + 1; // about 100 places of each

    // cut short: in an array of its own, so that a read past its end is one of the sanitizers' errors
    for (std::size_t n = 0; n < e.compressedSize; n += step) {
        const std::vector<unsigned long long> words( e.words, e.words + (n + 7) / 8 );
        check(refused({ words.empty() ? e.words : words.data(), n, e.size, e.crc32 }, c.bytes, c.name),
              c.name + ": cut to " + std::to_string(n) + " bytes, refused");
    }
    // one bit changed: refused, but for the few bits that deflate ignores, which change nothing
    std::vector<unsigned long long> words( e.words, e.words + (e.compressedSize + 7) / 8 );
    std::size_t flips = 0, kept = 0;
    for (std::size_t i = 0; i < e.compressedSize; i += step) {
        for (int bit = 0; bit < 8; ++bit) {
            const unsigned long long mask = 1ull << (8 * (i % 8) + bit);
            words[i / 8] ^= mask;
            ++flips;
            kept += refused({ words.data(), e.compressedSize, e.size, e.crc32 }, c.bytes, c.name) ? 0 : 1;
            words[i / 8] ^= mask;
        }
    }
    check(kept < 16 && kept < flips, c.name + ": a changed bit is refused (" + std::to_string(kept) + " of " +
          std::to_string(flips) + " change nothing)");
    // another size or CRC-32, or bytes after the stream
    check(refused({ e.words, e.compressedSize, e.size + 1, e.crc32 }, c.bytes, c.name), c.name + ": a larger size is refused");
    check(refused({ e.words, e.compressedSize, e.size - 1, e.crc32 }, c.bytes, c.name), c.name + ": a smaller size is refused");
    check(refused({ e.words, e.compressedSize, 0, e.crc32 }, c.bytes, c.name), c.name + ": no size is refused");
    check(refused({ e.words, e.compressedSize, e.size, e.crc32 ^ 1u }, c.bytes, c.name), c.name + ": another CRC-32 is refused");
    words.push_back(0);
    check(refused({ words.data(), e.compressedSize + 1, e.size, e.crc32 }, c.bytes, c.name), c.name + ": a byte too many is refused");
}
} // namespace

int
main()
{
    std::vector<Case> cases;
    const OFX::GPUKernelSource* const sources[] = { &OFX::GPUKernels::sxEmbed0, &OFX::GPUKernels::sxEmbed1,
                                                    &OFX::GPUKernels::sxEmbed2, &OFX::GPUKernels::sxEmbed3 };
    for (std::size_t i = 0; i < 4; ++i) {
        const std::string n = std::to_string(i);
        cases.push_back({ "cuda" + n, sources[i]->binaries->cuda, fileBytes("cuda" + n) });
        cases.push_back({ "hip" + n, sources[i]->binaries->hip, fileBytes("hip" + n) });
    }
    // the text: after its #line directive, the source with its characters that CMake treats specially
    // (without the CRs that CMake writes on Windows, which the script removes)
    std::string text = fileBytes("text.h");
    text.erase( std::remove(text.begin(), text.end(), '\r'), text.end() );
    cases.push_back({ "text", sources[0]->text, "#line 1 \"text.h\"\n" + text });
    const SxGPU::StoredText stored("a stored block");
    cases.push_back({ "stored", stored.embedded(), "a stored block" });

    // the first decompressions of the process, by 8 threads at once
    std::atomic<int> wrong(0);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (const Case& c : cases) {
                std::string got;
                if (!OFX::GPUDetail::decompress(c.embedded, &got) || got != c.bytes) {
                    ++wrong;
                }
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    check(wrong == 0, "8 threads decompress every case: " + std::to_string(wrong) + " wrong");

    for (const Case& c : cases) {
        std::string got = "old";
        check(!c.bytes.empty() && c.embedded.size == c.bytes.size(), c.name + ": the size of its file");
        check(OFX::GPUDetail::decompress(c.embedded, &got) && got == c.bytes, c.name + ": the bytes of its file");
        check(got.c_str()[got.size()] == '\0', c.name + ": a NUL after them");
        std::printf("%s: %zu bytes in %zu\n", c.name.c_str(), c.embedded.size, c.embedded.compressedSize);
        checkDamage(c);
    }
    // no memory for the size: an exception, which the layer turns into kOfxStatGPUOutOfMemory
    bool thrown = false;
    try {
        std::string got;
        OFX::GPUDetail::decompress({ stored.embedded().words, stored.embedded().compressedSize,
                                     (std::numeric_limits<std::size_t>::max)(), 0u }, &got);
    } catch (const std::length_error&) {
        thrown = true;
    }
    check(thrown, "a size that no string has: an exception");

    return SxCheck::summary("gpu embedding");
}
