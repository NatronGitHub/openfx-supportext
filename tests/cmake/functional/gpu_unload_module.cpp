// The plug-in binary of functional_gpu_unload (gpu_unload.cpp): a module with its own copy of the GPU layer, as a
// plug-in has. sxGPUUnloadPrepare() loads the layer and renders once, which builds the program, so that the
// test's hold covers no compile; sxGPUUnloadRender() then renders one kernel on the queue it is given, without
// waiting for it, and sxGPUUnloadFinish() unloads the layer (the last ofxsGPUUnload()). sxGPUUnloadPrepared() counts
// the sxGPUUnloadPrepare() calls since the binary was loaded: 1 after a reload, if the unload discarded its state.
#include <cstdio>

#include "ofxsGPU.h"

OFXS_GPU_DECLARE_KERNELS(sxGPUTestKernels)

namespace {
int gPrepared = 0; // the sxGPUUnloadPrepare() calls of this load of the binary

// one render of sxGPUTestIEEE on api's queue (an OFX::GPUApiEnum): 0, or 1 if it failed (a device that the layer
// refuses)
int
render(int api,
       void* queue)
{
    try {
        const OFX::GPUApiEnum e = static_cast<OFX::GPUApiEnum>(api);
        OFX::GPURender r(e, queue); // (the queue as the host passes it, for every API)
        const float values[4] = { 0.f, 1.f, -1.f, 1.f + 1.f / 4096 };
        OFX::GPUBuffer in = r.upload(values, 4);
        OFX::GPUBuffer out = r.scratch(OfxRectI{ 0, 0, 8, 1 }, 1);
        OfxsGPUProbeParams p;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestIEEE", p, { in, OFX::ofxsGPUOutput(out) }, OfxRectI{ 0, 0, 1, 1 } );
    } catch (const OFX::GPUError& e) {
        std::printf("the render failed: %s\n", e.what());

        return 1;
    }

    return 0;
}
} // namespace

// loads the layer and renders once (the layer stays loaded): 0, or 1 if the render failed, the layer then unloaded
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadPrepare(int api,
                   void* queue)
{
    ++gPrepared;
    OFX::ofxsGPULoad();
    const int status = render(api, queue);
    if (status != 0) {
        OFX::ofxsGPUUnload();
    }

    return status;
}

// after sxGPUUnloadPrepare(): renders; 0, or 1 if the render failed
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadRender(int api,
                  void* queue)
{
    return render(api, queue);
}

// the last ofxsGPUUnload()
extern "C" __attribute__((visibility("default"))) void
sxGPUUnloadFinish()
{
    OFX::ofxsGPUUnload();
}

// the sxGPUUnloadPrepare() calls since the binary was loaded
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadPrepared()
{
    return gPrepared;
}
