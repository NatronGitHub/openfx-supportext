// functional_gpu_unload: the GPU layer runs none of the plug-in's code after the plug-in's binary is unloaded
// (doc/gpu-layer.md, Section 7). The plug-in binary (gpu_unload_module.cpp) renders once, which builds its program;
// then, on a held queue (gpu_runtime_device.h: a busy kernel on OpenCL, a shared event on Metal, a stream that waits
// for a value in host memory on CUDA), it renders a kernel,
// which stays queued, and unloads the layer (ofxsGPUUnload()). The test unloads the binary (dlclose), checks that it
// is unmapped and that the hold still lasts, and only then lets the queue run and waits for it. A driver callback
// registered by the render (as clSetEventCallback was) would then call unmapped code, and the test would crash.
// A hold that ended before the render returned (a busy kernel too short on the device, or a render that waited for
// it) is tried once more, twice as long, and then fails. The layer's unload waits for no queue, but on an OpenCL driver
// whose release of the queued render's buffers waits until the hold has run (NVIDIA's), the kernel has run before the
// dlclose: the test then prints "SKIPPED: dlclose with pending work: not exercised on this driver", once nothing has
// crashed (not a failure with SX_GPU_REQUIRE_DEVICE=1). A Metal or CUDA unload that waits fails it. On SYCL, the last
// unload waits for the queued render by design (doc/gpu-layer.md, Section 6.7: AdaptiveCpp's runtime calls the
// plug-in's kernel launchers until they have run): the watchdog opens the queue after 2 s, the unload must have waited
// for it, and the test then unloads the binary and runs more work on the queue, which must not call into it.
// Prints "SKIPPED: <why>" without a device or on one that the layer refuses (a failure with SX_GPU_REQUIRE_DEVICE=1),
// or where the system keeps the binary loaded, which makes the check moot.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include <dlfcn.h>

#include "gpu_runtime_device.h"

int
main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // (a crash keeps the lines before it in the log)
    const char* const path = SX_GPU_UNLOAD_MODULE; // the plug-in binary's path (CMakeLists.txt)
    // no device, or one that the layer refuses: a skip, or a failure with SX_GPU_REQUIRE_DEVICE=1
    const auto skip = [](const std::string& why,
                         bool device) {
        const char* require = std::getenv("SX_GPU_REQUIRE_DEVICE");
        if ( device && require && (std::string(require) == "1") ) {
            std::printf("FAIL: SX_GPU_REQUIRE_DEVICE=1: %s\n", why.c_str());

            return 1;
        }
        std::printf("SKIPPED: %s\n", why.c_str());

        return 0;
    };
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        return skip("no device: " + why, true);
    }
    typedef int (*Entry)(int, void*);
    typedef void (*Finish)();
    const int api = static_cast<int>( dev->api() );
    const bool opencl = (dev->api() == OFX::GPUApiEnum::eGPUApiOpenCL);
#ifdef OFXS_GPU_PROVISIONAL_APIS
    const bool sycl = (dev->api() == OFX::GPUApiEnum::eGPUApiSYCL);
#else
    const bool sycl = false;
