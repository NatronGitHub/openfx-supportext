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

/*
 * OFX color-spaces transformations support as-well as bit-depth conversions.
 */

#ifndef openfx_supportext_ofxsLut_h
#define openfx_supportext_ofxsLut_h

#include <algorithm> // std::max (luminance)
#include <string>
#include <map>
#include <cmath>
#include <cfloat> // FLT_MIN
#include <cassert>
#include <cstddef> // std::ptrdiff_t
#include <cstring> // for memcpy
#include <type_traits> // std::is_floating_point, std::remove_pointer_t

#include "ofxCore.h"
#include "ofxsImageEffect.h"
#include "ofxsMacros.h"
#include "ofxsPixelProcessor.h"
#include "ofxsMultiThread.h"
#include "ofxsNonFinite.h" // MergeImages2D::MergeLimit, roundFromDouble
#include "ofxsThreadSuite.h"

#define OFXS_HUE_CIRCLE 1.f // if hue should be between 0 and 1
//#define OFXS_HUE_CIRCLE 360.f // if hue should be in degrees

// the Luminance Math choice parameter (see OFX::luminance())
#define kParamLuminanceMath "luminanceMath"
#define kParamLuminanceMathLabel "Luminance Math"
#define kParamLuminanceMathOptionRec709 "Rec. 709", "Use Rec. 709 (0.2126r + 0.7152g + 0.0722b).", "rec709"
// the Rec. 709 option of the Luminance Math param of the plug-in versions that use Color::rec709Luminance()
#define kParamLuminanceMathOptionRec709Weights "Rec. 709", "Use Rec. 709 (0.2125r + 0.7154g + 0.0721b).", "rec709"
#define kParamLuminanceMathOptionRec2020 "Rec. 2020", "Use Rec. 2020 (0.2627r + 0.6780g + 0.0593b).", "rec2020"
#define kParamLuminanceMathOptionACESAP0 "ACES AP0", "Use ACES AP0 (0.3439664498r + 0.7281660966g + -0.0721325464b).", "acesap0"
#define kParamLuminanceMathOptionACESAP1 "ACES AP1", "Use ACES AP1 (0.2722287168r +  0.6740817658g +  0.0536895174b).", "acesap1"
#define kParamLuminanceMathOptionCcir601 "CCIR 601", "Use CCIR 601 (0.2989r + 0.5866g + 0.1145b).", "ccir601"
#define kParamLuminanceMathOptionAverage "Average", "Use average of r, g, b.", "average"
#define kParamLuminanceMathOptionMaximum "Max", "Use max of r, g, b.", "max"

namespace OFX {
namespace Color {
/// numvals should be 256 for byte, 65536 for 16-bits, etc.

/// maps 0-(numvals-1) to 0.-1.
template<int numvals>
float
intToFloat(int value)
{
    return value * ( 1.f / (numvals - 1) );
}

/// maps 0.-1. to 0-(numvals-1)
template<int numvals>
int
floatToInt(float value)
{
    // the int conversion below is only reached strictly inside (0, 1): a NaN pixel (input data)
    // fails every comparison and gives 0, without a NaN test; it was (int)NaN (UB) before
    if ( !( (value > 0) && (value < 1.) ) ) {
        return (value >= 1.) ? (numvals - 1) : 0;
    }

    //return value * (numvals - 1) + 0.5; // gives a bad result with gcc 7.2.0 32 bits for value=intToFloat<0xff01>(0x8080)
    float v = value * (numvals - 1) + 0.5f;
    return int(v);
}

/// maps 0x0-0xffff to 0x0-0xff
inline unsigned char
uint16ToChar(unsigned short quantum)
{
    // see ScaleQuantumToChar() in ImageMagick's magick/quantum.h

    /* test:
       for(int i=0; i < 0x10000; ++i) {
       printf("%x -> %x,%x\n", i, uint16ToChar(i), floatToInt<256>(intToFloat<65536>(i)));
       assert(uint16ToChar(i) == floatToInt<256>(intToFloat<65536>(i)));
       }
     */
    return (unsigned char) ( ( (quantum + 128UL) - ( (quantum + 128UL) >> 8 ) ) >> 8 );
}

/// maps 0x0-0xff to 0x0-0xffff
inline unsigned short
charToUint16(unsigned char quantum)
{
    /* test:
       for(int i=0; i < 0x100; ++i) {
       printf("%x -> %x,%x\n", i, charToUint16(i), floatToInt<65536>(intToFloat<256>(i)));
       assert(charToUint16(i) == floatToInt<65536>(intToFloat<256>(i)));
       assert(i == uint16ToChar(charToUint16(i)));
       }
     */
    return (unsigned short) ( (quantum << 8) | quantum );
}

// maps 0x0-0xff00 to 0x0-0xff
inline unsigned char
uint8xxToChar(unsigned short quantum)
{
    /* test:
       for(int i=0; i < 0xff01; ++i) {
       printf("%x -> %x,%x, err=%d\n", i, uint8xxToChar(i), floatToInt<256>(intToFloat<0xff01>(i)),i - charToUint8xx(uint8xxToChar(i)));
       assert(uint8xxToChar(i) == floatToInt<256>(intToFloat<0xff01>(i)));
       }
     */
    return (unsigned char) ( (quantum + 0x80) >> 8 );
}

// maps 0x0-0xff to 0x0-0xff00
inline unsigned short
charToUint8xx(unsigned char quantum)
{
    /* test:
       for(int i=0; i < 0x100; ++i) {
       printf("%x -> %x,%x\n", i, charToUint8xx(i), floatToInt<0xff01>(intToFloat<256>(i)));
       assert(charToUint8xx(i) == floatToInt<0xff01>(intToFloat<256>(i)));
       assert(i == uint8xxToChar(charToUint8xx(i)));
       }
     */
    return (unsigned short) (quantum << 8);
}

/* @brief Converts a float ranging in [0 - 1.f] in the desired color-space to linear color-space also ranging in [0 - 1.f]*/
typedef float (*fromColorSpaceFunctionV1)(float v);

/* @brief Converts a float ranging in [0 - 1.f] in  linear color-space to the desired color-space to also ranging in [0 - 1.f]*/
typedef float (*toColorSpaceFunctionV1)(float v);


/**
 * @brief A Lut (look-up table) used to speed-up color-spaces conversions.
 * If you plan on doing linear conversion, you should just use the Linear class instead.
 **/
class Lut
{
    template<class MUTEX>
    friend class LutManager;

    std::string _name;                 ///< name of the lut
    fromColorSpaceFunctionV1 _fromFunc;
    toColorSpaceFunctionV1 _toFunc;

    /// the fast lookup tables are mutable, because they are automatically initialized post-construction,
    /// and never change afterwards
    mutable unsigned short toFunc_hipart_to_uint8xx[0x10000];                 /// contains  2^16 = 65536 values between 0-255
    mutable float fromFunc_uint8_to_float[256];                 /// values between 0-1.f

private:
    // Luts should be allocated and destroyed  through the LutManager
    Lut(const std::string & name,
        fromColorSpaceFunctionV1 fromFunc,
        toColorSpaceFunctionV1 toFunc)
        : _name(name)
        , _fromFunc(fromFunc)
        , _toFunc(toFunc)
    {
        fillTables();
    }

    virtual ~Lut()
    {
    }


    ///init luts
    ///it uses fromColorSpaceFloatToLinearFloat(float) and toColorSpaceFloatFromLinearFloat(float)
    ///Called by validate()
    void fillTables() const
    {
        // fill all
        for (int i = 0; i < 0x10000; ++i) {
            float inp = index_to_float( (unsigned short)i );
            float f = _toFunc(inp);
            toFunc_hipart_to_uint8xx[i] = Color::floatToInt<0xff01>(f);
        }
        // fill fromFunc_uint8_to_float, and make sure that
        // the entries of toFunc_hipart_to_uint8xx corresponding
        // to the transform of each byte value contain the same value,
        // so that toFunc(fromFunc(b)) is identity
        //
        for (int b = 0; b < 256; ++b) {
            float f = _fromFunc( Color::intToFloat<256>(b) );
            fromFunc_uint8_to_float[b] = f;
            int i = hipart(f);
            toFunc_hipart_to_uint8xx[i] = Color::charToUint8xx(b);
        }
    }

public:

    /* @brief Converts a float ranging in [0 - 1.f] in the desired color-space to linear color-space also ranging in [0 - 1.f]
     * This function is not fast!
     * @see fromColorSpaceFloatToLinearFloatFast(float)
     */
    float fromColorSpaceFloatToLinearFloat(float v) const WARN_UNUSED_RETURN
    {
        return _fromFunc(v);
    }

