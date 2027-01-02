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
 * The backends of SupportExt's GPU layer for the CUDA family (doc/gpu-layer.md, Sections 6.5, 6.8 and 7): CUDA
 * (ofxsGPUCUDA.cpp) and HIP (ofxsGPUHIP.cpp), which share their host flow, written once here over a driver adapter
 * API that each backend defines:
 * - the kernels come compiled ahead of time, a binary embedded compressed next to their text (GPUKernelBinaries), which
 *   the layer decompresses and the driver loads as a module, once per context (CUDA) or device (HIP) and source;
 * - a launch copies its parameter block, an argument by value (OfxsGPUBlock, gpu/ofxsGPUCompatCUDA.h), and the tables
 *   reach the device through the module's upload kernel (ofxsGPUUploadWords, there too), whose launch copies the words,
 *   never through a copy from host memory, which the driver may make wait for the stream;
 * - scratch and uploaded buffers are stream-ordered allocations of the host's stream, freed on it at the end of the
 *   render, so that nothing waits for the stream;
 * - with a stream, the render records an event at its end and keeps it until a later render or the last unload
 *   finds it complete, polling without waiting, which logs a kernel's fault: the driver gets no callback;
 * - without a stream (CUDA only: OFX then asks the plug-in to complete its work before it returns), the render uses
 *   the legacy default stream of the current context, and waits for it at its end.
 *
 * API is a struct of static functions (ofxsGPUCUDA.cpp's CUDAAdapter): the types Place (where the work goes: a
 * context or a device), Stream, Module, Function and Event as opaque values, and the driver calls with uniform
 * signatures, returning the driver's status, 0 for success. Internal to the components GPU_CUDA and GPU_HIP.
 */

#ifndef openfx_supportext_ofxsGPUCUDAFamily_h
#define openfx_supportext_ofxsGPUCUDAFamily_h

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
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
namespace CUDAFamily {
/// The words of one launch of the upload kernel: the host's twin of OfxsGPUUploadWords (gpu/ofxsGPUCompatCUDA.h)
constexpr int kUploadWords = 1000;
struct UploadWords
{
    unsigned int w[kUploadWords];
};
static_assert(sizeof(UploadWords) == 4000, "OfxsGPUUploadWords layout");

/// The shared state and backend of one API of the family
template <class API>
class Family
{
public:
    using Place = typename API::Place;

    // what the layer needs of a device, checked once per device (Section 6.5)
    struct DeviceInfo
    {
        bool ok = false;
        std::string error;
        std::string name;
        std::uint64_t totalMemory = 0;
        std::string arch; // the compute capability, or the GPU architecture: for the logs
    };

    // a kernel of a module, with its block shape (the driver's occupancy suggestion, Section 6.5)
    struct Kernel
    {
        typename API::Function function{};
        unsigned int blockX = 0;
        unsigned int blockY = 0;
    };

    // a module of the cache: loaded once, by the first render that needs it, while the renders that need another
    // module go on (CP.43); a failed load is remembered
    struct ModuleEntry
    {
        std::mutex mutex; // held while this module loads, and while its kernels are looked up
        bool built = false;
        bool loaded = false;
        Place place{};
        typename API::Module module{};
        std::string image; // the decompressed binary while the driver may read it (API::kModuleReadsImage), else empty
        std::map<std::string, Kernel> kernels;
    };

    struct Cache
    {
        std::mutex mutex; // guards the maps only, never held through a load
        std::map<std::uint64_t, DeviceInfo> devices; // per device
        std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<ModuleEntry> > modules; // per place and source
    };

    static Cache& cache()
    {
        static auto* c = new Cache; // never destroyed: released at the last ofxsGPUUnload(), not at exit

        return *c;
    }

    static std::atomic<unsigned long>& builds()
    {
        static std::atomic<unsigned long> n(0);

        return n;
    }

    // for the tests: allocations and polls that fail (failAllocations(), failPolls())
    static std::atomic<int>& allocationFailures()
    {
        static std::atomic<int> n(0);

        return n;
    }

    static std::atomic<int>& pollFailures()
    {
        static std::atomic<int> n(0);

        return n;
    }

