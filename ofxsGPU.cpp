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
 * The device interface of SupportExt's GPU layer (ofxsGPU.h, doc/gpu-layer.md, Sections 6.1 and 7): the choice of
 * the API, the "supported" properties, OFXS_GPU_DISABLE, the images' descriptors and their checks (Section 4.2), and
 * the render object, which dispatches to the backend of its API (ofxsGPUOpenCL.cpp, ofxsGPUMetal.cpp).
 */

#include "ofxsGPU.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <mutex>
#include <set>

#include "ofxGPURender.h"

#include "ofxsGPUBackend.h"
#include "ofxsGPUProvisional.h"

namespace OFX {
namespace {
// OFXS_GPU_DISABLE, read once (Section 6.1)
GPUApiSet
disabledApis()
{
    static std::once_flag once;
    static GPUApiSet disabled;

    std::call_once(once, [] {
        std::string s;
#ifdef _MSC_VER
        char* v = nullptr;
        std::size_t len = 0;
        if ( (_dupenv_s(&v, &len, "OFXS_GPU_DISABLE") != 0) || !v ) {
            return;
        }
        s = v;
        std::free(v);
#else
        const char* v = std::getenv("OFXS_GPU_DISABLE");
        if (!v) {
            return;
        }
        s = v;
#endif
        for (char& ch : s) {
            ch = static_cast<char>( std::tolower( static_cast<unsigned char>(ch) ) ); // OpenCL, Metal, CUDA too
        }
        if ( (s == "1") || (s == "all") ) {
            disabled = GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA};
#ifdef OFXS_GPU_PROVISIONAL_APIS
            disabled.insert(GPUApiEnum::eGPUApiHIP);
            disabled.insert(GPUApiEnum::eGPUApiSYCL);
#endif

            return;
        }
        std::size_t begin = 0;
        while ( begin <= s.size() ) {
            std::size_t end = s.find(',', begin);
            if (end == std::string::npos) {
                end = s.size();
            }
            std::string name = s.substr(begin, end - begin);
            const std::size_t first = name.find_first_not_of(" \t");
            const std::size_t last = name.find_last_not_of(" \t");
            name = (first == std::string::npos) ? std::string() : name.substr(first, last - first + 1);
            if (name == "opencl") {
                disabled.insert(GPUApiEnum::eGPUApiOpenCL);
            } else if (name == "metal") {
                disabled.insert(GPUApiEnum::eGPUApiMetal);
            } else if (name == "cuda") {
                disabled.insert(GPUApiEnum::eGPUApiCUDA);
            } else if (name == "hip") {
#ifdef OFXS_GPU_PROVISIONAL_APIS
                disabled.insert(GPUApiEnum::eGPUApiHIP);
#endif
            } else if (name == "sycl") {
#ifdef OFXS_GPU_PROVISIONAL_APIS
                disabled.insert(GPUApiEnum::eGPUApiSYCL);
#endif
            } else if ( !name.empty() ) {
                GPUDetail::logOnce("disable " + name, "OFXS_GPU_DISABLE: unknown API \"" + name + "\" (1, all, or a list of opencl, metal, cuda, hip and sycl)");
            }
            begin = end + 1;
        }
    });

    return disabled;
}

// the APIs that this build has
GPUApiSet
compiledApis()
{
    GPUApiSet r;

    for (const GPUDetail::BackendOps* b : GPUDetail::backends()) {
        r.insert(b->api);
    }

    return r;
}

const GPUApiEnum kApis[] = { GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA,
#ifdef OFXS_GPU_PROVISIONAL_APIS
                             GPUApiEnum::eGPUApiHIP, GPUApiEnum::eGPUApiSYCL
#endif
};

std::mutex gMutex; // guards gLoadCount and gDeclared
int gLoadCount = 0;
GPUApiSet gDeclared; // the APIs that an ofxsGPUDescribe() of this binary declared

[[noreturn]] void
fail(const std::string& message)
{
    throw GPUError(kOfxStatGPURenderFailed, message);
}
} // namespace