    /* @brief Converts a float ranging in [0 - 1.f] in  linear color-space to the desired color-space to also ranging in [0 - 1.f]
     * This function is not fast!
     */
    float toColorSpaceFloatFromLinearFloat(float v) const WARN_UNUSED_RETURN
    {
        return _toFunc(v);
    }

    /* @brief Converts a float ranging in [0 - 1.f] in linear color-space using the look-up tables.
     * @return A float in [0 - 1.f] in the destination color-space.
     */
    // It is not recommended to use this function, because the output is quantized
    // If one really needs float, one has to use the full function (or OpenColorIO)

    /* @brief Converts a float ranging in [0 - 1.f] in linear color-space using the look-up tables.
     * @return A byte in [0 - 255] in the destination color-space.
     */
    unsigned char toColorSpaceUint8FromLinearFloatFast(float v) const WARN_UNUSED_RETURN
    {
        return Color::uint8xxToChar(toFunc_hipart_to_uint8xx[hipart(v)]);
    }

    /* @brief Converts a float ranging in [0 - 1.f] in linear color-space using the look-up tables.
     * @return An unsigned short in [0 - 0xff00] in the destination color-space.
     */
    unsigned short toColorSpaceUint8xxFromLinearFloatFast(float v) const WARN_UNUSED_RETURN
    {
        return toFunc_hipart_to_uint8xx[hipart(v)];
    }