    // whether the last unload found renders still running: their modules are then never unloaded (Section 6.5)
    static std::atomic<bool>& inFlightAtUnload()
    {
        static std::atomic<bool> b(false);

        return b;
    }

    static bool takeFailure(std::atomic<int>& n)
    {
        int k = n.load();
        while ( (k > 0) && !n.compare_exchange_weak(k, k - 1) ) {
        }

        return k > 0;
    }

    [[noreturn]] static void fail(const std::string& message)
    {
        throw GPUError(kOfxStatGPURenderFailed, message);
    }

    // a driver error: kOfxStatGPUOutOfMemory for a shortage of memory (Section 7), else kOfxStatGPURenderFailed
    [[noreturn]] static void failWith(int err,
                                      const std::string& what)
    {
        throw GPUError(API::isOutOfMemory(err) ? kOfxStatGPUOutOfMemory : kOfxStatGPURenderFailed,
                       what + ": " + API::kName + " error " + API::errorName(err));
    }

    // a past render (Section 7): the event recorded at its end, on its place
    class Submission
    {
    public:
        Submission(Place p,
                   typename API::Event e)
            : _place(p)
            , _event(e)
        {
        }

        Submission(Submission&& o) noexcept
            : _place(o._place)
            , _event(o._event)
        {
            o._event = typename API::Event{};
        }

        Submission& operator=(Submission&& o) noexcept
        {
            if (this != &o) {
                destroy();
                _place = o._place;
                _event = o._event;
                o._event = typename API::Event{};
            }

            return *this;
        }

        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

        ~Submission() { destroy(); }

        const Place& place() const { return _place; }
        typename API::Event event() const { return _event; }

    private:
        // the driver releases a recorded event that hasn't completed once the device has completed it, and returns at
        // once (cuEventDestroy, hipEventDestroy)
        void destroy() noexcept
        {
            if (_event) {
                typename API::Scope scope(_place);
                if ( scope.ok() ) {
                    API::eventDestroy(_event);
                } else {
                    API::dropped( scope.status() ); // (released with its context)
                }
                _event = typename API::Event{};
            }
        }

        Place _place;
        typename API::Event _event;
    };

    static Submissions<Submission>& submissions()
    {
        static auto* s = new Submissions<Submission>; // never destroyed: released at the last ofxsGPUUnload()

        return *s;
    }

    // polls a render's event without waiting: true if it has completed or failed, after logging a failure
    static bool done(Submission& s)
    {
        int err = 0;
        {
            typename API::Scope scope( s.place() );
            if ( !scope.ok() ) {
                return true; // (a place that can't be entered: released)
            }
            err = takeFailure( pollFailures() ) ? API::kLaunchFailed : API::eventQuery( s.event() );
        }
        if (err == API::kNotReady) {
            return false;
        }
        if (err != 0) {
            logOnce( std::string(API::kKey) + "-exec " + API::errorName(err),
                     std::string("a ") + API::kName + " kernel failed after the render returned, error " + API::errorName(err) );
            forgetPlace( s.place() );
        }

        return true;
    }

    // after a kernel's fault on place, which leaves its context in an error state: its cached modules are dropped
    // without a call (its context releases them), so that a later render there loads them anew (Section 6.5)
    static void forgetPlace(const Place& place) noexcept
    {
        Cache& c = cache();
        std::vector<std::shared_ptr<ModuleEntry> > dropped; // destroyed after the lock is released
        std::lock_guard<std::mutex> lock(c.mutex);
        for (auto it = c.modules.begin(); it != c.modules.end();) {
            if ( it->first.first == API::placeId(place) ) {
                bool erase = !API::kModuleReadsImage;
                try {
                    if (!erase) {
                        keepModuleForever(it->second);
                        erase = true;
                    }
                    dropped.push_back(it->second);
                } catch (...) {
                }
                if (erase) {
                    it = c.modules.erase(it);
                } else {
                    ++it; // (out of memory: the entry holds the image that the driver may read)
                }
            } else {
                ++it;
            }
        }
    }

    // a destructor that couldn't keep its submission (out of memory): logged once, never throws (C.36)
    static void logFailedKeep() noexcept
    {
        try {
            logOnce(std::string(API::kKey) + "-keep", std::string("out of memory: a ") + API::kName + " render's fault, if any, is not logged");
        } catch (...) {
        }
    }

