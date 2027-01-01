// The OpenCL device of functional_gpu_runtime (gpu_runtime_device.h): the first device of the first platform (or of
// the first platform whose name contains SX_OPENCL_PLATFORM), a context and an in-order queue standing in for the
// host's, through the functions that the layer loads (ofxsGPUOpenCLAPI.h); a busy kernel that holds the queue; and
// the user events that stand for a failed or a queued submission, which no command waits on, through the OpenCL 1.2
// functions that the layer doesn't load.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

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

#include "ofxsGPUOpenCLAPI.h"

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
using namespace OFX::GPUOpenCL;

// OpenCL 1.2, Section 5.9 (user events)
typedef cl_event (OFXS_CL_API * PFN_clCreateUserEvent)(cl_context, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clSetUserEventStatus)(cl_event, cl_int);
typedef cl_int (OFXS_CL_API * PFN_clRetainEvent)(cl_event);
// OpenCL 1.2, Sections 5.10 and 5.13
typedef cl_int (OFXS_CL_API * PFN_clEnqueueMarkerWithWaitList)(cl_command_queue, cl_uint, const cl_event*, cl_event*);
typedef cl_int (OFXS_CL_API * PFN_clEnqueueBarrierWithWaitList)(cl_command_queue, cl_uint, const cl_event*, cl_event*);
typedef cl_int (OFXS_CL_API * PFN_clFlush)(cl_command_queue);

struct UserEvents
{
    PFN_clCreateUserEvent create = nullptr;
    PFN_clSetUserEventStatus setStatus = nullptr;
    PFN_clRetainEvent retain = nullptr;
};

// the busy kernel that holds the queue: one work-item, n steps of a linear congruential generator, whose result it
// writes so that the compiler keeps the loop
const char* const kHoldSource =
    "__kernel void sxGPUTestHold(__global uint* out, uint n)\n"
    "{\n"
    "    uint x = 1u;\n"
    "    for (uint i = 0; i < n; ++i) {\n"
    "        x = x * 1664525u + 1013904223u;\n"
    "    }\n"
    "    out[0] = x;\n"
    "}\n";

template <class F>
void
lookUp(const char* name,
       F* f)
{
#ifdef _WIN32
    HMODULE lib = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    // Through void (*)(), which -Wcast-function-type exempts: MinGW GCC rejects the direct cast from FARPROC.
    *f = lib ? reinterpret_cast<F>( reinterpret_cast<void (*)()>( GetProcAddress(lib, name) ) ) : nullptr;
#else
    void* lib = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL); // (the layer's, already loaded)
    *f = lib ? reinterpret_cast<F>( dlsym(lib, name) ) : nullptr;
#endif
}

UserEvents
userEvents()
{
    UserEvents u;
    lookUp("clCreateUserEvent", &u.create);
    lookUp("clSetUserEventStatus", &u.setStatus);
    lookUp("clRetainEvent", &u.retain);

    return u;
}

