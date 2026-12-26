// The OpenCL device of functional_gpu_runtime (gpu_runtime_device.h): the first device of the first platform (or of
// the first platform whose name contains SX_OPENCL_PLATFORM), a context and an in-order queue standing in for the
// host's, through the functions that the layer loads (ofxsGPUOpenCLAPI.h).
#include <cstdlib>
#include <string>
#include <vector>

#include "ofxsGPUOpenCLAPI.h"

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
using namespace OFX::GPUOpenCL;

class OpenCLDevice
    : public Device
{
public:
    OpenCLDevice(const Functions* f,
                 cl_context context,
                 cl_command_queue queue,
                 cl_command_queue outOfOrder)
        : _f(f)
        , _context(context)
        , _queue(queue)
        , _outOfOrder(outOfOrder)
    {
    }

    ~OpenCLDevice() override
    {
        _f->finish(_queue);
        if (_outOfOrder) {
            _f->releaseCommandQueue(_outOfOrder);
        }
        _f->releaseCommandQueue(_queue);
        _f->releaseContext(_context);
    }

    OpenCLDevice(const OpenCLDevice&) = delete;
    OpenCLDevice& operator=(const OpenCLDevice&) = delete;

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiOpenCL; }
    void* queue() override { return _queue; }
    void* outOfOrderQueue() override { return _outOfOrder; }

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

private:
    const Functions* _f;
    cl_context _context;
    cl_command_queue _queue;
    cl_command_queue _outOfOrder;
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

        return std::unique_ptr<Device>( new OpenCLDevice(f, context, queue, outOfOrder) );
    }
    *why = wanted ? std::string("no OpenCL device on a platform named like ") + wanted : std::string("no OpenCL device");

    return nullptr;
}
} // namespace SxGPU
