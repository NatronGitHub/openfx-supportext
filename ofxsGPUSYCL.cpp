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
 * The SYCL backend of SupportExt's GPU layer (doc/gpu-layer.md, Section 6.7): the component GPU_SYCL, compiled by the
 * SYCL compiler (AdaptiveCpp) with the kernels, which supportext_gpu_kernels() compiles into the plug-in with it
 * (gpu/ofxsGPUCompatSYCL.h). The host passes an in-order sycl::queue*, whose images are USM device pointers of its
 * context. SYCL has no render properties in OFX: the layer declares the provisional ones of ofxsGPUProvisional.h, only
 * where OFXS_GPU_PROVISIONAL_APIS is defined. Not for plug-ins.
 *
 * As on OpenCL, the render's buffers go to a pool once its last command has completed (ofxsGPUPool.h): sycl::free
 * waits until the device has run its queued work (Section 6.7), so a render never frees one. The parameter blocks
 * and tables reach the device through an upload kernel that takes them by value, since a copy from host memory needs
 * that memory until the copy has run. A render's submission is its last command's event, polled without waiting; SYCL
 * events carry no error, so a kernel's fault reaches the host through its queue's asynchronous handler only. The last
 * ofxsGPUUnload() waits for the renders still queued: AdaptiveCpp's runtime holds and calls their kernel launchers,
 * code of the plug-in's binary, until they have run (Section 6.7).
 */

#ifndef OFXS_GPU_PROVISIONAL_APIS
#error "ofxsGPUSYCL.cpp (GPU_SYCL): OFX has no SYCL properties yet; define OFXS_GPU_PROVISIONAL_APIS"
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <sycl/sycl.hpp>

#include "ofxsGPU.h"
#include "ofxsGPUBackend.h"
#include "ofxsGPUPool.h"

namespace OFX {
namespace GPUDetail {
namespace {
[[noreturn]] void
fail(const std::string& message)
{
    throw GPUError(kOfxStatGPURenderFailed, message);
}

[[noreturn]] void
failOutOfMemory(const std::string& message)
{
    throw GPUError(kOfxStatGPUOutOfMemory, message);
}

// a sycl::exception of a submission: kOfxStatGPUOutOfMemory for a shortage of memory (Section 7)
[[noreturn]] void
failWith(const sycl::exception& e,
         const std::string& what)
{
    const bool memory = (e.code() == sycl::errc::memory_allocation);

    throw GPUError(memory ? kOfxStatGPUOutOfMemory : kOfxStatGPURenderFailed, what + ": SYCL error " + e.what());
}

std::atomic<unsigned long> gBuilds(0);
std::atomic<int> gAllocationFailures(0); // for the tests: failSYCLAllocations()

bool
takeFailure(std::atomic<int>& n)
{
    int k = n.load();
    while ( (k > 0) && !n.compare_exchange_weak(k, k - 1) ) {
    }

    return k > 0;
}

struct DeviceInfo
{
    sycl::device device;
    bool ok = false;
    std::string name;
    std::string error;
    std::uint64_t maxAllocation = 0;
    std::uint64_t memory = 0;
};

// the kernels of a source, per device: the table that the SYCL compiler built with the plug-in (a source without one,
// built without the component GPU_SYCL, fails, and is remembered)
struct TableEntry
{
    sycl::device device;
    std::string sha256;
    const GPUSYCLKernels* table = nullptr;
};

struct Cache
{
    std::mutex mutex;
    std::vector<DeviceInfo> devices; // (a few: linear searches)
    std::vector<TableEntry> tables;
};

Cache&
cache()
{
    static auto* c = new Cache; // never destroyed: released at the last ofxsGPUUnload(), not at exit

    return *c;
}

// a device buffer of the layer's, with what the pool needs to reuse it; freed when destroyed (sycl::free may wait)
struct Buffer
{
    void* ptr = nullptr;
    sycl::context context;
    sycl::queue queue; // the queue of its last commands
    int flags = 0; // (one kind of buffer)
    std::size_t bytes = 0; // its size class (BufferPool::sizeClass())

    Buffer(void* p,
           const sycl::queue& q,
           std::size_t b)
        : ptr(p)
        , context( q.get_context() )
        , queue(q)
        , bytes(b)
    {
    }

