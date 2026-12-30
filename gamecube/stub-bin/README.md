# GameCube return stub

Entry 4 in the [1.4.6 package](../../docs/THIRD_PARTY.md) is a 2,268-byte
PowerPC program. The [entry code](start.S) and [reset request](main.c)
reconstruct the return path. The [disc loader](../stub/) has a different
job. It loads the boot menu from the embedded disc.

The [Makefile](Makefile) also assembles `cache_asm.S` and `system_asm.S`
from the [disc loader sources](../stub/source/) and includes the
[cubeboot IPC definitions](../payload/source/cubeboot/ipc.h).
See the [loader license](../stub/LICENSE), the separate notice in
[cache_asm.S](../stub/source/cache_asm.S) and the
[cubeboot GPLv2 license](../payload/source/cubeboot/LICENSE).

After [toolchain setup and extraction](../../docs/BUILD.md), run from the
repository root in Linux or WSL.

```sh
source tools/env.sh
make -C gamecube/stub-bin check
```

This compares the entire raw image with `original/extracted/stub.bin`.
Its SHA-256 is `e966e0abc6ddad4670bbcec5377b8ee4028887f94805a0ba0395df952b6a16e2`.
