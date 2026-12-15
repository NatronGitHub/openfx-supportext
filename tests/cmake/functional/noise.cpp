// functional_noise: the gradient noise of ofxsNoise.h.
//
// What it checks:
// - hash32 gives the lowbias32 values, seeded by an xor;
// - the 3D noise gives, within 1e-12, the values of an independent Python implementation of the same
//   definition (another lerp form, so not bit for bit), at 64 more points its recorded values (so that
//   a wrong gradient entry fails: each entry is used by one of their 512 corners but with a chance of
//   about 4e-15), the 1D and 2D noises their recorded values at 64 points each (so that a wrong entry
//   of their 8-entry tables fails), and the 4D noise
//   its recorded values (all within 1e-12: a compiler may contract a * b + c into a fused
//   multiply-add);
// - the 1D gradients are +-2 (3/8 each) and 0 (1/4), and the 2D gradients the 8 vectors (+-1, +-1),
//   (+-1, 0), (0, +-1), 1/8 each, at 80000 lattice points (the reference's distributions);
// - the noise is 0 at the lattice points, beyond kMaxCoord and at NaN, and at random points within
//   its bound: 1 in 1D and 2D (exact, and the 1D noise reaches it at a cell centre), 1.05 in 3D and
//   1.55 in 4D (the bounds for any gradients of the tables' shape, about 1.045 and 1.545, with a
//   margin);
// - the noise is continuous across the cell faces (the values 1e-9 apart differ by less than 1e-7);
// - fbm and turbulence with 1 octave are the noise and its absolute value, bit for bit (also where
//   the noise is negative), and 0 with 0 octaves; with 2 octaves, the sum of the two weighted noises
//   (within 1e-12); turbulence is >= 0, and the sum of the weighted |noise| at random points;
// - with a huge gain (an octave's amplitude infinite), fbm and turbulence are never NaN: 0 at a lattice
//   point, the finite octaves where the infinite ones are 0, and 0 where infinite octaves have opposite
//   signs (https://github.com/NatronGitHub/openfx-supportext/issues/429); with a NaN gain, 0 where an
//   octave after the first is not 0;
// - the periods, bit for bit at points of the 1/8 grid (where p - floor(p) is exact, so no rounding
//   can differ): 2^32 along each axis, and no period 16 or 32 along z, at 8 points;
// - with a NoisePeriod: in 1D to 4D, a period P along one axis repeats the noise bit for bit at +P,
//   +2P, -P and +-6e12 P along it (points of the 1/8 grid), the other axes don't repeat, and the noise
//   stays continuous across the wrap; every period 0 is the aperiodic noise and a period on an axis
//   beyond the dimension is ignored, bit for bit; fbm and turbulence with an integer lacunarity loop
//   with the period, and with lacunarity 2.5 they don't;
// - a period along z that is a multiple of the table's size (16 in 3D, 32 in 4D) gives the former
//   periodic lattice, z added to the hash and not hashed again (SupportExt 6f3fa1c's NoiseZ::periodic,
//   the reference host's lattice in 3D): at the period 16 in 3D and 32 in 4D, its golden and 64
//   recorded values (within 1e-12, and bit for bit on the 1/8 grid), a period 32 also repeats every 16
//   cells in 3D, and its statistics at 20000 random points (std 0.229, z neighbours anticorrelated,
//   -0.28), against those of the aperiodic lattice (0.258, -0.025); any other period along z keeps
//   the hashed lattice: at 10 in 3D, its recorded values, its period and, away from the wrap, the
//   aperiodic noise at z mod 10; at 16 in 4D, the aperiodic noise at z mod 16;
// - output component 0 is the 1-component noise (and fbm's the 1-component fbm, bit for bit), and
//   components 1 and 2 are other noises, with their recorded values;
// - nyquistOctaves stops at the first octave whose previous octave has 0.5 lattice cells per pixel or
//   more.
// Why: the plug-ins' renders (openfx-misc's NoiseOFX) depend on these values, and they must not change.
//
// Prints one line per failed check (at most 20), and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>

#include "ofxsNoise.h"

namespace {
using OFX::Noise::NoisePeriod;

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what,
      double got = 0.,
      double expected = 0.)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        if (gFailures <= 20) {
            std::printf("FAILED: %s (got %.17g, expected %.17g)\n", what, got, expected);
        }
    }
}

template <int dIn>
double
noise1(const double* p,
       uint32_t seed = 0,
       const NoisePeriod& period = NoisePeriod())
{
    double n;
    OFX::Noise::noise<dIn, 1>(p, &n, seed, period);

    return n;
}

void
checkHash()
{
    using OFX::Noise::hash32;
    check(hash32(0) == 0U, "hash32(0)", hash32(0), 0);
    check(hash32(1) == 0x688990c0U, "hash32(1)", hash32(1), 0x688990c0U);
    check(hash32(0x12345678U) == 0xf5e71c96U, "hash32(0x12345678)", hash32(0x12345678U), 0xf5e71c96U);
    check(hash32(0xffffffffU) == 0x6768824aU, "hash32(0xffffffff)", hash32(0xffffffffU), 0x6768824aU);
    check(hash32(1, 7) == 0xa7e3d3bbU, "hash32(1, 7)", hash32(1, 7), 0xa7e3d3bbU);
    check(hash32(6, 0) == hash32(1, 7), "hash32(v, seed) is lowbias32(v ^ seed)");
}

// The golden points of the 3D and 4D noises.
const double kP3[][3] = {
    { 0.3, 0.7, 0.1 }, { 12.25, -3.5, 0.75 }, { -100.1, 250.9, 3.3 }, { 1e6 + 0.5, -1e6 + 0.25, 0.5 },
};
const double kP4[][4] = { { 0.3, 0.7, 0.1, 0.45 }, { -6.6, 3.2, 5.9, -2.15 } };

