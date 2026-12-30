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
 * The GPU APIs of SupportExt's GPU layer and a set of them (doc/gpu-layer.md, Section 6.1), with no dependency: the
 * layer (ofxsGPU.h) and the per-instance decision (ofxsGPUDecision.h, which needs no GPU backend) both take them.
 */

#ifndef openfx_supportext_ofxsGPUApi_h
#define openfx_supportext_ofxsGPUApi_h

#include <initializer_list>

namespace OFX {
/// The GPU APIs (Section 6.1). The provisional ones exist only where OFXS_GPU_PROVISIONAL_APIS is defined, which a
/// target defines on all its sources (cmake/SupportExt.cmake, GPU_HIP)
enum class GPUApiEnum
{
    eGPUApiNone,
    eGPUApiOpenCL,
    eGPUApiMetal,
    eGPUApiCUDA,
#ifdef OFXS_GPU_PROVISIONAL_APIS
    eGPUApiHIP, ///< provisional: OFX has no HIP properties yet (ofxsGPUProvisional.h, Section 6.6)
    eGPUApiSYCL ///< provisional: OFX has no SYCL properties yet (ofxsGPUProvisional.h, Section 6.7)
#endif
};

/// A set of GPU APIs: GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal}
class GPUApiSet
{
public:
    GPUApiSet() = default;
    GPUApiSet(std::initializer_list<GPUApiEnum> apis)
    {
        for (GPUApiEnum a : apis) {
            insert(a);
        }
    }

    void insert(GPUApiEnum a) { _bits |= bit(a); }
    void erase(GPUApiEnum a) { _bits &= ~bit(a); }
    bool contains(GPUApiEnum a) const { return (a != GPUApiEnum::eGPUApiNone) && ( (_bits & bit(a)) != 0 ); }
    bool empty() const { return _bits == 0; }

private:
    static unsigned bit(GPUApiEnum a) { return (a == GPUApiEnum::eGPUApiNone) ? 0u : ( 1u << static_cast<unsigned>(a) ); }

    unsigned _bits = 0;
};
} // namespace OFX

#endif // openfx_supportext_ofxsGPUApi_h