    Buffer(Buffer&& o) noexcept
        : ptr(o.ptr)
        , context( std::move(o.context) )
        , queue( std::move(o.queue) )
        , flags(o.flags)
        , bytes(o.bytes)
    {
        o.ptr = nullptr;
    }

    Buffer& operator=(Buffer&& o) noexcept
    {
        if (this != &o) {
            release();
            ptr = o.ptr;
            context = std::move(o.context);
            queue = std::move(o.queue);
            flags = o.flags;
            bytes = o.bytes;
            o.ptr = nullptr;
        }

        return *this;
    }

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    ~Buffer() { release(); }

private:
    void release() noexcept
    {
        if (ptr) {
            try {
                sycl::free(ptr, context);
            } catch (...) {
            }
            ptr = nullptr;
        }
    }
};

using Pool = BufferPool<sycl::context, Buffer>;

Pool&
pool()
{
    static auto* p = new Pool; // never destroyed: released at the last ofxsGPUUnload()

    return *p;
}

// a past render (Section 7): its last command's event and its buffers, which go to the pool once it has completed
struct Submission
{
    sycl::event event;
    std::vector<Buffer> buffers;
    std::size_t workingSet = 0;
    std::uint64_t memory = 0;
};

Submissions<Submission>&
submissions()
{
    static auto* s = new Submissions<Submission>; // never destroyed: released at the last ofxsGPUUnload()

    return *s;
}

// polls a render's event without waiting: true once it has completed (its buffers then go to the pool); SYCL events
// carry no error status
bool
done(Submission& s)
{
    try {
        using sycl::info::event_command_status;
        if (s.event.get_info<sycl::info::event::command_execution_status>() != event_command_status::complete) {
            return false;
        }
    } catch (...) {
        return true; // (an event that can't be queried: released)
    }
    if ( !s.buffers.empty() ) {
        const sycl::context c = s.buffers.front().context;
        pool().give( c, std::move(s.buffers), s.workingSet, s.memory );
        s.buffers.clear();
    }

    return true;
}

// at the last ofxsGPUUnload(): waits until a render still queued has run, since its kernel launchers are code of the
// plug-in's binary, which AdaptiveCpp's runtime holds and may call until then (Section 6.7)
void
drop(Submission& s)
{
    try {
        s.event.wait();
    } catch (...) {
    }
}

void
logFailedKeep() noexcept
{
    try {
        logOnce("sycl-keep", "out of memory: a SYCL render's buffers are released now, which may wait");
    } catch (...) {
    }
}

// the words of one upload launch, which the kernel takes by value: with the destination pointer and the count, its
// arguments stay under the 4 KB that every CUDA device takes, for SYCL implementations that launch through CUDA
constexpr std::size_t kUploadWords = 960;

struct UploadWords
{
    unsigned int w[kUploadWords];
};

DeviceInfo
checkDevice(const sycl::device& d)
{
    DeviceInfo info;
    info.device = d;
    try {
        info.name = d.get_info<sycl::info::device::name>();
        if ( !d.has(sycl::aspect::usm_device_allocations) ) {
            info.error = "no USM device allocations";

            return info;
        }
        info.maxAllocation = d.get_info<sycl::info::device::max_mem_alloc_size>();
        info.memory = d.get_info<sycl::info::device::global_mem_size>();
    } catch (const sycl::exception& e) {
        info.error = std::string("its properties can't be queried: ") + e.what();

        return info;
    }
    info.ok = (info.maxAllocation > 0) && (info.memory > 0);
    if (!info.ok) {
        info.error = "no device memory size";
    }

    return info;
}

class SYCLBackend
    : public Backend
{
public:
    explicit SYCLBackend(void* queue)
    {
        if (!queue) {
            fail("no SYCL queue");
        }
        _queue = *static_cast<sycl::queue*>(queue); // (a copy refers to the same queue)
        if ( !_queue.is_in_order() ) {
            fail("an out-of-order SYCL queue");
        }
        _context = _queue.get_context();
        const sycl::device d = _queue.get_device();
        _cpu = d.is_cpu();
        Cache& c = cache();
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            auto it = std::find_if( c.devices.begin(), c.devices.end(),
                                    [&](const DeviceInfo& i) { return i.device == d; } );
            if ( it == c.devices.end() ) {
                c.devices.push_back( checkDevice(d) );
                it = c.devices.end() - 1;
            }
            _info = *it;
        }
        if (!_info.ok) {
            logOnce("sycl-device " + _info.name, "SYCL device " + _info.name + ": " + _info.error);
            fail("SYCL device " + _info.name + ": " + _info.error);
        }
    }

