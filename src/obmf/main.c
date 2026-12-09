/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "obmf_config.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Print CLI usage to stderr. */

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [options]\n"
		"  -u, --usb-path PATH   Required sysfs interface id (e.g. 1-1.1:1.2)\n"
		"  -r, --read [FILE]     Read config from device and write YAML\n"
		"                        (default FILE: <device name>.yaml,\n"
		"                        e.g. device name MY_BOARD_A00 -> MY_BOARD_A00.yaml)\n"
		"  -w, --write FILE      Write mode: load YAML and apply it to the device\n"
		"  -y, --yes             With --write: skip confirmation for device.commit_lock\n"
		"  -d, --debug           Verbose progress and protocol logging\n"
		"  -h, --help            Show this help\n"
		"\n"
		"Either --read or --write is required (no default mode).\n"
		"\n"
		"Read: unbinds obmf, reads Channel 0 and each supported channel over libusb,\n"
		"writes YAML, then restores Driver=obmf if it was bound at start.\n"
		"\n"
		"Write: validates YAML first, then unbinds obmf, checks each channel against the\n"
		"device, writes and applies each channel (runtime only), read-back verify, then\n"
		"commits to persistent storage and locks only when device.commit_lock is true\n"
		"(with confirmation unless -y), then restores obmf driver if it was bound at start.\n"
		"A device.vendor_config block (optional) writes vendor bytes into the Channel 0\n"
		"vendor region when its usb_id matches the connected hub, and is skipped otherwise.\n",
		prog);
}

/*
 * Derive default output filename stem from the device name, used whole
 * (MY_BOARD_A00 -> MY_BOARD_A00). Writes into buf; no-op when buf/len invalid, and
 * leaves buf empty when the name is empty or contains '/'.
 */

static void device_output_basename(const char *device_name, char *buf, size_t len)
{
	size_t n;

	if (!buf || !len)
		return;
	if (!device_name || !device_name[0]) {
		buf[0] = '\0';
		return;
	}

	n = strlen(device_name);
	if (n >= len)
		n = len - 1;
	memcpy(buf, device_name, n);
	buf[n] = '\0';

	/* The name comes from the device; it must not be able to choose a directory. */
	if (strchr(buf, '/'))
		buf[0] = '\0';
}

/*
 * Prompt before persisting and locking config. Returns true only for y/Y.
 * Non-interactive stdin (EOF) is treated as no.
 */

static bool confirm_commit_lock(unsigned int nchannels)
{
	char buf[16];

	fprintf(stderr,
		"Write %u item(s) (Channel 0 and/or channels) to persistent storage and "
		"permanently lock them? This cannot be undone. Proceed [y/N] ",
		nchannels);
	fflush(stderr);
	if (!fgets(buf, sizeof(buf), stdin))
		return false;
	return buf[0] == 'y' || buf[0] == 'Y';
}

/*
 * CLI entry: discover interface, unbind driver, read or write config over USB.
 * Write path validates YAML before touching USB. Restores obmf driver on exit.
 */

