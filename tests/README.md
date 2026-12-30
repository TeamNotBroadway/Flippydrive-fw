# FlippyDrive integration tests

These tests run portions of both RP2040 binaries and all ten indexed GameCube
programs. They use the [ordinary release build](../docs/BUILD.md), including
`build/source/recovery.uf2`. They need Python 3 with Unicorn 2.1.4. They
run offline and require neither an original package nor a console boot ROM.
The suite checks the release hashes before emulation. It documents behavior
of that specific build. Whole-file comparisons establish the byte match.

```sh
# In Linux or WSL, after toolchain setup
bash tools/build_from_source.sh

# In the same checkout, using Python with Unicorn on Windows or Linux
python -B -m unittest discover -s tests -v
```

## What executes

- [Boot disc model](boot_disc.py) loads the release-matching RP2040 ELF,
  compares every loadable segment to the bootloader binary and populates
  SRAM. It executes the nine command constructors and the Thumb dispatcher.
  The simulated PIO FIFO captures 32-bit stores in little-endian byte order.
  The reset line can drop between words. Logging, delays and the pin
  expander use stand-ins.
- [Loaders](test_loaders.py) starts at the GameCube apploader's `al_enter`
  callback. The test reads the apploader body and serves all five subsequent
  disc requests through ARM `cmd_read`, including the final aligned read
  beyond the end of the embedded disc. It checks low memory, the FST, BI2
  and the returned loader address. Both gzip loaders then run their own
  decompression and section copies. The tests compare the complete inflated
  DOLs, loaded sections, cleared BSS and handoff addresses. Swiss runs its
  XZ loader at physical addresses and transfers two distinct argument blocks.
  The loader's `memset` has 852 combinations of alignment, fill and byte count,
  with guards on both sides of the destination.
- [Disc interface](test_di.py) connects the linked PowerPC clients to the
  Thumb command handlers. The boot menu reads status and the DOL list,
  then signals update, direct boot and ESP readiness. Swiss reads the boot
  status through a simulated DVD service. The menu, backup tool and cubeboot
  query file status over the modeled DMA registers. The test checks both
  success and device-error returns. The backup tests execute its write,
  read and rename paths through the modeled DI registers. They also check
  the client request to leave bypass mode with a simulated drive response.
  The remote tool reads network status
  and sends a 32-byte request. The return stub receives the IPC acknowledgement
  and the test checks the ordering of the simulated watchdog request.
- [Recovery filesystem](test_volume.py) maps the UF2 volume at the RP2040
  uncached flash alias, with omitted flash bytes initially erased. The linked
  FatFs and `disk_read` mount the volume, enumerate all three directories,
  open the update by its long name and read it to EOF. The test checks the
  final 512 bytes separately as described in [the UF2 layout](../docs/RECOVERY.md).
  A disk write fails the test. The ROM memory helpers, allocator and hardware
  divider are simulated.

## Limits

The tests run selected functions with controlled inputs. They skip the
hardware startup sequence, physical bus timing, cache coherency, asynchronous
events, real storage and networking. They model the [main-ODE request
helpers](../main-ode/tests/README.md) for the IPC exchanges. They never
install an update, write to a device or execute the encrypted ESP32 entries.
A successful run confirms the tested paths and data layouts. It cannot
establish operation on a physical console.
