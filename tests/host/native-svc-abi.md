# Native ARM32 SVC bridge check

This focused Unicorn test executes the project-owned getter and setter bridges
from an assembled object (or linked ARM32 ELF), plus the original getter from
the `svc32.o` archive member. Getter tests check SVC register marshalling,
preferred core, the full 64-bit mask, and output preservation on failure. Setter
tests check the handle, preferred core, full 64-bit mask arguments, and returned
`Result` on success and failure. Both bridges are checked for 8-byte stack
alignment, SP, LR, and r4-r11 preservation. The vendor getter negative case
shows its observed SP -4 and r4 clobber. This covers these two project-owned
SVC paths; it is not a general libnx ABI audit.

Extract the vendor object from the matching libnx32 archive (do not use `svc.o`):

```sh
mkdir -p /tmp/svc32-review && cd /tmp/svc32-review
chroot /work/vita2hos-build/rootfs /opt/devkitpro/devkitARM/bin/arm-none-eabi-ar p \
  /opt/devkitpro/libnx32/lib/libnx.a svc32.o > svc32.o
```

Assemble the project-owned bridge using the same ARM32 SDK assembler:

```sh
/work/vita2hos-build/rootfs/opt/devkitpro/devkitARM/bin/arm-none-eabi-as \
  -o native_context_svc.o /path/to/vita2hos/source/native_context_svc.s
```

Install the optional host-side emulator packages in a private Python environment:

```sh
python -m pip install unicorn capstone pyelftools
python /path/to/vita2hos/tests/host/test_native_svc_abi.py \
  --bridge-object native_context_svc.o --vendor-object svc32.o
```

The test is intentionally opt-in and does not add emulator dependencies to the
general host suite.