int main(int argc, char **argv)
{
	const char *usb_path = NULL;
	const char *read_arg = NULL;
	const char *write_arg = NULL;
	char default_output[OBMF_DEVICE_NAME_LEN + 8];
	char output_base[OBMF_DEVICE_NAME_LEN + 1];
	const char *output;
	bool read_mode = false;
	bool debug = false;
	bool assume_yes = false;
	bool prepared = false;
	bool had_main_driver = false;
	bool write_loaded = false;
	struct obmf_usb_identity dev;
	struct obmf_config cfg;
	struct obmf_config readback;
	struct obmf_config_error cfg_err;
	struct obmf_usb_ctx *usb = NULL;
	unsigned int verify_mismatches;
	unsigned int lock_channels = 0;
	unsigned int channel_id;
	int ret, c;

	memset(&dev, 0, sizeof(dev));

	static const struct option opts[] = {
		{ "usb-path", required_argument, NULL, 'u' },
		{ "read", optional_argument, NULL, 'r' },
		{ "write", required_argument, NULL, 'w' },
		{ "yes", no_argument, NULL, 'y' },
		{ "debug", no_argument, NULL, 'd' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};

	while ((c = getopt_long(argc, argv, "u:r::w:ydh", opts, NULL)) != -1) {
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
			assume_yes = true;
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

	obmf_config_set_debug(debug);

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

	if (assume_yes && !write_arg) {
		fprintf(stderr, "error: -y/--yes is only valid with --write\n");
		usage(argv[0]);
		return 1;
	}

	obmf_config_init(&cfg);
	obmf_config_error_init(&cfg_err);

	if (write_arg) {
		ret = obmf_config_read_yaml(&cfg, write_arg);
		if (ret) {
			if (ret != -EPERM)
				fprintf(stderr, "error: YAML read failed: %s\n", strerror(-ret));
			obmf_config_free(&cfg);
			return 1;
		}
		write_loaded = true;
		obmf_config_debug("obmf_config: loaded and validated %s\n", write_arg);

		if (cfg.device.lock_request)
			lock_channels++;
		for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
			if (cfg.channels[channel_id].present &&
			    cfg.channels[channel_id].lock_request)
				lock_channels++;
		}
		if (cfg.commit_lock && !lock_channels) {
			fprintf(stderr,
				"error: device.commit_lock is true but neither the device nor any channel has lock_request: true\n");
			obmf_config_free(&cfg);
			return 1;
		}
		if (!cfg.commit_lock && lock_channels)
			fprintf(stderr,
				"warning: lock_request is ignored because device.commit_lock is false\n");

		if (cfg.commit_lock && !assume_yes && !confirm_commit_lock(lock_channels)) {
			fprintf(stderr, "obmf_config: write cancelled\n");
			obmf_config_free(&cfg);
			return 1;
		}
	}

	ret = obmf_discover(usb_path, &dev);
	if (ret) {
		if (ret == -EINVAL)
			fprintf(stderr, "error: invalid or missing --usb-path\n");
		else if (ret == -ENODEV)
			fprintf(stderr, "error: interface %s is not OBMF-compatible\n", usb_path);
		else
			fprintf(stderr, "error: discover failed: %s\n", strerror(-ret));
		if (write_loaded)
			obmf_config_free(&cfg);
		return 1;
	}

	obmf_config_debug("obmf_config: OBMF interface: %s (vid=%04x pid=%04x if=%u)\n",
			  dev.interface_id, dev.vid, dev.pid, dev.interface_num);

	if (cfg.vendor.present && !obmf_vendor_config_matches(&cfg.vendor, dev.vid, dev.pid)) {
		fprintf(stderr,
			"info: vendor_config is for USB %04x:%04x, the connected hub is %04x:%04x; skipping vendor_config\n",
			cfg.vendor.usb_id.vid, cfg.vendor.usb_id.pid, dev.vid, dev.pid);
		cfg.vendor.present = false;
	}

	ret = obmf_prepare_for_userspace(dev.interface_id, &had_main_driver);
	if (!ret)
		prepared = true;
	if (ret) {
		if (ret == -EBUSY)
			fprintf(stderr,
				"error: interface is bound to a non-obmf USB driver; unbind or use obmf first\n");
		else
			fprintf(stderr, "error: driver prepare failed: %s\n", strerror(-ret));
		if (write_loaded)
			obmf_config_free(&cfg);
		return 1;
	}

	usb = obmf_usb_open(&dev);
	if (!usb) {
		fprintf(stderr, "error: USB open failed\n");
		ret = 1;
		goto restore_driver;
	}

	if (write_arg) {
		ret = obmf_usb_write_all_channels(usb, &cfg, &cfg_err);
		if (ret) {
			obmf_config_error_print(&cfg_err, stderr);
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}
		obmf_config_debug("obmf_config: write complete\n");

		obmf_config_init(&readback);
		obmf_config_error_init(&cfg_err);
		ret = obmf_usb_read_all_channels(usb, &readback, &cfg_err);
		if (ret) {
			obmf_config_error_print(&cfg_err, stderr);
			fprintf(stderr, "obmf_config: write verify read-back failed\n");
			obmf_config_free(&readback);
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}

		verify_mismatches = obmf_config_compare_written(&cfg, &readback, stderr);
		obmf_config_free(&readback);
		if (verify_mismatches) {
			fprintf(stderr,
				"obmf_config: write verify failed (%u mismatch(es); config may differ on device)\n",
				verify_mismatches);
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}

		/*
		 * Reads return the applied value, and write_all has applied Channel 0, so this
		 * checks the applied vendor blob, like the device name above.
		 */
		obmf_config_error_init(&cfg_err);
		ret = obmf_usb_verify_vendor_config(usb, &cfg, stderr, &verify_mismatches,
						    &cfg_err);
		if (ret) {
			obmf_config_error_print(&cfg_err, stderr);
			fprintf(stderr, "obmf_config: vendor_config verify read-back failed\n");
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}
		if (verify_mismatches) {
			fprintf(stderr,
				"obmf_config: write verify failed (%u vendor_config mismatch(es); config may differ on device)\n",
				verify_mismatches);
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}
		obmf_config_debug("obmf_config: write verify OK\n");

		if (cfg.commit_lock) {
			obmf_config_error_init(&cfg_err);
			ret = obmf_usb_commit_lock(usb, &cfg, &cfg_err);
			if (ret) {
				obmf_config_error_print(&cfg_err, stderr);
				fprintf(stderr,
					"obmf_config: config was applied but the commit (lock) failed\n");
				obmf_config_free(&cfg);
				ret = 1;
				goto out;
			}
			obmf_config_debug("obmf_config: device config committed and locked\n");
		}

		obmf_config_free(&cfg);
		ret = 0;
		goto out;
	}

	ret = obmf_usb_read_all_channels(usb, &cfg, &cfg_err);
	if (ret) {
		obmf_config_error_print(&cfg_err, stderr);
		obmf_config_free(&cfg);
		ret = 1;
		goto out;
	}

	obmf_config_error_init(&cfg_err);
	ret = obmf_usb_read_vendor_config(usb, &cfg, dev.vid, dev.pid, &cfg_err);
	if (ret) {
		obmf_config_error_print(&cfg_err, stderr);
		fprintf(stderr,
			"warning: could not read the vendor region; vendor_config is not written\n");
	}

	if (read_arg) {
		output = read_arg;
	} else if (cfg.device.name[0]) {
		device_output_basename(cfg.device.name, output_base, sizeof(output_base));
		if (!output_base[0]) {
			fprintf(stderr,
				"error: device has no usable name; specify -r/--read FILE\n");
			obmf_config_free(&cfg);
			ret = 1;
			goto out;
		}
		snprintf(default_output, sizeof(default_output), "%s.yaml", output_base);
		output = default_output;
	} else {
		fprintf(stderr, "error: device has no name; specify -r/--read FILE\n");
		obmf_config_free(&cfg);
		ret = 1;
		goto out;
	}

	ret = obmf_config_write_yaml(&cfg, output);
	obmf_config_free(&cfg);
	if (ret) {
		fprintf(stderr, "error: YAML write failed: %s\n", strerror(-ret));
		ret = 1;
		goto out;
	}
	obmf_config_debug("obmf_config: wrote %s\n", output);
	ret = 0;

out:
	obmf_usb_close(usb);
restore_driver:
	if (prepared && had_main_driver) {
		obmf_config_debug("obmf_config: restoring obmf driver\n");
		if (obmf_main_driver_bind(dev.interface_id)) {
			fprintf(stderr, "warning: failed to restore obmf driver\n");
			ret = 1;
		}
	}
	return ret;
}
