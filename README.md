# LSTP and OBMF-ICP config tools

This repository builds two userspace configuration tools. Each reads and writes device
configuration over **libusb** as **YAML**, using libyaml:

| Tool | Protocol | Source | Notes |
|------|----------|--------|-------|
| `lstp_config_tool` | LSTP: **READ_CONFIG** / **WRITE_CONFIG** ([LSTP Specification 1.0 -- DEC_01_2026.pdf](LSTP%20Specification%201.0%20--%20DEC_01_2026.pdf)) | `src/lstp/` | Built by `make` and `make x86/arm/arm64` |
| `obmf_config_tool` | OBMF-ICP 1.0.0 with [Errata 1 RC1](obmf-icp-1-0-0_Errata1_RC1.pdf): register-map access on Channel 0 plus per-channel config (GPIO, Serial, I2C Controller, MMIO) and MMIO window contents | `src/obmf/` | Built by `make` and `make obmf-x86/arm/arm64` |

Both tools only touch sysfs to temporarily unbind the normal kernel driver (`lstp` or `obmf`) so
libusb can claim the interface, then restore it on exit if it was bound at start.

Licensed under the Apache License 2.0 — see [LICENSE](LICENSE).

## Source layout

```
Makefile         top-level build for both tools
src/lstp/        LSTP config tool (lstp_config_tool)
src/obmf/        OBMF-ICP config tool (obmf_config_tool)
board_configs/   LSTP board and sample YAML files
lib/             vendored libusb / libyaml build script
```

## Build

`make` produces up to **three binaries per tool** (six in total, `lstp_config_tool_*` and `obmf_config_tool_*`) when the required compilers are
installed; missing cross-compilers are skipped (not an error).

| Binary | Architecture | Typical target |
|--------|--------------|----------------|
| `build/lstp_config_tool_x86_64` | x86_64 | Intel/AMD laptop, dev VM |
| `build/lstp_config_tool_ARM_32` | 32-bit ARM | OpenBMC AST2600 / ARMv7 BMCs |
| `build/lstp_config_tool_ARM_64` | 64-bit ARM | OpenBMC AST2700 / Raspberry Pi 64-bit / AArch64 systems |

The ARM_32 binary is built for **armv7-a** (AST2600). On 64-bit ARM hosts
(e.g. some Raspberry Pi or OpenBMC images), it runs only when kernel 32-bit
compat is enabled. Use ARM_64 for native 64-bit ARM systems.

Install cross-compilers once, then build from **x86_64**, **aarch64**, or
**armv7l**:

```sh
sudo apt install gcc-arm-linux-gnueabihf gcc-aarch64-linux-gnu gcc-x86-64-linux-gnu
make clean-all
make
file build/lstp_config_tool_x86_64 build/lstp_config_tool_ARM_32 build/lstp_config_tool_ARM_64
ldd build/lstp_config_tool_ARM_32    # not a dynamic executable
ldd build/lstp_config_tool_ARM_64    # not a dynamic executable
```

On **x86_64**, native `gcc` builds `build/lstp_config_tool_x86_64`; ARM_32 and
ARM_64 are cross-compiled when their compilers are installed.

On **aarch64**, native `gcc` builds `build/lstp_config_tool_ARM_64`; ARM_32
and x86_64 are cross-compiled when their packages are installed.

On **armv7l** (32-bit ARM), native `gcc` builds `build/lstp_config_tool_ARM_32`;
x86_64 and ARM_64 are cross-compiled when their packages are installed.

```sh
make        # LSTP + OBMF tools: x86_64, ARM_32, ARM_64 when compilers are installed
make x86    # build/lstp_config_tool_x86_64 only
make arm    # build/lstp_config_tool_ARM_32 only
make arm64  # build/lstp_config_tool_ARM_64 only
```

### OBMF-ICP tool

`src/obmf/` builds a separate tool, `obmf_config_tool`, for OBMF-ICP devices (GPIO, Serial,
I2C Controller and MMIO channels). `make` builds it together with `lstp_config_tool`; to build only the OBMF tool for one architecture:

```sh
make obmf-x86    # build/obmf_config_tool_x86_64
make obmf-arm    # build/obmf_config_tool_ARM_32
make obmf-arm64  # build/obmf_config_tool_ARM_64
```

