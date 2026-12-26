// The SYCL device of functional_gpu_runtime_sycl and functional_gpu_unload_sycl (gpu_runtime_device.h): the first
// GPU, or the first CPU device with SX_SYCL_DEVICE=cpu, and an in-order queue standing in for the host's, with an
// asynchronous handler that prints the faults it gets. A queue is held by a single_task that spins on a word of host
// USM memory (an atomic_ref of system scope, SYCL 2020, Section 4.15.3), which openGate() sets; a queued submission is
// the event of a kernel on a queue held until the test allocates, frees or reads a buffer again, or destroys the
// device (on CUDA devices, sycl::free waits for the device's queued work, doc/gpu-layer.md, Section 6.7). The first
// hold compiles both kernels first. SYCL events carry no error status: the device has no failed submission.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include <sycl/sycl.hpp>

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
using Flag = sycl::atomic_ref<int, sycl::memory_order::relaxed, sycl::memory_scope::system,
                              sycl::access::address_space::global_space>;

void
printFaults(sycl::exception_list faults)
{
    for (const std::exception_ptr& e : faults) {
        try {
            std::rethrow_exception(e);
        } catch (const sycl::exception& x) {
            std::fprintf(stderr, "SYCL asynchronous fault: %s\n", x.what());
        }
    }
}

// a queue held until its word of host memory is set
struct Gate
{
    sycl::queue queue;
    int* word = nullptr;
    sycl::event spin;
    bool open = false;
};

class SYCLDevice
    : public Device
{
public:
    explicit SYCLDevice(const sycl::device& d)
        : _queue(d, printFaults, sycl::property::queue::in_order{})
        , _ooo( _queue.get_context(), d, printFaults )
        , _other( _queue.get_context(), d, printFaults, sycl::property::queue::in_order{} )
        , _fake( _queue.get_context(), d, printFaults, sycl::property::queue::in_order{} )
    {
    }

    ~SYCLDevice() override
    {
        releaseFakes();
        for (sycl::queue* q : { &_queue, &_ooo, &_other, &_fake }) {
            q->wait();
        }
    }

    SYCLDevice(const SYCLDevice&) = delete;
    SYCLDevice& operator=(const SYCLDevice&) = delete;

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiSYCL; }
    void* queue() override { return &_queue; }
    void* outOfOrderQueue() override { return &_ooo; }
    void* otherQueue() override { return &_other; }
    bool gpu() override { return _queue.get_device().is_gpu(); }

    void* newBuffer(std::size_t bytes,
                    const void* init) override
    {
        releaseFakes();
        void* p = sycl::malloc_device(bytes, _queue);
        if (p && init) {
            _queue.memcpy(p, init, bytes).wait();
        }

        return p;
    }

    void read(void* buffer,
              std::size_t bytes,
              void* out) override
    {
        releaseFakes();
        _queue.wait();
        _queue.memcpy(out, buffer, bytes).wait();
    }

    void release(void* buffer) override
    {
        releaseFakes();
        sycl::free(buffer, _queue);
    }

    // factor is unused: the hold ends at openGate()
    void* holdQueue(int /*factor*/) override { return hold(_queue); }

    bool held(void* gate) override { return !static_cast<Gate*>(gate)->open; }

    void openGate(void* gate) override
    {
        Gate* g = static_cast<Gate*>(gate);
        if (!g->open) {
            g->open = true;
            Flag( *g->word ).store(1);
        }
        g->spin.wait();
        sycl::free(g->word, g->queue);
        delete g;
    }

    // a kernel's event on a queue held until releaseFakes() (a sycl::event* for keepSubmission()); no failed one
    void* fakeSubmission(bool failed,
                         std::string* /*logKey*/) override
    {
        if (failed) {
            return nullptr;
        }
        if (!_fakeGate) {
            _fakeGate = static_cast<Gate*>( hold(_fake) );
        }

        return new sycl::event( empty(_fake) );
    }

    std::string driverVersion() override
    {
        const sycl::device d = _queue.get_device();

        return "SYCL " + d.get_info<sycl::info::device::version>() + ", driver " +
               d.get_info<sycl::info::device::driver_version>() + ", " +
               d.get_platform().get_info<sycl::info::platform::name>();
    }

private:
    // lets the queued stand-ins' queue run
    void releaseFakes()
    {
        if (_fakeGate) {
            openGate(_fakeGate);
            _fakeGate = nullptr;
        }
    }

    // a spin kernel on q; the first hold compiles it and the stand-ins' kernel before the hold (AdaptiveCpp compiles a
    // kernel at its first submission, which waits for the device's queued work on CUDA devices)
    Gate* hold(sycl::queue& q)
    {
        int* word = sycl::malloc_host<int>(1, q);
        if (!word) {
            return nullptr;
        }
        Gate* g = new Gate{ q, word, sycl::event(), false };
        if (!_compiled) {
            *word = 1;
            spin(q, word).wait();
            empty(q).wait();
            _compiled = true;
        }
        *word = 0;
        g->spin = spin(q, word);

        return g;
    }

    static sycl::event spin(sycl::queue& q,
                            int* word)
    {
        return q.single_task([=] {
            Flag f(*word);
            while (f.load() == 0) {
            }
        });
    }

    static sycl::event empty(sycl::queue& q) { return q.single_task([] {}); }

    sycl::queue _queue;
    sycl::queue _ooo; // out of order
    sycl::queue _other;
    sycl::queue _fake; // the queued stand-ins' queue, held by _fakeGate from the first one until releaseFakes()
    Gate* _fakeGate = nullptr;
    bool _compiled = false;
};
} // namespace

std::unique_ptr<Device>
openDevice(std::string* why)
{
    const char* env = std::getenv("SX_SYCL_DEVICE");
    const bool cpu = env && (std::strcmp(env, "cpu") == 0);
    try {
        const sycl::device d = cpu ? sycl::device(sycl::cpu_selector_v) : sycl::device(sycl::gpu_selector_v);

        return std::unique_ptr<Device>( new SYCLDevice(d) );
    } catch (const sycl::exception& e) {
        *why = std::string("no SYCL ") + (cpu ? "CPU" : "GPU") + " device: " + e.what();

        return nullptr;
    }
}
} // namespace SxGPU