namespace GPUDetail {
namespace {
struct Log
{
    std::mutex mutex;
    std::set<std::string> seen;
};

Log&
theLog()
{
    static Log* log = new Log; // never destroyed: logs may come at exit

    return *log;
}
} // namespace

void
logOnce(const std::string& key,
        const std::string& message)
{
    Log& log = theLog();
    std::lock_guard<std::mutex> lock(log.mutex);

    if ( log.seen.insert(key).second ) {
        std::fprintf( stderr, "openfx-supportext: GPU: %s\n", message.c_str() );
    }
}

bool
loggedOnce(const std::string& key)
{
    Log& log = theLog();
    std::lock_guard<std::mutex> lock(log.mutex);

    return log.seen.count(key) != 0;
}

const std::vector<const BackendOps*>&
backends()
{
    static const std::vector<const BackendOps*> b = {
#ifndef __APPLE__
        &openCLOps(),
#else
        &metalOps(),
#endif
#ifdef OFXS_GPU_HAVE_CUDA
        &cudaOps(),
#endif
#ifdef OFXS_GPU_HAVE_HIP
        &hipOps(),
#endif
#ifdef OFXS_GPU_HAVE_SYCL
        &syclOps(),
#endif
    };

    return b;
}

const BackendOps*
backendOps(GPUApiEnum api)
{
    for (const BackendOps* b : backends()) {
        if (b->api == api) {
            return b;
        }
    }

    return nullptr;
}

void
retireSubmissions(bool all)
{
    for (const BackendOps* b : backends()) {
        b->retire(all);
    }
}

void
keepSubmission(GPUApiEnum api,
               void* handle)
{
    if ( const BackendOps* b = backendOps(api) ) {
        b->keep(handle);
    }
}

std::size_t
pendingSubmissions()
{
    std::size_t n = 0;

    for (const BackendOps* b : backends()) {
        n += b->pending();
    }

    return n;
}

unsigned long
programBuilds()
{
    unsigned long n = 0;

    for (const BackendOps* b : backends()) {
        n += b->builds();
    }

    return n;
}

std::string
sourceWithBackend(const GPUKernelSource& source,
                  const char* backend)
{
    std::string s = std::string("#define OFXS_GPU_BACKEND_") + backend + " 1\n";

    s.append(source.text, source.length);

    return s;
}
} // namespace GPUDetail

void
ofxsGPULoad()
{
    std::lock_guard<std::mutex> lock(gMutex);

    ++gLoadCount;
}

void
ofxsGPUUnload()
{
    std::lock_guard<std::mutex> lock(gMutex);

    if (gLoadCount == 0) {
        return; // an unload after a failed load
    }
    if (--gLoadCount == 0) {
        // logs the faults it finds and waits for no queue; NVIDIA's release of a buffer may wait until its queue's queued
        // work has run, which runs no plug-in code (Section 6.3)
        GPUDetail::retireSubmissions(true);
        for (const GPUDetail::BackendOps* b : GPUDetail::backends()) {
            b->release();
        }
    }
}

void
ofxsGPUPurge()
{
    GPUDetail::retireSubmissions(false); // (the finished ones: their buffers go to the pool)
    for (const GPUDetail::BackendOps* b : GPUDetail::backends()) {
        b->purge();
    }
}

GPUApiSet
ofxsGPUAvailable(const GPUApiSet& apis)
{
    const GPUApiSet compiled = compiledApis();
    const GPUApiSet disabled = disabledApis();
    GPUApiSet r;

    for (GPUApiEnum a : kApis) {
        if ( apis.contains(a) && compiled.contains(a) && !disabled.contains(a) ) {
            r.insert(a);
        }
    }

    return r;
}

void
ofxsGPUDescribe(ImageEffectDescriptor& desc,
                const GPUApiSet& apis)
{
    const GPUApiSet available = ofxsGPUAvailable(apis);

    if ( available.contains(GPUApiEnum::eGPUApiOpenCL) ) {
        desc.setSupportsOpenCLRender(true);
    }
    if ( available.contains(GPUApiEnum::eGPUApiMetal) ) {
        desc.setSupportsMetalRender(true);
    }
    if ( available.contains(GPUApiEnum::eGPUApiCUDA) ) {
        // a render with the host's stream returns without waiting; a host without streams gets renders that wait at
        // their end, as OFX asks (Section 6.5)
        desc.setSupportsCudaRender(true);
        desc.setSupportsCudaStream(true);
    }
#ifdef OFXS_GPU_PROVISIONAL_APIS
    if ( available.contains(GPUApiEnum::eGPUApiHIP) ) {
        // OFX 1.4 and 1.5 hosts don't know it: no throw
        desc.getPropertySet().propSetString(kOfxImageEffectPropHIPRenderSupported, "true", 0, false);
    }
    if ( available.contains(GPUApiEnum::eGPUApiSYCL) ) {
        desc.getPropertySet().propSetString(kOfxImageEffectPropSYCLRenderSupported, "true", 0, false);
    }
#endif
    std::lock_guard<std::mutex> lock(gMutex);
    for (GPUApiEnum a : kApis) {
        if ( available.contains(a) ) {
            gDeclared.insert(a);
        }
    }
}

