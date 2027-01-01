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
 * The Metal backend of SupportExt's GPU layer (doc/gpu-layer.md, Sections 6.4 and 7), on Apple's platforms: the
 * host's queue gives the device; the layer builds its libraries (MSL 3.0, safe math) and pipelines, caches them per
 * device, source and kernel, and encodes the kernels in one command buffer that it commits without waiting.
 *
 * Plain C++, not Objective-C++: it sends Metal's messages through the Objective-C runtime's C functions
 * (objc_msgSend, sel_registerName, objc_lookUpClass), so that the binary that links it has no Objective-C metadata
 * (__objc_* sections), which can keep an image loaded: dyld never unloads one that isn't a bundle (Section 6.4).
 * Ownership follows Cocoa's rules, by hand: a Ref holds one reference, adopted from alloc, new... and the handles that
 * the tests hand over, retained otherwise; a Pool drains what the getters and the error out-parameters autorelease.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <objc/NSObjCRuntime.h> // (C: NSInteger, NSUInteger)
#include <objc/message.h>
#include <objc/runtime.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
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
// the types and constants of Metal's headers (Objective-C only) that the backend uses
struct Size // MTLSize
{
    NSUInteger width, height, depth;
};
constexpr NSUInteger kLanguageVersion3_0 = (3 << 16) + 0; // MTLLanguageVersion3_0
constexpr NSInteger kMathModeSafe = 0; // MTLMathModeSafe
constexpr NSInteger kMathFloatingPointFunctionsPrecise = 1; // MTLMathFloatingPointFunctionsPrecise
constexpr NSUInteger kResourceStorageModeShared = 0 << 4; // MTLResourceStorageModeShared
constexpr NSUInteger kResourceStorageModePrivate = 2 << 4; // MTLResourceStorageModePrivate
constexpr NSUInteger kBarrierScopeBuffers = 1 << 0; // MTLBarrierScopeBuffers
constexpr NSUInteger kCommandBufferStatusCompleted = 4; // MTLCommandBufferStatusCompleted
constexpr NSUInteger kCommandBufferStatusError = 5; // MTLCommandBufferStatusError

// a method, by its selector and its type R(A...) as Metal's headers declare it: method(receiver, args...) sends the
// message (nil answers 0 or nil) through objc_msgSend cast to that type, as the runtime requires; the arguments convert
// to the declared parameter types, so that a literal 0 is passed as an NSUInteger where the method takes one
template <class F>
class Method;

template <class R, class ... A>
class Method<R(A...)>
{
public:
    explicit Method(const char* name)
        : _selector( sel_registerName(name) )
    {
    }

    R operator()(id receiver,
                 A... args) const
    {
        return reinterpret_cast<R (*)(id, SEL, A...)>(&objc_msgSend)(receiver, _selector, args...);
    }

private:
    SEL _selector;
};

id
toId(void* p)
{
    return static_cast<id>(p);
}

// the methods that the backend sends, registered once (thread-safe initialization)
struct Methods
{
    Method<id()> alloc{ "alloc" };
    Method<id()> init{ "init" };
    Method<void()> drain{ "drain" };
    Method<id()> newObject{ "new" };
    Method<id()> description{ "description" };
    Method<const char*()> utf8String{ "UTF8String" };
    Method<void(NSUInteger)> setLanguageVersion{ "setLanguageVersion:" };
    Method<void(NSInteger)> setMathMode{ "setMathMode:" };
    Method<void(NSInteger)> setMathFloatingPointFunctions{ "setMathFloatingPointFunctions:" };
    Method<void(BOOL)> setFastMathEnabled{ "setFastMathEnabled:" };
    Method<id()> device{ "device" };
    Method<id()> name{ "name" };
    Method<std::uint64_t()> registryID{ "registryID" };
    Method<NSUInteger()> maxBufferLength{ "maxBufferLength" };
    Method<NSUInteger()> length{ "length" };
    Method<id(NSUInteger, NSUInteger)> newBufferWithLength{ "newBufferWithLength:options:" };
    Method<id(const void*, NSUInteger, NSUInteger)> newBufferWithBytes{ "newBufferWithBytes:length:options:" };
    Method<id(id, id, id*)> newLibraryWithSource{ "newLibraryWithSource:options:error:" };
    Method<id(id)> newFunctionWithName{ "newFunctionWithName:" };
    Method<id(id, id*)> newComputePipelineState{ "newComputePipelineStateWithFunction:error:" };
    Method<NSUInteger()> threadExecutionWidth{ "threadExecutionWidth" };
    Method<NSUInteger()> maxTotalThreadsPerThreadgroup{ "maxTotalThreadsPerThreadgroup" };
    Method<id()> commandBuffer{ "commandBuffer" };
    Method<id()> computeCommandEncoder{ "computeCommandEncoder" };
    Method<void(NSUInteger)> memoryBarrierWithScope{ "memoryBarrierWithScope:" };
    Method<void(id)> setComputePipelineState{ "setComputePipelineState:" };
    Method<void(const void*, NSUInteger, NSUInteger)> setBytes{ "setBytes:length:atIndex:" };
    Method<void(id, NSUInteger, NSUInteger)> setBuffer{ "setBuffer:offset:atIndex:" };
    Method<void(Size, Size)> dispatchThreads{ "dispatchThreads:threadsPerThreadgroup:" };
    Method<void()> endEncoding{ "endEncoding" };
    Method<void()> commit{ "commit" };
    Method<NSUInteger()> status{ "status" };
    Method<id()> error{ "error" };
};