class OpenCLDevice
    : public Device
{
public:
    OpenCLDevice(const Functions* f,
                 cl_context context,
                 cl_command_queue queue,
                 cl_command_queue outOfOrder,
                 cl_command_queue other)
        : _f(f)
        , _context(context)
        , _queue(queue)
        , _outOfOrder(outOfOrder)
        , _other(other)
        , _u( userEvents() )
    {
    }

    ~OpenCLDevice() override
    {
        // the user events left queued: a driver may wait for them at exit (NVIDIA's does)
        for (cl_event e : _queued) {
            _u.setStatus(e, CL_COMPLETE);
            _f->releaseEvent(e);
        }
        _f->finish(_queue);
        if (_hold) {
            _f->releaseKernel(_hold);
        }
        if (_holdProgram) {
            _f->releaseProgram(_holdProgram);
        }
        if (_holdOut) {
            _f->releaseMemObject(_holdOut);
        }
        if (_outOfOrder) {
            _f->releaseCommandQueue(_outOfOrder);
        }
        if (_other) {
            _f->finish(_other);
            _f->releaseCommandQueue(_other);
        }
        _f->releaseCommandQueue(_queue);
        _f->releaseContext(_context);
    }

    OpenCLDevice(const OpenCLDevice&) = delete;
    OpenCLDevice& operator=(const OpenCLDevice&) = delete;

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiOpenCL; }
    void* queue() override { return _queue; }
    void* outOfOrderQueue() override { return _outOfOrder; }
    void* otherQueue() override { return _other; }

    bool canOrderQueues() const override { return true; }

    bool orderQueues(void* queue,
                     void* after) override
    {
        PFN_clEnqueueMarkerWithWaitList marker = nullptr;
        PFN_clEnqueueBarrierWithWaitList barrier = nullptr;
        PFN_clFlush flush = nullptr;
        lookUp("clEnqueueMarkerWithWaitList", &marker);
        lookUp("clEnqueueBarrierWithWaitList", &barrier);
        lookUp("clFlush", &flush);
        cl_event e = nullptr;
        if ( !marker || !barrier || !flush || (marker(static_cast<cl_command_queue>(after), 0, nullptr, &e) != CL_SUCCESS) ) {
            return false;
        }
        // (Section 5.13: a queue must be flushed before another one waits for its events)
        const bool ordered = (flush( static_cast<cl_command_queue>(after) ) == CL_SUCCESS) &&
                             (barrier(static_cast<cl_command_queue>(queue), 1, &e, nullptr) == CL_SUCCESS);
        _f->releaseEvent(e);

        return ordered;
    }

    bool gpu() override
    {
        cl_device_id device = nullptr;
        cl_bitfield type = 0;

        return (_f->getCommandQueueInfo(_queue, CL_QUEUE_DEVICE, sizeof(device), &device, nullptr) == CL_SUCCESS) &&
               (_f->getDeviceInfo(device, CL_DEVICE_TYPE, sizeof(type), &type, nullptr) == CL_SUCCESS) &&
               (type & CL_DEVICE_TYPE_GPU);
    }

    void* newBuffer(std::size_t bytes,
                    const void* init) override
    {
        cl_int err = CL_SUCCESS;

        return _f->createBuffer(_context, CL_MEM_READ_WRITE | (init ? CL_MEM_COPY_HOST_PTR : 0), bytes, const_cast<void*>(init), &err);
    }

    void read(void* buffer,
              std::size_t bytes,
              void* out) override
    {
        _f->enqueueReadBuffer(_queue, static_cast<cl_mem>(buffer), CL_TRUE, 0, bytes, out, 0, nullptr, nullptr);
    }

    void release(void* buffer) override { _f->releaseMemObject( static_cast<cl_mem>(buffer) ); }

    // factor busy kernels of about 1.5 s each, in the in-order queue: the commands after them wait for them. The gate
    // is the last one's event
    void* holdQueue(int factor) override
    {
        if ( !_holdSteps && !calibrate() ) {
            return nullptr;
        }
        cl_event gate = nullptr;
        for (int i = 0; i < factor; ++i) {
            if ( !enqueueHold(_holdSteps, (i + 1 == factor) ? &gate : nullptr) ) {
                if (gate) {
                    _f->releaseEvent(gate);
                }

                return nullptr;
            }
        }

        return gate;
    }

    bool held(void* gate) override
    {
        cl_int status = CL_COMPLETE;
        const cl_int err = _f->getEventInfo(static_cast<cl_event>(gate), CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr);

        return (err == CL_SUCCESS) && (status > CL_COMPLETE);
    }

    // (the busy kernel ends by itself)
    void openGate(void* gate) override { _f->releaseEvent( static_cast<cl_event>(gate) ); }

    // a user event: set to CL_OUT_OF_RESOURCES, which the layer logs as a kernel's fault (OpenCL 1.2,
    // clSetUserEventStatus: a negative status is an error), or left CL_SUBMITTED, which nothing waits for, until the
    // destructor completes it
    void* fakeSubmission(bool failed,
                         std::string* logKey) override
    {
        cl_int err = CL_SUCCESS;
        const cl_event e = _u.create(_context, &err);
        if (e && failed) {
            _u.setStatus(e, CL_OUT_OF_RESOURCES);
            *logKey = "opencl-exec" + std::to_string(CL_OUT_OF_RESOURCES);
        } else if (e) {
            _u.retain(e); // (the layer gets the other reference)
            _queued.push_back(e);
        }

        return e;
    }

    std::string driverVersion() override
    {
        cl_device_id device = nullptr;
        _f->getCommandQueueInfo(_queue, CL_QUEUE_DEVICE, sizeof(device), &device, nullptr);

        return info(device, CL_DRIVER_VERSION) + ", " + info(device, CL_DEVICE_VERSION);
    }

