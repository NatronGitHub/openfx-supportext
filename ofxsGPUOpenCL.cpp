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
 * The OpenCL backend of SupportExt's GPU layer (doc/gpu-layer.md, Sections 6.2, 6.3 and 7), on platforms other than
 * Apple's: the library is loaded at run time; the host's in-order queue gives the context and the device; the layer
 * builds its own programs (OpenCL C 1.2, no relaxed math), caches them per context, device and source, and enqueues
 * the kernels without waiting.
 */

#include "ofxsGPUOpenCLAPI.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib> // strtol
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "ofxGPURender.h"

#include "ofxsGPUBackend.h"

// LoadLibraryExW, GetProcAddress (<windows.h> may already have come in through ofxsImageEffect.h's ofxsHWNDInteract.h)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace OFX {
namespace GPUOpenCL {
namespace {
void*
symbol(void* lib,
       const char* name)
{
#ifdef _WIN32
    return reinterpret_cast<void*>( GetProcAddress(static_cast<HMODULE>(lib), name) );
#else
    return dlsym(lib, name);
#endif
}

template <class F>
bool
lookUp(void* lib,
       const char* name,
       F* f)
{
    *f = reinterpret_cast<F>( symbol(lib, name) );

    return *f != nullptr;
}

const Functions*
load()
{
#ifdef _WIN32
    // the system's library only, never one next to the host's executable (Section 6.2)
    void* lib = reinterpret_cast<void*>( LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) );
#else
    void* lib = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL); // the ICD loader, that the host loaded
#endif
    if (!lib) {
        return nullptr;
    }
    static Functions f;
    const bool ok =
        lookUp(lib, "clGetPlatformIDs", &f.getPlatformIDs) && lookUp(lib, "clGetPlatformInfo", &f.getPlatformInfo) &&
        lookUp(lib, "clGetDeviceIDs", &f.getDeviceIDs) && lookUp(lib, "clGetDeviceInfo", &f.getDeviceInfo) &&
        lookUp(lib, "clCreateContext", &f.createContext) && lookUp(lib, "clReleaseContext", &f.releaseContext) &&
        lookUp(lib, "clCreateCommandQueue", &f.createCommandQueue) &&
        lookUp(lib, "clReleaseCommandQueue", &f.releaseCommandQueue) &&
        lookUp(lib, "clGetCommandQueueInfo", &f.getCommandQueueInfo) && lookUp(lib, "clCreateBuffer", &f.createBuffer) &&
        lookUp(lib, "clReleaseMemObject", &f.releaseMemObject) && lookUp(lib, "clGetMemObjectInfo", &f.getMemObjectInfo) &&
        lookUp(lib, "clCreateProgramWithSource", &f.createProgramWithSource) &&
        lookUp(lib, "clBuildProgram", &f.buildProgram) && lookUp(lib, "clGetProgramBuildInfo", &f.getProgramBuildInfo) &&
        lookUp(lib, "clReleaseProgram", &f.releaseProgram) && lookUp(lib, "clCreateKernel", &f.createKernel) &&
        lookUp(lib, "clSetKernelArg", &f.setKernelArg) && lookUp(lib, "clReleaseKernel", &f.releaseKernel) &&
        lookUp(lib, "clEnqueueNDRangeKernel", &f.enqueueNDRangeKernel) &&
        lookUp(lib, "clEnqueueReadBuffer", &f.enqueueReadBuffer) &&
        lookUp(lib, "clEnqueueWriteBuffer", &f.enqueueWriteBuffer) && lookUp(lib, "clFinish", &f.finish) &&
        lookUp(lib, "clGetEventInfo", &f.getEventInfo) && lookUp(lib, "clReleaseEvent", &f.releaseEvent) &&
        lookUp(lib, "clWaitForEvents", &f.waitForEvents);

    return ok ? &f : nullptr; // the library stays loaded
}
} // namespace

const Functions*
functions()
{
    static std::once_flag once;
    static const Functions* f = nullptr;

    std::call_once(once, [] { f = load(); });

    return f;
}
} // namespace GPUOpenCL