It targets OBMF-ICP 1.0.0 **with Errata 1 RC1 (3 Dec 2026)**, a copy of which is in the repository root ([obmf-icp-1-0-0_Errata1_RC1.pdf](obmf-icp-1-0-0_Errata1_RC1.pdf)). The errata changes the base specification's register map, so the tool follows the errata where the two differ. It is a release candidate: when the final errata is published the PDF and the offsets here need to be checked against it. The 2-byte registers sit on even offsets: on Channel 0 a reserved byte at 0x27, then 16-bit `CONFIG_STATUS` (0x28) and `CONFIG_CONTROL` (0x2A), `VENDOR_CONFIGURATION_OFFSET` at 0x2C and the `CHANNEL_OFFSET` table at 0x30. In every channel header a reserved byte at 0x13, then 16-bit `CHANNEL_STATUS` (0x14) and `CHANNEL_CONTROL` (0x16), with `CONFIGURATION_DATA` at 0x24. Each GPIO entry has a reserved byte at 0x27 and the fields after it move up by one. Devices built to the plain 1.0.0 PDF or to an earlier errata register map are not supported: for example, a 2-byte I2C config is rejected with a size error, and the older offsets would read the wrong registers.

`CHANNEL_CONTROL[CHANNEL_ENABLE]` is write-1 and self-clearing after an apply, so the tool reads whether a channel is enabled from `CHANNEL_STATUS[CHANNEL_ENABLED]`.

It uses the same toolchain and options as `lstp_config_tool`. A reference YAML file is
[board_configs/obmf/sample_obmf_all_channels.yaml](board_configs/obmf/sample_obmf_all_channels.yaml).

## Run (LSTP)

`--usb-path` and either `--read` or `--write` are required (sysfs interface id).
Root (sudo) is required for driver unbind and USB access.

### Read

Read all channels from the device and write YAML:

```sh
sudo ./build/lstp_config_tool_ARM_32 -u 1-1.1:1.2 -r
```

If `FILE` is omitted, the output filename is derived from the
management channel name before the first `_`:

```sh
sudo ./build/lstp_config_tool_ARM_32 -u 1-1.1:1.2 -r out.yaml
```

Read path:

1. READ_CONFIG on channel 0 (management), then channels `1..num_channels`
2. READ_CONFIG_MODE on channel 0 (included in YAML as `lock_state`)
3. Write YAML (`schema_version: 1`)

### Write

Load a YAML file and WRITE_CONFIG to the device. When `lock_state` is `nonvolatile` or
`locked`, the tool prompts for confirmation before touching the device (skipped with `-y`).
Non-volatile writes may consume OTP space on devices without flash firmware; locked mode
permanently fuses the config and cannot be undone.

```sh
sudo ./build/lstp_config_tool_ARM_32 -u 1-1.1:1.2 -w write.yaml
```


`-r` / `--read` and `-w` / `--write` are mutually exclusive.

### Options

| Option | Description |
|--------|-------------|
| `-u`, `--usb-path PATH` | Required sysfs interface id (e.g. `1-1.1:1.2`) |
| `-r`, `--read [FILE]` | Read config from device and write YAML (default FILE: `<name before '_'>.yaml`) |
| `-w`, `--write FILE` | Load YAML and WRITE_CONFIG to device |
| `-y`, `--yes` | With `--write`: skip confirmation for `lock_state` nonvolatile or locked |
| `-f`, `--force` | Force write even through errors, mismatches, or protocol violations |
| `-d`, `--debug` | Verbose USB/protocol logging |
| `-h`, `--help` | Usage |

## Run (OBMF-ICP)

`obmf_config_tool` takes the same options as `lstp_config_tool`: `--usb-path` and either `--read`
or `--write` are required, and root (sudo) is needed for driver unbind and USB access.

```sh
sudo ./build/obmf_config_tool_x86_64 -u 1-1.1:1.2 -r              # read; output file is <device name>.yaml, e.g. MY_BOARD_A00.yaml
sudo ./build/obmf_config_tool_x86_64 -u 1-1.1:1.2 -r out.yaml     # read to a named file
sudo ./build/obmf_config_tool_x86_64 -u 1-1.1:1.2 -w write.yaml   # validate, write, apply, verify
```

