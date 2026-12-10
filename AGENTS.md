# AGENTS.md

## Project

`lstp_config_tool` is a C11 CLI for reading and writing LSTP device configuration over libusb. `obmf_config_tool` is the equivalent for OBMF-ICP devices (GPIO, Serial, I2C Controller and MMIO channels). Both produce statically linked x86_64, ARMv7 hard-float and ARM64 binaries.

## Key files

- `src/lstp/main.c`: CLI flow, confirmation, and driver cleanup
- `src/lstp/lstp_usb.c`: USB and sysfs driver handling
- `src/lstp/lstp_config_usb.c`: protocol serialization and validation
- `src/lstp/yaml_config.c`: strict YAML schema parsing and emission
- `src/lstp/lstp_config.h`: shared types, wire layouts, and protocol constants
- `src/obmf/`: OBMF-ICP tool; each file is a port of the same-named `src/lstp/` file (`obmf_usb.c`, `obmf_config_usb.c`, `obmf_yaml_config.c`, `obmf_config.h`, ...) with no code shared with LSTP
- `board_configs/`, including `board_configs/obmf/sample_obmf_all_channels.yaml` (the fully annotated OBMF reference): schema examples that must track parser changes

## Build and checks

- Build the native x86 binary with `make x86`.
- Build every available architecture with `make`.
- Build the OBMF tool with `make obmf-x86` (also `obmf-arm`, `obmf-arm64`); plain `make` builds both tools.
- The first build may download and compile libusb and libyaml.
- Format changed C and header files with the repository `.clang-format`.
- Do not commit generated files under `build/` or root-level YAML device dumps.

## Safety and invariants

- Never run hardware tests, `sudo`, or device writes unless explicitly requested.
- Never bypass confirmation for nonvolatile or locked writes without explicit authorization; these operations may consume OTP or permanently lock a device.
- Validate YAML completely before accessing USB or modifying driver state.
- OBMF: never set `CONFIG_CONTROL[MANUF_PERSIST_ON_APPLY]` or `RUNTIME_CONFIG_DISABLE`. Write exact control values, never read-modify-write, and refuse a write while a persist-on-apply request would take effect: `MANUF_PERSIST_ON_APPLY` pending, `MANUF_CONFIG_LOCK_SUPPORTED` = 1 and `MANUF_CONFIG_LOCKED` = 0. The spec makes the bit a no-op when locking is unsupported or the device is already locked, so a pending bit does not block writes in those cases.
- If the `lstp` driver is unbound, preserve cleanup paths that restore it on exit.
- Preserve packed wire layouts, explicit little-endian conversions, and static assertions.
- Keep x86_64 and ARMv7 hard-float builds working.
- When changing the YAML schema, update validation, emission, documentation, and sample configurations together.

## Style

Follow the existing C style and include the Apache-2.0 SPDX header in new source files. Prefer focused changes and descriptive error messages.