namespace GPUDetail {
namespace {
using namespace GPUOpenCL;

// the build options (Section 6.3): OpenCL C 1.2 and correctly rounded division and square root, which checkDevice()
// requires; never a relaxed-math option (-cl-no-signed-zeros, -cl-mad-enable, -cl-unsafe-math-optimizations,
// -cl-fast-relaxed-math), with which a compiler could turn ofxsGPUTwoProd's fma back into a product (R3)
const char kBuildOptions[] = "-cl-std=CL1.2 -cl-fp32-correctly-rounded-divide-sqrt";

std::atomic<unsigned long> gBuilds(0);
std::atomic<int> gFailAllocations(0); // (failOpenCLAllocations())
std::atomic<int> gFailEnqueues(0); // (failOpenCLEnqueues())
std::atomic<std::size_t> gOutOfMemoryPurges(0);
std::atomic<std::size_t> gAllocations(0);

// takes one of the failures that the tests ask for (failOpenCLAllocations(), failOpenCLEnqueues()): true if there was one
bool
takeFailure(std::atomic<int>& n)
{
    int k = n.load();
    while ( (k > 0) && !n.compare_exchange_weak(k, k - 1) ) {
    }

    return k > 0;
}

// an owning handle of an OpenCL object, released by the loaded library's clRelease* function (R.1, R.12)
template <class H>
struct CLRelease
{
    cl_int (OFXS_CL_API * release)(H);
    void operator()(H h) const noexcept { release(h); }
};

template <class H>
using CLPtr = std::unique_ptr<typename std::remove_pointer<H>::type, CLRelease<H> >;

template <class H>
CLPtr<H>
own(H h,
    cl_int (OFXS_CL_API * release)(H))
{
    return CLPtr<H>( h, CLRelease<H>{release} );
}

[[noreturn]] void
fail(const std::string& message)
{
    throw GPUError(kOfxStatGPURenderFailed, message);
}

// an OpenCL error: kOfxStatGPUOutOfMemory for the allocation failures (Section 7), else kOfxStatGPURenderFailed
[[noreturn]] void
failWith(cl_int err,
         const std::string& what)
{
    const bool memory = (err == CL_INVALID_BUFFER_SIZE) || (err == CL_MEM_OBJECT_ALLOCATION_FAILURE) ||
                        (err == CL_OUT_OF_HOST_MEMORY) || (err == CL_OUT_OF_RESOURCES);

    throw GPUError( memory ? kOfxStatGPUOutOfMemory : kOfxStatGPURenderFailed, what + ": OpenCL error " + std::to_string(err) );
}

std::string
deviceString(const Functions* f,
             cl_device_id device,
             cl_uint what)
{
    std::size_t n = 0;
    if ( (f->getDeviceInfo(device, what, 0, nullptr, &n) != CL_SUCCESS) || (n == 0) ) {
        return std::string();
    }
    std::vector<char> s(n + 1, '\0');
    if (f->getDeviceInfo(device, what, n, s.data(), nullptr) != CL_SUCCESS) {
        return std::string();
    }

    return std::string( s.data() );
}

// "OpenCL C <major>.<minor> <vendor-specific information>" (Section 4.2, CL_DEVICE_OPENCL_C_VERSION): at least 1.2
bool
hasOpenCLC12(const std::string& version)
{
    const std::string prefix = "OpenCL C ";
    if (version.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    const char* p = version.c_str() + prefix.size();
    char* end = nullptr;
    const long major = std::strtol(p, &end, 10);
    if ( (end == p) || (*end != '.') ) {
        return false;
    }
    const char* q = end + 1;
    const long minor = std::strtol(q, &end, 10);
    if (end == q) {
        return false;
    }

    return (major > 1) || ( (major == 1) && (minor >= 2) );
}

// what the layer needs of a device, checked once per device (Section 6.3)
struct DeviceInfo
{
    bool ok;
    std::string error;
    std::string name;
    cl_ulong maxAlloc;
    cl_ulong globalMem;
};

// a program of the cache: built once, by the first render that needs it, while the renders that need another
// program or another device go on (CP.43)
struct ProgramEntry
{
    std::mutex mutex; // held while this program builds
    bool built = false;
    CLPtr<cl_program> program; // null after a failed build, which is remembered
};

struct Cache
{
    std::mutex mutex; // guards the maps only, never held through a build
    std::map<cl_device_id, DeviceInfo> devices;
    std::map<std::tuple<cl_context, cl_device_id, std::string>, std::shared_ptr<ProgramEntry> > programs; // source hash and build options
};

Cache&
cache()
{
    static Cache* c = new Cache; // never destroyed: released at the last ofxsGPUUnload(), not at exit

    return *c;
}

DeviceInfo
checkDevice(const Functions* f,
            cl_device_id device)
{
    DeviceInfo d;
    d.ok = false;
    d.maxAlloc = 0;
    d.globalMem = 0;
    d.name = deviceString(f, device, CL_DEVICE_NAME);
    if (deviceString(f, device, CL_DEVICE_PROFILE) != "FULL_PROFILE") {
        d.error = "not a full-profile OpenCL device";

        return d;
    }
    const std::string version = deviceString(f, device, CL_DEVICE_OPENCL_C_VERSION);
    if ( !hasOpenCLC12(version) ) {
        d.error = "no OpenCL C 1.2 (" + version + ")";

        return d;
    }
    cl_bitfield fp = 0;
    if (f->getDeviceInfo(device, CL_DEVICE_SINGLE_FP_CONFIG, sizeof(fp), &fp, nullptr) != CL_SUCCESS) {
        fp = 0;
    }
    // without it, a division may be off by 2.5 ulp, which a mask far above 1 amplifies beyond R12's tolerance
    if ( !(fp & CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT) ) {
        d.error = "no correctly rounded float division and square root (CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT)";

        return d;
    }
    if ( (f->getDeviceInfo(device, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof(d.maxAlloc), &d.maxAlloc, nullptr) != CL_SUCCESS) ||
         (f->getDeviceInfo(device, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof(d.globalMem), &d.globalMem, nullptr) != CL_SUCCESS) ) {
        d.error = "no CL_DEVICE_MAX_MEM_ALLOC_SIZE or CL_DEVICE_GLOBAL_MEM_SIZE";

        return d;
    }
    d.ok = true;

    return d;
}

// a buffer of the layer's (a parameter block, a scratch or an uploaded buffer), with what the pool needs to reuse it
struct Buffer
{
    CLPtr<cl_mem> mem;
    cl_command_queue queue = nullptr; // the queue of its last commands
    cl_bitfield flags = 0; // CL_MEM_READ_WRITE or CL_MEM_READ_ONLY (never CL_MEM_COPY_HOST_PTR)
    std::size_t bytes = 0; // its size class (Pool::sizeClass())
};

// The buffers of the finished renders, per context, for the later renders on the same queue to reuse instead of
// allocating (Section 4.3): NVIDIA's clReleaseMemObject of a buffer that a command has used waits until the commands
// queued on its queue have run, the host's included, so a buffer that the layer released at a later render's start
// would make that render wait for the host's work (Section 6.3). The sizes are rounded up to classes 2^(1/2) apart, so
// that renders whose windows vary reuse the same buffers. A context's pool keeps at most the larger of 256 MB and twice
// the largest working set of a render seen on it, and at most 1/8 of the device's memory; past that, the oldest buffers
// are released, which may wait. ofxsGPUPurge(), the last ofxsGPUUnload() and an allocation, a write or a launch that
// fails for want of memory release them all. The releases happen after the mutex is unlocked, as for the submissions.
class Pool
{
public:
    static constexpr std::size_t kFloor = std::size_t(256) << 20;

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
    bool take(cl_context context,
              cl_command_queue queue,
              cl_bitfield flags,
              std::size_t bytes,
              Buffer* out)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        const auto c = _free.find(context);
        if ( c == _free.end() ) {
            return false;
        }
        std::deque<Buffer>& list = c->second.buffers;
        for (auto it = list.rbegin(); it != list.rend(); ++it) { // (the newest first)
            if ( (it->queue == queue) && (it->flags == flags) && (it->bytes == bytes) ) {
                *out = std::move(*it);
                list.erase(std::next(it).base());
                c->second.total -= out->bytes;

                return true;
            }
        }

        return false;
    }

    /// keeps the buffers of a render whose commands have all completed, and whose working set was workingSet bytes, on
    /// a device whose memory is deviceMemory bytes
    void give(cl_context context,
              std::vector<Buffer> buffers,
              std::size_t workingSet,
              std::uint64_t deviceMemory)
    {
        std::vector<Buffer> evicted; // destroyed after the lock is released
        {
            std::lock_guard<std::mutex> lock(_mutex);
            Free& f = _free[context];
            f.largestSet = std::max(f.largestSet, workingSet);
            for (Buffer& b : buffers) {
                f.total += b.bytes;
                f.buffers.push_back( std::move(b) );
            }
            const std::uint64_t cap = std::min<std::uint64_t>(std::max(kFloor, 2 * f.largestSet), deviceMemory / 8);
            while ( (f.total > cap) && !f.buffers.empty() ) {
                f.total -= f.buffers.front().bytes;
                evicted.push_back( std::move( f.buffers.front() ) );
                f.buffers.pop_front();
            }
            _evictions += evicted.size();
            _peakKept = std::max(_peakKept, f.total + bytesLocked(context));
        }
    }

    /// releases every buffer of the context (an allocation, a write or a launch that failed for want of memory), or of all
    /// with null
    void clear(cl_context context = nullptr)
    {
        std::map<cl_context, Free> released; // destroyed after the lock is released
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!context) {
                released.swap(_free);
                _peakKept = 0;
            } else {
                const auto c = _free.find(context);
                if ( c != _free.end() ) {
                    released.insert( std::move(*c) );
                    _free.erase(c);
                }
            }
        }
    }