#endif
    // waits for the queue
    const auto wait = [&] {
        void* probe = dev->newBuffer(4, nullptr);
        int sink = 0;
        dev->read(probe, sizeof(sink), &sink);
        dev->release(probe);
    };
    const auto since = [](std::chrono::steady_clock::time_point t0) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    bool still = false;
    bool unloadWaited = false;
    double unloadMs = 0.;
    for (int factor = 1; ; factor *= 2) {
        void* module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!module) {
            std::printf("FAIL: %s\n", dlerror());

            return 1;
        }
        const Entry prepare = reinterpret_cast<Entry>( dlsym(module, "sxGPUUnloadPrepare") );
        const Entry render = reinterpret_cast<Entry>( dlsym(module, "sxGPUUnloadRender") );
        const Finish finish = reinterpret_cast<Finish>( dlsym(module, "sxGPUUnloadFinish") );
        if (!prepare || !render || !finish) {
            std::printf("FAIL: no sxGPUUnloadPrepare, sxGPUUnloadRender or sxGPUUnloadFinish in the plug-in binary: %s\n", dlerror());
            dlclose(module);

            return 1;
        }
        if (prepare(api, dev->queue()) != 0) {
            dlclose(module);
            wait();

            return skip("the plug-in binary's render failed (a device that the layer refuses)", true);
        }
        wait(); // (the queue is idle before the hold)
        void* gate = dev->holdQueue(factor);
        if (!gate) {
            finish();
            dlclose(module);
            std::printf("FAIL: the test can't hold the queue\n");

            return 1;
        }
        // the watchdog opens a Metal or CUDA queue after 20 s if the render or the unload waits for it: the test then fails
        // instead of hanging
        SxGPU::GateWatchdog watchdog( *dev, gate, std::chrono::seconds(sycl ? 2 : 20) );
        auto t0 = std::chrono::steady_clock::now();
        const int rendered = render(api, dev->queue());
        const double renderMs = since(t0);
        const bool heldAfterRender = dev->held(gate);
        t0 = std::chrono::steady_clock::now();
        finish();
        unloadMs = since(t0);
        const bool heldAfterUnload = dev->held(gate);
        dlclose(module);
        void* again = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        still = (again != nullptr);
        if (again) {
            dlclose(again);
        }
        // the kernel runs now: any callback that the render registered runs after it
        const bool ended = watchdog.open();
        wait();
        if (rendered != 0) {
            return skip("the plug-in binary's render failed (a device that the layer refuses)", true);
        }
        if (sycl) {
            if (heldAfterRender && !heldAfterUnload && ended && (unloadMs > 1000.)) {
                break; // (the unload waited for the hold, which the watchdog ended: exercised)
            }
            std::printf("FAIL: the SYCL unload didn't wait for the queued render (the render took %.1f ms, held after it: %d; "
                        "the unload %.1f ms)\n", renderMs, heldAfterRender ? 1 : 0, unloadMs);

            return 1;
        }
        if (heldAfterRender && heldAfterUnload && !ended) {
            break; // (exercised)
        }
        if ( (factor == 2) && heldAfterRender && !heldAfterUnload && opencl ) {
            // twice, the last unload returned only once the hold had run: its release of the queued render's buffers
            // waits until the queue has run its work (NVIDIA's does, Section 6.3), so the kernel ran before the dlclose
            unloadWaited = true;
            break;
        }
        if (factor == 2) {
            std::printf("FAIL: the hold of the queue ended before the plug-in binary was unloaded, twice (the render took %.1f ms, "
                        "the unload %.1f ms): the render or the unload waited for the queue%s\n", renderMs, unloadMs,
                        opencl ? ", or the device ran the busy kernel faster than its calibration" : "");

            return 1;
        }
        std::printf("the hold of the queue ended before the plug-in binary was unloaded (the render took %.1f ms, the unload "
                    "%.1f ms): once more, twice as long\n", renderMs, unloadMs);
    }
    dev.reset();
    if (still) {
        return skip("the system keeps the plug-in binary loaded after dlclose(): nothing ran after an unload", false);
    }
    if (unloadWaited) {
        // (nothing crashed; the layer's unload waits for no queue, the driver's release did)
        char why[256];
        std::snprintf(why, sizeof(why), "dlclose with pending work: not exercised on this driver (the last ofxsGPUUnload() "
                      "returned only once the hold had run, after %.1f ms: the driver's release of the queued render's "
                      "buffers waits until the queue has run its work); nothing crashed", unloadMs);

        return skip(why, false);
    }
    if (sycl) {
        std::printf("the SYCL unload waited %.1f ms for the queued render; the plug-in binary was then unloaded, more work "
                    "ran on the queue, and nothing called into it: passed\n", unloadMs);

        return 0;
    }
    std::printf("the plug-in binary was unloaded while its kernel was queued, and nothing called into it: passed\n");

    return 0;
}