const Methods&
msg()
{
    static const Methods m;

    return m;
}

// one reference to an Objective-C object, or nil, released with the Ref
class Ref
{
public:
    Ref() noexcept = default;

    // takes over a reference that the caller owns (alloc, new..., a handle given by __bridge_retained)
    static Ref adopt(id object) noexcept
    {
        Ref r;

        r._object = object;

        return r;
    }

    // a new reference to an object that the caller doesn't own (a getter's result, the host's handles)
    static Ref retain(id object) noexcept
    {
        if (object) {
            CFRetain(object);
        }

        return adopt(object);
    }

    Ref(Ref&& other) noexcept
        : _object(other._object)
    {
        other._object = nil;
    }

    Ref& operator=(Ref&& other) noexcept
    {
        if (this != &other) {
            reset();
            _object = other._object;
            other._object = nil;
        }

        return *this;
    }

    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() { reset(); }

    id get() const noexcept { return _object; }

    explicit operator bool() const noexcept { return _object != nil; }

private:
    void reset() noexcept
    {
        if (_object) {
            CFRelease(_object);
            _object = nil;
        }
    }

    id _object = nil;
};

// an autorelease pool (NSAutoreleasePool) for the scope, at each entry point of the backend: the getters' results, the
// error out-parameters and what Metal autoreleases inside its methods would otherwise stay until the host's thread
// exits, if it has no pool of its own
class Pool
{
public:
    Pool()
    {
        static const id poolClass = toId( objc_lookUpClass("NSAutoreleasePool") ); // (Foundation, linked)

        _pool = msg().init( msg().alloc(poolClass) );
    }

    ~Pool() { msg().drain(_pool); }

    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

private:
    id _pool;
};

[[noreturn]] void
fail(const std::string& message)
{
    throw GPUError(kOfxStatGPURenderFailed, message);
}

// a string's UTF-8 text (empty for nil)
std::string
utf8(id string)
{
    const char* s = msg().utf8String(string);

    return s ? std::string(s) : std::string();
}

// an NSString of the UTF-8 text, owned (CFString is toll-free bridged with NSString); nil if the text isn't UTF-8
Ref
nsString(const std::string& text)
{
    const CFStringRef s = CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>( text.data() ),
                                                  static_cast<CFIndex>( text.size() ), kCFStringEncodingUTF8, false);

    // (a CFStringRef is const only to C; the object is ours, and messages may be sent to it)
    return Ref::adopt( toId( const_cast<CFMutableStringRef>(s) ) );
}

std::string
describe(id error)
{
    // the full description (domain, code and user info: the compiler log), not localizedDescription, which can be
    // only "Compilation failed"
    if (!error) {
        return "no error description";
    }
    Pool pool;

    return utf8( msg().description(error) );
}

std::atomic<unsigned long> gBuilds(0);

// a library or a pipeline of the cache: built once, by the first render that needs it, while the renders that need
// another one go on (CP.43); nil after a failed build, which is remembered
struct Entry
{
    std::mutex mutex; // held while this entry builds
    bool built = false;
    Ref object;
};