    /// the bytes kept, the evictions past the cap, and the largest total kept since the last clear() of every context
    /// (for the tests)
    std::size_t bytes() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        return bytesLocked(nullptr);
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

    // the bytes of every context but except (with _mutex held)
    std::size_t bytesLocked(cl_context except) const
    {
        std::size_t n = 0;
        for (const auto& c : _free) {
            if (c.first != except) {
                n += c.second.total;
            }
        }

        return n;
    }

    mutable std::mutex _mutex;
    std::map<cl_context, Free> _free;
    std::size_t _evictions = 0;
    std::size_t _peakKept = 0; // (the buffers in use are not counted)
};

Pool&
pool()
{
    static auto* p = new Pool; // never destroyed: released at the last ofxsGPUUnload()

    return *p;
}

// the host copies that the pending writes of the renders still running at the last ofxsGPUUnload() read: never freed,
// so that the driver may read them however late, and the unload waits for no queue (at most the parameter blocks and
// uploads of 64 renders per last unload, Section 7)
void
keepCopiesForever(std::vector<std::vector<unsigned char> >* copies)
{
    static std::mutex m;
    static auto* kept = new std::vector<std::vector<unsigned char> >; // never destroyed
    std::lock_guard<std::mutex> lock(m);
    for (auto& c : *copies) {
        kept->push_back( std::move(c) );
    }
    copies->clear();
}