    /* @brief Converts a byte ranging in [0 - 255] in the destination color-space using the look-up tables.
     * @return A float in [0 - 1.f] in linear color-space.
     */
    float fromColorSpaceUint8ToLinearFloatFast(unsigned char v) const WARN_UNUSED_RETURN
    {
        return fromFunc_uint8_to_float[v];
    }

private:
    static float index_to_float(const unsigned short i);
    static unsigned short hipart(const float f);
};


////////////////////////////////////////////////////////////////
// Transfer functions
//
// from_func_*: EOTF (Electro-Optical Transfer Function)
// to_func_*: OETF (Opto-Electronic Transfer Function)
//
// more can be found at:
// https://github.com/colour-science/colour/tree/develop/colour/models/rgb/transfer_functions
//
////////////////////////////////////////////////////////////////

inline float
from_func_linear(float v)
{
    return v;
}

inline float
to_func_linear(float v)
{
    return v;
}

/// from sRGB to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_srgb(float v)
{
    if (v < 0.04045f) {
        return (v < 0.0f) ? 0.0f : v * (1.0f / 12.92f);
    } else {
        return std::pow( (v + 0.055f) * (1.0f / 1.055f), 2.4f );
    }
}

/// to sRGB from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_srgb(float v)
{
    if (v < 0.0031308f) {
        return (v < 0.0f) ? 0.0f : v * 12.92f;
    } else {
        return 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }
}

/// The sRGB transfer function (IEC 61966-2-1), not clamped: continued below 0 by its linear segment and
/// above 1 by its power curve (to_func_srgb and from_func_srgb give 0 below 0). The same formulas and
/// breakpoints (0.0031308, 0.04045) as to_func_srgb and from_func_srgb, which they equal from 0 up.
inline float
encodeSRGB(float v)
{
    return (v < 0.0031308f) ? v * 12.92f : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
}

inline float
decodeSRGB(float v)
{
    return (v < 0.04045f) ? v * (1.f / 12.92f) : std::pow( (v + 0.055f) * (1.f / 1.055f), 2.4f );
}

// Rec.709 and Rec.2020 share the same transfer function (and illuminant), except that
// Rec.2020 is more precise.
// https://www.itu.int/dms_pubrec/itu-r/rec/bt/R-REC-BT.2020-0-201208-S!!PDF-E.pdf
// Since this is float, we use the coefficients from Rec.2020

/// From Rec.709 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_Rec709(float v)
{
    //if (v < 0.081f) {
    if (v < 0.08145f) {
        return (v < 0.0f) ? 0.0f : v * (1.0f / 4.5f);
    } else {
        //return std::pow( (v + 0.099f) * (1.0f / 1.099f), (1.0f / 0.45f) );
        return std::pow( (v + 0.0993f) * (1.0f / 1.0993f), (1.0f / 0.45f) );
    }
}

// see above comment
/// to Rec.709 from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_Rec709(float v)
{
    //if (v < 0.018f) {
    if (v < 0.0181f) {
        return (v < 0.0f) ? 0.0f : v * 4.5f;
    } else {
        //return 1.099f * std::pow(v, 0.45f) - 0.099f;
        return 1.0993f * std::pow(v, 0.45f) - (1.0993f - 1.f);
    }
}

/*
   Following the formula:
   offset = pow(10,(blackpoint - whitepoint) * 0.002 / gamma)
   gain = 1/(1-offset)
   linear = gain * (pow(10,(1023*v - whitepoint)*0.002/gamma) - offset)
   cineon = (log10((v + offset) /gain)/ (0.002 / gamma) + whitepoint)/1023
   Here we're using: blackpoint = 95.0
   whitepoint = 685.0
   gammasensito = 0.6
 */
/// from Cineon to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_Cineon(float v)
{
    //return ( 1.f / ( 1.f - std::pow(10.f, -1.97f) ) ) * std::pow(10.f, ( (1023.f * v) - 685.f ) * 0.002f / 0.6f);
    //float offset = std::pow(10.f, (95.f - 685.f)*0.002f/0.6f);
    //float offset = 0.01079775161f;
    return ( 1.f / ( 1.f - 0.01079775161f ) ) * ( std::pow(10.f, ( (1023.f * v) - 685.f ) * 0.002f / 0.6f) - 0.01079775161f);
}

/// The argument of the log10 of the log encodings below, kept in the function's domain: below
/// the black offset, log10 would give NaN (or -inf at 0), e.g. when Lut::fillTables() encodes
/// negative values. Every positive value (denormals included) is unchanged.
inline float
log10DomainArg(float x)
{
    return (x > 0.f) ? x : FLT_MIN;
}

/// to Cineon from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_Cineon(float v)
{
    //float offset = std::pow(10.f, -1.97f);
    //float offset = std::pow(10.f, (95.f - 685.f)*0.002f/0.6f);
    //float offset = 0.01079775161f;

    //return (std::log10( (v + offset) / ( 1.f / (1.f - offset) ) ) / 0.0033f + 685.0f) / 1023.f;
    return (std::log10( log10DomainArg( (v + 0.01079775161f) / ( 1.f / (1.f - 0.01079775161f) ) ) ) / (0.002f / 0.6f) + 685.0f) / 1023.f;
}

/// from Gamma 1.8 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_Gamma1_8(float v)
{
    return (v < 0.0f) ? 0.0f : std::pow(v, 1.8f);
}

/// to Gamma 1.8 from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_Gamma1_8(float v)
{
    return (v < 0.0f) ? 0.0f : std::pow(v, 0.55f);
}

/// from Gamma 2.2 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_Gamma2_2(float v)
{
    return (v < 0.0f) ? 0.0f : std::pow(v, 2.2f);
}

/// to Gamma 2.2 from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_Gamma2_2(float v)
{
    return (v < 0.0f) ? 0.0f : std::pow(v, 0.45f);
}

/// from Panalog to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_Panalog(float v)
{
    return (std::pow(10.f, (1023.f * v - 681.f) / 444.f) - 0.0408f) / (1.0f - 0.0408f);
}

/// to Panalog from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_Panalog(float v)
{
    return (444.f * std::log10( log10DomainArg(0.0408f + (1.0f - 0.0408f) * v) ) + 681.f) / 1023.f;
}

/// from REDLog to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_REDLog(float v)
{
    return (std::pow(10.f, (1023.f * v - 1023.f) / 511.f) - 0.01f) / (1.0f - 0.01f);
}

/// to REDLog from Linear Opto-Electronic Transfer Function (OETF)
    inline float
to_func_REDLog(float v)
{
    return (511.f * std::log10( log10DomainArg(0.01f + (1.0f - 0.01f) * v) ) + 1023.f) / 1023.f;
}

/// from ViperLog to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_ViperLog(float v)
{
    return std::pow(10.f, (1023.f * v - 1023.f) / 500.f);
}

/// to ViperLog from Linear Opto-Electronic Transfer Function (OETF)
inline float
to_func_ViperLog(float v)
{
    return (500.f * std::log10( log10DomainArg(v) ) + 1023.f) / 1023.f;
}

/// from AlexaV3LogC to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_AlexaV3LogC(float v)
{
    // ref: "ALEXA LOG C Curve-Usage in VFX" PDF, p9
    return v > 0.1496582f ? std::pow(10.f, (v - 0.385537f) / 0.2471896f) * 0.18f - 0.00937677f
           : ( v / 0.9661776f - 0.04378604f) * 0.18f - 0.00937677f;
}

/// from Linear to AlexaV3LogC (EI=800) Opto-Electronic Transfer Function (OETF)
inline float
to_func_AlexaV3LogC(float v)
{
    // ref: "ALEXA LOG C Curve-Usage in VFX" PDF, p9
    return v > 0.010591f ?  0.247190f * std::log10(5.555556f * v + 0.052272f) + 0.385537f
           : v * 5.367655f + 0.092809f;
}

/// from SLog1 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_SLog1(float v)
{
    // ref: https://pro.sony.com/bbsccms/assets/files/micro/dmpc/training/S-Log2_Technical_PaperV1_0.pdf
    return (float)(v >= 90./1023. ? (std::pow( 10., (((v*1023.0-64.0)/(940.0-64.0)-0.616596-0.03)/0.432699))-0.037584)*0.9
           : ((v*1023.0-64.0)/(940.0-64.0)-0.030001222851889303)/5.*0.9);
}

/// from Linear to SLog1 Opto-Electronic Transfer Function (OETF)
inline float
to_func_SLog1(float v)
{
    // ref: https://pro.sony.com/bbsccms/assets/files/micro/dmpc/training/S-Log2_Technical_PaperV1_0.pdf
    return (float)(v >= -0.00008153227156 ? ((std::log10((v / 0.9) + 0.037584) * 0.432699 +0.616596+0.03)*(940.0-64.0) + 64.)/1023.
           : (((v / 0.9) * 5. + 0.030001222851889303)*(940.0-64.0) + 64.)/1023);
}

/// from SLog2 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_SLog2(float v)
{
    // http://community.thefoundry.co.uk/discussion/topic.aspx?f=189&t=100372
    // nuke.root().knob('luts').addCurve("SLog2-Ref", "{ (t>=90.0/1023.0)? 219.0*(pow(10.0, (((t*1023.0-64.0)/(940.0-64.0)-0.616596-0.03)/0.432699))-0.037584)/155.0*0.9 : ((t*1023.0-64.0)/(940.0-64.0)-0.030001222851889303)/3.53881278538813*0.9 }")
    // ref: https://pro.sony.com/bbsccms/assets/files/micro/dmpc/training/S-Log2_Technical_PaperV1_0.pdf
    return (float)(v >= 90./1023. ? 219.0 * (std::pow( 10., (((v*1023.0-64.0)/(940.0-64.0)-0.616596-0.03)/0.432699))-0.037584)/155.0*0.9
          : ((v*1023.0-64.0)/(940.0-64.0)-0.030001222851889303)/3.53881278538813*0.9);
}

/// from Linear to SLog2 Opto-Electronic Transfer Function (OETF)
inline float
to_func_SLog2(float v)
{
    // ref: https://pro.sony.com/bbsccms/assets/files/micro/dmpc/training/S-Log2_Technical_PaperV1_0.pdf
    return (float)(v >= -0.00008153227156 ? ((std::log10((v / 0.9) * 155. / 219. + 0.037584) * 0.432699 +0.616596+0.03)*(940.0-64.0) + 64.)/1023.
            : (((v / 0.9) * 3.53881278538813 + 0.030001222851889303)*(940.0-64.0) + 64.)/1023);
}

/// from SLog3 to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_SLog3(float v)
{
    // http://www.sony.co.uk/pro/support/attachment/1237494271390/1237494271406/technical-summary-for-s-gamut3-cine-s-log3-and-s-gamut3-s-log3.pdf
    return (float)(v >= 171.2102946929 / 1023.0 ? std::pow(10.0, ((v * 1023.0 - 420.0) / 261.5)) * (0.18 + 0.01) - 0.01
          : (v * 1023.0 - 95.0) * 0.01125000 / (171.2102946929 - 95.0));
}

/// from Linear to SLog3 Opto-Electronic Transfer Function (OETF)
inline float
to_func_SLog3(float v)
{
    // http://www.sony.co.uk/pro/support/attachment/1237494271390/1237494271406/technical-summary-for-s-gamut3-cine-s-log3-and-s-gamut3-s-log3.pdf
    return (float)(v >= 0.01125000 ? (420.0 + std::log10((v + 0.01) / (0.18 + 0.01)) * 261.5) / 1023.0
         : (v * (171.2102946929 - 95.0)/0.01125000 + 95.0) / 1023.0);
}

// from V-Log to Linear Electro-Optical Transfer Function (EOTF)
inline float
from_func_VLog(float v)
{
    // http://pro-av.panasonic.net/en/varicam/common/pdf/VARICAM_V-Log_V-Gamut.pdf
    const float cut2 = 0.181f, b = 0.00873f, c = 0.241514f, d = 0.598206f;
    return v < cut2 ? ( (v - 0.125f) / 5.6f ) : (std::pow(10.f, ( (v - d) / c) ) - b);
}

/// from Linear to VLog Opto-Electronic Transfer Function (OETF)
inline float
to_func_VLog(float v)
{
    // http://pro-av.panasonic.net/en/varicam/common/pdf/VARICAM_V-Log_V-Gamut.pdf
    const float cut1 = 0.01f, b = 0.00873f, c = 0.241514f, d = 0.598206f;
    return v < cut1 ? (5.6f * v + 0.125f) : (c * std::log10(v + b) + d);
}

// Infinite colours (the NaN rule of ofxsNonFinite.h): an infinite channel is a valid input, and the conversions below
// never make a NaN from inputs that are not NaN (inf - inf, 0 * inf, inf / inf); a NaN input may give NaN. Every
// infinite input is the same huge value +-M (MergeLimit's convention), and an output is the limit of its formula as M
// grows: two infinities of the same weight cancel (leaving the rest of the formula), otherwise the larger weight wins,
// and 0 * inf is 0. Each conversion's comment gives the limits that need more than that, and the one convention that
// is not a limit (L*a*b*, see xyz_to_lab).
//
// The helpers of namespace detail compute a formula on T, then, for a floating-point T and only where an output is a
// NaN made from inputs that are not NaN, its limit, the same formula computed on MergeLimit; every other output, finite
// or infinite, is unchanged. A formula is a generic lambda of its inputs (+, -, * and division by a constant), so that
// it is written once for both. The fast path keeps the outputs in registers and tests them once (a NaN in their sum),
// and the limit is one out-of-line call in tail position.
namespace detail {
// the limit of f(in...) computed on MergeLimit, or v (a NaN) if an input is NaN (out of line, off the fast path)
template <typename T, class Formula, typename... In>
NEVER_INLINE T
formulaLimit(T v,
             Formula f,
             In... in)
{
    if ( !MergeImages2D::mergeMadeNaN(static_cast<double>(v), in...) ) {
        return v;
    }

    return roundFromDouble<T>( f( MergeImages2D::MergeLimit(in)... ).value() );
}

// f(in...), or its limit where it is a NaN made from inputs that are not NaN
template <class Formula, typename... In>
inline auto
formulaOrLimit(Formula f,
               In... in)
{
    using T = decltype( f(in...) );
    const T v = f(in...);
    if constexpr (std::is_floating_point<T>::value) {
        if ( UNLIKELY( std::isnan(v) ) ) {
            return formulaLimit<T>(v, f, in...);
        }
    }

    return v;
}

// writes vx, vy and vz, where each one that is a NaN is replaced by its limit, f computed on MergeLimit, unless an
// input is NaN (out of line, off the fast path)
template <typename T, class Formula, typename... In>
NEVER_INLINE void
conversionLimit(T* x,
                T* y,
                T* z,
                T vx,
                T vy,
                T vz,
                Formula f,
                In... in)
{
    if ( !( std::isnan( static_cast<double>(in) ) || ... ) ) {
        MergeImages2D::MergeLimit lx(0.), ly(0.), lz(0.);
        f(&lx, &ly, &lz, MergeImages2D::MergeLimit(in)...);
        if ( std::isnan(vx) ) {
            vx = roundFromDouble<T>( lx.value() );
        }
        if ( std::isnan(vy) ) {
            vy = roundFromDouble<T>( ly.value() );
        }
        if ( std::isnan(vz) ) {
            vz = roundFromDouble<T>( lz.value() );
        }
    }
    *x = vx;
    *y = vy;
    *z = vz;
}

// f(x, y, z, in...), a formula with three outputs; each output that is a NaN made from inputs that are not NaN is its
// limit
template <typename T, class Formula, typename... In>
inline void
conversionOrLimit(T* x,
                  T* y,
                  T* z,
                  Formula f,
                  In... in)
{
    T vx, vy, vz;
    f(&vx, &vy, &vz, in...);
    if constexpr (std::is_floating_point<T>::value) {
        // a NaN output, or opposite infinities, which conversionLimit keeps
        if ( UNLIKELY( std::isnan(vx + vy + vz) ) ) {
            conversionLimit(x, y, z, vx, vy, vz, f, in...);

            return;
        }
    }
    *x = vx;
    *y = vy;
    *z = vz;
}

// conversionLimit for R'G'B' to a luma and two colour differences: an infinite grey (r = g = b = +-inf, whose colour
// differences are NaN, every colour-difference row mixing signs) has the colour differences of a grey, those of black
// (the offsets: Cb = Cr = 128/255, Pb = Pr = U = V = 0), which its rounded coefficients would not give (a multiple of
// M: rgb_to_ycbcr709's Cb coefficients, rounded to 3 decimals, sum to -0.001)
template <class Formula>
NEVER_INLINE void
lumaAndDifferencesLimit(float r,
                        float g,
                        float b,
                        float* y,
                        float* c1,
                        float* c2,
                        float vy,
                        float v1,
                        float v2,
                        Formula f)
{
    conversionLimit(y, c1, c2, vy, v1, v2, f, r, g, b);
    if ( std::isinf(r) && (r == g) && (g == b) ) {
        float y0;
        f(&y0, c1, c2, 0.f, 0.f, 0.f);
    }
}

// conversionOrLimit for R'G'B' to a luma and two colour differences (Y'CbCr, Y'PbPr, Y'UV), with the rule of an
// infinite grey of lumaAndDifferencesLimit. Every other infinite colour gives the limits of the formulas: (inf, 0.5,
// 0.25) has an infinite luma, and the limits of its colour differences along the ray (Pb = -inf, Pr = +inf).
template <class Formula>
inline void
lumaAndDifferences(float r,
                   float g,
                   float b,
                   float* y,
                   float* c1,
                   float* c2,
                   Formula f)
{
    float vy, v1, v2;
    f(&vy, &v1, &v2, r, g, b);
    if ( UNLIKELY( std::isnan(vy + v1 + v2) ) ) {
        lumaAndDifferencesLimit(r, g, b, y, c1, c2, vy, v1, v2, f);

        return;
    }
    *y = vy;
    *c1 = v1;
    *c2 = v2;
}

} // namespace detail

// The formulas of the linear conversions (the lumas, Y'CbCr, Y'PbPr, Y'UV and the 3x3 matrices), as conversion types
// for convertRow (below) and the per-pixel functions: operator() is the plain formula, on float, double or MergeLimit,
// nOutputs the number of its outputs, and pixel() the per-pixel function, with the limits of its infinite channels
// (see "Infinite colours").
struct Rgb709ToY
{
    static constexpr int nOutputs = 1;
    template <typename U>
    U operator()(U r, U g, U b) const
    {
        return U(0.2126729f * r + 0.7151522f * g + 0.0721750f * b);
    }