// The recorded 3D values at 64 points of the 1/1024 grid: x, y, z, the noise, and the noise of the
// former periodic lattice (SupportExt 6f3fa1c's NoiseZ::periodic, z added to the hash), which a period
// along z of 16 gives (see checkPeriodZLattice)
const double kR3[][5] = {
    { -23.3603515625, 19.7578125, -1.9716796875, 0.05694414949464371, 0.1033815977124302 },
    { 33.177734375, -31.2822265625, 24.556640625, -0.11129960656972146, -0.030980279510980369 },
    { -26.775390625, 54.3798828125, 33.70703125, -0.09607437381964937, 0.10331765267681062 },
    { -57.21484375, -7.8466796875, -16.935546875, 0.04888515657586339, -0.39962680083314794 },
    { -26.2939453125, -21.8935546875, -62.14453125, -0.353814707698144, 0.11468370071189067 },
    { 24.84375, 20.1962890625, 40.828125, 0.17585892700413247, 0.16385058713098805 },
    { -17.140625, -1.9775390625, 10.2939453125, -0.25386117974925115, 0.29441600492747788 },
    { -34.3271484375, -16.5048828125, 2.7314453125, -0.3294535199615869, 0.31972459693639993 },
    { -40.6796875, 18.9169921875, 0.2998046875, -0.352267966641985, -0.25253846142685094 },
    { 63.25, 54.78125, 50.4482421875, -0.39085120080467456, -0.19214590303720874 },
    { -62.3896484375, -14.0068359375, 24.255859375, -0.30287045558328934, -0.042782724647267012 },
    { -51.296875, -5.8486328125, 50.203125, -0.47263220271448564, 0.044200524151113328 },
    { -0.13671875, -54.408203125, -32.96484375, -0.2454346484773133, 0.1455254946573957 },
    { -53.013671875, -33.7568359375, -63.4462890625, 0.05283641967067723, -0.016530570480768281 },
    { -50.7294921875, 16.8134765625, 29.6630859375, -0.3138563440420815, -0.27949771836299947 },
    { -6.359375, 6.96875, -47.2919921875, -0.2369177904093258, 0.0058337249287092338 },
    { 42.0634765625, -11.3154296875, 50.62109375, -0.0476160498006468, 0.1706118477281324 },
    { 48.3955078125, -41.109375, 6.861328125, 0.3833874956549822, -0.16555078333840834 },
    { 55.1171875, -46.728515625, -36.7900390625, -0.06098774374699321, 0.29175277970725311 },
    { -19.2880859375, 48.09765625, 52.8671875, -0.2798484260203461, 0.097560436238083179 },
    { 31.8359375, -54.5947265625, -45.259765625, -0.42792134691774, -0.15097625975969745 },
    { 1.0576171875, 26.6005859375, 38.4189453125, 0.1765833272738724, 0.25030007714445335 },
    { 39.53125, -6.720703125, 26.6474609375, 0.15667085158315291, 0.17450159544783234 },
    { -5.41796875, -23.3642578125, 21.48828125, -0.15184150634060992, -0.045406995154743883 },
    { 44.5029296875, -24.5654296875, -0.5322265625, 0.0023483719516430857, 0.031111274161377309 },
    { 61.66796875, 38.45703125, -33.8505859375, 0.13001249484670194, -0.10481353968105178 },
    { 45.1806640625, 1.2509765625, -42.470703125, -0.03431225937576791, -0.070994551851052926 },
    { -17.1376953125, -10.3212890625, 60.734375, -0.37999013394273334, 0.12870762033932076 },
    { 28.6611328125, 7.0302734375, -13.46484375, 0.4082135976326126, 0.23540418169543487 },
    { -0.6318359375, -40.0322265625, -23.6787109375, 0.11975784000857986, -0.3904628871491721 },
    { 48.736328125, 21.123046875, 57.705078125, -0.2457665549267889, 0.12013436676541873 },
    { 49.4453125, -18.7333984375, -11.5302734375, 0.20961432866851198, 0.045050894180193798 },
    { 47.515625, 34.2158203125, -48.6591796875, -0.0009883346943744854, -0.25186896184815022 },
    { 5.2568359375, 8.009765625, -51.615234375, 0.025618005651134704, -0.11312607010133882 },
    { -40.048828125, 58.5078125, -54.2890625, -0.10753046907874828, -0.33792060653568462 },
    { 43.416015625, -34.8037109375, -62.74609375, -0.2733179997060332, 0.11075710658614525 },
    { 51.5712890625, 5.45703125, -62.7880859375, 0.01800796409855361, 0.35925285663695494 },
    { -39.9580078125, -41.85546875, 11.36328125, -0.01830271964348392, 0.088300887422724628 },
    { 46.5146484375, -56.951171875, 16.1162109375, 0.187915186541767, -0.083041365086711005 },
    { -5.6513671875, 26.8369140625, -46.69921875, 0.151067387564457, -0.074373063100850248 },
    { 2.0126953125, 31.9970703125, -33.3759765625, -0.1884453714610894, -0.0015103466229258163 },
    { -26.2451171875, 56.3759765625, -53.08203125, 0.4114815655140819, 0.27292166385901001 },
    { 30.5771484375, -56.681640625, -49.208984375, 0.12624236434893316, 0.24503672608214017 },
    { -5.1943359375, 21.859375, -7.96875, -0.26489025475487993, 0.12187273537014727 },
    { -6.5966796875, -34.1689453125, -54.044921875, 0.2560218604674642, 0.31882629833763115 },
    { -44.2255859375, 44.994140625, -36.109375, 0.25946828426180424, -0.23419453430711221 },
    { 42.2412109375, -44.498046875, -23.4970703125, 0.3234249208550599, -0.16238377421273748 },
    { -56.9755859375, 59.84375, 24.0693359375, 0.03661409098335037, 0.026411573439038001 },
    { 50.1787109375, 54.521484375, -11.9560546875, 0.19880503773572464, 0.43344094941993572 },
    { -26.1962890625, -31.03515625, -30.734375, 0.19587926257748522, -0.14911306717897158 },
    { -35.28125, 19.0234375, 51.513671875, 0.5548373227680794, 0.40970943637998158 },
    { 58.826171875, -53.9375, 38.890625, -0.15788905891472832, -0.19389191180735474 },
    { -19.828125, -59.7353515625, -17.5517578125, -0.284125790603238, 0.14398146452880858 },
    { -5.6611328125, 31.3349609375, 34.03125, -0.01473155718218006, 0.41591288727950565 },
    { -45.7255859375, 14.943359375, -24.56640625, -0.08000194080388805, -0.071126771403360281 },
    { -1.59375, -16.57421875, 56.8076171875, -0.06294265860928348, 0.56205532836525418 },
    { -22.255859375, -3.0693359375, 63.453125, 0.06663608013621529, -0.27564994298069301 },
    { 19.4248046875, 22.662109375, 17.4091796875, 0.13387818488848185, -0.22848930960276398 },
    { -36.7939453125, 34.6865234375, 27.7822265625, 0.32788290764826605, 0.079151558316026507 },
    { -63.720703125, 25.7841796875, -37.8408203125, -0.11220994558822145, 0.43566696549756584 },
    { -21.7197265625, 0.787109375, -29.69921875, 0.18367985122594369, -0.35234302449476984 },
    { 10.8662109375, -43.9931640625, -44.7861328125, -0.056122327566170055, 0.031412465105032969 },
    { -53.0009765625, -39.61328125, 56.2421875, -0.18223580061083722, 0.029499071878340246 },
    { -34.9814453125, -17.35546875, 34.58203125, -0.28137957653537055, 0.075213373392957347 },
};

