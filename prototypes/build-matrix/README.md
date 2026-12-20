# Build matrix prototype

This is a prototype, not product code. It answers the question that decision 7 of [the design document](../../docs/design.md) leaves to phase 0: which part of C++23 do MSVC, Apple Clang and GCC give Pulsa, with CMake, on the machines it is built on? It also builds yaml-cpp from its source at a pinned commit and links it statically, as decision 7 asks.

## What it does

- Builds one small program per feature, in `features/`, each its own CMake target, so a missing feature fails alone and does not hide the others. Each program checks its own result and exits with 0 when it holds.
- Builds `about.cpp`, which prints the standard library and the language level the compiler reports.
- Sets C++23 with no compiler extensions, the warnings of each compiler, and for macOS arm64 with a deployment target of 14.0.
- In `yaml/`, fetches yaml-cpp at commit `fce6a3c2ead8ac4146e7f6345f8e34b63f989311`, builds it as a static library and checks what the loader of design section 4.3 needs from it, on synthetic input only.

## What it leaves out

- `import std;` and modules.
- Warnings as errors. The scripts count the warnings instead.
- yaml-cpp on Windows and macOS. It is third-party code, and it runs only inside the container until the product build brings it in.

## Run it

On Windows, with Visual Studio or its Build Tools and CMake:

```powershell
pwsh -NoProfile -File prototypes/build-matrix/check.ps1
```

On macOS or Linux, with a C++ compiler and CMake (Ninja when present):

```bash
bash prototypes/build-matrix/check.sh
```

The Debian row and the yaml-cpp check run in a container:

```bash
docker build -f prototypes/build-matrix/Containerfile -t pulsa-build-matrix prototypes/build-matrix
docker run --rm pulsa-build-matrix
```

Each script prints one line per feature and a count. The build, the logs and the programs go to `build/`, which git ignores.

## What it showed

The results and what they mean for the product are in section 4.5 of the design document.
