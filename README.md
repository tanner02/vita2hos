# vita2hos

This fork was created with the intent to continue the original [vita2hos](https://github.com/xerpi/vita2hos) project. Development is discontinued because [Vista](https://github.com/aks796/vista) is further along. This repository is retained as an archived experiment, not as a ready-to-use compatibility layer.

## Build prerequisites

The project targets Nintendo Switch Horizon OS. A native build requires devkitPro with devkitARM, the ARM32 `libnx32`/deko3d/UAM dependencies expected by `CMakeLists.txt`, Python, CMake, and Ninja. A standard ARM64 Switch SDK installation alone is insufficient. Initialize the repository's submodules before configuring:

```sh
git submodule update --init --recursive
cmake --preset Debug
cmake --build --preset Debug
```

Use the `Release` preset in place of `Debug` for a release build. The presets expect `DEVKITPRO` to point to the devkitPro installation. Build output is placed in `build/Debug` or `build/Release`.

Host regression checks are documented in [tests/host/README.md](tests/host/README.md). They require a Linux or WSL host with C/C++ compilers, binutils, Python, and the initialized submodules.

See [STATUS.md](STATUS.md) for a brief account of completed work and remaining gaps.

## Limitations

The project explored selected Vita imports, file mapping, graphics translation, and media paths. Support is incomplete and uneven; successful builds or individual regression checks do not establish application compatibility, reliable gameplay, or hardware correctness. No compatibility guarantee is made.

## Credits

This project incorporates work from [Vita3K](https://vita3k.org/), [UAM](https://github.com/devkitPro/uam), [Ryujinx](https://ryujinx.org/), [yuzu](https://yuzu-emu.org/), [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere), and [Switchbrew](https://github.com/switchbrew/). See the vendored project licenses and history for detailed attribution. PlayStation and Nintendo trademarks belong to their respective owners.
