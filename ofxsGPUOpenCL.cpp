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

#include <atomic>
#include <cstdlib> // strtol
#include <cstring>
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
        lookUp(lib, "clGetEventInfo", &f.getEventInfo) && lookUp(lib, "clReleaseEvent", &f.releaseEvent);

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
    std::map<std::tuple<cl_context, cl_device_id, std::string>, std::shared_ptr<ProgramEntry> > programs;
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
    if (f->getDeviceInfo(device, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof(d.maxAlloc), &d.maxAlloc, nullptr) != CL_SUCCESS) {
        d.error = "no CL_DEVICE_MAX_MEM_ALLOC_SIZE";

        return d;
    }
    d.ok = true;

    return d;
}

// the last events of the past renders (Section 7): a kernel's fault is logged at a later render or at the last unload,
// and the driver never gets a callback
Submissions<CLPtr<cl_event> >&
submissions()
{
    static auto* s = new Submissions<CLPtr<cl_event> >; // never destroyed: released at the last ofxsGPUUnload()

    return *s;
}

// polls an event without waiting: true if its command has completed or failed, after logging a failure; an event whose
// status can't be queried is released too
bool
done(const CLPtr<cl_event>& event)
{
    const Functions* f = functions(); // (not null: an event comes from a backend, which needs the functions)
    cl_int status = CL_COMPLETE;
    if (f->getEventInfo(event.get(), CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr) != CL_SUCCESS) {
        return true;
    }
    if (status < 0) {
        logOnce( "opencl-exec" + std::to_string(status), "an OpenCL kernel failed after the render returned, error " + std::to_string(status) );
    }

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
        // the last kernel, if it has already completed, is released now; else a fault of it is logged at a later render or
        // at the last unload, without waiting (Section 6.3)
        try {
            if ( _last && !done(_last) ) {
                submissions().add(std::move(_last), done);
            }
        } catch (...) { // (out of memory: the event is released now, and a fault of it isn't logged)
            logFailedKeep();
        }
        // the buffers of _owned are released after this: the objects are deleted once the commands that use them
        // complete (OpenCL 1.2, Section 5.4.1). An enqueued command can't be withdrawn, so discard() has nothing to do.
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

    void* createScratch(std::size_t bytes) override { return create(CL_MEM_READ_WRITE, bytes, nullptr); }
    void* createUpload(const void* data,
                       std::size_t bytes) override
    {
        return create( CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, bytes, const_cast<void*>(data) );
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
            failWith(err, std::string("no OpenCL kernel ") + kernelName);
        }
        // the parameter block, copied at creation (Section 4.1)
        const CLPtr<cl_mem> block = own(_f->createBuffer( _context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, paramBytes, const_cast<void*>(params), &err ),
                                        _f->releaseMemObject);
        if (!block) {
            failWith(err, "the OpenCL parameter block");
        }
        const cl_mem b = block.get();
        err = _f->setKernelArg( kernel.get(), 0, sizeof(cl_mem), &b );
        for (std::size_t i = 0; (err == CL_SUCCESS) && ( i < buffers.size() ); ++i) {
            const cl_mem m = static_cast<cl_mem>(buffers[i]);
            // a null value for an absent image (OpenCL 1.2, clSetKernelArg)
            err = _f->setKernelArg(kernel.get(), static_cast<cl_uint>(i + 1), sizeof(cl_mem), m ? &m : nullptr);
        }
        cl_event event = nullptr;
        if (err == CL_SUCCESS) {
            const std::size_t global[2] = { static_cast<std::size_t>(width), static_cast<std::size_t>(height) };
            err = _f->enqueueNDRangeKernel(_queue, kernel.get(), 2, nullptr, global, nullptr, 0, nullptr, &event);
        }
        if (err != CL_SUCCESS) {
            failWith(err, std::string("the OpenCL launch of ") + kernelName);
        }
        _last = own(event, _f->releaseEvent);
    }

private:
    void* create(cl_bitfield flags,
                 std::size_t bytes,
                 void* data)
    {
        cl_int err = CL_SUCCESS;
        CLPtr<cl_mem> m = own(_f->createBuffer(_context, flags, bytes, data, &err), _f->releaseMemObject);
        if (!m) {
            failWith(err, "an OpenCL buffer");
        }
        const cl_mem handle = m.get();
        _owned.push_back( std::move(m) ); // (if this throws, m still owns the buffer)

        return handle;
    }

    std::shared_ptr<ProgramEntry> programFor(const GPUKernelSource& source)
    {
        Cache& c = cache();
        std::shared_ptr<ProgramEntry> e;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            std::shared_ptr<ProgramEntry>& slot = c.programs[std::make_tuple( _context, _device, std::string(source.sha256) )];
            if (!slot) {
                slot = std::make_shared<ProgramEntry>();
            }
            e = slot;
        }
        std::lock_guard<std::mutex> lock(e->mutex);
        if (e->built) {
            if (!e->program) {
                fail("the OpenCL program did not build on " + _info.name); // remembered (Section 6.3)
            }

            return e;
        }
        e->built = true;
        ++gBuilds;
        const std::string text = sourceWithBackend(source, "OPENCL");
        const char* s = text.c_str();
        const std::size_t n = text.size();
        cl_int err = CL_SUCCESS;
        CLPtr<cl_program> program = own(_f->createProgramWithSource(_context, 1, &s, &n, &err), _f->releaseProgram);
        if (program) {
            err = _f->buildProgram(program.get(), 1, &_device, kBuildOptions, nullptr, nullptr);
            if (err != CL_SUCCESS) {
                std::size_t logSize = 0;
                std::string log;
                if ( (_f->getProgramBuildInfo(program.get(), _device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &logSize) == CL_SUCCESS) && (logSize > 0) ) {
                    std::vector<char> b(logSize + 1, '\0');
                    if (_f->getProgramBuildInfo(program.get(), _device, CL_PROGRAM_BUILD_LOG, logSize, b.data(), nullptr) == CL_SUCCESS) {
                        log = b.data();
                    }
                }
                logOnce( "opencl-build " + _info.name + std::string(source.sha256), "the OpenCL program did not build on " + _info.name + ":\n" + log );
                program.reset();
            }
        }
        if (!program) {
            failWith(err, "the OpenCL program did not build on " + _info.name);
        }
        e->program = std::move(program);

        return e;
    }

    const Functions* _f;
    cl_command_queue _queue;
    cl_context _context;
    cl_device_id _device;
    DeviceInfo _info;
    std::vector<CLPtr<cl_mem> > _owned;
    CLPtr<cl_event> _last;
};
} // namespace

const char*
openCLBuildOptions()
{
    return kBuildOptions;
}

unsigned long
programBuilds()
{
    return gBuilds;
}

std::unique_ptr<Backend>
makeOpenCLBackend(void* queue)
{
    return std::unique_ptr<Backend>( new OpenCLBackend(queue) );
}

void
retireSubmissions(bool all)
{
    submissions().retire(done, all);
}

void
keepSubmission(void* handle)
{
    const Functions* f = functions();
    if (f && handle) {
        submissions().add(own(static_cast<cl_event>(handle), f->releaseEvent), done);
    }
}

std::size_t
pendingSubmissions()
{
    return submissions().size();
}

void
releaseOpenCLCache()
{
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);

    c.programs.clear(); // releases the programs
    c.devices.clear();
}
} // namespace GPUDetail
} // namespace OFX