void
ofxsGPUSetInstanceSupport(ImageEffect& effect,
                          const GPUApiSet& apis)
{
    const GPUApiSet available = ofxsGPUAvailable(apis);
    const GPUApiSet compiled = compiledApis();
    const auto on = [&](GPUApiEnum a) { return available.contains(a); };

    // through the Support library's instance setters, as GPUInstanceDecision::update(): one write path (they don't
    // throw on an OFX 1.4 host, which doesn't know the properties)
    if ( compiled.contains(GPUApiEnum::eGPUApiOpenCL) ) {
        effect.setSupportsOpenCLRender( on(GPUApiEnum::eGPUApiOpenCL) );
    }
    if ( compiled.contains(GPUApiEnum::eGPUApiMetal) ) {
        effect.setSupportsMetalRender( on(GPUApiEnum::eGPUApiMetal) );
    }
    if ( compiled.contains(GPUApiEnum::eGPUApiCUDA) ) {
        effect.setSupportsCudaRender( on(GPUApiEnum::eGPUApiCUDA) );
        effect.setSupportsCudaStream( on(GPUApiEnum::eGPUApiCUDA) );
    }
#ifdef OFXS_GPU_PROVISIONAL_APIS
    // the provisional properties have no setter in the Support library: set directly, without throwing on a host that
    // doesn't know them (every host, for now)
    if ( compiled.contains(GPUApiEnum::eGPUApiHIP) ) {
        effect.getPropertySet().propSetString(kOfxImageEffectPropHIPRenderSupported,
                                              on(GPUApiEnum::eGPUApiHIP) ? "true" : "false", false);
    }
    if ( compiled.contains(GPUApiEnum::eGPUApiSYCL) ) {
        effect.getPropertySet().propSetString(kOfxImageEffectPropSYCLRenderSupported,
                                              on(GPUApiEnum::eGPUApiSYCL) ? "true" : "false", false);
    }
#endif
}

GPUApiEnum
ofxsGPUApiFromArgs(const RenderArguments& args)
{
    // first: a texture render has kOfxImageEffectPropMetalEnabled 0 (ofxGPURender.h), and its images are
    // id<MTLTexture>, which a CPU render must never take for pixels
    if (args.isEnabledMetalTextureRender) {
        fail("Metal textures are not supported, only Metal buffers");
    }
    const int n = (args.isEnabledOpenCLRender ? 1 : 0) + (args.isEnabledMetalRender ? 1 : 0) + (args.isEnabledCudaRender ? 1 : 0);

    if (n == 0) {
        return GPUApiEnum::eGPUApiNone;
    }
    if (n > 1) {
        fail("the host enabled more than one GPU API for a render");
    }
    const GPUApiEnum api = args.isEnabledOpenCLRender ? GPUApiEnum::eGPUApiOpenCL :
                           args.isEnabledMetalRender ? GPUApiEnum::eGPUApiMetal : GPUApiEnum::eGPUApiCUDA;
    bool declared = false;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        declared = gDeclared.contains(api);
    }
    if ( !declared || !ofxsGPUAvailable(GPUApiSet{api}).contains(api) ) {
        fail("the host enabled a GPU API that the plug-in did not declare, or that OFXS_GPU_DISABLE turns off");
    }

    return api;
}