    static float pixel(float c0, float c1, float c2);
};

struct Rgb2020ToY
{
    static constexpr int nOutputs = 1;
    template <typename U>
    U operator()(U r, U g, U b) const
    {
        return U(0.2627002119 * r + 0.6779980711 * g + 0.0593017165 * b);
    }

    static float pixel(float c0, float c1, float c2);
};

struct RgbACESAP0ToY
{
    static constexpr int nOutputs = 1;
    template <typename U>
    U operator()(U r, U g, U b) const
    {
        return U(0.3439664498 * r + 0.7281660966 * g + -0.0721325464 * b);
    }

    static float pixel(float c0, float c1, float c2);
};

struct RgbACESAP1ToY
{
    static constexpr int nOutputs = 1;
    template <typename U>
    U operator()(U r, U g, U b) const
    {
        return U(0.2722287168 * r +  0.6740817658 * g +  0.0536895174 * b);
    }

    static float pixel(float c0, float c1, float c2);
};

// the Rec. 709 luminance of rec709Luminance, computed in double for the arithmetic types
struct Rec709Luminance
{
    static constexpr int nOutputs = 1;
    template <typename U>
    U operator()(U r, U g, U b) const
    {
        return static_cast<U>(0.2125 * r + 0.7154 * g + 0.0721 * b);
    }

