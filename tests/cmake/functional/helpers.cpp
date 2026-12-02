// compiles and instantiates the helpers shared with openfx-misc (#231)
#include "ofxsCoords.h"
#include "ofxsMultiView.h"
#include "ofxsNonFinite.h"
#include "ofxsTransformInteract.h"

float sxTestSamples(unsigned char c, float f)
{
    return OFX::sampleToFloat<unsigned char, 255>(c) + OFX::finiteSampleToFloat<float, 1>(f);
}

OfxRectD sxTestFormat(const OFX::Clip* clip, const OFX::ImageEffect& effect)
{
    return OFX::Coords::clipFormatCanonical(clip, effect);
}

OFX::Image* sxTestFetchView(OFX::Clip* clip, double time, int view)
{
    return OFX::fetchViewImage(clip, time, view);
}

void sxTestDenormalise(OFX::ImageEffect& effect, OFX::BooleanParam* centerChanged)
{
    OFX::ofxsTransformDenormaliseDefaults(effect, true, centerChanged);
}

#include "ofxsCurves.h"

double sxTestSoftEdge(double t)
{
    return OFX::ofxsCurve(OFX::OfxsCurveEnum::eSmooth, t) + OFX::ofxsFalloff(OFX::OfxsCurveEnum::eSmooth0, t)
           + OFX::ofxsSoftEdgeWeight(OFX::OfxsCurveEnum::eQuadratic, t, 1., 0.5);
}

#include <type_traits>
#include <utility>

#include "ofxsTransform3x3Processor.h"

// A processor built on Transform3x3ProcessorBase, as openfx-misc's GodRays: the base takes the filter and
// Clamp of the render from its constructor only (#305). Its getFilter() and getClamp() are gone, and so is the
// constructor without them, which rendered Cubic without Clamp: a subclass that still overrides them, or
// doesn't give them, fails to compile instead of rendering another filter.
class SxTestTransform3x3Processor
    : public OFX::Transform3x3ProcessorBase
{
public:
    using OFX::Transform3x3ProcessorBase::Transform3x3ProcessorBase;

private:
    void multiThreadProcessImages(const OfxRectI& /*window*/, const OfxPointD& /*renderScale*/) OVERRIDE {}
};

template <class T, class = void>
struct SxTestHasGetFilter : std::false_type {};
template <class T>
struct SxTestHasGetFilter<T, std::void_t<decltype( std::declval<const T&>().getFilter() )> > : std::true_type {};
template <class T, class = void>
struct SxTestHasGetClamp : std::false_type {};
template <class T>
struct SxTestHasGetClamp<T, std::void_t<decltype( std::declval<const T&>().getClamp() )> > : std::true_type {};

static_assert(!std::is_constructible<SxTestTransform3x3Processor, OFX::ImageEffect&>::value &&
              std::is_constructible<SxTestTransform3x3Processor, OFX::ImageEffect&, OFX::FilterEnum, bool>::value,
              "Transform3x3ProcessorBase takes the filter and Clamp of the render");
static_assert(!SxTestHasGetFilter<SxTestTransform3x3Processor>::value && !SxTestHasGetClamp<SxTestTransform3x3Processor>::value,
              "Transform3x3ProcessorBase has no getFilter() or getClamp() to override");

void sxTestTransform3x3Processor(OFX::ImageEffect& effect, const OFX::Matrix3x3* invtransform)
{
    SxTestTransform3x3Processor p(effect, OFX::eFilterCubic, true);
    p.setValues(invtransform, NULL, 1, true, 0., 1.);
}
