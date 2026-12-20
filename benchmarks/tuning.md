# Run the paired GPU experiments

[Open the release notebook in Colab](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) · [Notebook source](Forge.ipynb)

Use a fresh Linux x86-64 GPU notebook with Python 3.9+, CMake 3.20+, a C++17 compiler and EGL. The runner checks the actual driver, graphics adapter and OpenGL context. It does not book an accelerator, mount storage or open a network service. The default action lists the plan.

```sh
python -B benchmarks/colab.py
```

Inside a GPU runtime, run the following command from the project root. GPU time may be billed by your provider. One accelerator is enough. Jobs run sequentially.

```sh
python -B benchmarks/colab.py --run --stage-egl --fetch-fixture --work tmp-colab
```

`--stage-egl` allows the runner to fetch a pinned [NVIDIA package](https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/libnvidia-gl-580_580.82.07-0ubuntu1_amd64.deb) if NVIDIA EGL is missing and the driver reports **580.82.07**. The runner verifies SHA-256, extracts the user libraries under the new work directory and sets the search path for its own children. It does not install a system driver. Other versions need a working matching EGL provider. A usable CUDA device alone does not establish a hardware OpenGL context. Software rendering aborts the timing run.

`--fetch-fixture` downloads the six-pose [Meridian input](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/meridian.forge) and checks its SHA-256. To use an existing local copy, pass `--fixture meridian.forge`. Omit both options to generate the same scene on this host using NumPy. Its exact bytes can vary across toolchains. Use one file for all runs. The motion case always uses the built-in procedural scene.

The runner compiles in Release mode with `FORGE_GPU_TESTS=ON`, runs CTest, launches each sweep and rechecks the resulting JSON. The new directory contains `results/*.json`, `forge-results.zip` and a build tree. Download the ZIP before releasing a temporary runtime. The package holds timing records, counters, hashes and a standalone `Forge-Lab.html` for your own GPU. Open it offline or regenerate it with `python -B benchmarks/lab.py --input tmp-colab/results --output my-lab.html`. See the [measured trials](../docs/tuning.md) for the published T4 results. Raw frames live only during the comparison. No personal files or upload tokens are needed.

## Choose a sweep

| Name | Under test | Settings |
| --- | --- | --- |
| `motion` | Pose transfers, submission, motion BVH and fixed parts | 320 × 180, 25 samples, five phases, 48-row strips, built-in lens and guided filter |
| `paired` | Cross refitting with phase submission, batching, ring slots and full-height dispatch | Same shot as `motion` |
| `orbit`, `horizon` | Camera-study cuts starting at frames 250 and 480, respectively | 512 × 288, 60 samples, five phases, 72-row strips or full frame, OIDN CUDA |
| `submit` | Ring, flushes, batch sizes 1, 4, auto and 16 | 512 × 288, 12 samples, five strips |
| `shader` | Slabs, barycentric early exit, shadow order and specialized traversal | 512 × 288, 12 samples, full height |
| `seed`, `sequence` | Hoist per-pixel rotations outside the inner loop with standard or alternate sampling | 384 × 216, 16 samples, groups of four |
| `heavy` | Slab policy, upload and batches with higher sample count | 512 × 288, 64 samples |
| `high` | Slab policy at the top of the original sweep | 512 × 288, 256 samples |

The `motion`, `submit` and `shader` cases run by default. The two optional camera-study cases need `--oidn-lib` pointing to a trusted OIDN 2 library with CUDA. They recreate the per-phase mesh and optics of the [camera study](../docs/gallery.md#camera-study) at reduced resolution. Their timing excludes generating the input file. `full` and `refit-full` use one full-height strip. For the other modes the strip height remains fixed within each sweep. All pinhole cases use one phase, the same lighting fixture and no denoiser. For a shorter test, select `--sweeps motion --rounds 2 --frames 2`. For more cases, pass `--sweeps motion submit shader seed sequence heavy high`. Each experiment has one warm start per mode. Measured runs rotate order in forward/reverse pairs and include the first frame in the JSON. The console reports medians of the **remaining frames** and a separate median process time. Read [the timing definitions](../docs/telemetry.md) before comparing. None of these timings is directly interchangeable with the [saved-frame comparison](../docs/comparison.md).

`old-mask` reproduces the conservative flat-axis treatment from revision 2277221. It is an intentionally failing control for the far parallel box rejection in `tests/rays.glsl`. Its timings help test the hypothesis about low sample counts. A good time never makes this control a production choice. `branch` retains both safety margins. `early` is an experimental rejection outside the barycentric tolerance. A short set of passing edge rays cannot establish correctness for all scales. `static` tests the fixed scene first for opaque shadows and leaves tinted shadow order alone. `split` expands the four call patterns explicitly. `rotation` preserves the RNG state for subsequent bounces. Shader trials are generated in a temporary directory, separately from the installed shaders.

Each raw dump contains unnormalized RGBA32F sums and a separate RGBA8 image. The first baseline observation of each frame is retained and compared against every other observation of that frame. Pixel difference counts include any channel that differs bitwise. Checks cover the full schedule, ray tests, device, timing ranges, phase and dispatch counts, transfer sizes, file lengths, repeatability and digest relationships. The verifier can check the saved evidence offline. It cannot regenerate a frame from its digest.

## Use an existing build

```sh
python -B benchmarks/tune.py --run --forge build/forge --rays build/forge_rays --fixture meridian.forge --sweeps motion submit shader --output tmp-timings
python -B benchmarks/tune.py --verify tmp-timings/*.json
```

The second command is CPU-only. Pass explicit JSON filenames in shells without glob expansion. Tuning is sensitive to competing applications, driver cache state, temperature and power budgets. A slot wait measures only the CPU wait on a specific fence. It cannot explain memory pressure observed on another device.
