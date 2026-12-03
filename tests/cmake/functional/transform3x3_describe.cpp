// a plug-in that describes itself as a Transform3x3 one without deriving from Transform3x3Plugin, as
// openfx-arena's Text: it links with TRANSFORM3X3_DESCRIBE only, without ofxsTransform3x3.cpp's render
#include "ofxsTransform3x3.h"

void
sxTestTransform3x3Describe(OFX::ImageEffectDescriptor& desc,
                           OFX::ContextEnum context)
{
    OFX::Transform3x3Describe(desc, true);
    OFX::PageParamDescriptor* page = OFX::Transform3x3DescribeInContextBegin(desc, context, true);
    OFX::Transform3x3DescribeInContextEnd(desc, context, page, true, OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur);
}
