// functional_objects_a and functional_objects_b: modules that call the component TRANSFORM3X3, which neither compiles:
// its sources are compiled once, in the object library functional_objects (supportext_object_library), whose objects
// supportext_add_sources(... OBJECTS functional_objects) links into both. A module fails to link (no undefined
// symbols) if the objects don't reach it.
#include "ofxsTransform3x3.h"

void
sxTestObjects(OFX::ImageEffectDescriptor& desc)
{
    OFX::Transform3x3Describe(desc, true);
}