// a past render (Section 7): its last command's event, its buffers, and the host copies that its pending writes read.
// Once its commands have completed, its buffers go to the pool; otherwise (a failed command, the last unload, the
// list's bound, an out-of-memory keep) they are released, which may wait on NVIDIA, after a wait for its pending writes
// if it has copies left, since they are freed with it (the last unload keeps them forever instead: dropCopies())
class Submission
{
public:
    Submission(cl_context c,
               cl_command_queue q,
               std::uint64_t memory,
               CLPtr<cl_event> e,
               std::vector<Buffer> b,
               std::vector<std::vector<unsigned char> > w,
               std::size_t set)
        : _context(c)
        , _queue(q)
        , _deviceMemory(memory)
        , _event( std::move(e) )
        , _buffers( std::move(b) )
        , _copies( std::move(w) )
        , _workingSet(set)
    {
    }

    // the moves leave the source empty (no event, buffers or copies), so that its destructor does nothing; a move
    // assignment first settles the target, as its destructor would (C.64, C.21)
    Submission(Submission&& o) noexcept
        : _context(o._context)
        , _queue(o._queue)
        , _deviceMemory(o._deviceMemory)
        , _event( std::move(o._event) )
        , _buffers( std::move(o._buffers) )
        , _copies( std::move(o._copies) )
        , _workingSet(o._workingSet)
        , _completed(o._completed)
    {
        o.empty();
    }