void
checkGolden()
{
    // the Python implementation (seed 0)
    const double n3[] = { 0.04415738880000011, -0.111083984375, 0.24928158719999657, 0.08203125 };
    for (int i = 0; i < 4; ++i) {
        const double n = noise1<3>(kP3[i]);
        check(std::fabs(n - n3[i]) < 1e-12, "3D noise golden value", n, n3[i]);
    }
    // the recorded components 1 and 2 at the first point (their seeds, componentSeed)
    double v3[3];
    OFX::Noise::noise<3, 3>(kP3[0], v3);
    check(std::fabs(v3[1] - -0.228420864) < 1e-12, "3D noise component 1 golden value", v3[1],
          -0.228420864);
    check(std::fabs(v3[2] - -0.19298411519999994) < 1e-12, "3D noise component 2 golden value", v3[2],
          -0.19298411519999994);
    for (const auto& r : kR3) {
        const double n = noise1<3>(r);
        check(std::fabs(n - r[3]) < 1e-12, "3D noise recorded value", n, r[3]);
    }
    // the recorded 1D and 2D values at 64 points of the 1/1024 grid (x, noise) and (x, y, noise):
    // each entry of the 8-entry tables is used by one of their 128 or 256 corners but with a chance
    // of about 3e-7
    const double r1[][2] = {
        { -28.3134765625, -0.16056609526276588 },
        { -42.921875, 0.18553972244262695 },
        { 31.3291015625, -0.83158639679459156 },
        { 35.9287109375, 0.14050763531486155 },
        { 17.2626953125, -0.68748860725463601 },
        { -7.67578125, -0.15405535697937012 },
        { -15.4306640625, 0.45166872290792526 },
        { -3.169921875, 0.44125414278823882 },
        { -44.2265625, -0.59611371159553528 },
        { 38.6064453125, 0.93304343347699614 },
        { -39.328125, 0.33908486366271973 },
        { -24.2529296875, 0.2384031697329192 },
        { 45.23046875, 0 },
        { 6.533203125, -0.48016916593769565 },
        { -0.1240234375, -0.16338681802153587 },
        { 17.2255859375, -0.59354596189950826 },
        { 19.0791015625, -0.18813958625105442 },
        { -22.9111328125, -0.21438850265258225 },
        { 40.3984375, 0.097372055053710938 },
        { 28.6669921875, 0.14836494997143745 },
        { 49.361328125, -0.12800529599189758 },
        { -3.763671875, 0.62153027590829879 },
        { -52.3125, -0.1611328125 },
        { -32.8779296875, -0.23411486699842499 },
        { -4.9228515625, 0.12042229995131493 },
        { 35.0224609375, 0.0029146663182473276 },
        { 19.9013671875, -0.24104067299776943 },
        { -41.181640625, -0.14238486910471693 },
        { -12.9130859375, -0.13113001361489296 },
        { 61.3544921875, 0.13318474218249321 },
        { 53.134765625, 0.17035093903541565 },
        { 61.0263671875, 0.048636328428983688 },
        { 13.2392578125, -0.40944638772998587 },
        { -9.5712890625, 0.069839861243963242 },
        { -23.6728515625, 0.33784073102651746 },
        { -46.7236328125, -0.27052182885017828 },
        { -41.7578125, -0.4129038006067276 },
        { 9.7177734375, 0.17646158114075661 },
        { 56.1298828125, -0.1673126108944416 },
        { -2.3232421875, -0.82034921681770356 },
        { 15.8193359375, 0 },
        { -8.326171875, 0.82600685593206435 },
        { -59.7783203125, -0.38765652926304028 },
        { 1.6826171875, 0.80880304321908625 },
        { 6.0009765625, -0.0019531194157025311 },
        { -40.015625, -0.031227350234985352 },
        { -58.8720703125, -0.078330435153475264 },
        { -9.2900390625, -0.17293760553002357 },
        { -36.6796875, 0.81461432576179504 },
        { 54.111328125, 0.15381172299385071 },
        { 48.2685546875, 0.25984984176830039 },
        { 23.087890625, -0.13214841485023499 },
        { 0.912109375, -0.13214841485023499 },
        { -10.5673828125, 0.066159021109342575 },
        { 5.0419921875, 0.009852033752395073 },
        { -25.982421875, 0.03332403302192688 },
        { 12.4970703125, 0.99994850217626663 },
        { 27.134765625, 0.34197936777491122 },
        { -59.7041015625, -0.46701510926141054 },
        { -43.84375, 0.1812744140625 },
        { 15.0390625, 0 },
        { 24.9677734375, 0.058355692774057388 },
        { -24.62890625, 0.51142311189323664 },
        { 31.0703125, -0.16492179036140442 },
    };
    for (const auto& r : r1) {
        const double n = noise1<1>(r);
        check(std::fabs(n - r[1]) < 1e-12, "1D noise recorded value", n, r[1]);
    }
    const double r2[][3] = {
        { 40.0185546875, 27.08203125, -0.0011189979120769279 },
        { 25.798828125, -41.669921875, 0.00023274275109289033 },
        { 1.037109375, 41.9130859375, 0.066989599905210695 },
        { 23.533203125, 34.73828125, 0.45430512774120524 },
        { -53.15234375, 58.1806640625, -0.37391685680934678 },
        { -62.25390625, 44.087890625, 0.0042056705163579129 },
        { 48.615234375, 35.64453125, -0.36070969202211678 },
        { -51.6416015625, -4.37109375, 0.068732435961545033 },
        { -13.177734375, 61.9091796875, -0.017282563597402323 },
        { -46.3544921875, -7.0908203125, -0.47797087678062278 },
        { -28.1484375, 39.2548828125, 0.48921853258440207 },
        { -39.2138671875, -62.4091796875, -0.18752084833978594 },
        { -13.75390625, 29.6083984375, -0.2372673871951963 },
        { 33.7099609375, -53.990234375, -0.096267204218337801 },
        { -51.9375, 30.203125, -0.30171443300787359 },
        { 27.8642578125, 60.13671875, -0.033680206543806879 },
        { 24.494140625, -38.591796875, 0.6847074089414118 },
        { 25.15234375, 40.5166015625, -0.0047059211245449317 },
        { 0.2353515625, -28.173828125, -0.25679523836232138 },
        { 30.748046875, -62.6064453125, -0.29259679579614728 },
        { -60.044921875, -53.3955078125, -0.23126965287901163 },
        { -18.158203125, 26.486328125, 0.34954362490440727 },
        { 57.03125, -16.7431640625, 0.12614947825367129 },
        { -1.8623046875, -57.92578125, 0.036801617403052003 },
        { 52.4990234375, 38.1220703125, 0.07622551236354215 },
        { 36.4814453125, -15.888671875, 0.040782308177208626 },
        { -41.009765625, 62.9638671875, -0.0063237361447806562 },
        { -6.8193359375, 4.9326171875, 0.023610168686348465 },
        { -37.9833984375, -43.384765625, 0.2515304180403713 },
        { 60.4482421875, -6.2919921875, -0.17132775810662831 },
        { -53.2080078125, -5.283203125, 0.18236656740006574 },
        { -50.5078125, 44.24609375, -0.16930248638141077 },
        { 44.740234375, -31.6240234375, -0.48474752322219616 },
        { 5.279296875, -48.3828125, 0.29301357026124586 },
        { 8.3583984375, -36.0341796875, 0.076421591908307329 },
        { -62.2783203125, 31.25390625, -0.13203781000334169 },
        { 40.9560546875, -53.3115234375, -0.28604173513623732 },
        { 59.416015625, 8.8681640625, 0.43929737983162465 },
        { -21.7568359375, 17.7421875, -0.22907693064805001 },
        { -30.0380859375, -1.779296875, -0.28932365608118965 },
        { -35.171875, -56.828125, 0.04968459305473516 },
        { 52.201171875, 18.689453125, 0.36637213960763282 },
        { 28.564453125, 3.8115234375, -0.34438764918010312 },
        { -24.03515625, 31.119140625, -0.14983195602352972 },
        { -16.759765625, 53.7822265625, 0.13659811686117984 },
        { -22.453125, 28.25, -0.38899859040975571 },
        { -38.2177734375, 3.6171875, -0.31691129607443491 },
        { -48.9765625, -59.1376953125, -0.065315634203477635 },
        { -21.8115234375, 0.466796875, -0.044270664109196889 },
        { -10.828125, -27.7724609375, 0.015888987250107789 },
        { -62.3408203125, -36.923828125, 0.19802721314121111 },
        { 35.5947265625, -55.5048828125, 0.50527124769098164 },
        { 5.7724609375, 11.5419921875, 0.6085452369140133 },
        { -20.7578125, -45.658203125, 0.39929212185642682 },
        { -48.970703125, -19.2705078125, -0.020265699567872685 },
        { 12.3701171875, 8.99609375, -0.44779764786484133 },
        { 10.203125, -39.7783203125, 0.17890858860454423 },
        { 4.7509765625, -9.38671875, -0.18450435933619824 },
        { -13.6845703125, 61.6572265625, 0.374905555249747 },
        { 37.91796875, 62.0283203125, 0.097067101697049601 },
        { -19.279296875, 46.12890625, -0.030542806396365543 },
        { 49.4287109375, 47.1474609375, -0.53596529979086927 },
        { -47.2998046875, -7.4853515625, -0.055735142977773267 },
        { -63.318359375, 32.5673828125, -0.16738625197985227 },
    };
    for (const auto& r : r2) {
        const double n = noise1<2>(r);
        check(std::fabs(n - r[2]) < 1e-12, "2D noise recorded value", n, r[2]);
    }
    // the recorded 4D values
    const double n4[] = { 0.06396979208640015, -0.5096464803712 };
    for (int i = 0; i < 2; ++i) {
        const double n = noise1<4>(kP4[i]);
        check(std::fabs(n - n4[i]) < 1e-12, "4D noise golden value", n, n4[i]);
    }
}