struct Cache
{
    std::mutex mutex; // guards the maps only, never held through a build
    std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<Entry> > libraries; // device, source hash and options
    std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<Entry> > pipelines; // + kernel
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
    Ref options; // nil without Metal's MTLCompileOptions class
    std::string key;
};

// built once (the OS fixes them for the process's life; thread-safe initialization), read-only afterwards
const CompileOptions&
compileOptions()
{
    static const CompileOptions o = [] {
        Ref options = Ref::adopt( msg().newObject( toId( objc_lookUpClass("MTLCompileOptions") ) ) );

        msg().setLanguageVersion(options.get(), kLanguageVersion3_0);
        if ( __builtin_available(macOS 15.0, iOS 18.0, *) ) {
            msg().setMathMode(options.get(), kMathModeSafe);
            msg().setMathFloatingPointFunctions(options.get(), kMathFloatingPointFunctionsPrecise);

            return CompileOptions{ std::move(options), "msl3.0 safe precise" };
        }
        // deprecated from macOS 15, where mathMode replaces it
        msg().setFastMathEnabled(options.get(), NO);

        return CompileOptions{ std::move(options), "msl3.0 nofast" };
    }();

    return o;
}

// the command buffers of the past renders (Section 7): an error is logged at a later render or at the last unload, and
// Metal gets no completed handler, a block whose code would be in the plug-in's binary
Submissions<Ref>&
submissions()
{
    static auto* s = new Submissions<Ref>; // never destroyed: released at the last ofxsGPUUnload()

    return *s;
}

