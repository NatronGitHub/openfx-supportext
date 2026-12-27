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
 * The Metal backend of SupportExt's GPU layer (doc/gpu-layer.md, Sections 6.4 and 7), on Apple's platforms,
 * compiled with automatic reference counting: the host's queue gives the device; the layer builds its libraries
 * (MSL 3.0, safe math) and pipelines, caches them per device, source and kernel, and encodes the kernels in one
 * command buffer that it commits without waiting.
 */

#if !__has_feature(objc_arc)
#error "ofxsGPUMetal.mm is compiled with automatic reference counting (-fobjc-arc)"
#endif

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "ofxGPURender.h"

#include "ofxsGPUBackend.h"

namespace OFX {
namespace GPUDetail {
namespace {
[[noreturn]] void
fail(const std::string& message)
{
    throw GPUError(kOfxStatGPURenderFailed, message);
}

std::string
describe(NSError* error)
{
    // the full description (domain, code and user info: the compiler log), not localizedDescription, which can be
    // only "Compilation failed"
    return error ? std::string([[error description] UTF8String]) : std::string("no error description");
}

std::atomic<unsigned long> gBuilds(0);

// a library or a pipeline of the cache: built once, by the first render that needs it, while the renders that need
// another one go on (CP.43); nil after a failed build, which is remembered
template <class T>
struct Entry
{
    std::mutex mutex; // held while this entry builds
    bool built = false;
    T object = nil;
};

struct Cache
{
    std::mutex mutex; // guards the maps only, never held through a build
    std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<Entry<id<MTLLibrary> > > > libraries; // device, source hash and options
    std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<Entry<id<MTLComputePipelineState> > > > pipelines; // + kernel
};

Cache&
cache()
{
    static Cache* c = new Cache; // never destroyed: released at the last ofxsGPUUnload(), not at exit

    return *c;
}

// the entry of key in map, added if absent
template <class Map>
typename Map::mapped_type
entryOf(Map& map,
        const typename Map::key_type& key)
{
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);
    typename Map::mapped_type& slot = map[key];
    if (!slot) {
        slot = std::make_shared<typename Map::mapped_type::element_type>();
    }