    Submission& operator=(Submission&& o) noexcept
    {
        if (this != &o) {
            settle();
            _context = o._context;
            _queue = o._queue;
            _deviceMemory = o._deviceMemory;
            _event = std::move(o._event);
            _buffers = std::move(o._buffers);
            _copies = std::move(o._copies);
            _workingSet = o._workingSet;
            _completed = o._completed;
            o.empty();
        }

        return *this;
    }

    Submission(const Submission&) = delete;
    Submission& operator=(const Submission&) = delete;

    ~Submission() { settle(); }

    cl_event event() const { return _event.get(); }
    /// set by done(): every command completed, the buffers can be reused
    void setCompleted(bool c) { _completed = c; }
    /// the last unload: the pending writes' copies are kept forever, so that destroying this waits for nothing
    void dropCopies() noexcept
    {
        try {
            keepCopiesForever(&_copies);
        } catch (...) { // (out of memory: destroying this waits for the writes)
        }
    }

private:
    void empty() noexcept
    {
        _event.reset();
        _buffers.clear();
        _copies.clear();
        _completed = false;
    }

    void settle() noexcept
    {
        if ( !_completed && !_copies.empty() && _event ) {
            const cl_event e = _event.get();
            functions()->waitForEvents(1, &e); // (not null: an event comes from a backend, which needs the functions)
        }
        if ( _completed && !_buffers.empty() ) {
            for (Buffer& b : _buffers) {
                b.queue = _queue;
            }
            try {
                pool().give(_context, std::move(_buffers), _workingSet, _deviceMemory);
            } catch (...) { // (out of memory: the buffers are released)
            }
        }
        empty();
    }

    cl_context _context;
    cl_command_queue _queue;
    std::uint64_t _deviceMemory;
    CLPtr<cl_event> _event;
    std::vector<Buffer> _buffers;
    std::vector<std::vector<unsigned char> > _copies;
    std::size_t _workingSet;
    bool _completed = false;
};

// the past renders: a kernel's fault is logged at a later render or at the last unload, and the driver never gets a
// callback
Submissions<Submission>&
submissions()
{
    static auto* s = new Submissions<Submission>; // never destroyed: released at the last ofxsGPUUnload()

    return *s;
}

// polls a render's last event without waiting: true if its command has completed or failed, after logging a failure; an
// event whose status can't be queried is released too
bool
done(Submission& submission)
{
    const Functions* f = functions(); // (not null: an event comes from a backend, which needs the functions)
    cl_int status = CL_COMPLETE;
    if (f->getEventInfo(submission.event(), CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr) != CL_SUCCESS) {
        return true;
    }
    if (status < 0) {
        logOnce( "opencl-exec" + std::to_string(status), "an OpenCL kernel failed after the render returned, error " + std::to_string(status) );
    }
    submission.setCompleted(status == CL_COMPLETE);

    return status <= CL_COMPLETE;
}

// a destructor that couldn't keep its submission (out of memory): logged once, never throws (C.36)
void
logFailedKeep() noexcept
{
    try {
        logOnce("opencl-keep", "out of memory: an OpenCL render's fault, if any, is not logged");
    } catch (...) {
    }
}