// The periods (NoisePeriod), bit for bit at points of the 1/8 grid (where p - floor(p) is exact): a
// period P along an axis repeats the noise along it only.
template <int dIn>
void
checkPeriodDim(const double (&points)[8][4])
{
    const int periods[3] = { 16, 5, 3 };
    for (int k = 0; k < dIn; ++k) {
        for (int P : periods) {
            NoisePeriod period;
            period.cells[k] = P;
            int sameOther = 0, nOther = 0;
            for (const auto& e : points) {
                const double n = noise1<dIn>(e, 0, period);
                // also by a huge number of periods (cells about +-1e14, where the wrap takes most of the
                // cell's bits), both ways
                const double shifts[5] = { (double)P, 2. * P, -(double)P, 6e12 * P, -6e12 * P };
                for (double d : shifts) {
                    double b[4] = { e[0], e[1], e[2], e[3] };
                    b[k] += d;
                    const double nb = noise1<dIn>(b, 0, period);
                    check(nb == n, "period: the noise repeats along the axis, bit for bit", nb, n);
                }
                for (int j = 0; j < dIn; ++j) {
                    if (j != k) {
                        double b[4] = { e[0], e[1], e[2], e[3] };
                        b[j] += P;
                        sameOther += (noise1<dIn>(b, 0, period) == n);
                        ++nOther;
                    }
                }
            }
            // the other axes don't repeat: at most one of the points may match by chance
            check(nOther == 0 || sameOther <= 1, "period: the other axes don't repeat", sameOther, 1);
            // continuous across the wrap (P - 1e-9 and 1e-9 are neighbours on the periodic lattice)
            double a[4] = { 0.3, 0.6, 0.45, 0.7 }, b[4] = { 0.3, 0.6, 0.45, 0.7 };
            a[k] = P - 1e-9;
            b[k] = 1e-9;
            check(std::fabs(noise1<dIn>(a, 0, period) - noise1<dIn>(b, 0, period)) < 1e-7,
                  "period: continuous across the wrap", noise1<dIn>(a, 0, period), noise1<dIn>(b, 0, period));
        }
    }
    // every period 0 is the aperiodic noise, and a period beyond the dimension is ignored, bit for bit
    NoisePeriod beyond;
    for (int k = dIn; k < 4; ++k) {
        beyond.cells[k] = 16;
    }
    for (const auto& e : points) {
        check(noise1<dIn>(e, 0, NoisePeriod{ { 0, 0, 0, 0 } }) == noise1<dIn>(e), "period 0 is aperiodic, bit for bit",
              noise1<dIn>(e, 0, NoisePeriod{ { 0, 0, 0, 0 } }), noise1<dIn>(e));
        check(noise1<dIn>(e, 0, beyond) == noise1<dIn>(e), "a period beyond the dimension is ignored",
              noise1<dIn>(e, 0, beyond), noise1<dIn>(e));
    }
}