    static float pixel(float c0, float c1, float c2);
};
struct RgbToYCbCr601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* cb, U* cr, U r, U g, U b) const
    {
        *y  =  0.257f * r + 0.504f * g + 0.098f * b + 16 / 255.f;
        *cb = -0.148f * r - 0.291f * g + 0.439f * b + 128 / 255.f;
        *cr =  0.439f * r - 0.368f * g - 0.071f * b + 128 / 255.f;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YCbCrToRgb601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U cb, U cr) const
    {
        *r = 1.164f * (y - 16 / 255.f) + 1.596f * (cr - 128 / 255.f);
        *g = 1.164f * (y - 16 / 255.f) - 0.813f * (cr - 128 / 255.f) - 0.392f * (cb - 128 / 255.f);
        *b = 1.164f * (y - 16 / 255.f) + 2.017f * (cb - 128 / 255.f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYCbCr709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* cb, U* cr, U r, U g, U b) const
    {
        *y  =  0.183f * r + 0.614f * g + 0.062f * b + 16 / 255.f;
        *cb = -0.101f * r - 0.339f * g + 0.439f * b + 128 / 255.f;
        *cr =  0.439f * r - 0.399f * g - 0.040f * b + 128 / 255.f;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YCbCrToRgb709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U cb, U cr) const
    {
        *r = 1.164f * (y - 16 / 255.f) + 1.793f * (cr - 128 / 255.f);
        *g = 1.164f * (y - 16 / 255.f) - 0.533f * (cr - 128 / 255.f) - 0.213f * (cb - 128 / 255.f);
        *b = 1.164f * (y - 16 / 255.f) + 2.112f * (cb - 128 / 255.f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYPbPr601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* pb, U* pr, U r, U g, U b) const
    {
        *y  =  0.299f * r + (1 - 0.299f - 0.114f) * g + 0.114f * b;
        *pb =  (b - *y) / ( 2 * (1 - 0.114f) );
        *pr =  (r - *y) / ( 2 * (1 - 0.299f) );
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YPbPrToRgb601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U pb, U pr) const
    {
        *b = pb * ( 2 * (1 - 0.114f) ) + y;
        *r = pr * ( 2 * (1 - 0.299f) ) + y;
        *g = (y - 0.299f * *r - 0.114f * *b) / (1 - 0.299f - 0.114f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYPbPr709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* pb, U* pr, U r, U g, U b) const
    {
        *y  =  0.2126390058f * r + (1 - 0.2126390058f - 0.07219231534f) * g + 0.07219231534f * b;
        *pb =  (b - *y) / ( 2 * (1 - 0.07219231534f) );
        *pr =  (r - *y) / ( 2 * (1 - 0.2126390058f) );
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YPbPrToRgb709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U pb, U pr) const
    {
        *b = pb * ( 2 * (1 - 0.07219231534f) ) + y;
        *r = pr * ( 2 * (1 - 0.2126390058f) ) + y;
        *g = (y - 0.2126390058f * *r - 0.07219231534f * *b) / (1 - 0.2126390058f - 0.07219231534f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYPbPr2020
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* pb, U* pr, U r, U g, U b) const
    {
        *y  =  0.2627f * r + (1 - 0.2627f - 0.0593f) * g + 0.0593f * b;
        *pb =  (b - *y) / ( 2 * (1 - 0.0593f) );
        *pr =  (r - *y) / ( 2 * (1 - 0.2627f) );
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YPbPrToRgb2020
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U pb, U pr) const
    {
        *b = pb * ( 2 * (1 - 0.0593f) ) + y;
        *r = pr * ( 2 * (1 - 0.2627f) ) + y;
        *g = (y - 0.2627f * *r - 0.0593f * *b) / (1 - 0.2627f - 0.0593f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYuv601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* u, U* v, U r, U g, U b) const
    {
        *y =  0.299f   * r + 0.587f   * g + 0.114f  * b;
        *u = -0.14713f * r - 0.28886f * g + 0.436f  * b;
        *v =  0.615f   * r - 0.51499f * g - 0.10001f * b;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YuvToRgb601
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U u, U v) const
    {
        *r = y                + 1.13983f * v;
        *g = y - 0.39465f * u - 0.58060f * v;
        *b = y + 2.03211f * u;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYuv709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* u, U* v, U r, U g, U b) const
    {
        *y =  0.2126f  * r + 0.7152f  * g + 0.0722f  * b;
        *u = -0.09991f * r - 0.33609f * g + 0.436f   * b;
        *v =  0.615f   * r - 0.55861f * g - 0.05639f * b;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YuvToRgb709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U u, U v) const
    {
        *r = y               + 1.28033f * v;
        *g = y - 0.21482f * u - 0.38059f * v;
        *b = y + 2.12798f * u;
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbToYPbPr709Exact
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* y, U* pb, U* pr, U r, U g, U b) const
    {
        *y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        *pb = (b - *y) * (1.f / 1.8556f);
        *pr = (r - *y) * (1.f / 1.5748f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct YPbPrToRgb709Exact
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U y, U pb, U pr) const
    {
        *r = y + 1.5748f * pr;
        *b = y + 1.8556f * pb;
        *g = (y - 0.2126f * *r - 0.0722f * *b) * (1.f / 0.7152f);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct Rgb709ToXyz
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* x, U* y, U* z, U r, U g, U b) const
    {
        *x = U(0.4124564f * r + 0.3575761f * g + 0.1804375f * b);
        *y = Rgb709ToY()(r, g, b);
        *z = U(0.0193339f * r + 0.1191920f * g + 0.9503041f * b);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct XyzToRgb709
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U x, U y, U z) const
    {
        *r = U( 3.2404542f * x + -1.5371385f * y + -0.4985314f * z);
        *g = U(-0.9692660f * x +  1.8760108f * y +  0.0415560f * z);
        *b = U( 0.0556434f * x + -0.2040259f * y +  1.0572252f * z);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct Rgb2020ToXyz
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* x, U* y, U* z, U r, U g, U b) const
    {
        *x = U(0.6369580481 * r + 0.1446169036 * g + 0.1688809752 * b);
        *y = Rgb2020ToY()(r, g, b);
        *z = U(0.0000000000 * r + 0.0280726931 * g + 1.060985058  * b);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct XyzToRgb2020
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U x, U y, U z) const
    {
        *r = U( 1.7166511880 * x + -0.3556707838 * y + -0.2533662814 * z);
        *g = U(-0.6666843518 * x +  1.6164812366 * y +  0.0157685458 * z);
        *b = U( 0.0176398574 * x + -0.0427706133 * y +  0.9421031212 * z);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbACESAP0ToXyz
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* x, U* y, U* z, U r, U g, U b) const
    {
        *x = U(0.9525523959 * r + 0.0000000000 * g +  0.0000936786 * b);
        *y = RgbACESAP0ToY()(r, g, b);
        *z = U(0.0000000000 * r + 0.0000000000 * g +  1.0088251844 * b);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct XyzToRgbACESAP0
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U x, U y, U z) const
    {
        *r = U( 1.0498110175 * x +  0.0000000000 * y + -0.0000974845 * z);
        *g = U(-0.4959030231 * x +  1.3733130458 * y +  0.0982400361 * z);
        *b = U( 0.0000000000 * x +  0.0000000000 * y +  0.9912520182 * z);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct RgbACESAP1ToXyz
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* x, U* y, U* z, U r, U g, U b) const
    {
        *x = U( 0.6624541811 * r +  0.1340042065 * g +  0.1561876870 * b);
        *y = RgbACESAP1ToY()(r, g, b);
        *z = U(-0.0055746495 * r +  0.0040607335 * g +  1.0103391003 * b);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

struct XyzToRgbACESAP1
{
    static constexpr int nOutputs = 3;
    template <typename U>
    void operator()(U* r, U* g, U* b, U x, U y, U z) const
    {
        *r = U( 1.6410233797 * x + -0.3248032942 * y + -0.2364246952 * z);
        *g = U(-0.6636628587 * x +  1.6153315917 * y +  0.0167563477 * z);
        *b = U( 0.0117218943 * x + -0.0082844420 * y +  0.9883948585 * z);
    }

    static void pixel(float c0, float c1, float c2, float* o0, float* o1, float* o2);
};

/// convert RGB to HSV
/// In Nuke's viewer, sRGB values are used (apply to_func_srgb to linear
/// RGB values before calling this function)
// r,g,b values are from 0 to 1
/// h = [0,OFXS_HUE_CIRCLE], s = [0,1], v = [0,1]
///		if s == 0, then h = 0 (undefined)
void rgb_to_hsv( float r, float g, float b, float *h, float *s, float *v );
/// wrapHue: wrap the hue into [0, OFXS_HUE_CIRCLE) first (new plug-in versions should set it;
/// false keeps the old output, wrong for hues in [-1, -5/6) mod 1, see the implementation)
void hsv_to_rgb( float h, float s, float v, float *r, float *g, float *b, bool wrapHue = false );

/// fixedOutOfRange: compute the hue from the unclamped channels (new plug-in versions should set it;
/// false keeps the old output, with a wrong hue and saturation when a channel is outside [0,1], see
/// the implementation). With it, the saturation is that of the colour clamped to [0,1], an infinite
/// grey (all channels the same infinity) gives h = s = 0, and another infinite colour the hue of
/// its direction (see the implementation).
void rgb_to_hsl( float r, float g, float b, float *h, float *s, float *l, bool fixedOutOfRange = false );
/// wrapHue: as for hsv_to_rgb
void hsl_to_rgb( float h, float s, float l, float *r, float *g, float *b, bool wrapHue = false );

void rgb_to_hsi( float r, float g, float b, float *h, float *s, float *i );
/// wrapHue: wrap a hue outside [0, OFXS_HUE_CIRCLE] into the circle (new plug-in versions
/// should set it; false keeps the old, non-periodic output for out-of-range hues)
void hsi_to_rgb( float h, float s, float i, float *r, float *g, float *b, bool wrapHue = false );

void rgb_to_ycbcr601( float r, float g, float b, float *y, float *cb, float *cr );
void ycbcr_to_rgb601( float y, float cb, float cr, float *r, float *g, float *b );

void rgb_to_ycbcr709( float r, float g, float b, float *y, float *cb, float *cr );
void ycbcr_to_rgb709( float y, float cb, float cr, float *r, float *g, float *b );

void rgb_to_ypbpr601( float r, float g, float b, float *y, float *pb, float *pr );
void ypbpr_to_rgb601( float y, float pb, float pr, float *r, float *g, float *b );

void rgb_to_ypbpr709( float r, float g, float b, float *y, float *pb, float *pr );
void ypbpr_to_rgb709( float y, float pb, float pr, float *r, float *g, float *b );

void rgb_to_ypbpr2020( float r, float g, float b, float *y, float *pb, float *pr );
void ypbpr_to_rgb2020( float y, float pb, float pr, float *r, float *g, float *b );

void rgb_to_yuv601( float r, float g, float b, float *y, float *u, float *v );
void yuv_to_rgb601( float y, float u, float v, float *r, float *g, float *b );

void rgb_to_yuv709( float r, float g, float b, float *y, float *u, float *v );
void yuv_to_rgb709( float y, float u, float v, float *r, float *g, float *b );

/// The hue of (r, g, b), in [0, OFXS_HUE_CIRCLE), whose largest component is maxv, for delta =
/// maxv - min(r, g, b) > 0: the formula of rgb_to_hsv, not limited to [0, 1] colours, and 0 where it is
/// not finite (e.g. inf / inf with two infinite components).
inline float
hueOf(float r,
      float g,
      float b,
      float maxv,
      float delta)
{
    float h;
    if (r == maxv) {
        h = (g - b) / delta;          // between yellow & magenta
    } else if (g == maxv) {
        h = 2 + (b - r) / delta;      // between cyan & yellow
    } else {
        h = 4 + (r - g) / delta;      // between magenta & cyan
    }
    h *= OFXS_HUE_CIRCLE / 6;
    if ( !std::isfinite(h) ) {
        return 0.f;
    }

    return (h < 0) ? h + OFXS_HUE_CIRCLE : h;
}

/// R'G'B' to Y'PbPr with the exact BT.709 matrix (ITU-R BT.709-6, Kr = 0.2126, Kb = 0.0722: Pb = (B' - Y') /
/// 1.8556, Pr = (R' - Y') / 1.5748), and its inverse. rgb_to_ypbpr709 uses the coefficients computed from the
/// primaries instead (Kr = 0.2126390058, Kb = 0.07219231534).
inline void
rgbToYPbPr709Exact(float r,
                   float g,
                   float b,
                   float *y,
                   float *pb,
                   float *pr)
{
    detail::lumaAndDifferences(r, g, b, y, pb, pr, RgbToYPbPr709Exact());
}

inline void
yPbPrToRGB709Exact(float y,
                   float pb,
                   float pr,
                   float *r,
                   float *g,
                   float *b)
{
    detail::conversionOrLimit(r, g, b, YPbPrToRgb709Exact(), y, pb, pr);
}

// r,g,b values are from 0 to 1
// Convert pixel values from linear RGB_709 or sRGB to XYZ color spaces.
// Uses the standard D65 white point.
template<typename T>
T rgb709_to_y( T r, T g, T b )
{
    // coefficients are those of http://www.brucelindbloom.com/index.html?Eqn_RGB_XYZ_Matrix.html
    // from 07 Apr 2017
    return detail::formulaOrLimit(Rgb709ToY(), r, g, b);
}

// The luminance of linear RGB with the Rec. 709 weights 0.2125, 0.7154 and 0.0721, which some plug-in versions use.
// They round the ITU-R BT.709 weights (0.2126, 0.7152, 0.0722) differently from rgb709_to_y() (0.2126729, 0.7151522,
// 0.0721750), which luminance() uses. Computed in double for the arithmetic types; T may also be a type with the
// double products and the sum, such as MergeImages2D::MergeLimit. Infinite channels give the limit (see "Infinite
// colours").
template<typename T>
inline T
rec709Luminance(const T& r,
                const T& g,
                const T& b)
{
    return detail::formulaOrLimit(Rec709Luminance(), r, g, b);
}

template<typename T>
void
rgb709_to_xyz(T r,
              T g,
              T b,
              T *x,
              T *y,
              T *z)
{
    //*x = 0.412453f * r + 0.357580f * g + 0.180423f * b;
    //*y = 0.212671f * r + 0.715160f * g + 0.072169f * b;
    //*z = 0.019334f * r + 0.119193f * g + 0.950227f * b;
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    //> with(linalg):
    //> M:=matrix([[3.2409699419, -1.5373831776, -0.4986107603],[-0.9692436363, 1.8759675015, 0.0415550574],[ 0.0556300797, -0.2039769589,  1.0569715142]]);
    //> inverse(M);

    // coefficients are those of http://www.brucelindbloom.com/index.html?Eqn_RGB_XYZ_Matrix.html
    // from 07 Apr 2017
    detail::conversionOrLimit(x, y, z, Rgb709ToXyz(), r, g, b);
}

// Convert pixel values from XYZ to linear RGB_709 or sRGB color spaces.
// Uses the standard D65 white point.
template<typename T>
void
xyz_to_rgb709(T x,
              T y,
              T z,
              T *r,
              T *g,
              T *b)
{
    //*r =  3.240479f * x - 1.537150f * y - 0.498535f * z;
    //*g = -0.969256f * x + 1.875992f * y + 0.041556f * z;
    //*b =  0.055648f * x - 0.204043f * y + 1.057311f * z;
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    //*r =  3.2409699419 * x + -1.5373831776 * y + -0.4986107603 * z;
    //*g = -0.9692436363 * x +  1.8759675015 * y +  0.0415550574 * z;
    //*b =  0.0556300797 * x + -0.2039769589 * y +  1.0569715142 * z;

    // coefficients are those of http://www.brucelindbloom.com/index.html?Eqn_RGB_XYZ_Matrix.html
    // from 07 Apr 2017
    detail::conversionOrLimit(r, g, b, XyzToRgb709(), x, y, z);
}

// r,g,b values are from 0 to 1
// Convert pixel values from RGB_2020 to XYZ color spaces.
// Uses the standard D65 white point.
template<typename T>
T rgb2020_to_y( T r, T g, T b )
{
    return detail::formulaOrLimit(Rgb2020ToY(), r, g, b);
}

template<typename T>
void
rgb2020_to_xyz(T r,
               T g,
               T b,
               T *x,
               T *y,
               T *z)
{
    //> with(linalg):
    //> P:=matrix([[1.7166511880,-0.3556707838,-0.2533662814],[-0.6666843518,1.6164812366,0.0157685458],[0.0176398574,-0.0427706133,0.9421031212]]);
    //> inverse(P);

    detail::conversionOrLimit(x, y, z, Rgb2020ToXyz(), r, g, b);
}

// Convert pixel values from XYZ to RGB_2020 color spaces.
// Uses the standard D65 white point.
template<typename T>
void
xyz_to_rgb2020(T x,
               T y,
               T z,
               T *r,
               T *g,
               T *b)
{
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    detail::conversionOrLimit(r, g, b, XyzToRgb2020(), x, y, z);
}

// r,g,b values are from 0 to 1
// Convert pixel values from RGB_ACES_AP0 to XYZ color spaces.
// Uses the ACES white point (approx. D60).
template<typename T>
T rgbACESAP0_to_y( T r, T g, T b )
{
    return detail::formulaOrLimit(RgbACESAP0ToY(), r, g, b);
}

template<typename T>
void
rgbACESAP0_to_xyz(T r,
                  T g,
                  T b,
                  T *x,
                  T *y,
                  T *z)
{
    // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values
    // and
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    detail::conversionOrLimit(x, y, z, RgbACESAP0ToXyz(), r, g, b);
}

// Convert pixel values from XYZ to RGB_ACES_AP0 (with the ACES illuminant) color spaces.
// Uses the ACES white point (approx. D60).
template<typename T>
void
xyz_to_rgbACESAP0(T x,
                  T y,
                  T z,
                  T *r,
                  T *g,
                  T *b)
{
    // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values
    // and
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    detail::conversionOrLimit(r, g, b, XyzToRgbACESAP0(), x, y, z);
}

// r,g,b values are from 0 to 1
// Convert pixel values from RGB_ACES_AP1 to XYZ color spaces.
// Uses the ACES white point (approx. D60).
template<typename T>
T rgbACESAP1_to_y( T r, T g, T b )
{
    return detail::formulaOrLimit(RgbACESAP1ToY(), r, g, b);
}

template<typename T>
void
rgbACESAP1_to_xyz(T r,
                  T g,
                  T b,
                  T *x,
                  T *y,
                  T *z)
{
    // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values
    // and
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    detail::conversionOrLimit(x, y, z, RgbACESAP1ToXyz(), r, g, b);
}

// Convert pixel values from XYZ to RGB_ACES_AP1 color spaces.
// Uses the ACES white point (approx. D60).
template<typename T>
void
xyz_to_rgbACESAP1(T x,
                  T y,
                  T z,
                  T *r,
                  T *g,
                  T *b)
{
    // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values
    // and
    // https://github.com/ampas/aces-dev/blob/master/transforms/ctl/README-MATRIX.md
    detail::conversionOrLimit(r, g, b, XyzToRgbACESAP1(), x, y, z);
}

void xyz_to_lab( float x, float y, float z, float *l, float *a, float *b );
void lab_to_xyz( float l, float a, float b, float *x, float *y, float *z );

void rgb709_to_lab( float r, float g, float b, float *l, float *a, float *b_ );
void lab_to_rgb709( float l, float a, float b, float *r, float *g, float *b_ );

// Row conversions, for the linear conversions above (their conversion types: Rgb709ToXyz, XyzToRgb709, the Rec. 2020
// and ACES matrices, RgbToYCbCr601 and the other Y'CbCr, Y'PbPr and Y'UV conversions, RgbToYPbPr709Exact and
// YPbPrToRgb709Exact, Rgb709ToY and the other lumas, Rec709Luminance): convertRow<Conversion, nComponents>(in, out, n)
// converts the n pixels of in, nComponents floats each (3 or 4, the first three are converted), into out, which has
// nComponents floats per pixel for a conversion with three outputs (the fourth component, alpha, is copied), and one
// for a luma. As the transform filters do, it computes the plain formula over the row, in a loop that the compiler can
// vectorize, in blocks of 64 pixels (more for a luma), tests each block's outputs for NaN, and computes again, with Conversion::pixel
// (the per-pixel function, with the limits of its infinite channels), only the pixels with a NaN output and no NaN
// input; so its output is that of the per-pixel function. in and out must not overlap (the repair reads the inputs
// again).
namespace detail {
// the pixels of convertRow whose outputs have a NaN and whose inputs have none, converted with Conversion::pixel
// (out of line, off the fast path)
template <class Conversion, int nComponents>
NEVER_INLINE void
repairRow(const float* in,
          float* out,
          int n)
{
    constexpr int outStride = (Conversion::nOutputs == 1) ? 1 : nComponents;
    for (int i = 0; i < n; ++i) {
        const float* p = in + static_cast<std::ptrdiff_t>(i) * nComponents;
        float* q = out + static_cast<std::ptrdiff_t>(i) * outStride;
        if ( std::isnan(p[0]) || std::isnan(p[1]) || std::isnan(p[2]) ) {
            continue; // a NaN input may give NaN
        }
        if constexpr (Conversion::nOutputs == 1) {
            if ( std::isnan(q[0]) ) {
                q[0] = Conversion::pixel(p[0], p[1], p[2]);
            }
        } else {
            if ( std::isnan(q[0]) || std::isnan(q[1]) || std::isnan(q[2]) ) {
                Conversion::pixel(p[0], p[1], p[2], &q[0], &q[1], &q[2]);
            }
        }
    }
}
} // namespace detail

namespace detail {
// whether one of the len floats of o is NaN: a NaN makes their sum NaN (so does inf - inf, which only costs a repair
// that changes nothing); eight independent sums vectorize, where a test per float vectorizes badly with GCC
ALWAYS_INLINE bool
hasNaN(const float* o,
       int len) // at most a block: int indices vectorize better than std::ptrdiff_t ones with clang
{
    float acc[8] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
    const int len8 = len - len % 8;
    for (int k = 0; k < len8; k += 8) {
        for (int j = 0; j < 8; ++j) {
            acc[j] += o[k + j];
        }
    }
    for (int k = len8; k < len; ++k) {
        acc[0] += o[k];
    }
    float sum = 0.f;
    for (int j = 0; j < 8; ++j) {
        sum += acc[j];
    }

    return std::isnan(sum);
}

// convertRow on one block of n pixels (inlined, so that the full blocks are converted with a constant n; int indices,
// as in hasNaN)
template <class Conversion, int nComponents>
ALWAYS_INLINE void
convertBlock(const float* in,
             float* out,
             int n)
{
    constexpr int outStride = (Conversion::nOutputs == 1) ? 1 : nComponents;
    const Conversion f{};
    for (int i = 0; i < n; ++i) {
        const float* p = in + i * nComponents;
        float* q = out + i * outStride;
        if constexpr (Conversion::nOutputs == 1) {
            q[0] = f(p[0], p[1], p[2]);
        } else {
            f(&q[0], &q[1], &q[2], p[0], p[1], p[2]);
            if constexpr (nComponents == 4) {
                q[3] = p[3]; // a whole pixel is stored, which vectorizes better than three components of four
            }
        }
    }
    // every float of the block, the copied alpha included (a NaN alpha only costs a repair that changes nothing)
    if ( UNLIKELY( hasNaN(out, n * outStride) ) ) {
        repairRow<Conversion, nComponents>(in, out, n);
    }
}
} // namespace detail

template <class Conversion, int nComponents>
inline void
convertRow(const float* in,
           float* out,
           int n)
{
    static_assert(nComponents == 3 || nComponents == 4, "convertRow: 3 or 4 components per pixel");
    constexpr int outStride = (Conversion::nOutputs == 1) ? 1 : nComponents;
    // blocks of 64 pixels (of 64 * nComponents pixels for a luma, whose test would cost more on shorter blocks), whose
    // outputs are tested while they are still in the L1 cache; a constant block size lets the compiler unroll and
    // vectorize both loops
    constexpr int blockSize = 64 * nComponents / outStride;
    int start = 0;
    for (; start + blockSize <= n; start += blockSize) {
        detail::convertBlock<Conversion, nComponents>(in + static_cast<std::ptrdiff_t>(start) * nComponents,
                                                      out + static_cast<std::ptrdiff_t>(start) * outStride, blockSize);
    }
    if (start < n) {
        detail::convertBlock<Conversion, nComponents>(in + static_cast<std::ptrdiff_t>(start) * nComponents,
                                                      out + static_cast<std::ptrdiff_t>(start) * outStride, n - start);
    }
}

// the per-pixel functions of the conversion types
inline void
RgbToYCbCr601::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    rgb_to_ycbcr601(c0, c1, c2, o0, o1, o2);
}

inline void
YCbCrToRgb601::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    ycbcr_to_rgb601(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYCbCr709::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    rgb_to_ycbcr709(c0, c1, c2, o0, o1, o2);
}

inline void
YCbCrToRgb709::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    ycbcr_to_rgb709(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYPbPr601::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    rgb_to_ypbpr601(c0, c1, c2, o0, o1, o2);
}

inline void
YPbPrToRgb601::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    ypbpr_to_rgb601(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYPbPr709::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    rgb_to_ypbpr709(c0, c1, c2, o0, o1, o2);
}

inline void
YPbPrToRgb709::pixel(float c0,
                     float c1,
                     float c2,
                     float* o0,
                     float* o1,
                     float* o2)
{
    ypbpr_to_rgb709(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYPbPr2020::pixel(float c0,
                      float c1,
                      float c2,
                      float* o0,
                      float* o1,
                      float* o2)
{
    rgb_to_ypbpr2020(c0, c1, c2, o0, o1, o2);
}

inline void
YPbPrToRgb2020::pixel(float c0,
                      float c1,
                      float c2,
                      float* o0,
                      float* o1,
                      float* o2)
{
    ypbpr_to_rgb2020(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYuv601::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    rgb_to_yuv601(c0, c1, c2, o0, o1, o2);
}

inline void
YuvToRgb601::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    yuv_to_rgb601(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYuv709::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    rgb_to_yuv709(c0, c1, c2, o0, o1, o2);
}

inline void
YuvToRgb709::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    yuv_to_rgb709(c0, c1, c2, o0, o1, o2);
}

inline void
RgbToYPbPr709Exact::pixel(float c0,
                          float c1,
                          float c2,
                          float* o0,
                          float* o1,
                          float* o2)
{
    rgbToYPbPr709Exact(c0, c1, c2, o0, o1, o2);
}

inline void
YPbPrToRgb709Exact::pixel(float c0,
                          float c1,
                          float c2,
                          float* o0,
                          float* o1,
                          float* o2)
{
    yPbPrToRGB709Exact(c0, c1, c2, o0, o1, o2);
}

inline void
Rgb709ToXyz::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    rgb709_to_xyz<float>(c0, c1, c2, o0, o1, o2);
}

inline void
XyzToRgb709::pixel(float c0,
                   float c1,
                   float c2,
                   float* o0,
                   float* o1,
                   float* o2)
{
    xyz_to_rgb709<float>(c0, c1, c2, o0, o1, o2);
}

inline void
Rgb2020ToXyz::pixel(float c0,
                    float c1,
                    float c2,
                    float* o0,
                    float* o1,
                    float* o2)
{
    rgb2020_to_xyz<float>(c0, c1, c2, o0, o1, o2);
}

inline void
XyzToRgb2020::pixel(float c0,
                    float c1,
                    float c2,
                    float* o0,
                    float* o1,
                    float* o2)
{
    xyz_to_rgb2020<float>(c0, c1, c2, o0, o1, o2);
}

inline void
RgbACESAP0ToXyz::pixel(float c0,
                       float c1,
                       float c2,
                       float* o0,
                       float* o1,
                       float* o2)
{
    rgbACESAP0_to_xyz<float>(c0, c1, c2, o0, o1, o2);
}

inline void
XyzToRgbACESAP0::pixel(float c0,
                       float c1,
                       float c2,
                       float* o0,
                       float* o1,
                       float* o2)
{
    xyz_to_rgbACESAP0<float>(c0, c1, c2, o0, o1, o2);
}

inline void
RgbACESAP1ToXyz::pixel(float c0,
                       float c1,
                       float c2,
                       float* o0,
                       float* o1,
                       float* o2)
{
    rgbACESAP1_to_xyz<float>(c0, c1, c2, o0, o1, o2);
}

inline void
XyzToRgbACESAP1::pixel(float c0,
                       float c1,
                       float c2,
                       float* o0,
                       float* o1,
                       float* o2)
{
    xyz_to_rgbACESAP1<float>(c0, c1, c2, o0, o1, o2);
}

inline float
Rgb709ToY::pixel(float c0,
                 float c1,
                 float c2)
{
    return rgb709_to_y(c0, c1, c2);
}

inline float
Rgb2020ToY::pixel(float c0,
                  float c1,
                  float c2)
{
    return rgb2020_to_y(c0, c1, c2);
}

inline float
RgbACESAP0ToY::pixel(float c0,
                     float c1,
                     float c2)
{
    return rgbACESAP0_to_y(c0, c1, c2);
}

inline float
RgbACESAP1ToY::pixel(float c0,
                     float c1,
                     float c2)
{
    return rgbACESAP1_to_y(c0, c1, c2);
}

inline float
Rec709Luminance::pixel(float c0,
                       float c1,
                       float c2)
{
    return rec709Luminance(c0, c1, c2);
}


// an object that holds precomputed LUTs for the whole application.
// The LutManager object should be constructed in the plugin factory's load() function, and destructed in the unload() function
// Luts are allocated on request, and destructed either on request, or when the LutManager is destroyed
template <class MUTEX>
class LutManager
{
    typedef OFX::MultiThread::AutoMutexT<MUTEX> AutoMutex;

    typedef std::map<std::string, const Lut* > LutsMap;

public:
    LutManager()
    : _lock()
    , _luts()
    {
    }

    ~LutManager()
    {
        for (typename LutsMap::iterator it = _luts.begin(); it != _luts.end(); ++it) {
            delete it->second;
        }
    }

    /**
     * @brief Returns a pointer to a lut with the given name and the given from and to functions.
     * If a lut with the same name didn't already exist, then it will create one.
     * Ownership of the returned pointer remains to the LutManager.
     * You must release the lut when you are done using it.
     * @WARNING: Not thread-safe. You should call it in the load() action of your plug-in
     **/
    const Lut* getLut(const std::string & name,
                                 fromColorSpaceFunctionV1 fromFunc,
                                 toColorSpaceFunctionV1 toFunc)
    {
        AutoMutex l(_lock);
        typename LutsMap::iterator found = _luts.find(name);

        if ( found != _luts.end() ) {

            return found->second;
        } else {
            Lut* lut = new Lut(name, fromFunc, toFunc);;
            //lut->validate();
            _luts[name] = lut;

            return lut;
        }

        return NULL;
    }

    /**
     * @brief Release a lut previously retrieved with getLut()
     **/
    void releaseLut(const std::string& name)
    {
        AutoMutex l(_lock);
        typename LutsMap::iterator found = _luts.find(name);
        if ( found != _luts.end() ) {
            delete found->second;
            _luts.erase(found);
        }
    }

    ///buit-ins color-spaces
    const Lut* linearLut()
    {
        return getLut("Linear", from_func_linear, to_func_linear);
    }

    const Lut* sRGBLut()
    {
        return getLut("sRGB", from_func_srgb, to_func_srgb);
    }

    const Lut* Rec709Lut()
    {
        return getLut("Rec709", from_func_Rec709, to_func_Rec709);
    }

    const Lut* CineonLut()
    {
        return getLut("Cineon", from_func_Cineon, to_func_Cineon);
    }

    const Lut* Gamma1_8Lut()
    {
        return getLut("Gamma1_8", from_func_Gamma1_8, to_func_Gamma1_8);
    }

    const Lut* Gamma2_2Lut()
    {
        return getLut("Gamma2_2", from_func_Gamma2_2, to_func_Gamma2_2);
    }

    const Lut* PanalogLut()
    {
        return getLut("Panalog", from_func_Panalog, to_func_Panalog);
    }

    const Lut* ViperLogLut()
    {
        return getLut("ViperLog", from_func_ViperLog, to_func_ViperLog);
    }

    const Lut* REDLogLut()
    {
        return getLut("REDLog", from_func_REDLog, to_func_REDLog);
    }

    const Lut* AlexaV3LogCLut()
    {
        return getLut("AlexaV3LogC", from_func_AlexaV3LogC, to_func_AlexaV3LogC);
    }

    const Lut* SLog1Lut()
    {
        return getLut("SLog1", from_func_SLog1, to_func_SLog1);
    }

    const Lut* SLog2Lut()
    {
        return getLut("SLog2", from_func_SLog2, to_func_SLog2);
    }

    const Lut* SLog3Lut()
    {
        return getLut("SLog3", from_func_SLog3, to_func_SLog3);
    }

    const Lut* VLogLut()
    {
        return getLut("V-Log", from_func_VLog, to_func_VLog);
    }

private:
    LutManager &operator= (const LutManager &);
    LutManager(const LutManager &);


    mutable MUTEX _lock;                 ///< protects _luts
    LutsMap _luts;
};

}         //namespace Color

// Luminance formulas shared by the openfx-misc color plugins (ColorCorrect, ColorLookup,
// ColorSuppress, HueCorrect, Saturation), for their Luminance Math parameter.
enum LuminanceMathEnum
{
    eLuminanceMathRec709,
    eLuminanceMathRec2020,
    eLuminanceMathACESAP0,
    eLuminanceMathACESAP1,
    eLuminanceMathCcir601,
    eLuminanceMathAverage,
    eLuminanceMathMaximum,
};

// The luminance of (r, g, b) with the formula selected by the Luminance Math parameter.
template<typename T>
T
luminance(T r,
          T g,
          T b,
          LuminanceMathEnum luminanceMath)
{
    switch (luminanceMath) {
    case eLuminanceMathRec709:
    default:

        return Color::rgb709_to_y(r, g, b);

    case eLuminanceMathRec2020:     // https://www.itu.int/dms_pubrec/itu-r/rec/bt/R-REC-BT.2087-0-201510-I!!PDF-E.pdf

        return Color::rgb2020_to_y(r, g, b);
    case eLuminanceMathACESAP0:     // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values

        return Color::rgbACESAP0_to_y(r, g, b);
    case eLuminanceMathACESAP1:     // https://en.wikipedia.org/wiki/Academy_Color_Encoding_System#Converting_ACES_RGB_values_to_CIE_XYZ_values

        return Color::rgbACESAP1_to_y(r, g, b);
    case eLuminanceMathCcir601:

        return Color::detail::formulaOrLimit([](auto r, auto g, auto b) { return decltype(r)(0.2989f * r + 0.5866f * g + 0.1145f * b); }, r, g, b);
    case eLuminanceMathAverage:

        return Color::detail::formulaOrLimit([](auto r, auto g, auto b) { return (r + g + b) / 3; }, r, g, b);
    case eLuminanceMathMaximum:

        return (std::max)((std::max)(r, g), b);
    }
}
}     //namespace OFX

/*
 RGB reference primaries.
 
 more can be found at https://github.com/colour-science/colour/tree/develop/colour/models/rgb/dataset

 ACES-Gamut
 http://www.digitalpreservation.gov/partners/documents/IIF_Overview_August_2010.pdf
 -      |  CIE x  |  CIE y
 Red    | 0.73470 | 0.26530
 Green  | 0.00000 | 1.00000
 Blue   | 0.00010 | -0.07700
 White  | 0.32168 | 0.33767 (approx. D60)
 
 Sony S-Gamut3.Cine
 http://www.sony.co.uk/pro/support/attachment/1237494271390/1237494271406/technical-summary-for-s-gamut3-cine-s-log3-and-s-gamut3-s-log3.pdf
 -      |  CIE x  |  CIE y
 Red    | 0.76600 | 0.27500
 Green  | 0.22500 | 0.80000
 Blue   | 0.08900 | -0.08700
 White  | 0.31270 | 0.32900 (D65)

 Sony S-Gamut/S-Gamut3
 http://www.sony.co.uk/pro/support/attachment/1237494271390/1237494271406/technical-summary-for-s-gamut3-cine-s-log3-and-s-gamut3-s-log3.pdf
 -      |  CIE x  |  CIE y
 Red    | 0.73000 | 0.28000
 Green  | 0.14000 | 0.85500
 Blue   | 0.10000 | -0.05000
 White  | 0.31270 | 0.32900 (D65)

 DCI-P3
 http://www.sony.co.uk/pro/support/attachment/1237494271390/1237494271406/technical-summary-for-s-gamut3-cine-s-log3-and-s-gamut3-s-log3.pdf
 -      |  CIE x  |  CIE y
 Red    | 0.68000 | 0.32000
 Green  | 0.26500 | 0.69000
 Blue   | 0.15000 | 0.06000
 White  | 0.31400 | 0.35100 (DCI)
 
 sRGB/Rec709
 http://en.wikipedia.org/wiki/SRGB
 -      |  CIE x  |  CIE y
 Red    | 0.64000 | 0.33000
 Green  | 0.30000 | 0.60000
 Blue   | 0.15000 | 0.06000
 White  | 0.31270 | 0.32900 (D65)

 */

#endif // ifndef openfx_supportext_ofxsLut_h
