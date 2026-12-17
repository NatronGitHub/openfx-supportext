// A pocketfft transform, for the targets of tests/cmake/pocketfft (configured, not built).
#include <complex>
#include <vector>

#include "pocketfft_hdronly.h"

std::vector<std::complex<double>>
sxPocketfftForward(const std::vector<double>& x)
{
    std::vector<std::complex<double>> y(x.size() / 2 + 1);
    pocketfft::r2c({ x.size() }, { sizeof(double) }, { sizeof(std::complex<double>) }, 0, pocketfft::FORWARD, x.data(),
                   y.data(), 1.);

    return y;
}