// polls a command buffer without waiting: true if it has completed or failed, after logging its error, or if it is nil
bool
done(const Ref& cb)
{
    if (!cb) {
        return true; // (nothing to wait for, nor to release)
    }
    Pool pool;
    const NSUInteger status = msg().status( cb.get() );
    const id error = msg().error( cb.get() );
    if ( (status == kCommandBufferStatusError) || error ) {
        logOnce( "metal-exec " + describe(error), "a Metal command buffer failed after the render returned: " + describe(error) );
    }

    return status >= kCommandBufferStatusCompleted;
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
        : _queue( Ref::retain( toId(queue) ) ) // a reference of the backend's own: the host owns its objects
    {
        Pool pool;

        _device = Ref::retain( msg().device( _queue.get() ) );
        if (!_device) {
            fail("the host's Metal queue has no device");
        }
    }

    ~MetalBackend() override
    {
        Pool pool;

        commit();
        // released here, in the pool, rather than after this body
        _owned.clear();
        _device = Ref();
        _queue = Ref();
    }

    MetalBackend(const MetalBackend&) = delete;
    MetalBackend& operator=(const MetalBackend&) = delete;

    std::string deviceName() const override
    {
        Pool pool;

        return utf8( msg().name( _device.get() ) );
    }

    std::uint64_t maxAllocation() const override
    {
        Pool pool;

        return msg().maxBufferLength( _device.get() );
    }

    std::uint64_t bufferSize(void* handle) const override
    {
        Pool pool;

        return msg().length( toId(handle) );
    }

    void* createScratch(std::size_t bytes) override
    {
        Pool pool;

        return keep( Ref::adopt( msg().newBufferWithLength(_device.get(), bytes, kResourceStorageModePrivate) ) );
    }

    void* createUpload(const void* data,
                       std::size_t bytes) override
    {
        Pool pool;

        return keep( Ref::adopt( msg().newBufferWithBytes(_device.get(), data, bytes, kResourceStorageModeShared) ) );
    }

    void discard() noexcept override { _discarded = true; } // the render is unwinding: nothing more of it runs

    // Metal's watchdog measures a command buffer (Section 6.4): the next launch starts a new one, which the queue
    // executes after this one
    void endGroup() override
    {
        Pool pool;

        commit();
    }

    void launch(const GPUKernelSource& source,
                const char* kernelName,
                const void* params,
                std::size_t paramBytes,
                const std::vector<void*>& buffers,
                int width,
                int height) override
    {
        Pool pool;

        _committable = false; // until this launch is fully encoded: a failed launch commits nothing
        const id pipeline = pipelineFor(source, kernelName);
        if (!_encoder) {
            _commandBuffer = Ref::retain( msg().commandBuffer( _queue.get() ) );
            // the default, serial, dispatch type
            _encoder = Ref::retain( msg().computeCommandEncoder( _commandBuffer.get() ) );
            if (!_commandBuffer || !_encoder) {
                fail("no Metal command buffer");
            }
        } else {
            msg().memoryBarrierWithScope(_encoder.get(), kBarrierScopeBuffers); // the passes depend on each other
        }
        const id encoder = _encoder.get();
        msg().setComputePipelineState(encoder, pipeline);
        msg().setBytes(encoder, params, paramBytes, 0);
        for (std::size_t i = 0; i < buffers.size(); ++i) {
            // nil for an absent image, which the kernel never reads (Section 4.2)
            msg().setBuffer(encoder, toId(buffers[i]), 0, i + 1);
        }
        const NSUInteger w = msg().threadExecutionWidth(pipeline);
        const NSUInteger h = (std::max)(NSUInteger(1), msg().maxTotalThreadsPerThreadgroup(pipeline) / w);
        msg().dispatchThreads(encoder, Size{ NSUInteger(width), NSUInteger(height), 1 }, Size{ w, h, 1 });
        _committable = true;
    }

private:
    // ends the encoder and commits the current command buffer, without waiting, unless a launch failed or the render is
    // unwinding; the next launch starts a new one. Each committed command buffer is kept in the submissions, unless it
    // has already completed, so that its error is logged later, without waiting (Section 6.4); the command buffer
    // keeps the buffers it uses
    void commit() noexcept
    {
        if (!_encoder) {
            return;
        }
        msg().endEncoding( _encoder.get() );
        if (_committable && !_discarded) {
            msg().commit( _commandBuffer.get() );
            try {
                if ( !done(_commandBuffer) ) {
                    submissions().add(std::move(_commandBuffer), done);
                }
            } catch (...) { // (out of memory: an error of it isn't logged)
                logFailedKeep();
            }
        }
        _encoder = Ref();
        _commandBuffer = Ref();
        _committable = false;
    }

    void* keep(Ref b)
    {
        if (!b) {
            throw GPUError(kOfxStatGPUOutOfMemory, "no Metal buffer");
        }
        const id handle = b.get();
        _owned.push_back( std::move(b) ); // released with the backend, after the commit

        return handle;
    }

    // the pipeline, owned by the cache until the last unload (ofxsGPUUnload(): never during a render)
    id pipelineFor(const GPUKernelSource& source,
                   const char* kernelName)
    {
        Cache& c = cache();
        const std::uint64_t device = msg().registryID( _device.get() );
        const CompileOptions& options = compileOptions();
        const std::string hash = std::string(source.sha256) + " " + options.key; // the source and the options (Section 6.4)
        const auto library = entryOf( c.libraries, std::make_pair(device, hash) );
        {
            std::lock_guard<std::mutex> lock(library->mutex);
            if (!library->built) {
                const Ref s = nsString( sourceWithBackend(source, "METAL") ); // (throws: not remembered)
                library->built = true;
                ++gBuilds;
                id error = nil; // (autoreleased)
                if (s && options.options) {
                    library->object = Ref::adopt( msg().newLibraryWithSource(_device.get(), s.get(), options.options.get(), &error) );
                }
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
            const Ref n = nsString(kernelName);
            const Ref function = Ref::adopt( n ? msg().newFunctionWithName( library->object.get(), n.get() ) : nil );
            id error = nil; // (autoreleased)
            if (function) {
                pipeline->object = Ref::adopt( msg().newComputePipelineState(_device.get(), function.get(), &error) );
            }
            if (!pipeline->object) {
                logOnce( "metal-pipeline " + deviceName() + hash + kernelName,
                         std::string("no Metal pipeline for ") + kernelName + " on " + deviceName() + ": " + describe(error) );
            }
        }
        if (!pipeline->object) {
            fail(std::string("no Metal pipeline for ") + kernelName);
        }

        return pipeline->object.get();
    }

    Ref _queue;
    Ref _device;
    Ref _commandBuffer;
    Ref _encoder;
    bool _committable = false; // false before the first launch, and after a failed one
    bool _discarded = false;
    std::vector<Ref> _owned;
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
    Pool pool;

    submissions().retire(done, all, [](auto&) {}); // (a command buffer keeps what it uses)
}

void
keep(void* handle)
{
    if (handle) {
        Pool pool;

        submissions().add(Ref::adopt( toId(handle) ), done); // (the reference that the caller gives)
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
    Pool pool;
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
