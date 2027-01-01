/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

/*
 * The buffer pool of the GPU layer's backends whose release of a buffer may wait for the device (doc/gpu-layer.md,
 * Section 4.3): OpenCL's (NVIDIA's clReleaseMemObject) and SYCL's (sycl::free); and the bound of what a pool keeps, CUDA's
 * too. Internal to the components GPU, GPU_CUDA and GPU_SYCL, not for plug-ins.
 */

#ifndef openfx_supportext_ofxsGPUPool_h
#define openfx_supportext_ofxsGPUPool_h

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <list>
#include <mutex>
#include <utility>
#include <vector>

namespace OFX {
namespace GPUDetail {
/// The bytes that a pool keeps for reuse at most (Section 4.3): the larger of 256 MB and twice the largest working set of
/// a render, and at most 1/8 of the device's memory
inline std::uint64_t
poolCap(std::size_t largestSet,
        std::uint64_t deviceMemory)
{
    return (std::min<std::uint64_t>)( (std::max)(std::size_t(256) << 20, 2 * largestSet), deviceMemory / 8 );
}

/// The buffers of the finished renders, per context, for the later renders on the same queue to reuse instead of
/// allocating (Section 4.3): a release of a buffer that waited for the device's queued work, the host's included, at a
/// later render's start would make that render wait for the host's work. The sizes are rounded up to classes 2^(1/2)
/// apart, so that renders whose windows vary reuse the same buffers. A context's pool keeps at most the larger of
/// 256 MB and twice the largest working set of a render seen on it, and at most 1/8 of the device's memory; past that,
/// the oldest buffers are released, which may wait. ofxsGPUPurge(), the last ofxsGPUUnload() and an allocation, a write
/// or a launch that fails for want of memory release them all. The releases happen after the mutex is unlocked, as for
/// the submissions. Context is compared with ==; Buffer is movable, releases its buffer when destroyed, and has the
/// members queue (compared with ==), flags and bytes (its size class).
template <class Context, class Buffer>
class BufferPool
{
public:
    /// the size of the class of bytes: the smallest of 2^n and 2^n * 2^(1/2) (rounded up to 256 bytes) that holds it
    static std::size_t sizeClass(std::size_t bytes)
    {
        std::size_t p = 256;
        while ( p < bytes && p <= (std::numeric_limits<std::size_t>::max() >> 1) ) {
            p <<= 1;
        }
        if (p < bytes) {
            return bytes;
        }
        // (between p/2 and p: p/2 * 2^(1/2), 181/128 = 1.4140625 being 2^(1/2) rounded down to 1/128, then up to 256 bytes)
        const std::size_t mid = ( (p / 256 * 181 + 255) / 256 ) * 256;

        return (p > 256 && mid >= bytes) ? mid : p;
    }

    /// moves to *out a buffer of the context and queue, of flags and exactly bytes (a size class): false if there is none
    template <class Queue, class Flags>
    bool take(const Context& context,
              const Queue& queue,
              Flags flags,
              std::size_t bytes,
              Buffer* out)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        Free* f = find(context);
        if (!f) {
            return false;
        }
        std::deque<Buffer>& list = f->buffers;
        for (auto it = list.rbegin(); it != list.rend(); ++it) { // (the newest first)
            if ( (it->queue == queue) && (it->flags == flags) && (it->bytes == bytes) ) {
                *out = std::move(*it);
                list.erase(std::next(it).base());
                f->total -= out->bytes;

                return true;
            }
        }

        return false;
    }

    /// keeps the buffers of a render whose commands have all completed, and whose working set was workingSet bytes, on
    /// a device whose memory is deviceMemory bytes
    void give(const Context& context,
              std::vector<Buffer> buffers,
              std::size_t workingSet,
              std::uint64_t deviceMemory)
    {
        std::vector<Buffer> evicted; // destroyed after the lock is released
        {
            std::lock_guard<std::mutex> lock(_mutex);
            Free* f = find(context);
            if (!f) {
                _free.emplace_back( context, Free() );
                f = &_free.back().second;
            }
            f->largestSet = (std::max)(f->largestSet, workingSet);
            for (Buffer& b : buffers) {
                f->total += b.bytes;
                f->buffers.push_back( std::move(b) );
            }
            const std::uint64_t cap = poolCap(f->largestSet, deviceMemory);
            while ( (f->total > cap) && !f->buffers.empty() ) {
                f->total -= f->buffers.front().bytes;
                evicted.push_back( std::move( f->buffers.front() ) );
                f->buffers.pop_front();
            }
            _evictions += evicted.size();
            _peakKept = (std::max)(_peakKept, bytesLocked());
        }
    }

    /// releases every buffer of the context (an allocation, a write or a launch that failed for want of memory)
    void clear(const Context& context)
    {
        std::list<std::pair<Context, Free> > released; // destroyed after the lock is released
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto it = _free.begin(); it != _free.end(); ++it) {
                if (it->first == context) {
                    released.splice(released.end(), _free, it);
                    break;
                }
            }
        }
    }

    /// releases every buffer of every context
    void clear()
    {
        std::list<std::pair<Context, Free> > released; // destroyed after the lock is released
        {
            std::lock_guard<std::mutex> lock(_mutex);
            released.swap(_free);
            _peakKept = 0;
        }
    }

    /// the bytes kept, the evictions past the cap, and the largest total kept since the last clear() of every context
    /// (for the tests)
    std::size_t bytes() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        return bytesLocked();
    }

    std::size_t evictions() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        return _evictions;
    }

    std::size_t peakKept() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        return _peakKept;
    }

private:
    struct Free
    {
        std::deque<Buffer> buffers; // the oldest first
        std::size_t total = 0;
        std::size_t largestSet = 0;
    };

    // the context's buffers, or null (with _mutex held)
    Free* find(const Context& context)
    {
        for (auto& c : _free) {
            if (c.first == context) {
                return &c.second;
            }
        }

        return nullptr;
    }

    // the bytes of every context (with _mutex held)
    std::size_t bytesLocked() const
    {
        std::size_t n = 0;
        for (const auto& c : _free) {
            n += c.second.total;
        }

        return n;
    }

    mutable std::mutex _mutex;
    // (a few contexts: a linear search; a list, whose nodes move without copying the buffers: std::deque's move
    // constructor may throw, so a vector of them would copy when it grows)
    std::list<std::pair<Context, Free> > _free;
    std::size_t _evictions = 0;
    std::size_t _peakKept = 0; // (the buffers in use are not counted)
};
} // namespace GPUDetail
} // namespace OFX

#endif // openfx_supportext_ofxsGPUPool_h
