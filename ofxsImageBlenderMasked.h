/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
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

#ifndef openfx_supportext_ofxsImageBlenderMasked_h
#define openfx_supportext_ofxsImageBlenderMasked_h

#include "ofxsProcessing.H"
#include "ofxsMaskMix.h"
#include "ofxsRGBAProcessing.h"
#include "ofxsImageBlender.H"
#include "ofxsMacros.h"

namespace OFX {
/** @brief  Base class used to blend two images together */
class ImageBlenderMaskedBase
    : public ImageBlenderBase
{
protected:
    bool _doMasking;
    const OFX::Image *_maskImg;
    bool _maskInvert;
    bool _maskFringe; // apply the effect only at the edge of the mask (ofxsMaskFringe)
    MaskClampEnum _maskClamp; // clamp the weight of the mask (ofxsMaskClampedWeight)
    OfxsProcessChannels _process; // the channels to blend
    const OFX::Image *_unprocessedImg; // the image of the channels that are not blended

public:
    /** @brief no arg ctor */
    ImageBlenderMaskedBase(OFX::ImageEffect &instance)
        : ImageBlenderBase(instance)
        , _doMasking(false)
        , _maskImg(NULL)
        , _maskInvert(false)
        , _maskFringe(false)
        , _maskClamp(MaskClampEnum::eMaskClampNone)
        , _process{true, true, true, true}
        , _unprocessedImg(NULL)
    {
    }

    void setMaskImg(const OFX::Image *v,
                    bool maskInvert,
                    bool maskFringe = false,
                    MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone)
    {
        _maskImg = v; _maskInvert = maskInvert; _maskFringe = maskFringe; _maskClamp = maskClamp;
    }

    void doMasking(bool v)
    {
        _doMasking = v;
    }

    // the channels to blend (a channel selector): the others are copied from unprocessedImg (black and
    // transparent if it is NULL)
    void setProcessChannels(const OfxsProcessChannels& process,
                            const OFX::Image *unprocessedImg)
    {
        _process = process;
        _unprocessedImg = unprocessedImg;
    }
};

/** @brief templated class to blend between two images */
template <class PIX, int nComponents, int maxValue, bool masked>
class ImageBlenderMasked
    : public ImageBlenderMaskedBase
{
public:
    // ctor
    ImageBlenderMasked(OFX::ImageEffect &instance)
        : ImageBlenderMaskedBase(instance)
    {
    }

    // For an integer PIX, the mix of ofxsMaskMixPix (the same expression, rounded and clamped), so
    // that the result does not depend on whether a mask is connected (it was truncated, 1 level
    // lower for half of the values). A float PIX is unchanged.
    static PIX Lerp(const PIX &v1,
                    const PIX &v2,
                    float blend)
    {
        if (maxValue == 1) {
            return PIX( (v2 - v1) * blend + v1 );
        }

        return ofxsClampIfInt<PIX, maxValue>(ofxsMixValue(v2, v1, blend), 0, maxValue);
    }

    // and do some processing
    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE FINAL
    {
        unused(rs);
        float tmpPix[nComponents];
        float blend = _blend;
        float blendComp = 1.0f - blend;
        const bool all = ofxsProcessChannelsAll(_process, nComponents);

        for (int y = procWindow.y1; y < procWindow.y2; y++) {
            if ( _effect.abort() ) {
                break;
            }

            PIX *dstPix = (PIX *) _dstImg->getPixelAddress(procWindow.x1, y);

            for (int x = procWindow.x1; x < procWindow.x2; x++) {
                PIX *fromPix = (PIX *)  (_fromImg ? _fromImg->getPixelAddress(x, y) : 0);
                PIX *toPix   = (PIX *)  (_toImg   ? _toImg->getPixelAddress(x, y)   : 0);

                if ( masked && (fromPix || toPix) ) {
                    for (int c = 0; c < nComponents; ++c) {
                        // all images are supposed to be black and transparent outside their bounds
                        tmpPix[c] = toPix ? (float)toPix[c] : 0.f;
                    }
                    ofxsMaskMixPix<PIX, nComponents, maxValue, masked>(tmpPix, x, y, fromPix, _doMasking, _maskImg, blend, _maskInvert, dstPix, _maskFringe, _maskClamp);
                } else if (fromPix && toPix) {
                    assert(!masked);
                    for (int c = 0; c < nComponents; ++c) {
                        dstPix[c] = Lerp(fromPix[c], toPix[c], blend);
                    }
                } else if (fromPix) {
                    assert(!masked);
                    for (int c = 0; c < nComponents; ++c) {
                        dstPix[c] = ofxsClampIfInt<PIX, maxValue>(fromPix[c] * blendComp, 0, maxValue); // rounded, as Lerp
                    }
                } else if (toPix) {
                    assert(!masked);
                    for (int c = 0; c < nComponents; ++c) {
                        dstPix[c] = ofxsClampIfInt<PIX, maxValue>(toPix[c] * blend, 0, maxValue); // rounded, as Lerp
                    }
                } else {
                    // everything is black and transparent
                    for (int c = 0; c < nComponents; ++c) {
                        dstPix[c] = PIX(0);
                    }
                }
                if (!all) {
                    ofxsCopyBackUnprocessedChannels<PIX, nComponents>(_unprocessedImg ? (const PIX *)_unprocessedImg->getPixelAddress(x, y) : NULL, dstPix, _process);
                }

                dstPix += nComponents;
            }
        }
    }
};
};

#endif // ifndef openfx_supportext_ofxsImageBlenderMasked_h