void
checkPeriods1D4D()
{
    const double points[8][4] = {
        { -20, -7.375, 5.25, 17.875 }, { -15.375, -2.75, 9.875, -17.5 }, { -10.75, 1.875, 14.5, -12.875 },
        { -6.125, 6.5, 19.125, -8.25 }, { -1.5, 11.125, -16.25, -3.625 }, { 3.125, 15.75, -11.625, 1 },
        { 7.75, -19.625, -7, 5.625 }, { 12.375, -15, -2.375, 10.25 },
    };
    checkPeriodDim<1>(points);
    checkPeriodDim<2>(points);
    checkPeriodDim<3>(points);
    checkPeriodDim<4>(points);
    // fbm and turbulence loop with the period with an integer lacunarity (2 and 3), not with 2.5
    const NoisePeriod pz{ { 0, 0, 16 } };
    int same25 = 0;
    for (const auto& e : points) {
        const double b[3] = { e[0], e[1], e[2] + 16. };
        for (double lacunarity : { 2., 3. }) {
            double f, fb, t, tb;
            OFX::Noise::fbm<3, 1>(e, &f, 4, lacunarity, 0.5, 0, pz);
            OFX::Noise::fbm<3, 1>(b, &fb, 4, lacunarity, 0.5, 0, pz);
            OFX::Noise::turbulence<3, 1>(e, &t, 4, lacunarity, 0.5, 0, pz);
            OFX::Noise::turbulence<3, 1>(b, &tb, 4, lacunarity, 0.5, 0, pz);
            check(fb == f, "period: fbm with an integer lacunarity loops, bit for bit", fb, f);
            check(tb == t, "period: turbulence with an integer lacunarity loops, bit for bit", tb, t);
        }
        double f, fb;
        OFX::Noise::fbm<3, 1>(e, &f, 4, 2.5, 0.5, 0, pz);
        OFX::Noise::fbm<3, 1>(b, &fb, 4, 2.5, 0.5, 0, pz);
        same25 += (fb == f);
    }
    check(same25 <= 1, "period: fbm with lacunarity 2.5 doesn't loop", same25, 1);
}

