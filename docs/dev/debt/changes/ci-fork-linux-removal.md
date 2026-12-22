# TechnicalDebt

## add Build

- [AnyTogether CI](../../.github/workflows/anytogether-ci.yml) runs no GPU tests: the Linux lavapipe job is gone, and the macOS jobs have no Vulkan device, so the AGC driver, shader recompiler and VideoOut tests skip there. Graphics pull requests run their Metal GPU tests on a developer's Mac and give the result. Closes when: a Metal step runs the GPU tests on the GitHub runner.
