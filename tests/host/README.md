# Host regression checks

Run on Linux or WSL with C/C++ compilers, Python, binutils, and the initialized submodules:

```sh
git submodule update --init --recursive
sh tests/host/run.sh
```

The runner builds into a temporary directory, runs focused host checks with AddressSanitizer and UndefinedBehaviorSanitizer, then removes the artifacts. The ARM NEON pixel-conversion check is separate and requires an ARM Linux compiler, sysroot, and QEMU user emulator; see the commands below.

```sh
arm-linux-gnueabihf-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -mfpu=neon -mfloat-abi=hard \
  -fsanitize=undefined -fno-sanitize-recover=all -Iinclude tests/host/video_frame.c -lm -o /tmp/video-frame-arm
qemu-arm -cpu cortex-a15 -L /usr/arm-linux-gnueabihf /tmp/video-frame-arm
```

The cross-execution check exercises the actual NEON branch against scalar pixel arithmetic and an independent oracle. It does not establish Switch behavior or performance.
