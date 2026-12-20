# Contributing to Forge

Start with a clean Release build. Enable `FORGE_GPU_TESTS` to check the driver, trace analytical edge cases, export and replay a moving scene, and compare the accumulation buffers.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFORGE_GPU_TESTS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Reporting a rendering issue

Include the output of `forge info`, the command, the earliest affected frame and a small scene you can redistribute. If the scene is private, try the [card example](examples/scene.py) first. Keep access tokens, machine-specific paths, game assets and unlicensed media out of reports.

For a suspected precision error, add the smallest possible ray to [the GPU tests](tests/rays.cpp). Comparing two images can miss a defect shared by both kernels. When the failure involves motion, compare an uninterrupted sequence with a separate run starting on its last frame.

## Performance patches

1. Keep the device, driver, shader sources, scene time, filter and samples constant.
2. Run [the benchmark](tools/benchmark.py) before and after the patch. Include the JSON reports, first-run setup time and any extra memory.
3. Check raw floating-point sums and display pixels separately. Describe any changed pixels or differences in image quality. Use a separate comparison for `--quick-edges`.
4. Include a small and a moving workload. A faster still can hide a regression in per-pose upload or shutter integration.

Use the supplied `.clang-format` for C++ and GLSL. Python utilities target the standard library. Work on one change at a time and explain its expected effect in the pull request.
