// functional_gpu_decision: OFX::GPUInstanceDecision (ofxsGPUDecision.h, doc/gpu-filters.md Section 9), on the fake
// host of common/MockHost.h, with a choice param whose option 2 needs the CPU.
//
// What it checks:
// - constant on that option (not animating, no keys), the instance writes "false" to every GPU mode that its
//   descriptor declared (OpenCL buffers and images, Metal buffers and textures, CUDA and its stream); on another
//   option, "true" to the declared modes and "false" to the others; a change of the param through changedParam()
//   follows, a change of another param doesn't;
// - a param that varies (keys, or kOfxParamPropIsAnimating 1) keeps the GPU declared, and the render's check then
//   refuses a GPU render (kOfxStatGPURenderFailed) at a time where the param is on that option, and passes it at
//   another time; on a host without kOfxParamPropIsAnimating, a constant param counts as varying: nothing throws,
//   the GPU stays declared, and the render's check refuses the GPU render at that time;
// - a descriptor that declares no GPU API, or a host without the GPU properties: nothing is written;
// - the provisional HIP and SYCL properties (OFXS_GPU_PROVISIONAL_APIS) follow the rules, and an undeclared one is
//   never written;
// - predicate rules (cpuWhen with the parameters that a predicate reads): a predicate on a Boolean param follows it as
//   the Choice rule does (changedParam(), keys), and a predicate that reads no parameter, such as the source clip's
//   components, is followed by changedClip();
// - the render's check passes a CPU render at any time, refuses a GPU API that the descriptor didn't declare (a
//   Metal texture render where only Metal buffers are declared too), and passes an OpenCL render where only OpenCL
//   images are declared (an OpenCL host enables the API when either of its modes is "true").
// Why: a host that reads the instance's properties renders on the CPU where a compat option has no GPU path, and the
// render's check keeps a host that ignores them (OFX 1.4) from a GPU render that the plug-in can't do.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxGPURender.h"
#include "ofxsGPUDecision.h"
#include "ofxsGPUProvisional.h" // (OFXS_GPU_PROVISIONAL_APIS, defined on this test)
#include "ofxsMacros.h" // OVERRIDE

namespace {

using SxCheck::check;
typedef std::vector<double> V;

const char* const kModes[6] = {
    kOfxImageEffectPropOpenCLRenderSupported, kOfxImageEffectPropOpenCLSupported,
    kOfxImageEffectPropMetalRenderSupported, kOfxImageEffectPropMetalTextureSupported,
    kOfxImageEffectPropCudaRenderSupported, kOfxImageEffectPropCudaStreamSupported,
};

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
        , gpu(*this)
    {
        gpu.cpuWhen(*fetchChoiceParam("filter"), { 2 });
    }