    class RenderBackend
        : public Backend
    {
    public:
        explicit RenderBackend(void* stream)
            : _stream( API::streamOf(stream) )
            , _synchronous(stream == nullptr)
        {
            if ( !API::load() ) {
                // (only a render that asks for the API comes here: a host that never enables it logs nothing)
                logOnce( std::string(API::kKey) + "-driver", std::string(API::kName) + ": " + API::loadError() );
                fail( std::string(API::kName) + ": " + API::loadError() );
            }
            if (_synchronous && !API::kAllowsNoStream) {
                fail(std::string("no ") + API::kName + " stream in the render arguments");
            }
            const int err = API::placeOf(stream, &_place);
            if (err != 0) {
                failWith(err, std::string(_synchronous ? "no current " : "the host's ") + API::kName +
                         (_synchronous ? " context, and no stream" : " stream can't be queried"));
            }
            Cache& c = cache();
            const std::uint64_t device = API::deviceId(_place);
            bool known = false;
            {
                std::lock_guard<std::mutex> lock(c.mutex);
                const auto it = c.devices.find(device);
                if ( it != c.devices.end() ) {
                    _info = it->second;
                    known = true;
                }
            }
            if (!known) {
                // (the driver's queries run without the mutex, as loads do; two first renders may both check)
                _info = checkDevice(_place);
                std::lock_guard<std::mutex> lock(c.mutex);
                c.devices.emplace(device, _info);
            }
            if (!_info.ok) {
                logOnce(std::string(API::kKey) + "-device " + _info.name, std::string(API::kName) + " device " + _info.name + ": " + _info.error);
                fail(std::string(API::kName) + " device " + _info.name + ": " + _info.error);
            }
        }

        ~RenderBackend() override
        {
            // the render's buffers are freed on its stream, after its work, without waiting; with a stream, an event at
            // its end is polled now and kept if its work hasn't completed, so that a fault is logged at a later render or
            // at the last unload; without one, the render waits for its work, as OFX asks (Sections 6.5 and 7)
            typename API::Scope scope(_place);
            if ( !scope.ok() ) {
                // nothing can be released without the place. The host destroyed the context during the render, which OFX
                // doesn't allow: the render's buffers stay in the device's pool until the process ends (Section 6.5)
                return;
            }
            API::keepMemory(_place, _workingSet, _info.totalMemory);
            for (std::uint64_t p : _owned) {
                API::freeAsync(p, _stream);
            }
            if (_launched == 0) {
                return;
            }
            if (_synchronous) {
                // (each launch has waited for its kernel and reported a fault, so this only waits for the frees)
                const int err = API::streamSynchronize(_stream);
                if (err != 0) {
                    try {
                        logOnce( std::string(API::kKey) + "-exec " + API::errorName(err),
                                 std::string("a ") + API::kName + " kernel failed, error " + API::errorName(err) );
                    } catch (...) {
                    }
                    forgetPlace(_place);
                }

                return;
            }
            typename API::Event e{};
            if ( (API::eventCreate(&e) != 0) || (API::eventRecord(e, _stream) != 0) ) {
                if (e) {
                    API::eventDestroy(e);
                }
                logFailedKeep();

                return;
            }
            try {
                Submission s(_place, e);
                if ( !done(s) ) {
                    submissions().add(std::move(s), done, dropUnfinished);
                }
            } catch (...) { // (out of memory: the event is released, and a fault of the kernel isn't logged)
                logFailedKeep();
            }
        }

        RenderBackend(const RenderBackend&) = delete;
        RenderBackend& operator=(const RenderBackend&) = delete;

        std::string deviceName() const override { return _info.name; }
        std::uint64_t maxAllocation() const override { return _info.totalMemory; }

        std::uint64_t bufferSize(void* handle) const override
        {
            typename API::Scope scope(_place);
            std::uint64_t base = 0;
            std::size_t size = 0;
            const std::uint64_t p = reinterpret_cast<std::uintptr_t>(handle);
            if ( !scope.ok() || (API::addressRange(p, &base, &size) != 0) || (p < base) ) {
                fail(std::string("an image buffer that is not ") + API::kName + " device memory");
            }

            return base + size - p;
        }

        void* createScratch(std::size_t bytes) override
        {
            typename API::Scope scope(_place);

            return reinterpret_cast<void*>( static_cast<std::uintptr_t>( allocate(scope, bytes) ) );
        }

        void* createUpload(const void* data,
                           std::size_t bytes) override
        {
            typename API::Scope scope(_place);
            const std::uint64_t p = allocate(scope, bytes);
            _pending.emplace_back( p, std::vector<unsigned int>( (bytes + 3) / 4, 0u ) );
            std::memcpy(_pending.back().second.data(), data, bytes);

            return reinterpret_cast<void*>( static_cast<std::uintptr_t>(p) );
        }

        // each launch is a command of the in-order stream, which the watchdogs see alone
        void endGroup() override {}

        // an enqueued launch can't be withdrawn: the earlier passes run (Section 6.8)
        void discard() noexcept override {}

        void launch(const GPUKernelSource& source,
                    const char* kernelName,
                    const void* params,
                    std::size_t /*paramBytes*/, // (the kernel's argument has the block's type, so its size)
                    const std::vector<void*>& buffers,
                    int width,
                    int height) override
        {
            typename API::Scope scope(_place);
            if ( !scope.ok() ) {
                failWith(scope.status(), std::string("the ") + API::kName + " context can't be made current");
            }
            const std::shared_ptr<ModuleEntry> m = moduleFor(source);
            const Kernel k = kernelOf(*m, kernelName);
            // the tables uploaded so far, by the module's upload kernel
            if ( !_pending.empty() ) {
                const Kernel upload = kernelOf(*m, "ofxsGPUUploadWords");
                for (auto& u : _pending) {
                    write(upload, u.first, u.second);
                }
                _pending.clear();
            }
            // argument 0 the parameter block, by value (Section 4.1), then the buffers (0 for an absent image): the
            // launch copies them all
            std::vector<std::uint64_t> values(buffers.size(), 0);
            std::vector<void*> args( 1 + buffers.size() );
            args[0] = const_cast<void*>(params);
            for (std::size_t i = 0; i < buffers.size(); ++i) {
                values[i] = reinterpret_cast<std::uintptr_t>(buffers[i]);
                args[i + 1] = &values[i];
            }
            const unsigned int gx = static_cast<unsigned int>( (static_cast<std::uint64_t>(width) + k.blockX - 1) / k.blockX );
            const std::uint64_t gy = (static_cast<std::uint64_t>(height) + k.blockY - 1) / k.blockY;
            if (gy > 65535) {
                fail(std::string("a launch window too tall for a ") + API::kName + " grid");
            }
            int err = API::launch(k.function, gx, static_cast<unsigned int>(gy), k.blockX, k.blockY, _stream, args.data(), 0);
            if (err != 0) {
                failWith(err, std::string("the ") + API::kName + " launch of " + kernelName);
            }
            ++_launched;
            if (_synchronous) {
                // without a stream the render waits for its work anyway (OFX): it waits here, after each kernel, so that
                // a kernel's fault fails the render (kOfxStatGPURenderFailed) and the host can render on the CPU
                err = takeFailure( pollFailures() ) ? API::kLaunchFailed : API::streamSynchronize(_stream);
                if (err != 0) {
                    forgetPlace(_place);
                    failWith(err, std::string("the ") + API::kName + " kernel " + kernelName);
                }
            }
        }

    private:
        static DeviceInfo checkDevice(const Place& place)
        {
            DeviceInfo d;
            typename API::Scope scope(place);
            if ( !scope.ok() ) {
                d.error = "its context can't be made current";

                return d;
            }
            d.name = API::deviceName(place);
            d.arch = API::deviceArch(place);
            std::string why;
            if ( !API::deviceUsable(place, &why) ) {
                d.error = why;

                return d;
            }
            d.totalMemory = API::totalMemory(place);
            d.ok = d.totalMemory > 0;
            if (!d.ok) {
                d.error = "no device memory size";
            }

            return d;
        }

        // a stream-ordered allocation of bytes (at least 4) on the render's stream, freed on it by the destructor
        std::uint64_t allocate(const typename API::Scope& scope,
                               std::size_t bytes)
        {
            if ( !scope.ok() ) {
                failWith(scope.status(), std::string("the ") + API::kName + " context can't be made current");
            }
            _owned.reserve(_owned.size() + 1); // (nothing throws once the allocation is made)
            std::uint64_t p = 0;
            const int err = takeFailure( allocationFailures() ) ? API::kOutOfMemory :
                            API::mallocAsync( _place, &p, (std::max)(bytes, std::size_t(4)), _stream );
            if (err != 0) {
                failWith(err, std::string("a ") + API::kName + " buffer");
            }
            _owned.push_back(p);
            _workingSet += bytes;

            return p;
        }

        // writes words to dst by launches of the upload kernel, kUploadWords at a time
        void write(const Kernel& upload,
                   std::uint64_t dst,
                   const std::vector<unsigned int>& words)
        {
            for (std::size_t first = 0; first < words.size(); first += kUploadWords) {
                int n = static_cast<int>( (std::min)(words.size() - first, std::size_t(kUploadWords)) );
                UploadWords w;
                std::memcpy( w.w, words.data() + first, n * sizeof(unsigned int) );
                std::uint64_t d = dst + first * sizeof(unsigned int);
                void* args[3] = { &d, &w, &n };
                const unsigned int threads = 256;
                const unsigned int blocks = (static_cast<unsigned int>(n) + threads - 1) / threads;
                const int err = API::launch(upload.function, blocks, 1, threads, 1, _stream, args, 0);
                if (err != 0) {
                    failWith(err, std::string("a ") + API::kName + " upload");
                }
                ++_launched;
            }
        }

        std::shared_ptr<ModuleEntry> moduleFor(const GPUKernelSource& source)
        {
            Cache& c = cache();
            std::shared_ptr<ModuleEntry> e;
            {
                std::lock_guard<std::mutex> lock(c.mutex);
                std::shared_ptr<ModuleEntry>& slot = c.modules[std::make_pair( API::placeId(_place), std::string(source.sha256) )];
                if (!slot) {
                    slot = std::make_shared<ModuleEntry>();
                }
                e = slot;
            }
            std::lock_guard<std::mutex> lock(e->mutex);
            if (e->built) {
                if (!e->loaded) {
                    fail(std::string("the ") + API::kName + " kernels did not load on " + _info.name); // remembered
                }

                return e;
            }
            // a source without this API's binary (a build without the component GPU_CUDA or GPU_HIP) fails as a load
            // does, and is remembered
            const GPUEmbedded* bin = source.binaries ? &API::binaryOf(*source.binaries) : nullptr;
            const bool noBinary = !bin || !bin->words;
            if (!noBinary) {
                // (under this module's mutex only, as its load: the renders that need another module go on)
                e->image = embeddedBytes(source, *bin, std::string("the ") + API::kName + " kernels");
            }
            ++builds();
            typename API::Module m{};
            const int err = noBinary ? 0 : API::moduleLoad( &m, e->image.c_str() );
            if ( (err != 0) || !API::kModuleReadsImage ) {
                std::string().swap(e->image); // (an assignment may keep the memory)
            }
            if ( (err != 0) && API::isOutOfMemory(err) ) {
                failWith(err, std::string("the ") + API::kName + " module"); // (not remembered: the host's retry loads it)
            }
            e->built = true;
            if (noBinary) {
                fail(std::string("no ") + API::kName + " binary in these kernels (built without the component GPU_" + API::kName + ")");
            }
            if (err != 0) {
                logOnce( std::string(API::kKey) + "-load " + _info.name + std::string(source.sha256),
                         std::string("the ") + API::kName + " kernels did not load on " + _info.name + " (" + _info.arch + ", " +
                         API::driverDescription() + "): " + API::errorName(err) );
                failWith(err, std::string("the ") + API::kName + " kernels did not load on " + _info.name);
            }
            e->loaded = true;
            e->place = _place;
            e->module = m;

            return e;
        }

        // the kernel kernelName of the module, and its block: the occupancy suggestion, warp-wide rows
        Kernel kernelOf(ModuleEntry& m,
                        const char* kernelName)
        {
            std::lock_guard<std::mutex> lock(m.mutex);
            const auto it = m.kernels.find(kernelName);
            if ( it != m.kernels.end() ) {
                return it->second;
            }
            Kernel k;
            int err = API::moduleGetFunction(&k.function, m.module, kernelName);
            if (err != 0) {
                failWith(err, std::string("no ") + API::kName + " kernel " + kernelName);
            }
            int block = 0;
            err = API::occupancyBlockSize(k.function, &block);
            if ( (err != 0) || (block <= 0) ) {
                block = 256;
            }
            const int warp = API::warpSize(_place);
            k.blockX = static_cast<unsigned int>( (std::min)(warp, block) );
            k.blockY = static_cast<unsigned int>( (std::max)(1, block / static_cast<int>(k.blockX) ) );
            m.kernels.emplace(kernelName, k);

            return k;
        }

        typename API::Stream _stream;
        bool _synchronous; // no stream: the legacy default stream, waited for at the end
        Place _place{};
        DeviceInfo _info;
        std::vector<std::uint64_t> _owned; // the render's allocations, freed on its stream at its end
        std::size_t _workingSet = 0; // the bytes of _owned
        std::vector<std::pair<std::uint64_t, std::vector<unsigned int> > > _pending; // uploads written at the next launch
        unsigned long _launched = 0;
    };

