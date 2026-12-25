// functional_grain_measure's count of the bytes allocated (grain_measure.cpp, its peak-memory check): operator new
// and delete replaced, their nothrow forms too (which a standard library may implement on malloc directly), each
// block keeping its size in a header of kHeader bytes, which keeps the alignment of std::max_align_t. In a file of its
// own, so that the compiler doesn't inline them into their callers.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {
constexpr std::size_t kHeader = std::max( alignof(std::max_align_t), sizeof(std::size_t) );
std::atomic<std::size_t> gLive{0};
std::atomic<std::size_t> gPeak{0};
} // namespace

namespace SxAllocation {
// the bytes allocated and not freed yet
std::size_t
live()
{
    return gLive.load();
}

// their peak since resetPeak()
std::size_t
peak()
{
    return gPeak.load();
}

void
resetPeak()
{
    gPeak = gLive.load();
}
} // namespace SxAllocation

void*
operator new(std::size_t n)
{
    char* block = static_cast<char*>( std::malloc(n + kHeader) );
    if (!block) {
        throw std::bad_alloc();
    }
    *reinterpret_cast<std::size_t*>(block) = n;
    const std::size_t live = gLive += n;
    std::size_t peak = gPeak.load();
    while ( live > peak && !gPeak.compare_exchange_weak(peak, live) ) {
    }

    return block + kHeader;
}

void
operator delete(void* p) noexcept
{
    if (p) {
        char* block = static_cast<char*>(p) - kHeader;
        gLive -= *reinterpret_cast<std::size_t*>(block);
        std::free(block);
    }
}

void
operator delete(void* p,
                std::size_t) noexcept
{
    operator delete(p);
}

void*
operator new(std::size_t n,
             const std::nothrow_t&) noexcept
{
    try {
        return operator new(n);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void
operator delete(void* p,
                const std::nothrow_t&) noexcept
{
    operator delete(p);
}