// A period along z that is a multiple of the table's size (16 in 3D, 32 in 4D) gives the former
// periodic lattice, z added to the hash of the other coordinates and not hashed again (SupportExt
// 6f3fa1c's NoiseZ::periodic, the reference host's lattice in 3D): its values recorded from that code
// (within 1e-12, and bit for bit at points of the 1/8 grid), and its statistics, z neighbours
// anticorrelated. Any other period along z keeps the hashed lattice.
void
checkPeriodZLattice()
{
    const NoisePeriod p3{ { 0, 0, 16 } }, p4{ { 0, 0, 32 } };
    // the values of 6f3fa1c's checkPeriodicZ: the independent Python implementation of that lattice
    // (seed 0), the components 1 and 2 at the first point, the 64 recorded values (z from -64 to 63, so
    // every wrap), and the 4D values
    const double n3[] = { -0.007579084799999924, 0.2613525390625, -0.028757068800005725, -0.009765625 };
    for (int i = 0; i < 4; ++i) {
        const double n = noise1<3>(kP3[i], 0, p3);
        check(std::fabs(n - n3[i]) < 1e-12, "z period 16: the former periodic 3D golden value", n, n3[i]);
    }
    double v3[3];
    OFX::Noise::noise<3, 3>(kP3[0], v3, 0, p3);
    check(std::fabs(v3[1] - 0.054848409599999974) < 1e-12, "z period 16: the former 3D component 1", v3[1],
          0.054848409599999974);
    check(std::fabs(v3[2] - 0.12772515840000001) < 1e-12, "z period 16: the former 3D component 2", v3[2],
          0.12772515840000001);
    for (const auto& r : kR3) {
        const double n = noise1<3>(r, 0, p3);
        check(std::fabs(n - r[4]) < 1e-12, "z period 16: the former periodic 3D recorded value", n, r[4]);
    }
    const double n4[] = { -0.14034810216959984, -0.15773631571199978 };
    for (int i = 0; i < 2; ++i) {
        const double n = noise1<4>(kP4[i], 0, p4);
        check(std::fabs(n - n4[i]) < 1e-12, "z period 32: the former periodic 4D golden value", n, n4[i]);
    }
    // bit for bit at points of the 1/8 grid: x, y, z, w, 3D noise, 4D noise, 3D fbm (3 octaves,
    // lacunarity 2, gain 0.5)
    const double exact[][7] = {
        { -20, -7.375, 5.25, 17.875, -0.157470703125, -0.37511849403381348, -0.104736328125 },
        { -15.375, -2.75, 9.875, -17.5, -0.075201869010925293, 0.42243170738220215, 0.005486607551574707 },
        { -10.75, 1.875, 14.5, -12.875, -0.11663055419921875, -0.49801251292228699, -0.08733367919921875 },
        { -6.125, 6.5, 19.125, -8.25, 0.44671916961669922, 0.22681689262390137, 0.51922893524169922 },
        { -1.5, 11.125, -16.25, -3.625, 0.1148223876953125, 0.17838302254676819, 0.1011505126953125 },
        { 3.125, 15.75, -11.625, 1, -0.23424726724624634, -0.38724225759506226, -0.22142988443374634 },
        { 7.75, -19.625, -7, 5.625, -0.5303192138671875, 0.42858713865280151, -0.6084442138671875 },
        { 12.375, -15, -2.375, 10.25, -0.19377708435058594, 0.061626970767974854, -0.066091537475585938 },
    };
    for (const auto& e : exact) {
        double f;
        OFX::Noise::fbm<3, 1>(e, &f, 3, 2., 0.5, 0, p3);
        check(noise1<3>(e, 0, p3) == e[4], "z period 16: the former 3D noise, bit for bit", noise1<3>(e, 0, p3), e[4]);
        check(noise1<4>(e, 0, p4) == e[5], "z period 32: the former 4D noise, bit for bit", noise1<4>(e, 0, p4), e[5]);
        check(f == e[6], "z period 16: the former 3D fbm, bit for bit", f, e[6]);
    }
    // a period that is a multiple of the table's size also repeats every 16 cells in 3D
    const double a[3] = { 3.375, -7.625, 0.125 }, b[3] = { a[0], a[1], a[2] + 16. };
    const NoisePeriod p32{ { 0, 0, 32 } };
    check(noise1<3>(b, 0, p32) == noise1<3>(a, 0, p32), "z period 32: the 3D noise repeats every 16 cells",
          noise1<3>(b, 0, p32), noise1<3>(a, 0, p32));
    // a period along z that is not a multiple of the table's size keeps the hashed lattice: in 3D at
    // the period 10, its values recorded from e9592a2 (bit for bit at the points of the 1/8 grid), its
    // period, and where the cell doesn't wrap (z mod 10 below 9), the aperiodic noise at z mod 10; in
    // 4D at the period 16 (not a multiple of 32), only the aperiodic noise at z mod 16
    const NoisePeriod p10{ { 0, 0, 10 } }, p4z16{ { 0, 0, 16 } };
    const double n10[8] = {
        -0.118011474609375, 0.28188759088516235, -0.024261474609375, -0.28460597991943359,
        0.0084991455078125, -0.10027527809143066, 0.22650146484375, 0.32896041870117188,
    };
    for (int i = 0; i < 8; ++i) {
        const double* e = exact[i];
        const double n = noise1<3>(e, 0, p10);
        check(n == n10[i], "z period 10: the hashed 3D noise, bit for bit", n, n10[i]);
        const double up[3] = { e[0], e[1], e[2] + 10. }, down[3] = { e[0], e[1], e[2] - 10. };
        check(noise1<3>(up, 0, p10) == n && noise1<3>(down, 0, p10) == n, "z period 10: exact",
              noise1<3>(up, 0, p10), n);
        for (int dIn = 3; dIn <= 4; ++dIn) {
            const double P = (dIn == 3) ? 10. : 16.;
            const double zm = e[2] - P * std::floor(e[2] / P);
            if (zm < P - 1.) {
                const double m[4] = { e[0], e[1], zm, e[3] };
                const double np = (dIn == 3) ? noise1<3>(e, 0, p10) : noise1<4>(e, 0, p4z16);
                const double na = (dIn == 3) ? noise1<3>(m) : noise1<4>(m);
                check(np == na, dIn == 3 ? "z period 10: the aperiodic 3D noise at z mod 10" :
                      "4D z period 16: the aperiodic 4D noise at z mod 16", np, na);
            }
        }
    }
    // the statistics at 20000 random points, measured: with the period 16, the std is 0.229 and the
    // correlation of noise(p) and noise(p + (0, 0, 1)) -0.28; aperiodic, 0.258 and -0.025
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> coord(-100., 100.);
    const NoisePeriod periods[2] = { p3, NoisePeriod() };
    double sum[2] = {}, sum2[2] = {}, sumZ[2] = {};
    const int count = 20000;
    for (int i = 0; i < count; ++i) {
        const double p[3] = { coord(rng), coord(rng), coord(rng) }, q[3] = { p[0], p[1], p[2] + 1. };
        for (int j = 0; j < 2; ++j) {
            const double n = noise1<3>(p, 0, periods[j]), nq = noise1<3>(q, 0, periods[j]);
            sum[j] += n;
            sum2[j] += n * n;
            sumZ[j] += n * nq;
        }
    }
    double sd[2], corr[2];
    for (int j = 0; j < 2; ++j) {
        const double mean = sum[j] / count, var = sum2[j] / count - mean * mean;
        sd[j] = std::sqrt(var);
        corr[j] = (sumZ[j] / count - mean * mean) / var;
    }
    check(corr[0] < -0.2, "z period 16: z neighbours are anticorrelated", corr[0], -0.28);
    check(std::fabs(corr[1]) < 0.1, "aperiodic: z neighbours are nearly uncorrelated", corr[1], -0.025);
    check(std::fabs(sd[0] - 0.229) < 0.01, "z period 16: the std of the former periodic lattice", sd[0], 0.229);
    check(std::fabs(sd[1] - 0.258) < 0.01, "aperiodic: the std of the hashed lattice", sd[1], 0.258);
}

// The 1D and 2D gradient distributions, at 80000 lattice points: within 0.01 of 3/8, 3/8 and 1/4 (1D),
// and of 1/8 each (2D): about 6 and 8 standard deviations
void
checkGradients()
{
    const int count = 80000;
    int n1[3] = { 0, 0, 0 }; // +2, -2, 0
    int n2[3][3] = {};       // [x + 1][y + 1]
    int other = 0;
    for (int i = 0; i < count; ++i) {
        // the hashes of the lattice points x = i - count / 2 in 1D and (x, y = 3 i - count) in 2D (seed
        // 0): those of the corners of a cell whose two coordinates along each axis are the same
        const uint32_t x = static_cast<uint32_t>(i - count / 2), y = static_cast<uint32_t>(3 * i - count);
        const uint32_t lattice1[1][2] = { { x, x } }, lattice2[2][2] = { { x, x }, { y, y } };
        uint32_t h1[2], h2[4];
        OFX::Noise::detail::cornerHashes<1>(lattice1, 0, false, h1);
        OFX::Noise::detail::cornerHashes<2>(lattice2, 0, false, h2);
        const double g1 = *OFX::Noise::detail::gradient<1>(h1[0]);
        if (g1 == 2.) {
            ++n1[0];
        } else if (g1 == -2.) {
            ++n1[1];
        } else if (g1 == 0.) {
            ++n1[2];
        } else {
            ++other;
        }
        const double* g2 = OFX::Noise::detail::gradient<2>(h2[0]);
        const bool unit = (g2[0] == 0. || std::fabs(g2[0]) == 1.) && (g2[1] == 0. || std::fabs(g2[1]) == 1.) &&
                          !(g2[0] == 0. && g2[1] == 0.);
        if (unit) {
            ++n2[static_cast<int>(g2[0]) + 1][static_cast<int>(g2[1]) + 1];
        } else {
            ++other;
        }
    }
    check(other == 0, "1D gradients are +-2 or 0, 2D gradients (+-1 or 0, +-1 or 0)", other, 0);
    const double f1[3] = { 3. / 8., 3. / 8., 1. / 4. };
    for (int k = 0; k < 3; ++k) {
        const double f = static_cast<double>(n1[k]) / count;
        check(std::fabs(f - f1[k]) < 0.01, "1D gradient frequency", f, f1[k]);
    }
    for (int x = 0; x < 3; ++x) {
        for (int y = 0; y < 3; ++y) {
            if (x != 1 || y != 1) {
                const double f = static_cast<double>(n2[x][y]) / count;
                check(std::fabs(f - 1. / 8.) < 0.01, "2D gradient frequency", f, 1. / 8.);
            }
        }
    }
    // the 1D bound, reached at a cell centre whose corner gradients are 2 and -2 (or -2 and 2)
    double reached = 0.;
    for (int i = 0; i < 1000; ++i) {
        const double x = i - 499.5;
        reached = std::fmax( reached, std::fabs( noise1<1>(&x) ) );
    }
    check(reached == 1., "the 1D noise reaches 1", reached, 1.);
}