class OpenCLBackend
    : public Backend
{
public:
    explicit OpenCLBackend(void* queue)
        : _f( functions() )
        , _queue( static_cast<cl_command_queue>(queue) )
        , _context(nullptr)
        , _device(nullptr)
    {
        if (!_f) {
            fail("the OpenCL library does not load");
        }
        cl_bitfield props = 0;
        if ( (_f->getCommandQueueInfo(_queue, CL_QUEUE_CONTEXT, sizeof(_context), &_context, nullptr) != CL_SUCCESS) ||
             (_f->getCommandQueueInfo(_queue, CL_QUEUE_DEVICE, sizeof(_device), &_device, nullptr) != CL_SUCCESS) ||
             (_f->getCommandQueueInfo(_queue, CL_QUEUE_PROPERTIES, sizeof(props), &props, nullptr) != CL_SUCCESS) ) {
            fail("the host's OpenCL queue can't be queried");
        }
        if (props & CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE) {
            fail("the host's OpenCL queue is out of order");
        }
        Cache& c = cache();
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            auto it = c.devices.find(_device);
            if ( it == c.devices.end() ) {
                it = c.devices.emplace( _device, checkDevice(_f, _device) ).first;
            }
            _info = it->second;
        }
        if (!_info.ok) {
            logOnce("opencl-device " + _info.name, "OpenCL device " + _info.name + ": " + _info.error);
            fail("OpenCL device " + _info.name + ": " + _info.error);
        }
    }

    ~OpenCLBackend() override
    {
        // the render's last event is released now, and its buffers go to the pool, if its last command has already
        // completed; else they are kept: a fault of the kernel is logged at a later render or at the last unload, and
        // the buffers go to the pool once it has completed, without waiting (Sections 4.3 and 6.3). Without a command,
        // no command uses the buffers. An enqueued command can't be withdrawn, so discard() has nothing to do.
        try {
            Submission s( _context, _queue, _info.globalMem, std::move(_last), std::move(_owned), std::move(_copies), _workingSet );
            if ( !s.event() ) {
                s.setCompleted(true);
            } else if ( !done(s) ) {
                submissions().add(std::move(s), done);
            }
        } catch (...) { // (out of memory: released now, and a fault of the kernel isn't logged)
            logFailedKeep();
        }
    }

    OpenCLBackend(const OpenCLBackend&) = delete;
    OpenCLBackend& operator=(const OpenCLBackend&) = delete;

    std::string deviceName() const override { return _info.name; }
    std::uint64_t maxAllocation() const override { return _info.maxAlloc; }

    std::uint64_t bufferSize(void* handle) const override
    {
        std::size_t n = 0;
        if (_f->getMemObjectInfo(static_cast<cl_mem>(handle), CL_MEM_SIZE, sizeof(n), &n, nullptr) != CL_SUCCESS) {
            fail("an image buffer that is not an OpenCL buffer");
        }

        return n;
    }

    void* createScratch(std::size_t bytes) override { return obtain(CL_MEM_READ_WRITE, bytes, nullptr); }
    void* createUpload(const void* data,
                       std::size_t bytes) override
    {
        return obtain(CL_MEM_READ_ONLY, bytes, data);
    }

    void discard() noexcept override {}

    void launch(const GPUKernelSource& source,
                const char* kernelName,
                const void* params,
                std::size_t paramBytes,
                const std::vector<void*>& buffers,
                int width,
                int height) override
    {
        const std::shared_ptr<ProgramEntry> program = programFor(source);
        cl_int err = CL_SUCCESS;
        // a kernel object per launch (Appendix A.2); an enqueued kernel keeps what it needs
        const CLPtr<cl_kernel> kernel = own(_f->createKernel(program->program.get(), kernelName, &err), _f->releaseKernel);
        if (!kernel) {
            failOpenCL(err, std::string("no OpenCL kernel ") + kernelName);
        }
        // the parameter block (Section 4.1), from the pool or new
        const cl_mem b = static_cast<cl_mem>( obtain(CL_MEM_READ_ONLY, paramBytes, params) );
        err = _f->setKernelArg( kernel.get(), 0, sizeof(cl_mem), &b );
        for (std::size_t i = 0; (err == CL_SUCCESS) && ( i < buffers.size() ); ++i) {
            const cl_mem m = static_cast<cl_mem>(buffers[i]);
            // a null value for an absent image (OpenCL 1.2, clSetKernelArg)
            err = _f->setKernelArg(kernel.get(), static_cast<cl_uint>(i + 1), sizeof(cl_mem), m ? &m : nullptr);
        }
        cl_event event = nullptr;
        if (err == CL_SUCCESS) {
            const std::size_t global[2] = { static_cast<std::size_t>(width), static_cast<std::size_t>(height) };
            err = takeFailure(gFailEnqueues) ? CL_MEM_OBJECT_ALLOCATION_FAILURE :
                  _f->enqueueNDRangeKernel(_queue, kernel.get(), 2, nullptr, global, nullptr, 0, nullptr, &event);
        }
        if (err != CL_SUCCESS) {
            failOpenCL(err, std::string("the OpenCL launch of ") + kernelName);
        }
        _last = own(event, _f->releaseEvent);
    }