    ~SYCLBackend() override
    {
        // the buffers go to the pool once the render's last command has completed: at once if it has (or if nothing
        // was launched), else when a later render or the last unload polls its event (Sections 4.3 and 7)
        try {
            Submission s;
            s.buffers = std::move(_buffers);
            s.workingSet = _workingSet;
            s.memory = _info.memory;
            if (_launched) {
                s.event = _last;
                if ( !done(s) ) {
                    submissions().add(std::move(s), done);
                }
            } else if ( !s.buffers.empty() ) {
                pool().give( _context, std::move(s.buffers), _workingSet, _info.memory );
            }
        } catch (...) { // (out of memory: the buffers are released, which may wait)
            logFailedKeep();
        }
    }

    SYCLBackend(const SYCLBackend&) = delete;
    SYCLBackend& operator=(const SYCLBackend&) = delete;

    std::string deviceName() const override { return _info.name; }
    std::uint64_t maxAllocation() const override { return _info.maxAllocation; }

    // SYCL 2020 tells the kind of a USM pointer but not its allocation's size: the size of a host image's buffer is
    // the host's responsibility (Section 6.7). On a CPU device, whose kernels run on host threads and read host memory,
    // AdaptiveCpp reports every pointer as host memory: any pointer is taken there
    std::uint64_t bufferSize(void* handle) const override
    {
        if (_cpu) {
            return (std::numeric_limits<std::uint64_t>::max)();
        }
        try {
            if (sycl::get_pointer_type(handle, _context) == sycl::usm::alloc::device) {
                return (std::numeric_limits<std::uint64_t>::max)();
            }
        } catch (...) {
        }
        fail("an image buffer that is not USM device memory of the queue's context");
    }

    void* createScratch(std::size_t bytes) override { return allocate(bytes); }

    void* createUpload(const void* data,
                       std::size_t bytes) override
    {
        void* p = allocate(bytes);
        std::vector<unsigned int> words( (bytes + 3) / 4, 0u );
        std::memcpy(words.data(), data, bytes);
        write(static_cast<unsigned int*>(p), words);

        return p;
    }

    // each launch is a command of the in-order queue, which the watchdogs see alone
    void endGroup() override {}

    // an enqueued command can't be withdrawn: the earlier passes run (Section 6.8)
    void discard() noexcept override {}

    void launch(const GPUKernelSource& source,
                const char* kernelName,
                const void* params,
                std::size_t paramBytes,
                const std::vector<void*>& buffers,
                int width,
                int height) override
    {
        const GPUSYCLKernel& k = kernelOf(source, kernelName);
        // the parameter block (Section 4.1), by the upload kernel
        std::vector<unsigned int> block( (paramBytes + 3) / 4, 0u );
        std::memcpy(block.data(), params, paramBytes);
        unsigned int* b = static_cast<unsigned int*>( allocate(paramBytes) );
        write(b, block);
        // argument 0 the block, then the buffers (null for an absent image)
        std::vector<void*> args(1 + buffers.size(), nullptr);
        args[0] = b;
        std::copy( buffers.begin(), buffers.end(), args.begin() + 1 );
        sycl::event e;
        int err = 0;
        try {
            err = k.submit( &_queue, args.data(), static_cast<unsigned int>( args.size() ), width, height, &e );
        } catch (const sycl::exception& x) {
            failWith(x, std::string("the SYCL launch of ") + kernelName);
        }
        if (err != 0) {
            fail(std::string("the SYCL kernel ") + kernelName + " takes another number of buffers");
        }
        _last = e;
        _launched = true;
    }

private:
    // the table of the source's kernels on this device, and its kernel kernelName
    const GPUSYCLKernel& kernelOf(const GPUKernelSource& source,
                                  const char* kernelName)
    {
        const GPUSYCLKernels* table = nullptr;
        {
            Cache& c = cache();
            const sycl::device d = _queue.get_device();
            std::lock_guard<std::mutex> lock(c.mutex);
            auto it = std::find_if(c.tables.begin(), c.tables.end(),
                                   [&](const TableEntry& t) { return (t.device == d) && (t.sha256 == source.sha256); });
            if ( it == c.tables.end() ) {
                ++gBuilds;
                TableEntry t;
                t.device = d;
                t.sha256 = source.sha256;
                t.table = source.binaries ? source.binaries->sycl : nullptr;
                c.tables.push_back(t);
                it = c.tables.end() - 1;
            }
            table = it->table;
        }
        if (!table) {
            fail("no SYCL kernels in this source (built without the component GPU_SYCL)"); // remembered
        }
        for (unsigned int i = 0; i < table->count; ++i) {
            if (std::strcmp(table->kernels[i].name, kernelName) == 0) {
                return table->kernels[i];
            }
        }
        fail(std::string("no SYCL kernel ") + kernelName);
    }

