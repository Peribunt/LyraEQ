# EqualizerAPO 1.4.2 dependency bundle

This directory is a self-contained x64 dependency bundle for the preserved EqualizerAPO 1.4.2 source tree. The original x64 project entries now resolve these files relative to each project directory instead of relying on `C:\Program Files`. Win32 and ARM64 entries were left unchanged.

## FFTW 3.3.10

- Source of binaries and headers: MSYS2 `mingw-w64-x86_64-fftw` 3.3.10-5 package.
- Archive: `https://repo.msys2.org/mingw/mingw64/mingw-w64-x86_64-fftw-3.3.10-5-any.pkg.tar.zst`
- Archive SHA-256: `8fd1603b95b03c0c2e849681a4083b4404a847bde4413af60171371eff6cb4ec`
- Header: `fftw/include/fftw3.h` (`mingw64/include/fftw3.h` in the package).
- Runtime: `fftw/bin/fftw3f.dll`, from `mingw64/bin/libfftw3f-3.dll`.
- Thread runtime: `fftw/bin/fftw3f_threads.dll`, from `mingw64/bin/libfftw3f_threads-3.dll`.
- Import library: `fftw/lib/fftw3f.lib`.

FFTW publishes source for 3.3.10 but its own prebuilt Windows archive is older. The archived MSYS2 package supplies the requested 3.3.10 x64 binaries. MSVC 14.44 `dumpbin.exe /exports` and `lib.exe /def:... /machine:x64` were used to create x64 import descriptors. The base descriptor names `fftw3f.dll`. EqualizerAPO also references `fftwf_make_planner_thread_safe`; MSYS2 exports that API from the threads DLL, so its 30 import descriptors were merged with the base descriptors into `fftw3f.lib`. Both runtime DLLs must remain together.

The threads DLL's single import-directory string was changed from `libfftw3f-3.dll` to the shorter, zero-padded `fftw3f.dll`, and `dumpbin /dependents` verified the resulting dependency. This avoids loading two independent copies of the FFTW planner. Its only non-system dependency is therefore the adjacent `fftw3f.dll`.

The original package, selected extracted files, export listings, module definitions, and component import libraries are retained under `_downloads` and `_sources` for provenance and reproducibility.

## libsndfile 1.2.2

- Official release: `https://github.com/libsndfile/libsndfile/releases/tag/1.2.2`
- Archive: `https://github.com/libsndfile/libsndfile/releases/download/1.2.2/libsndfile-1.2.2-win64.zip`
- Archive SHA-256: `2173935c0c1ed13cf627951d34483f9d405ead2eb473190461c42ba220643a3f`
- Headers: `libsndfile/include`.
- Import library: `libsndfile/lib/sndfile.lib`.
- Runtime: `libsndfile/bin/sndfile.dll`.

These are the unmodified files from the official `libsndfile-1.2.2-win64.zip` release asset. `dumpbin /dependents` showed only `KERNEL32.dll`; no third-party codec DLLs are needed.

## muParserX 3.0.1

- Upstream repository: `https://github.com/beltoforion/muparserx`.
- Recovered source commit: `8f0e218239152420940cb1b4aee6692f531f3f2f` (2014-05-27).
- Reproducible archive: `https://github.com/beltoforion/muparserx/archive/8f0e218239152420940cb1b4aee6692f531f3f2f.zip`.
- Source and headers: `muparserx_v3_0_1/parser`.
- Static release library: `muparserx_v3_0_1/lib64/muparserx.lib`.
- Build helper: `muparserx_v3_0_1/build_msvc_x64.cmd`.

The current upstream tag listing no longer advertises v3.0.1. The commit above was recovered from the official Git history and its `mpDefines.h` identifies itself as `3.0.1 (20140526; development snapshot)`. The following version-changing commit, `68c12e06f16aed9568392e3d4c02f8089bd29b7b`, identifies itself as 3.0.2 and removes semicolon handling; it was not used.

The static library was built with MSVC 14.44.35207 as x64 Release using `/MD /O2 /std:c++17 /DUNICODE /D_UNICODE`, matching the EqualizerAPO runtime, language level, and wide-string parser ABI. The helper also uses `/fp:fast`, consistent with the historical project and consuming project. It compiles `parser/*.cpp` and archives the objects with MSVC `lib.exe`.

One compatibility-only upstream fix was applied to `parser/suSortPred.h`: removal of the empty `std::binary_function` base, matching upstream commit `b94a181` ("Removed the use of std::binary_function...") so the preserved parser compiles as C++17 with current MSVC. No parser behavior or semicolon handling was changed. Compiler warnings in the preserved source were left as-is.

## TCLAP 1.2.4

- Official archive: `https://sourceforge.net/projects/tclap/files/tclap-1.2.4.tar.gz/download`
- Archive SHA-256: `634c5b59dbb1ccbc9d6a5f6de494a257e29a3f59dcb6fc30445ff39b45188574`
- Headers: `tclap-1.2.4/include`.

TCLAP is header-only. No compilation or source changes were needed.