private:
    // a buffer of flags, of bytes or more (its size class, Pool::sizeClass()), from the pool if it has one for this
    // queue, else new (Section 4.3), holding a copy of data if not null: written by a non-blocking write, which reads a
    // host copy that the render's submission keeps. Never CL_MEM_COPY_HOST_PTR: NVIDIA's enqueue of a kernel that takes
    // such a buffer waits until the queue has run its queued work (Section 6.3). An allocation that fails for want of
    // memory releases the context's pool, and is tried once more; a write that fails so releases it too (failOpenCL())
    void* obtain(cl_bitfield flags,
                 std::size_t bytes,
                 const void* data)
    {
        _owned.reserve(_owned.size() + 1); // (nothing below throws once a write is enqueued)
        _copies.reserve(_copies.size() + 1);
        std::size_t size = Pool::sizeClass(bytes);
        if (size > _info.maxAlloc) {
            size = bytes; // (a class of its own)
        }
        Buffer b;
        cl_int err = CL_SUCCESS;
        if ( !pool().take(_context, _queue, flags, size, &b) ) {
            b.mem = own(create(flags, size, &err), _f->releaseMemObject);
            if ( !b.mem && ( (err == CL_MEM_OBJECT_ALLOCATION_FAILURE) || (err == CL_OUT_OF_RESOURCES) ) ) {
                ++gOutOfMemoryPurges;
                pool().clear(_context); // (may wait on NVIDIA, Section 4.3)
                b.mem = own(create(flags, size, &err), _f->releaseMemObject);
            }
            if (!b.mem) {
                failWith(err, "an OpenCL buffer"); // (a shortage has released the pool above)
            }
            b.flags = flags;
            b.bytes = size;
        }
        if (data) {
            const unsigned char* d = static_cast<const unsigned char*>(data);
            std::vector<unsigned char> copy(d, d + bytes);
            cl_event e = nullptr;
            err = takeFailure(gFailEnqueues) ? CL_MEM_OBJECT_ALLOCATION_FAILURE :
                  _f->enqueueWriteBuffer(_queue, b.mem.get(), CL_FALSE, 0, bytes, copy.data(), 0, nullptr, &e);
            if (err != CL_SUCCESS) {
                failOpenCL(err, "an OpenCL upload");
            }
            _copies.push_back( std::move(copy) ); // (its data stays where the write reads it)
            _last = own(e, _f->releaseEvent);
        }
        const cl_mem handle = b.mem.get();
        _workingSet += b.bytes;
        _owned.push_back( std::move(b) );

        return handle;
    }

    // clCreateBuffer, or a failure for want of memory that the tests ask for (failOpenCLAllocations())
    cl_mem create(cl_bitfield flags,
                  std::size_t bytes,
                  cl_int* err)
    {
        if ( takeFailure(gFailAllocations) ) {
            *err = CL_MEM_OBJECT_ALLOCATION_FAILURE;

            return nullptr;
        }
        const cl_mem m = _f->createBuffer(_context, flags, bytes, nullptr, err);
        if (m) {
            ++gAllocations;
        }

        return m;
    }

    // failWith(), after releasing the context's pool where the error is a shortage of memory, so that the host's retry
    // (kOfxStatGPUOutOfMemory) finds that memory: NVIDIA reports a shortage at the first write or launch that uses a
    // buffer, not at its creation (Section 4.3). The release happens outside the pool's lock, and may wait on NVIDIA
    [[noreturn]] void failOpenCL(cl_int err,
                                 const std::string& what)
    {
        if ( (err == CL_MEM_OBJECT_ALLOCATION_FAILURE) || (err == CL_OUT_OF_RESOURCES) ) {
            ++gOutOfMemoryPurges;
            pool().clear(_context);
        }
        failWith(err, what);
    }

    std::shared_ptr<ProgramEntry> programFor(const GPUKernelSource& source)
    {
        Cache& c = cache();
        std::shared_ptr<ProgramEntry> e;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            std::shared_ptr<ProgramEntry>& slot = c.programs[std::make_tuple( _context, _device, std::string(source.sha256) + " " + kBuildOptions )];
            if (!slot) {
                slot = std::make_shared<ProgramEntry>();
            }
            e = slot;
        }
        cl_int err = CL_SUCCESS;
        {
            std::lock_guard<std::mutex> lock(e->mutex);
            if (e->built) {
                if (!e->program) {
                    fail("the OpenCL program did not build on " + _info.name); // remembered (Section 6.3)
                }

                return e;
            }
            ++gBuilds;
            const std::string text = sourceWithBackend(source, "OPENCL");
            const char* s = text.c_str();
            const std::size_t n = text.size();
            CLPtr<cl_program> program = own(_f->createProgramWithSource(_context, 1, &s, &n, &err), _f->releaseProgram);
            std::string log;
            if (program) {
                err = _f->buildProgram(program.get(), 1, &_device, kBuildOptions, nullptr, nullptr);
                if (err != CL_SUCCESS) {
                    std::size_t logSize = 0;
                    if ( (_f->getProgramBuildInfo(program.get(), _device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &logSize) == CL_SUCCESS) && (logSize > 0) ) {
                        std::vector<char> b(logSize + 1, '\0');
                        if (_f->getProgramBuildInfo(program.get(), _device, CL_PROGRAM_BUILD_LOG, logSize, b.data(), nullptr) == CL_SUCCESS) {
                            log = b.data();
                        }
                    }
                    program.reset();
                }
            }
            // a build that failed for a shortage of memory is not remembered, so that a later render (the host's
            // retry, once failOpenCL() has released the pool) builds again; any other failure is, and is logged once
            const bool shortage = (err == CL_OUT_OF_RESOURCES) || (err == CL_OUT_OF_HOST_MEMORY) ||
                                  (err == CL_MEM_OBJECT_ALLOCATION_FAILURE);
            if (program || !shortage) {
                e->built = true;
            }
            if (!program && !shortage) {
                logOnce( "opencl-build " + _info.name + std::string(source.sha256), "the OpenCL program did not build on " + _info.name + ":\n" + log );
            }
            if (program) {
                e->program = std::move(program);

                return e;
            }
        } // (the program's mutex is released before failOpenCL() releases the pool, which may wait: CP.22, CP.43)
        failOpenCL(err, "the OpenCL program did not build on " + _info.name);
    }

    const Functions* _f;
    cl_command_queue _queue;
    cl_context _context;
    cl_device_id _device;
    DeviceInfo _info;
    std::vector<Buffer> _owned; // the render's buffers, and the parameter blocks of its launches
    std::vector<std::vector<unsigned char> > _copies; // what the pending writes into pooled buffers read
    std::size_t _workingSet = 0; // the bytes of _owned
    CLPtr<cl_event> _last; // the last command's event: a launch's, or a write's
};