GPUImage::GPUImage(const Image* image)
    : _handle(nullptr)
    , _bytes(0)
{
    _desc.x1 = _desc.y1 = _desc.x2 = _desc.y2 = 0;
    _desc.rowStride = 0;
    _desc.nComponents = 4;
    _desc.depth = OFXS_GPU_DEPTH_FLOAT;
    _desc.present = 0;
    if (!image) {
        return;
    }
    if ( image->getOpenCLImage() ) {
        fail("OpenCL images are not supported, only OpenCL buffers");
    }
    int sampleBytes = 0;
    switch ( image->getPixelDepth() ) {
    case eBitDepthUByte:
        _desc.depth = OFXS_GPU_DEPTH_UBYTE;
        sampleBytes = 1;
        break;
    case eBitDepthUShort:
        _desc.depth = OFXS_GPU_DEPTH_USHORT;
        sampleBytes = 2;
        break;
    case eBitDepthFloat:
        _desc.depth = OFXS_GPU_DEPTH_FLOAT;
        sampleBytes = 4;
        break;
    default:
        fail("an image depth other than 8-bit, 16-bit and float");
    }
    const int nComponents = image->getPixelComponentCount();
    if ( (nComponents < 1) || (nComponents > 4) ) {
        fail("an image with other than 1 to 4 components");
    }
    const OfxRectI& b = image->getBounds();
    _desc.nComponents = nComponents;
    _desc.present = 1;
    if ( (b.x1 >= b.x2) || (b.y1 >= b.y2) ) {
        return; // empty bounds: every fetch is black, no buffer is read
    }
    const std::int64_t rowBytes = image->getRowBytes();
    const std::int64_t width = static_cast<std::int64_t>(b.x2) - b.x1;
    const std::int64_t height = static_cast<std::int64_t>(b.y2) - b.y1;
    if ( (rowBytes <= 0) || (rowBytes % sampleBytes != 0) || (rowBytes < width * nComponents * sampleBytes) ) {
        fail("image row bytes that are not positive multiples of the sample size, at least a row");
    }
    if ( !image->getPixelData() ) {
        fail("an image with no buffer");
    }
    _desc.x1 = b.x1;
    _desc.y1 = b.y1;
    _desc.x2 = b.x2;
    _desc.y2 = b.y2;
    if (rowBytes / sampleBytes > std::numeric_limits<int>::max()) {
        fail("image rows too large");
    }
    _desc.rowStride = static_cast<int>(rowBytes / sampleBytes);
    _handle = const_cast<void*>( image->getPixelData() );
    _bytes = static_cast<std::uint64_t>( (height - 1) * rowBytes + width * nComponents * sampleBytes );
}

namespace {
// the queue or stream that the host passed for api in args (null: a CUDA render without a stream, Section 6.5)
void*
queueOf(GPUApiEnum api,
        const RenderArguments& args)
{
    switch (api) {
    case GPUApiEnum::eGPUApiOpenCL:
        if (!args.pOpenCLCmdQ) {
            fail("no OpenCL command queue in the render arguments");
        }

        return args.pOpenCLCmdQ;
    case GPUApiEnum::eGPUApiMetal:
        if (!args.pMetalCmdQ) {
            fail("no Metal command queue in the render arguments");
        }

        return args.pMetalCmdQ;
    case GPUApiEnum::eGPUApiCUDA:
        return args.pCudaStream; // (optional: kOfxImageEffectPropCudaStream)
#ifdef OFXS_GPU_PROVISIONAL_APIS
    case GPUApiEnum::eGPUApiHIP:
        // (the Support library's RenderArguments has no HIP stream: the plug-in passes it to GPURender(api, queue))
        fail("no HIP stream in the render arguments: OFX has no HIP properties yet");
    case GPUApiEnum::eGPUApiSYCL:
        // (the same for the SYCL queue)
        fail("no SYCL queue in the render arguments: OFX has no SYCL properties yet");
#endif
    default:
        fail("a GPU API that the render arguments don't carry");
    }
}
} // namespace

GPURender::GPURender(GPUApiEnum api,
                     const RenderArguments& args)
    : GPURender( api, queueOf(api, args) )
{
}

GPURender::GPURender(GPUApiEnum api,
                     void* queue)
    : _api(api)
    , _uncaught( std::uncaught_exceptions() )
{
    GPUDetail::retireSubmissions(false); // logs the faults of the past renders (Section 7), without waiting
    const GPUDetail::BackendOps* b = GPUDetail::backendOps(api);
    if (!b) {
        fail("a GPU API that this build does not have");
    }
    _backend = b->open(queue);
}

