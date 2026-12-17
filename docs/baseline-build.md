# EqualizerAPO 1.4.2 x64 baseline build

## Source and toolchain

- Source: `src/EqualizerAPO`, detached at upstream tag 1.4.2, commit `ca41d38cd09fe3cd9f29e40df51bbe408df65822`.
- Compiler/toolset: Visual Studio 2022 Professional, MSVC 14.44.35207, MSBuild at `C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe`.
- Target/configuration: Release, x64.
- Dependency provenance, versions, archive hashes, and the muParserX compatibility detail are recorded in `deps/README.md`.
- No DSP filter source was changed. The only EqualizerAPO source-code addition is the Benchmark `--config` and `--float-output` support. The three project files use workspace-relative dependency paths only for x64; Win32 and ARM64 entries remain unchanged.
- No file under `C:\Program Files\EqualizerAPO` was modified.

## Dependency build

TCLAP is header-only. FFTW and libsndfile use the x64 binaries documented in `deps/README.md`. The FFTW MSVC import library was generated from the exported symbol tables with `lib.exe`; its base and threading descriptors were combined so the existing project reference resolves `fftwf_make_planner_thread_safe` as well as the base API.

muParserX 3.0.1 was rebuilt from the preserved source using its reproducible helper:

```bat
cmd.exe /c C:\Users\ReaP\EqualizerAPO-Enhanced\deps\muparserx_v3_0_1\build_msvc_x64.cmd
```

The helper calls `vcvars64.bat`, compiles with `/MD /O2 /std:c++17` and Unicode definitions, and archives the objects into `deps/muparserx_v3_0_1/lib64/muparserx.lib`. The resulting static library was successfully linked into the baseline. The dependency build log is `build/baseline/muparserx-build.log`.

## Baseline build command

The complete build was run successfully with:

```bat
cmd.exe /c C:\Users\ReaP\EqualizerAPO-Enhanced\tools\build_x64.cmd
```

The helper builds the projects sequentially, in dependency order, into their normal `src/EqualizerAPO/x64/Release` output directory. Its effective MSBuild commands are:

```bat
MSBuild.exe src\EqualizerAPO\Common.vcxproj /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<absolute-src-EqualizerAPO>\ /nologo /verbosity:minimal
MSBuild.exe src\EqualizerAPO\Benchmark\Benchmark.vcxproj /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<absolute-src-EqualizerAPO>\ /nologo /verbosity:minimal
MSBuild.exe src\EqualizerAPO\EqualizerAPO\EqualizerAPO.vcxproj /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<absolute-src-EqualizerAPO>\ /nologo /verbosity:minimal
```

`SolutionDir` is required when invoking the individual projects because their original parent-directory include entries assume solution build context. The successful final build log is `build/baseline/build.log`.

## Baseline artifacts

`build/baseline` contains:

- `Benchmark.exe`
- `EqualizerAPO.dll`
- `Common.lib`
- `fftw3f.dll` and `fftw3f_threads.dll`
- `sndfile.dll`
- build logs and smoke-test logs/output WAVs

The VC++ runtime is dynamically linked through the normal system `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`, and UCRT imports already provided by the host; no extra VC runtime copy was needed. `dumpbin /headers` reported `8664 machine (x64)` for both `Benchmark.exe` and `EqualizerAPO.dll`. `dumpbin /dependents` confirmed the two FFTW DLLs and `sndfile.dll` imports, all of which are adjacent to the executable.

Artifact SHA-256 values at capture time:

| File | SHA-256 |
| --- | --- |
| Benchmark.exe | `8f6623869872292ecbaa5b96ac891460538fe0284bdb8c14104b3113fb3b0a4a` |
| EqualizerAPO.dll | `c2be77ebad3136b0c93585c37cc87244750bb97831fbf4bf6ce8862990e882ba` |
| Common.lib | `eabb6d27e013b2d4c56de75d19ca55a5150e2081eb88104052ea563da7064ac7` |
| fftw3f.dll | `90f5067dfb0642d1d1386cb9e8f4d1eead4e5fb586307c160e7f64dc6169d901` |
| fftw3f_threads.dll | `010e2d06fc07e86525f5c9b89a0a4e0d11a481d224f9d8514168662f7db8d762` |
| sndfile.dll | `4e3bd2de8e1485110eaebef8e1239471f73d608773831c323bf528e05645655e` |

## Smoke results

All requested smoke commands exited successfully. Exact commands and complete console output are preserved in `docs/baseline-smoke.txt`; raw command logs are also in `build/baseline`.

- Installed default registry configuration, 5 seconds at 48 kHz stereo, batch size 480: **exit 0**; 480000 samples processed; reported **0.19% one-core real-time-equivalent CPU** in this run; maximum output `-3.447099 dB`. The default output was inspected as PCM format tag 1, 16-bit, 48 kHz stereo.
- Isolated `test/null-config.txt` with `--float-output`: **exit 0**; the isolated 0 dB preamp plus 0 dB PK filter processed successfully and reported 0 dB maximum output. The output RIFF header was inspected as IEEE float format tag 3, **32-bit**, 48 kHz stereo.
- The same isolated configuration without `--float-output`: **exit 0**; its output remained PCM format tag 1, **16-bit**, confirming that the default was not changed.

No installed configuration was edited. The sandbox configuration is confined to `test/null-config.txt`.
