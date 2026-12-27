// The plug-in binary of functional_gpu_unload (gpu_unload.cpp): a module with its own copy of the GPU layer, as a
// plug-in has. sxGPUUnloadPrepare() loads the layer and renders once, which builds the program, so that the
// test's hold covers no compile; sxGPUUnloadRender() then renders one kernel on the queue it is given, without
// waiting for it, and sxGPUUnloadFinish() unloads the layer (the last ofxsGPUUnload()).
#include <cstdio>

#include "ofxsGPU.h"

OFXS_GPU_DECLARE_KERNELS(sxGPUTestKernels)

namespace {
// one render of sxGPUTestIEEE: 0, or 1 if it failed (a device that the layer refuses)
int
render(int metal,
       void* queue)
{
    try {
        OFX::RenderArguments a = OFX::RenderArguments();
        a.isEnabledOpenCLRender = !metal;
        a.isEnabledMetalRender = (metal != 0);
        a.pOpenCLCmdQ = metal ? nullptr : queue;
        a.pMetalCmdQ = metal ? queue : nullptr;
        OFX::GPURender r(metal ? OFX::GPUApiEnum::eGPUApiMetal : OFX::GPUApiEnum::eGPUApiOpenCL, a);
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
sxGPUUnloadPrepare(int metal,
                   void* queue)
{
    OFX::ofxsGPULoad();
    const int status = render(metal, queue);
    if (status != 0) {
        OFX::ofxsGPUUnload();
    }

    return status;
}

// after sxGPUUnloadPrepare(): renders; 0, or 1 if the render failed
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadRender(int metal,
                  void* queue)
{
    return render(metal, queue);
}

// the last ofxsGPUUnload()
extern "C" __attribute__((visibility("default"))) void
sxGPUUnloadFinish()
{
    OFX::ofxsGPUUnload();
}