Read path:

1. Read the Channel 0 register map (device name, vendor and device ID, channel count, lock state)
2. Read each channel's header and config; channel types other than GPIO, Serial, I2C Controller
   and MMIO are skipped with a warning
3. Write YAML (`schema_version: 1`, `protocol: obmf-icp`)

Write path:

1. Validate the whole YAML before any USB access
2. Check every YAML channel against the device (type, config size, GPIO count)
3. Refuse the write if `CONFIG_CONTROL[MANUF_PERSIST_ON_APPLY]` is already pending (the next apply
   would save to non-volatile memory); reset the device and retry
4. Write only the read-write fields, then apply (runtime only):
   - `device.name` is buffered by the device, so it is applied with
     `CONFIG_CONTROL[APPLY_CONFIGURATION]` and checked with `CONFIG_STATUS[CONFIGURATION_VALID]`
   - each channel is applied with `CHANNEL_CONTROL[APPLY_CONFIGURATION]`, together with
     `CHANNEL_ENABLE` when the channel is to be enabled (it applies only to that apply), and
     checked with `CHANNEL_STATUS[CONFIGURATION_VALID]` and `CHANNEL_STATUS[CHANNEL_ENABLED]`
   - a locked item is refused unless it reports `RUNTIME_CONFIG_SUPPORTED`; the device would ignore
     the write
5. Read back and verify (reads return the applied configuration, not the buffered one)
6. Only when `device.commit_lock: true`: persist and lock. The tool selects Channel 0 (when
   `device.lock_request: true`) and every channel with `lock_request: true` (writing only
   `MANUF_CONFIG_LOCK_REQUEST`), then sets `CONFIG_CONTROL[MANUF_CONFIG_LOCK_COMMIT]`, waits
   for it to clear and checks `CONFIGURATION_LOCKED` on each selected item. This is
   **irreversible**, so the tool asks for confirmation first (skipped with `-y`)

The tool never sets `RUNTIME_CONFIG_DISABLE` or `MANUF_PERSIST_ON_APPLY`. Both are write-1 and
self-clearing in the RC1 errata, so a pending `MANUF_PERSIST_ON_APPLY` goes away on the next apply
or reset.

Options: `-u`, `-r [FILE]`, `-w FILE`, `-y` (skip the commit confirmation), `-d`, `-h`; see
`obmf_config_tool --help`. `-r` and `-w` are mutually exclusive.

### MMIO channel

A channel with `type: mmio` (channel type 0x01) is configured like the other channel types: the
tool reads it, writes its name and `enabled` state, applies it, and can select it for the commit.
Its configuration (Table 75) holds `max_mmio_read_size` and `max_mmio_write_size` (read-write, bytes
per transaction) and the read-only `mmio_window_base_address` and `mmio_window_size`. The tool opens
the channel and does not use it: it never reads or writes the MMIO window itself, so whatever
programs the device through the channel does so independently of this tool.

## YAML (LSTP)

- Root: `schema_version: 1`, `channels:` map keyed by channel id
- Channel 0: `type: management`, `lock_state: nonvolatile\|locked\|volatile`, plus `config.lstp_version` and `config.num_channels`
- Data channels: type-specific `config` (GPIO, I2C, UART, SPI, etc.)
- READ_CONFIG output is normalized to the current schema. Newer firmware may return bytes beyond the current known config layout; the tool drops those bytes, prints a warning, and does not preserve them in YAML. Any other unexpected read size fails the read.
- WRITE_CONFIG sends only fields this tool understands. Valid current YAML may still fail on a target board if the config state is locked/fused or firmware rejects an unsupported option, nonexistent offset, or size policy.
- **Write validation** is strict: every schema field must be present with a valid value; channel count must match `num_channels`
- Optional YAML document markers (`---` at the top, `...` at the end) are ignored by the parser; only `schema_version` and `channels` content matter. Files under `board_configs/` may include them for readability.

### Write-time value checks (selected)

