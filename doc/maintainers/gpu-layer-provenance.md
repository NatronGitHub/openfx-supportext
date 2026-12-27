# GPU layer: provenance record

For maintainers only. Implementers of the GPU layer don't open this file, nor
the files it lists: they work from [doc/gpu-layer.md](../gpu-layer.md), whose
requirements use no code, comment or identifier of these files.

This is the record of what was read when the general mechanisms of
doc/gpu-layer.md (Sections 2 to 6 and 12) were designed, kept so that the
provenance of that design can be checked. Source: Blender Foundation, Blender, `intern/cycles`, commit d812e0543394c5b4ad2141769d70d7bdfa3e1eb0 (2026-12-22), https://projects.blender.org/blender/blender/src/commit/d812e0543394c5b4ad2141769d70d7bdfa3e1eb0/intern/cycles, Apache-2.0.

| Mechanism | Files read, at that commit |
|---|---|
| Per-device compatibility headers over one dialect | `intern/cycles/kernel/device/cpu/compat.h`, `cuda/compat.h`, `hip/compat.h`, `metal/compat.h`, `oneapi/compat.h`, `optix/compat.h`; `intern/cycles/kernel/device/cuda/config.h` |
| Kernels written once in the dialect, with the work-item index and bounds check | `intern/cycles/kernel/device/gpu/kernel.h` |
| Per-device parameter and global access | `intern/cycles/kernel/device/cuda/globals.h`, `metal/globals.h`, `metal/context_begin.h`, `metal/context_end.h` |
| Thin device, queue and memory layer | `intern/cycles/device/device.h`, `device/queue.h`, `device/memory.h` |
| CUDA: precompiled binaries and PTX, a cache keyed by source and flags, launches on a stream | `intern/cycles/device/cuda/device_impl.cpp`, `device/cuda/queue.cpp`, `device/cuda/kernel.cpp`, `intern/cycles/kernel/device/cuda/CMakeLists.txt` |
| Metal: run-time compile of inlined sources, compile options, binary archives keyed by device, OS and source | `intern/cycles/device/metal/device_impl.mm`, `device/metal/kernel.mm` |
| Inlining includes with line directives | `intern/cycles/util/path.cpp` |
| The C++ build of the kernels, per CPU architecture | `intern/cycles/kernel/device/cpu/kernel.cpp`, `kernel_avx2.cpp`, `kernel_arch_impl.h` |
| Fast-math settings (not copied) | `intern/cycles/CMakeLists.txt` (math flags), `intern/cycles/kernel/device/hip/CMakeLists.txt`, `oneapi/CMakeLists.txt` |
