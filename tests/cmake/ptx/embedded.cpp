// ptx_embedded <file.ptx>, run by check.cmake: the source that supportext_gpu_kernels() generated embeds that PTX, byte
// for byte once decompressed, and no HIP binary. Includes no OFX header.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "ofxsGPUKernelSource.h"

OFXS_GPU_DECLARE_KERNELS(kernels)

int
main(int argc,
     char** argv)
{
    const OFX::GPUKernelBinaries* const b = OFX::GPUKernels::kernels.binaries;
    std::string ptx;
    if ( (argc != 2) || !b || b->hip.words || b->sycl || !OFX::GPUDetail::decompress(b->cuda, &ptx) ) {
        std::printf("FAIL: no PTX embedded, or another binary\n");

        return 1;
    }
    std::ifstream f(argv[1], std::ios::binary);
    const std::string file{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
    if ( file.empty() || (ptx != file) ) {
        std::printf( "FAIL: the %zu bytes embedded are not the %zu of %s\n", ptx.size(), file.size(), argv[1] );

        return 1;
    }
    std::printf("%zu bytes of PTX embedded in %zu\n", ptx.size(), b->cuda.compressedSize);

    return 0;
}
