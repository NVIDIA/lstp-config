/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lstp_config.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RET_SUCCESS 0
#define RET_FAIL 1
#define RET_SKIP 2

/* Print CLI usage to stderr. */

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [options]\n"
		"  -u, --usb-path PATH   Required sysfs interface id (e.g. 1-1.1:1.2)\n"
		"  -r, --read [FILE]     Read config from device and write YAML\n"
		"                        (default FILE: <name before '_'>.yaml)\n"
		"  -w, --write FILE      Write mode: load YAML and WRITE_CONFIG to device\n"
		"  -y, --yes             With --write: skip confirmation for nonvolatile or locked modes\n"
		"  -f, --force           Force write even through errors, mismatches, or protocol violations\n"
		"  -d, --debug           Verbose progress and protocol logging\n"
		"  -h, --help            Show this help\n"
		"\n"
		"Either --read or --write is required (no default mode).\n"
		"\n"
		"Read: unbinds lstp, READ_CONFIG over libusb, writes YAML,\n"
		"then restores Driver=lstp if it was bound at start.\n"
		"\n"
		"Write: validates YAML first, then unbinds lstp, sets config mode when supported,\n"
		"WRITE_CONFIG for each channel, read-back verify, then WRITE_CONFIG_MODE when\n"
		"lock_state is nonvolatile or locked (with confirmation unless -y),\n"
		"then restores lstp driver if it was bound at start.\n",
		prog);
}

/*
 * Derive default output filename stem from management channel name (text before '_').
 * Writes into buf; no-op when buf/len invalid or name empty.
 */

static void mgmt_output_basename(const char *mgmt_name, char *buf, size_t len)
{
	const char *underscore;
	size_t n;

	if (!buf || !len)
		return;
	if (!mgmt_name || !mgmt_name[0]) {
		buf[0] = '\0';
		return;
	}

	underscore = strchr(mgmt_name, '_');
	n = underscore ? (size_t)(underscore - mgmt_name) : strlen(mgmt_name);
	if (n >= len)
		n = len - 1;
	memcpy(buf, mgmt_name, n);
	buf[n] = '\0';
}

/*
 * Prompt before writing nonvolatile or locked config. Returns true only for y/Y.
 * Non-interactive stdin (EOF) is treated as no.
 */

static bool confirm_write_config_mode(uint8_t mode)
{
	char buf[16];
	const char *prompt;

	switch (mode) {
	case LSTP_CONFIG_MODE_NONVOLATILE:
		prompt = "Write config to non-volatile storage? On devices without flash "
			 "firmware this consumes OTP (one-time programmable) space. Proceed";
		break;
	case LSTP_CONFIG_MODE_LOCKED:
		prompt =
			"Permanently fuse (lock) this device config? This cannot be undone. Proceed";
		break;
	default:
		return true;
	}

	fprintf(stderr, "%s [y/N] ", prompt);
	fflush(stderr);
	if (!fgets(buf, sizeof(buf), stdin))
		return false;
	return buf[0] == 'y' || buf[0] == 'Y';
}

/*
 * CLI entry: discover interface, unbind driver, read or write config over USB.
 * Write path validates YAML before touching USB. Restores lstp driver on exit.
 */