// (the last unload keeps the copies that pending writes read, and waits for no queue)
void
retire(bool all)
{
    submissions().retire(done, all, [](Submission& s) { s.dropCopies(); });
}

void
keep(void* handle)
{
    const Functions* f = functions();
    if (f && handle) {
        submissions().add(Submission( nullptr, nullptr, 0, own(static_cast<cl_event>(handle), f->releaseEvent), {}, {}, 0 ), done);
    }
}

std::size_t
pending()
{
    return submissions().size();
}

std::unique_ptr<Backend>
openBackend(void* queue)
{
    return std::unique_ptr<Backend>( new OpenCLBackend(queue) );
}

void
purge()
{
    pool().clear();
}

void
release()
{
    pool().clear();
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);

    c.programs.clear(); // releases the programs
    c.devices.clear();
}

unsigned long
builds()
{
    return gBuilds;
}
} // namespace

const BackendOps&
openCLOps()
{
    static const BackendOps ops = { GPUApiEnum::eGPUApiOpenCL, "OpenCL", openBackend, retire, purge, release, pending, keep, builds };

    return ops;
}

const char*
openCLBuildOptions()
{
    return kBuildOptions;
}

OpenCLPoolStats
openCLPoolStats()
{
    Pool& p = pool();

    return OpenCLPoolStats{ p.bytes(), p.evictions(), p.peakKept(), gOutOfMemoryPurges.load(), gAllocations.load() };
}

void
failOpenCLAllocations(int n)
{
    gFailAllocations = n;
}

void
failOpenCLEnqueues(int n)
{
    gFailEnqueues = n;
}

std::size_t
openCLSizeClass(std::size_t bytes)
{
    return Pool::sizeClass(bytes);
}
} // namespace GPUDetail
} // namespace OFX