    static std::unique_ptr<Backend> open(void* stream)
    {
        return std::unique_ptr<Backend>( new RenderBackend(stream) );
    }

    // a submission released before it was done (at the last unload, or past Submissions::kMax): its kernels may still
    // be running, so the last unload keeps the modules (release())
    static void dropUnfinished(Submission&) { inFlightAtUnload() = true; }

    static void retire(bool all)
    {
        submissions().retire(done, all, dropUnfinished);
    }

    // the free memory that the layer's pools keep (CUDA) goes back to the system (Section 6.5)
    static void purge() { API::trimMemory(); }

    // the last unload: the modules are unloaded, unless a render was still running at the unload (retire(true) has just
    // released its event), whose kernels may still be running: those modules are kept, never unloaded
    static void release()
    {
        Cache& c = cache();
        std::map<std::pair<std::uint64_t, std::string>, std::shared_ptr<ModuleEntry> > modules;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            modules.swap(c.modules);
            c.devices.clear();
        }
        const bool keep = inFlightAtUnload().exchange(false);
        for (auto& m : modules) {
            ModuleEntry& e = *m.second;
            if (!e.loaded) {
                continue;
            }
            if (keep) {
                keepModuleForever(m.second);
                continue;
            }
            typename API::Scope scope(e.place);
            if ( scope.ok() ) {
                API::moduleUnload(e.module);
            } else if (API::kModuleReadsImage) {
                keepModuleForever(m.second);
            }
        }
        API::trimMemory();
    }

    // a module whose kernels may run after the last unload, or that was dropped without an unload while the driver may
    // read its image: never unloaded (at most one per place and source per last unload that finds work in flight, and
    // per kernel's fault)
    static void keepModuleForever(const std::shared_ptr<ModuleEntry>& m)
    {
        static std::mutex mutex;
        static auto* kept = new std::vector<std::shared_ptr<ModuleEntry> >; // never destroyed
        std::lock_guard<std::mutex> lock(mutex);
        kept->push_back(m);
    }

    static std::size_t pending() { return submissions().size(); }

    // the tests' stand-ins: an event of the current place
    static void keep(void* handle)
    {
        if ( handle && API::load() ) {
            Place p{};
            if (API::placeOf(nullptr, &p) == 0) {
                submissions().add(Submission( p, static_cast<typename API::Event>(handle) ), done, dropUnfinished);
            }
        }
    }

    static unsigned long buildCount() { return builds(); }

    static const BackendOps& ops()
    {
        static const BackendOps o = { API::kApi, API::kName, open, retire, purge, release, pending, keep, buildCount };

        return o;
    }
};
} // namespace CUDAFamily
} // namespace GPUDetail
} // namespace OFX

#endif // openfx_supportext_ofxsGPUCUDAFamily_h