private:
    std::string info(cl_device_id device,
                     cl_uint what) const
    {
        char s[512] = { 0 };
        _f->getDeviceInfo(device, what, sizeof(s) - 1, s, nullptr);

        return s;
    }

    // builds the busy kernel, and finds the number of steps that it runs in about 1.5 s: false if it can't
    bool calibrate()
    {
        cl_int err = CL_SUCCESS;
        cl_device_id device = nullptr;
        if (_f->getCommandQueueInfo(_queue, CL_QUEUE_DEVICE, sizeof(device), &device, nullptr) != CL_SUCCESS) {
            return false;
        }
        const char* source = kHoldSource;
        _holdProgram = _f->createProgramWithSource(_context, 1, &source, nullptr, &err);
        if ( !_holdProgram || (_f->buildProgram(_holdProgram, 1, &device, "", nullptr, nullptr) != CL_SUCCESS) ) {
            return false;
        }
        _hold = _f->createKernel(_holdProgram, "sxGPUTestHold", &err);
        _holdOut = _f->createBuffer(_context, CL_MEM_READ_WRITE, sizeof(cl_uint), nullptr, &err);
        if (!_hold || !_holdOut) {
            return false;
        }
        // longer until it takes 100 ms, then scaled to 1.5 s. Each time is the shorter of two launches: a driver may
        // compile the kernel at its first launch (PoCL does), and a loaded machine may delay one, either of which can
        // take more than 100 ms for a kernel of a fraction of a millisecond
        const double target = 1500.;
        cl_uint steps = 1u << 16;
        double ms = 0.;
        for (;;) {
            for (int i = 0; i < 2; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                if ( !enqueueHold(steps, nullptr) || (_f->finish(_queue) != CL_SUCCESS) ) {
                    return false;
                }
                const double t = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ms = (i == 0) ? t : std::min(ms, t);
            }
            if ( (ms >= 100.) || (steps >= (1u << 30)) ) {
                break;
            }
            steps *= 4;
        }
        _holdSteps = static_cast<cl_uint>( std::min( 4294967295., std::max(1., steps * target / std::max(ms, 1e-3)) ) );

        return true;
    }

    bool enqueueHold(cl_uint steps,
                     cl_event* event)
    {
        const std::size_t one = 1;

        return (_f->setKernelArg( _hold, 0, sizeof(cl_mem), &_holdOut ) == CL_SUCCESS)
               && (_f->setKernelArg( _hold, 1, sizeof(steps), &steps ) == CL_SUCCESS)
               && (_f->enqueueNDRangeKernel(_queue, _hold, 1, nullptr, &one, nullptr, 0, nullptr, event) == CL_SUCCESS);
    }

    const Functions* _f;
    cl_context _context;
    cl_command_queue _queue;
    cl_command_queue _outOfOrder;
    cl_command_queue _other;
    UserEvents _u;
    std::vector<cl_event> _queued; // fakeSubmission()'s queued user events, with a reference each
    cl_program _holdProgram = nullptr; // the busy kernel of holdQueue(), built by calibrate()
    cl_kernel _hold = nullptr;
    cl_mem _holdOut = nullptr;
    cl_uint _holdSteps = 0; // its steps in about 1.5 s, 0 until calibrated
};
} // namespace

std::unique_ptr<Device>
openDevice(std::string* why)
{
    const Functions* f = functions();
    if (!f) {
        *why = "no OpenCL library (libOpenCL.so.1, OpenCL.dll)";

        return nullptr;
    }
    const UserEvents u = userEvents();
    if (!u.create || !u.setStatus || !u.retain) {
        *why = "no OpenCL 1.2 user events (clCreateUserEvent, clSetUserEventStatus, clRetainEvent)";

        return nullptr;
    }
    cl_uint n = 0;
    if ( (f->getPlatformIDs(0, nullptr, &n) != CL_SUCCESS) || (n == 0) ) {
        *why = "no OpenCL platform";

        return nullptr;
    }
    std::vector<cl_platform_id> platforms(n);
    f->getPlatformIDs(n, platforms.data(), nullptr);
    const char* wanted = std::getenv("SX_OPENCL_PLATFORM");
    for (cl_platform_id p : platforms) {
        char name[256] = { 0 };
        f->getPlatformInfo(p, CL_PLATFORM_NAME, sizeof(name) - 1, name, nullptr);
        if ( wanted && *wanted && (std::string(name).find(wanted) == std::string::npos) ) {
            continue;
        }
        cl_device_id device = nullptr;
        if (f->getDeviceIDs(p, CL_DEVICE_TYPE_ALL, 1, &device, nullptr) != CL_SUCCESS) {
            continue;
        }
        cl_int err = CL_SUCCESS;
        const cl_context context = f->createContext(nullptr, 1, &device, nullptr, nullptr, &err);
        if (!context) {
            continue;
        }
        const cl_command_queue queue = f->createCommandQueue(context, device, 0, &err);
        if (!queue) {
            f->releaseContext(context);
            continue;
        }
        const cl_command_queue outOfOrder = f->createCommandQueue(context, device, CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, &err);
        const cl_command_queue other = f->createCommandQueue(context, device, 0, &err);

        return std::unique_ptr<Device>( new OpenCLDevice(f, context, queue, outOfOrder, other) );
    }
    *why = wanted ? std::string("no OpenCL device on a platform named like ") + wanted : std::string("no OpenCL device");

    return nullptr;
}
} // namespace SxGPU