| Channel | Field | Allowed values |
|---------|-------|----------------|
| SPI | `num_devices` | 1–2 |
| SPI | `clock_speed_hz` | non-zero |
| SPI | `output_drive_strength_ma`, `slew_rate`, `input_debounce_us`, `glitch_filter_width_ns` | 0–65535 |
| I2C | `speed` | `100k`, `400k`, `1m`, or `3p4m` |
| I2C | `output_drive_strength_ma`, `slew_rate`, `input_debounce_us`, `glitch_filter_width_ns` | 0–65535 |
| I2C | `bus_low_timeout_ms`, `bus_arbitration_retries` | 0–255 |
| UART | `baud_rate` | non-zero |
| UART | `data_bits` | 5–8 |
| UART | `stop_bits` | 1 or 2 |
| UART | `parity` | `none`, `odd`, `even`, `mark`, or `space` |
| UART | `flow_control` | `none`, `xon_xoff`, `rts_cts`, or `dtr_dsr` |
| UART | `output_drive_strength_ma`, `slew_rate`, `input_debounce_us`, `glitch_filter_width_ns` | 0–65535 |
| GPIO | `ngpio` | 1–255 per block |
| GPIO pin | `name` | non-empty |
| GPIO pin | `default_output` | `low`, `high`, or `z` |
| GPIO pin | numeric fields | within wire limits (uint16 where applicable) |

Invalid wire blobs are also rejected immediately before WRITE_CONFIG.

Example files in the repo:

| File | Description |
|------|-------------|
| `board_configs/lstp_config_schema.yaml` | YAML schema and per-channel config field reference |
| `board_configs/sample_all_channels.yaml` | Reference: management + SPI + GPIO + I2C + UART + IPMI + MMIO |
| `board_configs/sample_0_channels.yaml` | No I/O channels (management only) |
| `board_configs/sample_gpio14.yaml` | Default: 1 GPIO channel (14 pins) |
| `board_configs/sample_gpio12_uart.yaml` | 1 GPIO channel (12 pins) + 1 UART channel |
| `board_configs/sample_gpio12_i2c.yaml` | 1 GPIO channel (12 pins) + 1 I2C channel |
| `board_configs/sample_gpio10_uart_i2c.yaml` | 1 GPIO channel (10 pins) + 1 UART + 1 I2C |

## YAML (OBMF-ICP)

[board_configs/obmf/sample_obmf_all_channels.yaml](board_configs/obmf/sample_obmf_all_channels.yaml) documents every field. In short:

- Root: `schema_version: 1`, `protocol: obmf-icp`, optional `device:` block, `channels:` keyed 1-255
- The YAML lists the full space: every GPIO of a channel (set unused ones to `direction: disabled`)
  and every supported channel (set unused ones to `enabled: false`)
- Writes send only read-write fields; read-only values (for example `device_role`, lock state) are
  reported on read and ignored on write
- `device.commit_lock` is the only way to persist and lock; there is no non-volatile-but-unlocked mode
- A commit locks only what is selected: Channel 0 with `device.lock_request: true` (default false)
  and each channel with `lock_request: true`. At least one must be selected. Leave an item
  unselected to keep it changeable. `manuf_config_locked` (`MANUF_CONFIG_LOCKED`) is reported only once Channel 0 and **all** channels
  are locked, so it stays false after a partial commit
- Locked devices still accept runtime configuration if they report `RUNTIME_CONFIG_SUPPORTED`
- `type: mmio` channels take `config` (`max_mmio_read_size`, `max_mmio_write_size`, plus the
  read-only `mmio_window_base_address` and `mmio_window_size`); the tool does not read or write the
  window itself, see [MMIO channel](#mmio-channel)

Example files in the repo:

| File | Description |
|------|-------------|
| `board_configs/obmf/obmf_config_schema.yaml` | YAML schema and per-channel config field reference |
| `board_configs/obmf/sample_gpio12_uart.yaml` | 1 GPIO channel (12 GPIOs) + 1 serial (UART) channel |
| `board_configs/obmf/sample_gpio12_i2c.yaml` | 1 GPIO channel (12 GPIOs) + 1 I2C controller channel |
| `board_configs/obmf/sample_gpio10_uart_i2c.yaml` | 1 GPIO channel (10 GPIOs) + 1 I2C controller + 1 serial (UART) channel |
| `board_configs/obmf/sample_gpio12_mmio.yaml` | 1 GPIO channel (12 GPIOs) + 1 MMIO channel |
| `board_configs/obmf/sample_obmf_all_channels.yaml` | Fully annotated reference for every field |