    OFX::GPUInstanceDecision gpu;

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

// predicate rules: the CPU where the Boolean param "flag" is true, or where the source is "gray" (what a plug-in reads
// of its source clip, here set by the test)
class PredicateEffect
    : public OFX::ImageEffect
{
public:
    explicit PredicateEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
        , gpu(*this)
    {
        OFX::BooleanParam* flag = fetchBooleanParam("flag");
        // a null entry, a parameter that the plug-in doesn't have, is left out
        gpu.cpuWhen( { flag, nullptr }, [flag](double time) { return flag->getValueAtTime(time); } );
        gpu.cpuWhen( {}, [this](double) { return gray; } );
    }

    OFX::GPUInstanceDecision gpu;
    bool gray = false;

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

// the instance: declared[i] is the descriptor's value of kModes[i] ("" for a host without it)
struct Instance
{
    SxMock::Effect mock;
    std::unique_ptr<TestEffect> effect;

    explicit Instance(const std::vector<std::string>& declared,
                      int filter = 2,
                      int isAnimating = 0) // -1: a host without kOfxParamPropIsAnimating
        : mock(NULL)
    {
        for (int i = 0; i < 6; ++i) {
            if ( !declared[i].empty() ) {
                mock.props.s[kModes[i]] = { declared[i] };
            }
        }
        SxMock::Param& p = mock.addParam("filter", kOfxParamTypeChoice, V{(double)filter});
        if (isAnimating >= 0) {
            p.props.i[kOfxParamPropIsAnimating] = { isAnimating };
        }
        mock.addParam("other", kOfxParamTypeChoice, V{0.});
        effect.reset( new TestEffect( mock.handle() ) );
    }

    SxMock::Param& filter() { return *mock.params.params["filter"]; }

    // the instance's values of kModes ("" where it has none)
    std::vector<std::string> modes() const
    {
        std::vector<std::string> r;
        for (const char* m : kModes) {
            const auto it = mock.props.s.find(m);
            r.push_back( ( it == mock.props.s.end() || it->second.empty() ) ? std::string() : it->second[0] );
        }

        return r;
    }

    void changed(const char* name,
                 double time = 0.)
    {
        OFX::InstanceChangedArgs a = OFX::InstanceChangedArgs();
        a.reason = OFX::eChangeUserEdit;
        a.time = time;
        effect->gpu.changedParam(a, name);
    }
};

const std::vector<std::string> kAll(6, "true");
const std::vector<std::string> kOff(6, "false");

// the status that the render's check throws (0: none); E: TestEffect or PredicateEffect
template <class E>
int
checkStatus(const E& e,
            double time,
            bool openCL,
            bool metal = false,
            bool texture = false,
            bool cuda = false)
{
    OFX::RenderArguments a = OFX::RenderArguments();
    a.time = time;
    a.isEnabledOpenCLRender = openCL;
    a.isEnabledMetalRender = metal;
    a.isEnabledMetalTextureRender = texture;
    a.isEnabledCudaRender = cuda;
    try {
        e.gpu.checkRender(a);
    } catch (const OFX::Exception::Suite& ex) {
        return ex.status();
    }

    return 0;
}
} // namespace

int
main()
{
    SxMock::install();

    // constant on the option: everything declared is "false", then follows the param
    {
        Instance in(kAll);
        in.effect->gpu.update(0.);
        check(in.modes() == kOff, "constant on the option: every declared mode is false");
        check(checkStatus(*in.effect, 0., true) == kOfxStatGPURenderFailed, "constant on the option: a GPU render is refused");
        check(checkStatus(*in.effect, 0., false) == 0, "a CPU render passes");
        in.filter().value[0] = 1.;
        in.changed("filter");
        check(in.modes() == kAll, "changed to another option: every declared mode is true again");
        check(checkStatus(*in.effect, 0., true) == 0 && checkStatus(*in.effect, 0., false, true) == 0 &&
              checkStatus(*in.effect, 0., false, false, true) == 0 && checkStatus(*in.effect, 0., false, false, false, true) == 0,
              "another option: a GPU render of each declared API passes");
        in.filter().value[0] = 2.;
        in.changed("other");
        check(in.modes() == kAll, "a change of another param writes nothing");
        in.changed("filter");
        check(in.modes() == kOff, "changed back to the option: false");
    }
    // only some modes declared: "true" for those, "false" for the others of the same API
    {
        const std::vector<std::string> some = { "true", "false", "", "", "", "" };
        Instance in(some, 0);
        in.effect->gpu.update(0.);
        check(in.modes() == std::vector<std::string>{ "true", "false", "", "", "", "" },
              "OpenCL buffers only: OpenCL buffers true, images false, nothing written for Metal and CUDA");
        check(checkStatus(*in.effect, 0., false, true) == kOfxStatGPURenderFailed, "an undeclared Metal render is refused");
        check(checkStatus(*in.effect, 0., false, false, true) == kOfxStatGPURenderFailed, "an undeclared Metal texture render is refused");
        check(checkStatus(*in.effect, 0., false, false, false, true) == kOfxStatGPURenderFailed, "an undeclared CUDA render is refused");
        check(checkStatus(*in.effect, 0., true) == 0, "the declared OpenCL render passes");
    }
    {
        Instance in( std::vector<std::string>{ "", "true", "true", "", "", "" }, 0 );
        check(checkStatus(*in.effect, 0., true) == 0, "OpenCL images declared: an OpenCL render passes");
        check(checkStatus(*in.effect, 0., false, false, true) == kOfxStatGPURenderFailed,
              "Metal buffers declared: a Metal texture render is refused");
    }
    // a param that varies keeps the GPU, and the render's check decides per time
    {
        Instance in(kAll);
        in.filter().keys = { 0., 10. };
        in.filter().rate = { -0.25 }; // 2 at time 0, 1 at time 4
        in.effect->gpu.update(0.);
        check(in.modes() == kAll, "keyed: the GPU stays declared");
        check(checkStatus(*in.effect, 0., true) == kOfxStatGPURenderFailed, "keyed: a GPU render on the option is refused");
        check(checkStatus(*in.effect, 4., true) == 0, "keyed: a GPU render at another option passes");
        check(in.effect->gpu.needsCPU(0.) && !in.effect->gpu.needsCPU(4.), "keyed: needsCPU follows the time");
    }
    {
        Instance in(kAll, 2, 1);
        in.effect->gpu.update(0.);
        check(in.modes() == kAll, "animating (an expression): the GPU stays declared");
        check(checkStatus(*in.effect, 0., true) == kOfxStatGPURenderFailed, "animating: a GPU render on the option is refused");
    }
    {
        Instance in(kAll, 2, -1);
        in.effect->gpu.update(0.); // must not throw
        check(in.modes() == kAll, "a host without kOfxParamPropIsAnimating: the GPU stays declared");
        check(checkStatus(*in.effect, 0., true) == kOfxStatGPURenderFailed,
              "a host without kOfxParamPropIsAnimating: a GPU render on the option is refused");
    }
    // nothing declared, or a host without the properties: nothing written
    {
        Instance in(kOff);
        in.effect->gpu.update(0.);
        check(in.modes() == kOff, "nothing declared: still false");
        in.filter().value[0] = 0.;
        in.changed("filter");
        check(in.modes() == kOff, "nothing declared, another option: still false");
        check(checkStatus(*in.effect, 0., true) == kOfxStatGPURenderFailed && checkStatus(*in.effect, 0., false, true) == kOfxStatGPURenderFailed,
              "nothing declared: every GPU render is refused");
    }
    {
        Instance in( std::vector<std::string>(6), 2 );
        in.effect->gpu.update(0.);
        check( in.modes() == std::vector<std::string>(6), "a host without the GPU properties: nothing written" );
    }
    // the provisional HIP and SYCL properties follow the rules as the others do; an undeclared one is never written
    {
        SxMock::Effect mock(NULL);
        mock.props.s[kOfxImageEffectPropHIPRenderSupported] = { "true" };
        SxMock::Param& p = mock.addParam("filter", kOfxParamTypeChoice, V{2.});
        p.props.i[kOfxParamPropIsAnimating] = { 0 };
        mock.addParam("other", kOfxParamTypeChoice, V{0.});
        TestEffect e( mock.handle() );
        check(e.gpu.declaresHIP() && !e.gpu.declaresSYCL(), "HIP declared, SYCL not");
        e.gpu.update(0.);
        check(mock.props.s[kOfxImageEffectPropHIPRenderSupported] == std::vector<std::string>{ "false" } &&
              mock.props.s.count(kOfxImageEffectPropSYCLRenderSupported) == 0,
              "constant on the option: HIP false, SYCL not written");
        p.value[0] = 1.;
        OFX::InstanceChangedArgs a = OFX::InstanceChangedArgs();
        a.reason = OFX::eChangeUserEdit;
        e.gpu.changedParam(a, "filter");
        check(mock.props.s[kOfxImageEffectPropHIPRenderSupported] == std::vector<std::string>{ "true" },
              "another option: HIP true again");
    }

    // predicate rules: a Boolean param, and what the plug-in reads of a clip
    {
        SxMock::Effect mock(NULL);
        for (const char* m : kModes) {
            mock.props.s[m] = { "true" };
        }
        SxMock::Param& flag = mock.addParam("flag", kOfxParamTypeBoolean, V{0.});
        flag.props.i[kOfxParamPropIsAnimating] = { 0 };
        mock.addParam("other", kOfxParamTypeChoice, V{0.});
        PredicateEffect e( mock.handle() );
        const auto modes = [&mock]() {
            std::vector<std::string> r;
            for (const char* m : kModes) {
                r.push_back(mock.props.s[m].empty() ? std::string() : mock.props.s[m][0]);
            }

            return r;
        };
        OFX::InstanceChangedArgs a = OFX::InstanceChangedArgs();
        a.reason = OFX::eChangeUserEdit;
        e.gpu.update(0.);
        check(modes() == kAll, "predicates: neither holds, every declared mode is true");
        check(checkStatus(e, 0., true) == 0, "predicates: neither holds, a GPU render passes");
        flag.value[0] = 1.;
        e.gpu.changedParam(a, "other");
        check(modes() == kAll, "predicates: a change of a param that no predicate reads writes nothing");
        e.gpu.changedParam(a, "flag");
        check(modes() == kOff, "predicates: the Boolean param on, every declared mode is false");
        check(checkStatus(e, 0., true) == kOfxStatGPURenderFailed, "predicates: the Boolean param on, a GPU render is refused");
        flag.value[0] = 0.;
        e.gpu.changedParam(a, "flag");
        check(modes() == kAll, "predicates: the Boolean param off again, true");
        e.gray = true;
        check(modes() == kAll && checkStatus(e, 0., true) == kOfxStatGPURenderFailed,
              "predicates: the clip predicate holds, the render's check refuses before any update");
        e.gpu.changedClip(a);
        check(modes() == kOff, "predicates: changedClip() follows the clip predicate");
        e.gray = false;
        e.gpu.changedClip(a);
        check(modes() == kAll, "predicates: changedClip() turns the GPU on again");
        flag.value[0] = 1.;
        flag.keys = { 0., 10. };
        flag.rate = { -0.1 }; // true at time 0, false after it
        e.gpu.update(0.);
        check(modes() == kAll, "predicates: the Boolean param keyed, the GPU stays declared");
        check(e.gpu.needsCPU(0.) && !e.gpu.needsCPU(6.), "predicates: keyed, needsCPU follows the time");
    }

    return SxCheck::summary("gpu decision");
}