    // a device buffer of bytes or more (its size class), from the pool if it has one for this queue, else a new one;
    // a failed allocation releases the context's pool, and is tried once more
    void* allocate(std::size_t bytes)
    {
        std::size_t size = Pool::sizeClass( (std::max)(bytes, std::size_t(4)) );
        if ( size > _info.maxAllocation ) {
            failOutOfMemory("a SYCL buffer above the device's allocation limit");
        }
        _buffers.reserve(_buffers.size() + 1); // (nothing throws once the buffer is held)
        Buffer b(nullptr, _queue, size);
        if ( !pool().take(_context, _queue, 0, size, &b) ) {
            for (int attempt = 0; attempt < 2 && !b.ptr; ++attempt) {
                try {
                    b.ptr = takeFailure(gAllocationFailures) ? nullptr : sycl::malloc_device(size, _queue);
                } catch (const sycl::exception&) {
                    b.ptr = nullptr;
                }
                if (!b.ptr && attempt == 0) {
                    pool().clear(_context); // (sycl::free may wait, Section 6.7)
                }
            }
            if (!b.ptr) {
                failOutOfMemory("a SYCL buffer");
            }
            b.queue = _queue;
            b.bytes = size;
        }
        _workingSet += size;
        void* p = b.ptr;
        _buffers.push_back( std::move(b) );

        return p;
    }

    // writes words to dst by launches of the upload kernel, kUploadWords at a time
    void write(unsigned int* dst,
               const std::vector<unsigned int>& words)
    {
        for (std::size_t first = 0; first < words.size(); first += kUploadWords) {
            const std::size_t n = (std::min)(words.size() - first, kUploadWords);
            UploadWords w;
            std::memcpy( w.w, words.data() + first, n * sizeof(unsigned int) );
            unsigned int* d = dst + first;
            try {
                _last = _queue.parallel_for( sycl::range<1>(n), [=](sycl::id<1> i) { d[i] = w.w[i]; } );
            } catch (const sycl::exception& x) {
                failWith(x, "a SYCL upload");
            }
            _launched = true;
        }
    }

    sycl::queue _queue;
    sycl::context _context;
    DeviceInfo _info;
    std::vector<Buffer> _buffers;
    std::size_t _workingSet = 0;
    sycl::event _last; // the render's last command
    bool _launched = false;
    bool _cpu = false; // a CPU device (bufferSize())
};

std::unique_ptr<Backend>
open(void* queue)
{
    return std::unique_ptr<Backend>( new SYCLBackend(queue) );
}

void
retire(bool all)
{
    submissions().retire(done, all, drop);
}

void
purge()
{
    pool().clear(); // (sycl::free may wait)
}

void
release()
{
    pool().clear();
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.tables.clear();
    c.devices.clear();
}

std::size_t
pending()
{
    return submissions().size();
}

// for the tests: a sycl::event* that the caller allocated with new, kept as a submission without buffers
void
keep(void* handle)
{
    std::unique_ptr<sycl::event> e( static_cast<sycl::event*>(handle) );
    Submission s;
    s.event = *e;
    if ( !done(s) ) {
        submissions().add(std::move(s), done);
    }
}

unsigned long
builds()
{
    return gBuilds.load();
}
} // namespace

const BackendOps&
syclOps()
{
    static const BackendOps ops = { GPUApiEnum::eGPUApiSYCL, "SYCL", &open, &retire, &purge, &release, &pending, &keep,
                                    &builds };

    return ops;
}

void
failSYCLAllocations(int n)
{
    gAllocationFailures = n;
}

std::size_t
syclPoolBytes()
{
    return pool().bytes();
}
} // namespace GPUDetail
} // namespace OFX