// |noise| <= 1 in 1D and 2D (exact bounds, reached), about 1.045 in 3D and 1.545 in 4D (the bounds
// for any gradients of the tables' shape), with a margin
const double kBound[4] = { 1. + 1e-12, 1. + 1e-12, 1.05, 1.55 };

template <int dIn>
void
checkRangeAndContinuity(std::mt19937& rng)
{
    std::uniform_real_distribution<double> coord(-1000., 1000.);
    std::uniform_int_distribution<int> lattice(-1000, 1000);
    double p[dIn];
    for (int i = 0; i < 20000; ++i) {
        for (int k = 0; k < dIn; ++k) {
            p[k] = coord(rng);
        }
        const double n = noise1<dIn>(p);
        check(std::fabs(n) <= kBound[dIn - 1], "noise within its bound", n, kBound[dIn - 1]);
        // across a cell face: axis k at an integer, 1e-9 on each side
        const int k = i % dIn;
        p[k] = lattice(rng);
        double before[dIn], after[dIn];
        for (int j = 0; j < dIn; ++j) {
            before[j] = after[j] = p[j];
        }
        before[k] -= 1e-9;
        after[k] += 1e-9;
        const double a = noise1<dIn>(before), b = noise1<dIn>(after);
        check(std::fabs(a - b) < 1e-7, "noise continuous across a cell face", a, b);
        // at a lattice point
        for (int j = 0; j < dIn; ++j) {
            p[j] = lattice(rng);
        }
        check(noise1<dIn>(p) == 0., "noise 0 at a lattice point", noise1<dIn>(p), 0.);
    }
    for (int k = 0; k < dIn; ++k) {
        p[k] = 0.5;
    }
    p[0] = 2e15;
    check(noise1<dIn>(p) == 0., "noise 0 beyond kMaxCoord", noise1<dIn>(p), 0.);
    p[0] = std::numeric_limits<double>::quiet_NaN();
    check(noise1<dIn>(p) == 0., "noise 0 at NaN", noise1<dIn>(p), 0.);
}

void
checkFractal()
{
    const double p[3] = { 3.7, -1.2, 0.4 };
    double n, f, t;
    OFX::Noise::noise<3, 1>(p, &n);
    OFX::Noise::fbm<3, 1>(p, &f, 1, 2., 0.5);
    OFX::Noise::turbulence<3, 1>(p, &t, 1, 2., 0.5);
    check(f == n, "fbm with 1 octave is the noise", f, n);
    check(t == std::fabs(n), "turbulence with 1 octave is |noise|", t, std::fabs(n));
    OFX::Noise::fbm<3, 1>(p, &f, 0, 2., 0.5);
    check(f == 0., "fbm with 0 octaves is 0", f, 0.);
    const double p2[3] = { p[0] * 3., p[1] * 3., p[2] * 3. };
    double n2;
    OFX::Noise::noise<3, 1>(p2, &n2);
    // octave 1 at p * 3: a fused multiply-add may round p * 3 - floor differently
    const double tol = 1e-12;
    OFX::Noise::fbm<3, 1>(p, &f, 2, 3., 0.25);
    check(std::fabs( f - (n + 0.25 * n2) ) < tol, "fbm with 2 octaves", f, n + 0.25 * n2);
    OFX::Noise::turbulence<3, 1>(p, &t, 2, 3., 0.25);
    check(std::fabs( t - ( std::fabs(n) + 0.25 * std::fabs(n2) ) ) < tol, "turbulence with 2 octaves", t,
          std::fabs(n) + 0.25 * std::fabs(n2));
    // where the noise is negative
    const double q[3] = { 12.25, -3.5, 0.75 };
    double nq, tq;
    OFX::Noise::noise<3, 1>(q, &nq);
    OFX::Noise::turbulence<3, 1>(q, &tq, 1, 2., 0.5);
    check(nq < 0., "the noise is negative at (12.25, -3.5, 0.75)", nq, 0.);
    check(tq == -nq, "turbulence with 1 octave is -noise where the noise is negative", tq, -nq);
    // turbulence >= 0, the sum of the weighted |noise|, at random points
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> coord(-100., 100.);
    for (int i = 0; i < 1000; ++i) {
        const double r[3] = { coord(rng), coord(rng), coord(rng) };
        double tr;
        OFX::Noise::turbulence<3, 1>(r, &tr, 3, 2., 0.5);
        double sum = 0.;
        for (int o = 0; o < 3; ++o) {
            const double frequency = (o == 0) ? 1. : (o == 1) ? 2. : 4.;
            const double ro[3] = { r[0] * frequency, r[1] * frequency, r[2] * frequency };
            sum += std::fabs( noise1<3>(ro) ) / frequency; // the weight 0.5^o
        }
        check(tr >= 0., "turbulence >= 0", tr, 0.);
        check(std::fabs(tr - sum) < tol, "turbulence is the sum of the weighted |noise|", tr, sum);
    }
    // the output components
    double v[3];
    OFX::Noise::noise<3, 3>(p, v);
    check(v[0] == n, "component 0 is the 1-component noise", v[0], n);
    check(v[1] != v[0] && v[2] != v[0] && v[2] != v[1], "the components are other noises", v[1], v[2]);
    OFX::Noise::fbm<3, 3>(p, v, 2, 3., 0.25);
    check(v[0] == f, "fbm component 0 is the 1-component fbm", v[0], f); // f: fbm<3, 1> at p, 2 octaves
    // a seed changes the noise
    check(noise1<3>(p, 1) != n, "a seed gives another noise", noise1<3>(p, 1), n);
}