GPURender::~GPURender()
{
    if ( _backend && (std::uncaught_exceptions() > _uncaught) ) {
        _backend->discard(); // a failure (a later launch, scratch() or upload(), or the plug-in's own): see Section 6.8
    }
}

std::string
GPURender::deviceName() const
{
    return _backend->deviceName();
}

void
GPURender::endGroup()
{
    _backend->endGroup();
}

GPUBuffer
GPURender::scratch(const OfxRectI& bounds,
                   int nComponents)
{
    if ( (nComponents < 1) || (nComponents > 4) ) {
        fail("a scratch buffer with other than 1 to 4 components");
    }
    OfxsGPUImageDesc d;
    d.x1 = bounds.x1;
    d.y1 = bounds.y1;
    d.x2 = (std::max)(bounds.x1, bounds.x2);
    d.y2 = (std::max)(bounds.y1, bounds.y2);
    d.nComponents = nComponents;
    d.depth = OFXS_GPU_DEPTH_FLOAT;
    d.present = 1;
    const std::uint64_t width = static_cast<std::uint64_t>( static_cast<std::int64_t>(d.x2) - d.x1 );
    const std::uint64_t height = static_cast<std::uint64_t>( static_cast<std::int64_t>(d.y2) - d.y1 );
    if (width * nComponents > static_cast<std::uint64_t>( std::numeric_limits<int>::max() ) ) {
        fail("scratch rows too large");
    }
    d.rowStride = static_cast<int>(width * nComponents);
    // checked before multiplying (ES.103): rowBytes < 2^33, and height * rowBytes only if within the limit
    const std::uint64_t rowBytes = width * nComponents * sizeof(float);
    if ( (rowBytes > 0) && ( height > _backend->maxAllocation() / rowBytes ) ) {
        throw GPUError(kOfxStatGPUOutOfMemory, "a scratch buffer above the device's allocation limit");
    }
    const std::uint64_t bytes = height * rowBytes;

    return GPUBuffer( _backend->createScratch( static_cast<std::size_t>( (std::max)(bytes, std::uint64_t(4)) ) ), d );
}

GPUBuffer
GPURender::uploadBytes(const void* data,
                       std::size_t bytes)
{
    if ( (bytes == 0) || !data ) {
        fail("an empty table");
    }
    if ( bytes > _backend->maxAllocation() ) {
        throw GPUError(kOfxStatGPUOutOfMemory, "a table above the device's allocation limit");
    }
    OfxsGPUImageDesc d;
    d.x1 = d.y1 = d.x2 = d.y2 = 0;
    d.rowStride = 0;
    d.nComponents = 1;
    d.depth = OFXS_GPU_DEPTH_FLOAT;
    d.present = 0;

    return GPUBuffer(_backend->createUpload(data, bytes), d);
}

void
GPURender::launchBytes(const GPUKernelSource& source,
                       const char* kernelName,
                       const void* params,
                       std::size_t paramBytes,
                       std::initializer_list<GPUArg> args,
                       const OfxRectI& window)
{
    const bool empty = (window.x1 >= window.x2) || (window.y1 >= window.y2);
    std::vector<void*> buffers;

    for (const GPUArg& a : args) {
        const OfxsGPUImageDesc& d = *a._desc;
        if (a._writes) {
            // the bounds of what a launch writes contain its window (Section 4.2)
            if ( !d.present || ( !empty && ( (d.x1 > window.x1) || (d.y1 > window.y1) || (d.x2 < window.x2) || (d.y2 < window.y2) ) ) ) {
                fail("an output whose bounds don't contain the launch window");
            }
        }
        if ( a._hostImage && a._handle && (a._bytes > 0) && (_backend->bufferSize(a._handle) < a._bytes) ) {
            fail("an image buffer smaller than its bounds need");
        }
        buffers.push_back(a._handle);
    }
    if (empty) {
        return;
    }
    const std::int64_t width = static_cast<std::int64_t>(window.x2) - window.x1;
    const std::int64_t height = static_cast<std::int64_t>(window.y2) - window.y1;
    if ( ( width > std::numeric_limits<int>::max() ) || ( height > std::numeric_limits<int>::max() ) ) {
        fail("a launch window too large");
    }
    _backend->launch( source, kernelName, params, paramBytes, buffers, static_cast<int>(width), static_cast<int>(height) );
}
} // namespace OFX
