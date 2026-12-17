# pocketfft patches

`cmake/pocketfft.cmake` applies the `*.patch` files of this directory to
`pocketfft_hdronly.h`, in the order of their names, after it checks the
SHA-256 of the pinned commit's header and before the header goes into the
build tree. There is no patch today.

## Adding a patch

1. Fetch the header at the pinned commit (the `SUPPORTEXT_POCKETFFT_COMMIT`
   line of `cmake/pocketfft.cmake`):
   `cmake -DPOCKETFFT_DIR=/tmp/pocketfft -P cmake/pocketfft.cmake`.
2. In an empty directory, copy `/tmp/pocketfft/include/pocketfft_hdronly.h`
   to `a/` and to `b/`, edit `b/pocketfft_hdronly.h`, and write the patch
   with `diff -u a/pocketfft_hdronly.h b/pocketfft_hdronly.h` (`git apply`
   strips the `a/` and `b/`, in the header's directory).
3. Name it `NNNN-what-it-does.patch` (`NNNN` gives the order), and say in it
   why it is needed, and whether it was sent upstream.
4. Reconfigure: the fetch runs again, as the patches changed, and stops with
   the `git apply` error if a patch doesn't apply, or if the patched header
   has a `thread_local` (macOS never unloads a binary that has one).

The build needs `git` only when there is a patch.

## Upgrading pocketfft

Change both lines of `cmake/pocketfft.cmake`: `SUPPORTEXT_POCKETFFT_COMMIT`,
the new commit of https://github.com/mreineck/pocketfft (branch `cpp`), and
`SUPPORTEXT_POCKETFFT_SHA256`, the SHA-256 of its `pocketfft_hdronly.h`
(`curl -fsSL https://raw.githubusercontent.com/mreineck/pocketfft/<commit>/pocketfft_hdronly.h | shasum -a 256`).
Check that every patch still applies and that the header has no
`thread_local` (the fetch stops otherwise), then build and run the consumers'
tests (here, `GRAINFIT`'s `functional_grain_fit`), and tell the openfx*
repositories that use `supportext_pocketfft()`, which get the new version with
their next SupportExt bump.