int main(int argc, char **argv)
{
	const char *usb_path = NULL;
	const char *read_arg = NULL;
	const char *write_arg = NULL;
	char default_output[LSTP_CH_NAME_LEN + 8];
	char output_base[LSTP_CH_NAME_LEN + 1];
	const char *output;
	bool read_mode = false;
	bool debug = false;
	bool skip_nonvolatile_confirmation = false;
	bool user_force_flash = false;
	bool prepared = false;
	bool had_main_driver = false;
	bool write_loaded = false;
	bool lock_matches = false;
	struct lstp_usb_identity dev;
	struct lstp_config cfg;
	struct lstp_config readback;
	struct lstp_config_error cfg_err;
	struct lstp_usb_ctx *usb = NULL;
	unsigned int verify_mismatches;
	int ret, c;

	memset(&dev, 0, sizeof(dev));

	static const struct option opts[] = {
		{ "usb-path", required_argument, NULL, 'u' },
		{ "read", optional_argument, NULL, 'r' },
		{ "write", required_argument, NULL, 'w' },
		{ "yes", no_argument, NULL, 'y' },
		{ "force", no_argument, NULL, 'f' },
		{ "debug", no_argument, NULL, 'd' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};

	while ((c = getopt_long(argc, argv, "u:r::w:yfdh", opts, NULL)) != -1) {
		switch (c) {
		case 'u':
			usb_path = optarg;
			break;
		case 'r':
			read_mode = true;
			if (optarg)
				read_arg = optarg;
			break;
		case 'w':
			write_arg = optarg;
			break;
		case 'y':
			skip_nonvolatile_confirmation = true;
			break;
		case 'f':
			user_force_flash = true;
			break;
		case 'd':
			debug = true;
			break;
		case 'h':
			usage(argv[0]);
			return 0;
		default:
			usage(argv[0]);
			return 1;
		}
	}

	lstp_config_set_debug(debug);

	if (read_mode && !read_arg && optind < argc && argv[optind][0] != '-')
		read_arg = argv[optind++];

	if (optind < argc) {
		fprintf(stderr, "error: unexpected argument '%s'\n", argv[optind]);
		usage(argv[0]);
		return 1;
	}

	if (!usb_path) {
		fprintf(stderr, "error: --usb-path is required (e.g. 1-1.1:1.2)\n");
		usage(argv[0]);
		return 1;
	}

	if (read_mode && write_arg) {
		fprintf(stderr, "error: --read and --write are mutually exclusive\n");
		usage(argv[0]);
		return 1;
	}

	if (!read_mode && !write_arg) {
		fprintf(stderr, "error: --read or --write is required\n");
		usage(argv[0]);
		return 1;
	}

	if (skip_nonvolatile_confirmation && !write_arg) {
		fprintf(stderr, "error: -y/--yes is only valid with --write\n");
		usage(argv[0]);
		return 1;
	}
	lstp_config_init(&cfg);
	lstp_config_error_init(&cfg_err);

	if (write_arg) {
		ret = lstp_config_read_yaml(&cfg, write_arg);
		if (ret) {
			if (ret != -EPERM)
				fprintf(stderr, "error: YAML read failed: %s\n", strerror(-ret));
			lstp_config_free(&cfg);
			return 1;
		}
		write_loaded = true;
		lstp_config_debug("lstp_config: loaded and validated %s\n", write_arg);
	}

	ret = lstp_discover(usb_path, &dev);
	if (ret) {
		if (ret == -EINVAL)
			fprintf(stderr, "error: invalid or missing --usb-path\n");
		else if (ret == -ENODEV)
			fprintf(stderr, "error: interface %s is not LSTP-compatible\n", usb_path);
		else
			fprintf(stderr, "error: discover failed: %s\n", strerror(-ret));
		if (write_loaded)
			lstp_config_free(&cfg);
		return 1;
	}

	lstp_config_debug("lstp_config: LSTP interface: %s (vid=%04x pid=%04x if=%u)\n",
			  dev.interface_id, dev.vid, dev.pid, dev.interface_num);

	ret = lstp_prepare_for_userspace(dev.interface_id, &had_main_driver);
	if (!ret)
		prepared = true;
	if (ret) {
		if (ret == -EBUSY)
			fprintf(stderr,
				"error: interface is bound to a non-lstp USB driver; unbind or use lstp first\n");
		else
			fprintf(stderr, "error: driver prepare failed: %s\n", strerror(-ret));
		if (write_loaded)
			lstp_config_free(&cfg);
		return 1;
	}

	usb = lstp_usb_open(&dev);
	if (!usb) {
		fprintf(stderr, "error: USB open failed\n");
		ret = 1;
		goto restore_driver;
	}

	if (write_arg) {
		if (!user_force_flash) {
			lstp_config_init(&readback);
			lstp_config_error_init(&cfg_err);
			ret = lstp_usb_read_all_channels(usb, &readback, &cfg_err);
			if (ret) {
				lstp_config_error_print(&cfg_err, stderr);
				lstp_config_free(&readback);
				lstp_config_free(&cfg);
				ret = RET_FAIL;
				goto out;
			}

			verify_mismatches =
				lstp_config_compare_written(&cfg, &readback, stderr, true);
			lock_matches = lstp_config_check_lock_state(&cfg, &readback);
			lstp_config_free(&readback);
			if (verify_mismatches == 0 && lock_matches) {
				fprintf(stderr,
					"lstp_config: device is already at the desired config\n");
				lstp_config_free(&cfg);
				ret = RET_SKIP;
				goto out;
			}
		}

		if (cfg.channels[LSTP_CH0_ID].lock_known) {
			uint8_t desired = cfg.channels[LSTP_CH0_ID].config_mode;

			if ((desired == LSTP_CONFIG_MODE_NONVOLATILE ||
			     desired == LSTP_CONFIG_MODE_LOCKED) &&
			    !skip_nonvolatile_confirmation && !confirm_write_config_mode(desired)) {
				fprintf(stderr, "lstp_config: write cancelled\n");
				lstp_config_free(&cfg);
				ret = RET_FAIL;
				goto out;
			}
		}

		ret = lstp_usb_write_all_channels(usb, &cfg, &cfg_err);
		if (ret) {
			lstp_config_error_print(&cfg_err, stderr);
			lstp_config_free(&cfg);
			ret = 1;
			goto out;
		}
		lstp_config_debug("lstp_config: write complete\n");

		lstp_config_init(&readback);
		lstp_config_error_init(&cfg_err);
		ret = lstp_usb_read_all_channels(usb, &readback, &cfg_err);
		if (ret) {
			lstp_config_error_print(&cfg_err, stderr);
			fprintf(stderr, "lstp_config: write verify read-back failed\n");
			lstp_config_free(&readback);
			lstp_config_free(&cfg);
			ret = 1;
			goto out;
		}

		verify_mismatches = lstp_config_compare_written(&cfg, &readback, stderr, false);
		lstp_config_free(&readback);
		if (verify_mismatches) {
			fprintf(stderr,
				"lstp_config: write verify failed (%u mismatch(es); config may differ on device)\n",
				verify_mismatches);
			lstp_config_free(&cfg);
			ret = 1;
			goto out;
		}
		lstp_config_debug("lstp_config: write verify OK\n");

		if (cfg.channels[0].lock_known) {
			uint8_t desired = cfg.channels[0].config_mode;

			if (desired == LSTP_CONFIG_MODE_LOCKED) {
				lstp_config_error_init(&cfg_err);
				ret = lstp_usb_write_config_mode(usb, LSTP_CONFIG_MODE_LOCKED,
								 &cfg_err);
				if (ret) {
					lstp_config_error_print(&cfg_err, stderr);
					fprintf(stderr,
						"lstp_config: config was written but WRITE_CONFIG_MODE (locked) failed\n");
					lstp_config_free(&cfg);
					ret = 1;
					goto out;
				}
				lstp_config_debug("lstp_config: device config locked (fused)\n");
			} else if (desired == LSTP_CONFIG_MODE_NONVOLATILE) {
				lstp_config_error_init(&cfg_err);
				ret = lstp_usb_write_config_mode(usb, LSTP_CONFIG_MODE_NONVOLATILE,
								 &cfg_err);
				if (ret == -EOPNOTSUPP) {
					lstp_config_debug(
						"lstp_config: WRITE_CONFIG_MODE unsupported; config write succeeded\n");
				} else if (ret) {
					lstp_config_error_print(&cfg_err, stderr);
					fprintf(stderr,
						"lstp_config: config was written but WRITE_CONFIG_MODE (nonvolatile) failed\n");
					lstp_config_free(&cfg);
					ret = 1;
					goto out;
				} else {
					lstp_config_debug(
						"lstp_config: config mode set to nonvolatile\n");
				}
			} else if (desired == LSTP_CONFIG_MODE_VOLATILE) {
				lstp_config_error_init(&cfg_err);
				ret = lstp_usb_write_config_mode(usb, LSTP_CONFIG_MODE_VOLATILE,
								 &cfg_err);
				if (ret == -EOPNOTSUPP) {
					lstp_config_debug(
						"lstp_config: WRITE_CONFIG_MODE unsupported; config write succeeded\n");
				} else if (ret) {
					lstp_config_error_print(&cfg_err, stderr);
					fprintf(stderr,
						"lstp_config: config was written but WRITE_CONFIG_MODE (volatile) failed\n");
					lstp_config_free(&cfg);
					ret = 1;
					goto out;
				} else {
					lstp_config_debug(
						"lstp_config: config mode set to volatile\n");
				}
			}
		}

		lstp_config_free(&cfg);
		ret = 0;
		goto out;
	}

	ret = lstp_usb_read_all_channels(usb, &cfg, &cfg_err);
	if (ret) {
		lstp_config_error_print(&cfg_err, stderr);
		lstp_config_free(&cfg);
		ret = 1;
		goto out;
	}

	if (read_arg) {
		output = read_arg;
	} else if (cfg.channels[0].name[0]) {
		mgmt_output_basename(cfg.channels[0].name, output_base, sizeof(output_base));
		if (!output_base[0]) {
			fprintf(stderr,
				"error: management channel has no name; specify -r/--read FILE\n");
			lstp_config_free(&cfg);
			ret = 1;
			goto out;
		}
		snprintf(default_output, sizeof(default_output), "%s.yaml", output_base);
		output = default_output;
	} else {
		fprintf(stderr, "error: management channel has no name; specify -r/--read FILE\n");
		lstp_config_free(&cfg);
		ret = 1;
		goto out;
	}

	ret = lstp_config_write_yaml(&cfg, output);
	lstp_config_free(&cfg);
	if (ret) {
		fprintf(stderr, "error: YAML write failed: %s\n", strerror(-ret));
		ret = 1;
		goto out;
	}
	lstp_config_debug("lstp_config: wrote %s\n", output);
	ret = 0;

out:
	lstp_usb_close(usb);
restore_driver:
	if (prepared && had_main_driver) {
		lstp_config_debug("lstp_config: restoring lstp driver\n");
		if (lstp_main_driver_bind(dev.interface_id))
			fprintf(stderr, "warning: failed to restore lstp driver\n");
	}
	return ret;
}