// A huge gain: the amplitude of octave i, gain^i, is infinite from octave 2 on, and fbm and turbulence
// are never NaN (inf * 0 and inf - inf were): an octave of 0 adds nothing, and infinite octaves of
// opposite signs give 0. A NaN gain gives 0 where an octave after the first is not 0.
void
checkFractalOverflow()
{
    const double huge = 1e300; // octave 2: 1e600, infinite
    const double origin[3] = { 0., 0., 0. }; // every octave is at a lattice point: 0
    double f, t;
    OFX::Noise::fbm<3, 1>(origin, &f, 3, 2., huge);
    OFX::Noise::turbulence<3, 1>(origin, &t, 3, 2., huge);
    check(f == 0. && t == 0., "huge gain: 0 at a lattice point", f, t);
    // octaves 1 and 2 at lattice points (1, 1, 1) and (2, 2, 2): octave 0 alone
    const double half[3] = { 0.5, 0.5, 0.5 };
    OFX::Noise::fbm<3, 1>(half, &f, 3, 2., huge);
    check(f == noise1<3>(half) && f != 0., "huge gain: infinite octaves of 0 add nothing", f, noise1<3>(half));
    // octaves 2 and 3 (at 4 p and 8 p) infinite: +-inf with the same sign, 0 with opposite signs
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> coord(-10., 10.);
    int opposite = 0, nans = 0;
    for (int i = 0; i < 1000; ++i) {
        const double r[3] = { coord(rng), coord(rng), coord(rng) };
        const double r4[3] = { 4. * r[0], 4. * r[1], 4. * r[2] }, r8[3] = { 8. * r[0], 8. * r[1], 8. * r[2] };
        const double n2 = noise1<3>(r4), n3 = noise1<3>(r8);
        OFX::Noise::fbm<3, 1>(r, &f, 4, 2., huge);
        const double expected = (n2 * n3 < 0.) ? 0. : (n2 + n3 > 0.) ? HUGE_VAL : -HUGE_VAL;
        opposite += (n2 * n3 < 0.);
        check(f == expected, "huge gain: fbm is +-inf, or 0 for infinite octaves of opposite signs", f, expected);
        for (const double g : { huge, -huge }) { // with -huge, the signs of the infinite octaves alternate
            OFX::Noise::fbm<3, 1>(r, &f, 4, 2., g);
            OFX::Noise::turbulence<3, 1>(r, &t, 4, 2., g);
            nans += std::isnan(f) + std::isnan(t);
        }
    }
    check(opposite > 100, "huge gain: infinite octaves of opposite signs happen", opposite, 100);
    // a NaN gain: the octaves from 1 on are NaN, and the sum is 0 (off the lattice)
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double q[3] = { 0.3, 0.7, 0.1 };
    OFX::Noise::fbm<3, 1>(q, &f, 3, 2., nan);
    OFX::Noise::turbulence<3, 1>(q, &t, 3, 2., nan);
    check(f == 0. && t == 0., "NaN gain: fbm and turbulence are 0", f, t);
    check(nans == 0, "huge gain: fbm and turbulence are never NaN", nans, 0);
}

void
checkPeriods()
{
    const double a[4] = { 3.375, -7.625, 0.125, 1.5 };
    const double shift = 4294967296.; // 2^32
    double b[4];
    for (int i = 0; i < 4; ++i) {
        b[i] = a[i];
    }
    // no period 16 or 32 along z: at most one of 8 distinct points of the 1/8 grid may match by chance
    // (the odd multipliers 2k + 1 are bijections mod 8, so the offsets differ)
    for (const double dz : { 16., 32. }) {
        int same3 = 0, same4 = 0;
        for (int i = 0; i < 8; ++i) {
            double c[4], d[4];
            for (int k = 0; k < 4; ++k) {
                c[k] = d[k] = a[k] + 0.125 * (i * (2 * k + 1) % 8);
            }
            d[2] = c[2] + dz;
            same3 += noise1<3>(d) == noise1<3>(c);
            same4 += noise1<4>(d) == noise1<4>(c);
        }
        check(same3 <= 1, dz == 16. ? "3D: no period 16 along z" : "3D: no period 32 along z", same3, 1);
        check(same4 <= 1, dz == 16. ? "4D: no period 16 along z" : "4D: no period 32 along z", same4, 1);
    }
    for (int k = 0; k < 4; ++k) {
        for (int i = 0; i < 4; ++i) {
            b[i] = a[i];
        }
        b[k] = a[k] + shift;
        if (k < 3) {
            check(noise1<3>(b) == noise1<3>(a), "3D: period 2^32 along x, y and z", noise1<3>(b), noise1<3>(a));
        }
        if (k < 2) {
            check(noise1<2>(b) == noise1<2>(a), "2D: period 2^32 along x and y", noise1<2>(b), noise1<2>(a));
        }
        check(noise1<4>(b) == noise1<4>(a), "4D: period 2^32 along x, y, z and w", noise1<4>(b), noise1<4>(a));
    }
    b[0] = a[0] + shift;
    check(noise1<1>(b) == noise1<1>(a), "1D: period 2^32", noise1<1>(b), noise1<1>(a));
}

void
checkNyquist()
{
    using OFX::Noise::nyquistOctaves;
    // octave i > 0 while lacunarity^(i-1) * cellsPerPixel < 0.5
    check(nyquistOctaves(10, 2., 1. / 350.) == 9, "nyquistOctaves size 350", nyquistOctaves(10, 2., 1. / 350.), 9);
    check(nyquistOctaves(10, 2., 1. / 5.) == 3, "nyquistOctaves size 5", nyquistOctaves(10, 2., 1. / 5.), 3);
    check(nyquistOctaves(10, 2., 0.25) == 2, "nyquistOctaves at the limit", nyquistOctaves(10, 2., 0.25), 2);
    check(nyquistOctaves(10, 2., 0.5) == 1, "nyquistOctaves 0.5 cells per pixel", nyquistOctaves(10, 2., 0.5), 1);
    check(nyquistOctaves(0, 2., 0.01) == 1, "nyquistOctaves of 0 octaves", nyquistOctaves(0, 2., 0.01), 1);
    check(nyquistOctaves(4, -2., 0.01) == 4, "nyquistOctaves with a negative lacunarity",
          nyquistOctaves(4, -2., 0.01), 4);
}
} // namespace

int
main()
{
    std::mt19937 rng(1);
    checkHash();
    checkGolden();
    checkPeriods1D4D();
    checkPeriodZLattice();
    checkGradients();
    checkRangeAndContinuity<1>(rng);
    checkRangeAndContinuity<2>(rng);
    checkRangeAndContinuity<3>(rng);
    checkRangeAndContinuity<4>(rng);
    checkFractal();
    checkFractalOverflow();
    checkPeriods();
    checkNyquist();
    std::printf("functional_noise: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