    return slot;
}

// the compile options of Section 6.4: MSL 3.0, and no fast math (R3), and the key that names them in the cache
struct CompileOptions
{
    MTLCompileOptions* options;
    std::string key;
};

// built once (the SDK and the OS fix them for the process's life; thread-safe initialization), read-only afterwards
const CompileOptions&
compileOptions()
{
    static const CompileOptions o = [] {
        MTLCompileOptions* options = [MTLCompileOptions new];

        options.languageVersion = MTLLanguageVersion3_0;
#if defined(__MAC_15_0) || defined(__IPHONE_18_0) // an SDK that has mathMode (Xcode 16 or later)
        if (@available(macOS 15.0, iOS 18.0, *)) {
            options.mathMode = MTLMathModeSafe;
            options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;

            return CompileOptions{ options, "msl3.0 safe precise" };
        }
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // deprecated from macOS 15, where mathMode replaces it
        options.fastMathEnabled = NO;
#pragma clang diagnostic pop

        return CompileOptions{ options, "msl3.0 nofast" };
    }();

    return o;
}

// the command buffers of the past renders (Section 7): an error is logged at a later render or at the last unload, and
// Metal gets no completed handler, a block whose code is in the plug-in's binary
Submissions<id<MTLCommandBuffer> >&
submissions()
{
    static auto* s = new Submissions<id<MTLCommandBuffer> >; // never destroyed: released at the last ofxsGPUUnload()

    return *s;
}

// polls a command buffer without waiting: true if it has completed or failed, after logging its error, or if it is nil
bool
done(id<MTLCommandBuffer> cb)
{
    if (!cb) {
        return true; // (nothing to wait for, nor to release)
    }
    const MTLCommandBufferStatus status = cb.status;
    if ( (status == MTLCommandBufferStatusError) || cb.error ) {
        logOnce( "metal-exec " + describe(cb.error), "a Metal command buffer failed after the render returned: " + describe(cb.error) );
    }

    return status >= MTLCommandBufferStatusCompleted;
}

// a destructor that couldn't keep its submission (out of memory): logged once, never throws (C.36)
void
logFailedKeep() noexcept
{
    try {
        logOnce("metal-keep", "out of memory: a Metal command buffer's error, if any, is not logged");
    } catch (...) {
    }
}

class MetalBackend
    : public Backend
{
public:
    explicit MetalBackend(void* queue)
        : _queue( (__bridge id<MTLCommandQueue>)queue ) // the host owns its objects: __bridge only
        , _device(_queue.device)
    {
        if (!_device) {
            fail("the host's Metal queue has no device");
        }
    }

    ~MetalBackend() override
    {
        if (_encoder) {
            [_encoder endEncoding];
            if (_committable && !_discarded) {
                [_commandBuffer commit]; // no wait; the command buffer keeps the buffers it uses
                // its error is logged later, without waiting (Section 6.4), unless it has already completed
                try {
                    if ( !done(_commandBuffer) ) {
                        submissions().add(_commandBuffer, done);
                    }
                } catch (...) { // (out of memory: an error of it isn't logged)
                    logFailedKeep();
                }
            }
        }
    }

    MetalBackend(const MetalBackend&) = delete;
    MetalBackend& operator=(const MetalBackend&) = delete;

    std::string deviceName() const override { return std::string([_device.name UTF8String]); }
    std::uint64_t maxAllocation() const override { return _device.maxBufferLength; }

    std::uint64_t bufferSize(void* handle) const override
    {
        return ( (__bridge id<MTLBuffer>)handle ).length;
    }

    void* createScratch(std::size_t bytes) override
    {
        id<MTLBuffer> b = [_device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];

        return keep(b);
    }

    void* createUpload(const void* data,
                       std::size_t bytes) override
    {
        id<MTLBuffer> b = [_device newBufferWithBytes:data length:bytes options:MTLResourceStorageModeShared];

        return keep(b);
    }

    void discard() noexcept override { _discarded = true; } // the render is unwinding: nothing of it runs

    void launch(const GPUKernelSource& source,
                const char* kernelName,
                const void* params,
                std::size_t paramBytes,
                const std::vector<void*>& buffers,
                int width,
                int height) override
    {
        _committable = false; // until this launch is fully encoded: a failed launch commits nothing
        id<MTLComputePipelineState> pipeline = pipelineFor(source, kernelName);
        if (!_encoder) {
            _commandBuffer = [_queue commandBuffer];
            _encoder = [_commandBuffer computeCommandEncoder]; // the default, serial, dispatch type
            if (!_commandBuffer || !_encoder) {
                fail("no Metal command buffer");
            }
        } else {
            [_encoder memoryBarrierWithScope:MTLBarrierScopeBuffers]; // the passes depend on each other
        }
        [_encoder setComputePipelineState:pipeline];
        [_encoder setBytes:params length:paramBytes atIndex:0];
        for (std::size_t i = 0; i < buffers.size(); ++i) {
            // nil for an absent image, which the kernel never reads (Section 4.2)
            [_encoder setBuffer:(__bridge id<MTLBuffer>)buffers[i] offset:0 atIndex:i + 1];
        }
        const NSUInteger w = pipeline.threadExecutionWidth;
        const NSUInteger h = (std::max)(NSUInteger(1), pipeline.maxTotalThreadsPerThreadgroup / w);
        [_encoder dispatchThreads:MTLSizeMake(width, height, 1) threadsPerThreadgroup:MTLSizeMake(w, h, 1)];
        _committable = true;
    }

private:
    void* keep(id<MTLBuffer> b)
    {
        if (!b) {
            throw GPUError(kOfxStatGPUOutOfMemory, "no Metal buffer");
        }
        _owned.push_back(b); // released with the backend, after the commit

        return (__bridge void*)b;
    }

    id<MTLComputePipelineState> pipelineFor(const GPUKernelSource& source,
                                            const char* kernelName)
    {
        Cache& c = cache();
        const std::uint64_t device = _device.registryID;
        const CompileOptions& options = compileOptions();
        const std::string hash = std::string(source.sha256) + " " + options.key; // the source and the options (Section 6.4)
        const auto library = entryOf( c.libraries, std::make_pair(device, hash) );
        {
            std::lock_guard<std::mutex> lock(library->mutex);
            if (!library->built) {
                library->built = true;
                ++gBuilds;
                const std::string text = sourceWithBackend(source, "METAL");
                NSString* s = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
                NSError* error = nil;
                library->object = s ? [_device newLibraryWithSource:s options:options.options error:&error] : nil;
                if (!library->object) {
                    logOnce( "metal-build " + deviceName() + hash, "the Metal library did not build on " + deviceName() + ":\n" + describe(error) );
                }
            }
            if (!library->object) {
                fail("the Metal library did not build on " + deviceName()); // remembered
            }
        }
        const auto pipeline = entryOf( c.pipelines, std::make_pair(device, hash + "/" + kernelName) );
        std::lock_guard<std::mutex> lock(pipeline->mutex);
        if (!pipeline->built) {
            pipeline->built = true;
            id<MTLFunction> function = [library->object newFunctionWithName:@(kernelName)];
            NSError* error = nil;
            pipeline->object = function ? [_device newComputePipelineStateWithFunction:function error:&error] : nil;
            if (!pipeline->object) {
                logOnce( "metal-pipeline " + deviceName() + hash + kernelName,
                         std::string("no Metal pipeline for ") + kernelName + " on " + deviceName() + ": " + describe(error) );
            }
        }
        if (!pipeline->object) {
            fail(std::string("no Metal pipeline for ") + kernelName);
        }

        return pipeline->object;
    }

    id<MTLCommandQueue> _queue;
    id<MTLDevice> _device;
    id<MTLCommandBuffer> _commandBuffer = nil;
    id<MTLComputeCommandEncoder> _encoder = nil;
    bool _committable = false; // false before the first launch, and after a failed one
    bool _discarded = false;
    std::vector<id<MTLBuffer> > _owned;
};

unsigned long
builds()
{
    return gBuilds;
}

std::unique_ptr<Backend>
openBackend(void* queue)
{
    return std::unique_ptr<Backend>( new MetalBackend(queue) );
}

void
retire(bool all)
{
    submissions().retire(done, all, [](auto&) {}); // (a command buffer keeps what it uses)
}

void
keep(void* handle)
{
    if (handle) {
        submissions().add( (__bridge_transfer id<MTLCommandBuffer>)handle, done );
    }
}

std::size_t
pending()
{
    return submissions().size();
}

void
purge()
{
    // (Metal keeps no buffers for reuse)
}

void
release()
{
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);

    c.pipelines.clear();
    c.libraries.clear();
}
} // namespace

const BackendOps&
metalOps()
{
    static const BackendOps ops = { GPUApiEnum::eGPUApiMetal, "Metal", openBackend, retire, purge, release, pending, keep, builds };

    return ops;
}
} // namespace GPUDetail
} // namespace OFX
