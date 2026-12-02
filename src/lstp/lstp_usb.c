/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

#include "lstp_config.h"

#include <errno.h>
#include <libgen.h>
#include <libusb-1.0/libusb.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Enable verbose logging (-d). Not thread-safe; set once at startup. */
static bool lstp_cfg_debug_enabled;

void lstp_config_set_debug(bool enable)
{
	lstp_cfg_debug_enabled = enable;
}

/* Log to stderr when debug enabled (no prefix). */

void lstp_config_debug(const char *fmt, ...)
{
	va_list ap;

	if (!lstp_cfg_debug_enabled)
		return;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* Log to stderr with "lstp_config: " prefix when debug enabled. */

void lstp_config_dbg(const char *fmt, ...)
{
	va_list ap;

	if (!lstp_cfg_debug_enabled)
		return;
	fprintf(stderr, "lstp_config: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* Read hex uint16 from sysfs path; returns 0 or negative errno/-EIO. */

static int sysfs_read_hex16(const char *path, uint16_t *out)
{
	FILE *f;
	unsigned v;

	f = fopen(path, "r");
	if (!f)
		return -errno;
	if (fscanf(f, "%x", &v) != 1) {
		fclose(f);
		return -EIO;
	}
	fclose(f);
	*out = (uint16_t)v;
	return 0;
}

/* Read hex uint8 from sysfs path; returns 0 or negative errno/-EIO. */

static int sysfs_read_hex8(const char *path, uint8_t *out)
{
	FILE *f;
	unsigned v;

	f = fopen(path, "r");
	if (!f)
		return -errno;
	if (fscanf(f, "%x", &v) != 1) {
		fclose(f);
		return -EIO;
	}
	fclose(f);
	*out = (uint8_t)v;
	return 0;
}

/* Write string to sysfs control file; returns 0 or negative errno. */

static int sysfs_write(const char *path, const char *val)
{
	FILE *f;

	f = fopen(path, "w");
	if (!f)
		return -errno;
	if (fprintf(f, "%s", val) < 0) {
		fclose(f);
		return -errno;
	}
	fclose(f);
	return 0;
}

/* Copy USB device portion of interface_id (before ':') into dev. */

static int device_name_from_interface(const char *interface_id, char *dev, size_t dev_len)
{
	const char *colon = strchr(interface_id, ':');
	size_t n;

	if (!interface_id || !interface_id[0] || !colon)
		return -EINVAL;

	n = (size_t)(colon - interface_id);
	if (n >= dev_len)
		return -ENAMETOOLONG;

	memcpy(dev, interface_id, n);
	dev[n] = '\0';
	return 0;
}

/* True when interface class/subclass/protocol match LSTP (0xff/0x3f/0x01). */

static bool is_lstp_interface_sysfs(const char *interface_id)
{
	char path[LSTP_SYSFS_PATH_MAX];
	uint8_t cls, sub, proto;

	snprintf(path, sizeof(path), "%s/%s/bInterfaceClass", LSTP_USB_SYSFS_DEVICES, interface_id);
	if (sysfs_read_hex8(path, &cls))
		return false;
	snprintf(path, sizeof(path), "%s/%s/bInterfaceSubClass", LSTP_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &sub))
		return false;
	snprintf(path, sizeof(path), "%s/%s/bInterfaceProtocol", LSTP_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &proto))
		return false;

	return cls == LSTP_USB_CLASS && sub == LSTP_USB_SUBCLASS && proto == LSTP_USB_PROTOCOL;
}

/* Fill lstp_usb_identity from sysfs; -ENODEV if not LSTP-compatible. */

static int fill_identity(const char *interface_id, struct lstp_usb_identity *out)
{
	char dev[LSTP_INTERFACE_ID_MAX];
	char path[LSTP_SYSFS_PATH_MAX];
	int ret;

	if (!interface_id || !interface_id[0] || !out)
		return -EINVAL;
	if (!is_lstp_interface_sysfs(interface_id))
		return -ENODEV;
	if (strlen(interface_id) >= LSTP_INTERFACE_ID_MAX)
		return -ENAMETOOLONG;

	strncpy(out->interface_id, interface_id, LSTP_INTERFACE_ID_MAX);
	out->interface_id[LSTP_INTERFACE_ID_MAX - 1] = '\0';

	ret = device_name_from_interface(interface_id, dev, sizeof(dev));
	if (ret)
		return ret;

	snprintf(path, sizeof(path), "%s/%s/idVendor", LSTP_USB_SYSFS_DEVICES, dev);
	if (sysfs_read_hex16(path, &out->vid))
		return -EIO;

	snprintf(path, sizeof(path), "%s/%s/idProduct", LSTP_USB_SYSFS_DEVICES, dev);
	if (sysfs_read_hex16(path, &out->pid))
		return -EIO;

	snprintf(path, sizeof(path), "%s/%s/bInterfaceNumber", LSTP_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &out->interface_num))
		return -EIO;

	return 0;
}

/* Write interface id to driver bind/unbind sysfs node. */

static int driver_sysfs_write(const char *driver_dir, const char *iface, const char *op)
{
	char path[LSTP_SYSFS_PATH_MAX];

	snprintf(path, sizeof(path), "%s/%s", driver_dir, op);

	return sysfs_write(path, iface);
}

/* Classify kernel driver owning interface, or LSTP_DRV_NONE if unbound. */

enum lstp_bound_driver lstp_get_bound_driver(const char *interface_id)
{
	char path[LSTP_SYSFS_PATH_MAX];
	char link[LSTP_SYSFS_PATH_MAX];
	char driver_name[64];
	ssize_t n;

	if (!interface_id || !interface_id[0])
		return LSTP_DRV_NONE;

	snprintf(path, sizeof(path), "%s/%s/driver", LSTP_USB_SYSFS_DEVICES, interface_id);
	n = readlink(path, link, sizeof(link) - 1);
	if (n < 0)
		return LSTP_DRV_NONE;
	link[n] = '\0';

	strncpy(driver_name, link, sizeof(driver_name) - 1);
	driver_name[sizeof(driver_name) - 1] = '\0';

	if (strcmp(basename(driver_name), "lstp") == 0)
		return LSTP_DRV_MAIN;

	return LSTP_DRV_BLOCKING;
}

/* Validate usb_path and populate lstp_usb_identity from sysfs. */

int lstp_discover(const char *usb_path, struct lstp_usb_identity *out)
{
	int ret;

	if (!out)
		return -EINVAL;
	if (!usb_path || !usb_path[0])
		return -EINVAL;

	ret = fill_identity(usb_path, out);
	if (ret)
		return ret;

	lstp_config_debug("lstp_config: using interface %s\n", out->interface_id);
	return 0;
}

/* Unbind lstp when bound; sets had_main_driver for restore on exit. */

int lstp_prepare_for_userspace(const char *interface_id, bool *had_main_driver)
{
	enum lstp_bound_driver owner;
	int ret;

	if (!interface_id || !had_main_driver)
		return -EINVAL;

	*had_main_driver = false;
	owner = lstp_get_bound_driver(interface_id);
	lstp_config_debug("lstp_config: prepare: interface %s current driver owner=%d\n",
			  interface_id, (int)owner);

	if (owner == LSTP_DRV_BLOCKING)
		return -EBUSY;

	if (owner == LSTP_DRV_MAIN) {
		lstp_config_debug("lstp_config: prepare: unbinding lstp driver\n");
		ret = lstp_main_driver_unbind(interface_id);
		if (ret)
			return ret;
		*had_main_driver = true;
	}

	return 0;
}

/* Unbind lstp kernel driver from interface_id. */

int lstp_main_driver_unbind(const char *interface_id)
{
	return driver_sysfs_write(LSTP_DRIVER_SYSFS_LSTP, interface_id, "unbind");
}

/* Re-bind lstp kernel driver after userspace session. */

int lstp_main_driver_bind(const char *interface_id)
{
	return driver_sysfs_write(LSTP_DRIVER_SYSFS_LSTP, interface_id, "bind");
}

/* True when LSTP header bit 7 marks a response packet. */

static bool lstp_is_response(uint8_t cmd_status)
{
	return (cmd_status & 0x80) != 0;
}

/* Build sysfs device name (bus-port.port...) from libusb device. */

static int format_usb_sysfs_devname(libusb_device *dev, char *buf, size_t len)
{
	uint8_t ports[16];
	int n = libusb_get_port_numbers(dev, ports, sizeof(ports));
	int bus = libusb_get_bus_number(dev);
	int pos;
	unsigned int i;

	if (n < 0)
		return lstp_libusb_err(n);
	if (!len)
		return -EINVAL;

	pos = snprintf(buf, len, "%d", bus);
	if (pos < 0 || (size_t)pos >= len)
		return -ENAMETOOLONG;

	for (i = 0; i < (unsigned int)n; i++) {
		int w = snprintf(buf + pos, len - (size_t)pos, i == 0 ? "-%u" : ".%u", ports[i]);

		if (w < 0 || (size_t)w >= len - (size_t)pos)
			return -ENAMETOOLONG;
		pos += w;
	}
	return 0;
}

/* Copy device portion of interface_id into devname (best-effort). */

static void interface_device_name(const char *interface_id, char *devname, size_t len)
{
	const char *colon = strchr(interface_id, ':');

	if (!interface_id || !interface_id[0]) {
		if (len)
			devname[0] = '\0';
		return;
	}
	if (!colon) {
		strncpy(devname, interface_id, len);
	} else {
		size_t n = (size_t)(colon - interface_id);

		if (n >= len)
			n = len - 1;
		memcpy(devname, interface_id, n);
		devname[n] = '\0';
	}
	if (len)
		devname[len - 1] = '\0';
}

/* Locate bulk IN/OUT endpoints and RX size for LSTP interface number. */

static int discover_endpoints(libusb_device_handle *handle, int interface_num, uint8_t *ep_out,
			      uint8_t *ep_in, size_t *bulk_rx_size)
{
	libusb_device *dev = libusb_get_device(handle);
	struct libusb_config_descriptor *cfg;
	const struct libusb_interface *interface;
	const struct libusb_interface_descriptor *alt;
	int ret;
	unsigned int i, j, k;
	bool have_out = false, have_in = false;

	ret = libusb_get_active_config_descriptor(dev, &cfg);
	if (ret)
		return lstp_libusb_err(ret);

	/* Match interface_num across all altsettings; collect bulk IN/OUT endpoints. */
	for (i = 0; i < cfg->bNumInterfaces; i++) {
		interface = &cfg->interface[i];
		for (j = 0; j < (unsigned int)interface->num_altsetting; j++) {
			alt = &interface->altsetting[j];
			if ((int)alt->bInterfaceNumber != interface_num)
				continue;

			if (alt->bNumEndpoints != LSTP_USB_NUM_ENDPOINTS)
				continue;

			for (k = 0; k < alt->bNumEndpoints; k++) {
				const struct libusb_endpoint_descriptor *ep = &alt->endpoint[k];
				uint8_t addr = ep->bEndpointAddress;

				if ((ep->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
				    LIBUSB_TRANSFER_TYPE_BULK)
					continue;

				if (addr & LIBUSB_ENDPOINT_IN) {
					*ep_in = addr;
					*bulk_rx_size = ep->wMaxPacketSize;
					if (*bulk_rx_size > LSTP_USB_EP_MAX_SIZE)
						*bulk_rx_size = LSTP_USB_EP_MAX_SIZE;
					have_in = true;
				} else {
					*ep_out = addr;
					have_out = true;
				}
			}
		}
	}

	libusb_free_config_descriptor(cfg);

	if (!have_out || !have_in)
		return -ENOENT;
	if (*bulk_rx_size < LSTP_USB_EP_MIN_SIZE)
		return -EINVAL;
	return 0;
}

/* Open libusb handle for vid/pid, optionally matching sysfs topology. */

static libusb_device_handle *open_matching_device(libusb_context *libctx, uint16_t vid,
						  uint16_t pid, const char *interface_id)
{
	libusb_device **list = NULL;
	libusb_device_handle *handle = NULL;
	char want_dev[LSTP_INTERFACE_ID_MAX];
	ssize_t n;
	int ret;
	ssize_t i;

	interface_device_name(interface_id, want_dev, sizeof(want_dev));

	n = libusb_get_device_list(libctx, &list);
	if (n < 0)
		return NULL;

	for (i = 0; i < n; i++) {
		struct libusb_device_descriptor desc;
		char devname[LSTP_INTERFACE_ID_MAX];

		if (libusb_get_device_descriptor(list[i], &desc))
			continue;
		if (desc.idVendor != vid || desc.idProduct != pid)
			continue;

		if (want_dev[0]) {
			if (format_usb_sysfs_devname(list[i], devname, sizeof(devname)))
				continue;
			if (strcmp(devname, want_dev) != 0)
				continue;
		}

		ret = libusb_open(list[i], &handle);
		if (!ret)
			break;
		handle = NULL;
	}

	libusb_free_device_list(list, 1);
	return handle;
}

static void drain_bulk_in(struct lstp_usb_ctx *ctx);

/* Monotonic milliseconds for deadlines. */

static uint64_t monotonic_cntr_ms_gettime(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/*
 * Read bulk IN until one complete LSTP packet of any type is assembled.
 * Returns -ETIMEDOUT once deadline (monotonic_cntr_ms_gettime) passes.
 */

static int lstp_usb_recv_one_packet(struct lstp_usb_ctx *ctx, uint8_t *rx, size_t rx_cap,
				    size_t *pkt_len, uint64_t deadline)
{
	struct lstp_header *hdr;
	size_t received = 0;
	size_t need;
	int transferred = 0;
	int ret;

	for (;;) {
		uint64_t now = monotonic_cntr_ms_gettime();

		if (received >= rx_cap)
			return -EMSGSIZE;
		if (now >= deadline)
			return -ETIMEDOUT;

		transferred = 0;
		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_in, rx + received,
					   (int)(rx_cap - received), &transferred,
					   (unsigned int)(deadline - now));

		if (ret)
			return lstp_libusb_err(ret);
		if (transferred <= 0)
			return -EIO;

		received += (size_t)transferred;

		if (received < sizeof(*hdr))
			continue;

		hdr = (struct lstp_header *)rx;
		need = sizeof(*hdr) + lstp_le16((const uint8_t *)&hdr->length);
		if (need > rx_cap)
			return -EMSGSIZE;
		if (received >= need)
			break;
	}

	*pkt_len = need;
	return 0;
}

/*
 * Read bulk IN until a channel-0 response arrives. Every other packet
 * (unsolicited IRQ/log packets from any channel, and any response-type
 * packet on a data channel) that interleaves with the response is dropped,
 * not treated as errors. The
 * deadline covers the whole wait, so IRQ traffic cannot extend it.
 */

static int lstp_usb_recv_packet(struct lstp_usb_ctx *ctx, uint8_t *rx, size_t rx_cap,
				size_t *pkt_len)
{
	uint64_t deadline = monotonic_cntr_ms_gettime() + LSTP_USB_RESPONSE_TIMEOUT_MS;
	struct lstp_header *hdr = (struct lstp_header *)rx;
	int ret;

	for (;;) {
		ret = lstp_usb_recv_one_packet(ctx, rx, rx_cap, pkt_len, deadline);
		if (ret)
			return ret;

		/* A channel-0 response ends the wait; any other packet is dropped. */
		if (hdr->ch_id == LSTP_CH0_ID && lstp_is_response(hdr->cmd_status))
			return 0;

		lstp_config_dbg("rx: dropped IRQ packet ch=%u cmd_status=0x%02x len=%zu\n",
				hdr->ch_id, hdr->cmd_status, *pkt_len);
	}
}

/*
 * LSTP request/response on bulk OUT/IN via channel 0.
 * Builds request in tx, reads full response packet into rx.
 * On failure or bad status, drains stale IN data before returning.
 * Retries transient USB errors; sets *payload_len and optional *lstp_status_out.
 */

static int lstp_usb_exchange(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint8_t cmd, const void *req,
			     uint16_t req_len, uint8_t *rx, size_t rx_cap, size_t *payload_len,
			     uint8_t *lstp_status_out)
{
	uint8_t tx[LSTP_USB_EP_MAX_SIZE];
	size_t tx_len = sizeof(struct lstp_header) + req_len;
	size_t pkt_len = 0;
	unsigned int attempt;
	int transferred = 0;
	int ret;
	struct lstp_header *hdr;
	size_t plen;
	uint8_t status;

	if (!ctx || !ctx->handle || !rx || !payload_len || tx_len > sizeof(tx))
		return -EINVAL;
	if (req_len && !req)
		return -EINVAL;
	if (rx_cap < sizeof(struct lstp_header))
		return -EINVAL;
	if (lstp_status_out)
		*lstp_status_out = LSTP_STATUS_NONE;

	hdr = (struct lstp_header *)tx;
	hdr->ch_id = ch_id;
	hdr->cmd_status = cmd & 0x7f;
	hdr->length = 0;
	lstp_put_le16((uint8_t *)&hdr->length, req_len);
	if (req_len)
		memcpy(tx + sizeof(*hdr), req, req_len);

	ret = -ETIMEDOUT;
	for (attempt = 0; attempt < LSTP_USB_EXCHANGE_RETRIES; attempt++) {
		if (attempt > 0) {
			lstp_config_dbg("exchange: retry %u after %s\n", attempt, strerror(-ret));
			drain_bulk_in(ctx);
		}

		transferred = 0;
		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_out, tx, (int)tx_len, &transferred,
					   LSTP_USB_TIMEOUT_MS);
		if (ret) {
			ret = lstp_libusb_err(ret);
		} else if (transferred != (int)tx_len) {
			ret = -EIO;
		} else {
			ret = lstp_usb_recv_packet(ctx, rx, rx_cap, &pkt_len);
		}

		if (!ret)
			break;
		if (!lstp_usb_error_retriable(ret))
			break;
	}

	if (ret) {
		drain_bulk_in(ctx);
		return ret;
	}

	/* Already checked for only Channel-0 responses*/
	hdr = (struct lstp_header *)rx;

	status = hdr->cmd_status & 0x7f;
	if (lstp_status_out)
		*lstp_status_out = status;
	ret = lstp_status_to_errno(status);
	if (ret) {
		drain_bulk_in(ctx);
		return ret;
	}

	plen = lstp_le16((const uint8_t *)&hdr->length);
	if (sizeof(struct lstp_header) + plen > pkt_len)
		return -EIO;

	*payload_len = plen;
	return 0;
}

/* Max READ_CONFIG payload bytes per chunk for this session. */

size_t lstp_usb_read_chunk_max(const struct lstp_usb_ctx *ctx)
{
	size_t max_chunk;

	if (!ctx)
		return 0;
	max_chunk = ctx->bulk_rx_size - sizeof(struct lstp_header) -
		    sizeof(struct lstp_read_config_resp);
	if (max_chunk > LSTP_READ_CONFIG_MAX)
		max_chunk = LSTP_READ_CONFIG_MAX;
	return max_chunk;
}

/* Max WRITE_CONFIG payload bytes per chunk for this session. */

size_t lstp_usb_write_chunk_max(const struct lstp_usb_ctx *ctx)
{
	size_t max_chunk;

	if (!ctx)
		return 0;
	max_chunk = ctx->bulk_rx_size - sizeof(struct lstp_header) -
		    sizeof(struct lstp_write_config_req);
	if (max_chunk > 0xffff)
		max_chunk = 0xffff;
	return max_chunk;
}

/* True when USB errno is worth retrying in exchange loop. */

bool lstp_usb_error_retriable(int err)
{
	return err == -ETIMEDOUT || err == -EIO;
}

/* One READ_CONFIG; returns malloc'd payload (caller frees). */

static int read_config_once(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint16_t offset,
			    uint16_t read_len, uint8_t **out, size_t *out_len,
			    uint8_t *lstp_status_out)
{
	uint8_t req[sizeof(struct lstp_read_config_req)];
	uint8_t rx[LSTP_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	size_t cap;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !out || !out_len)
		return -EINVAL;

	cap = ctx->bulk_rx_size;
	if (cap > sizeof(rx))
		cap = sizeof(rx);

	req[0] = ch_id;
	lstp_put_le16(req + 1, offset);
	lstp_put_le16(req + 3, read_len);

	ret = lstp_usb_exchange(ctx, LSTP_CH0_ID, LSTP_CH0_CMD_READ_CONFIG, req, sizeof(req), rx,
				cap, &payload_len, &lstp_status);
	if (lstp_status_out)
		*lstp_status_out = lstp_status;
	if (ret)
		return ret;

	*out = malloc(payload_len);
	if (!*out)
		return -ENOMEM;
	memcpy(*out, rx + sizeof(struct lstp_header), payload_len);
	*out_len = payload_len;
	return 0;
}

/*
 * READ_CONFIG with chunk sizing; legacy read-all fallback at offset 0 on -EIO.
 * Legacy removal: delete the offset-0 retry below and remove
 * LSTP_DEPRECATED_READ_CONFIG_MAX once all supported firmware accepts sized
 * reads.
 * Sets out/out_len to malloc'd payload.
 */

int lstp_usb_read_config(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint16_t offset,
			 uint16_t read_len, uint8_t **out, size_t *out_len,
			 uint8_t *lstp_status_out)
{
	size_t max_chunk;
	uint16_t try_len;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !out || !out_len)
		return -EINVAL;

	max_chunk = lstp_usb_read_chunk_max(ctx);
	if (read_len && read_len <= max_chunk)
		try_len = read_len;
	else
		try_len = LSTP_DEPRECATED_READ_CONFIG_MAX;

	ret = read_config_once(ctx, ch_id, offset, try_len, out, out_len, &lstp_status);
	if (lstp_status_out)
		*lstp_status_out = lstp_status;
	if (!ret)
		return 0;

	/* Legacy fallback: old firmware rejects sized reads at offset 0. */
	if (offset == 0 && try_len != LSTP_DEPRECATED_READ_CONFIG_MAX && ret == -EIO) {
		ret = read_config_once(ctx, ch_id, offset, LSTP_DEPRECATED_READ_CONFIG_MAX, out,
				       out_len, &lstp_status);
		if (lstp_status_out)
			*lstp_status_out = lstp_status;
	}
	return ret;
}

/* One WRITE_CONFIG chunk; rejects oversize chunk_len. */

int lstp_usb_write_config(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint16_t offset, uint8_t ch_type,
			  uint8_t ch_flags, const char *name, const uint8_t *config_chunk,
			  uint16_t chunk_len, uint8_t *lstp_status_out)
{
	uint8_t req[LSTP_USB_EP_MAX_SIZE];
	struct lstp_write_config_req *wreq;
	size_t hdr_len = sizeof(struct lstp_write_config_req);
	size_t req_len;
	size_t max_chunk;
	uint8_t rx[LSTP_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !name)
		return -EINVAL;

	max_chunk = lstp_usb_write_chunk_max(ctx);
	if (chunk_len > max_chunk)
		return -EINVAL;
	if (hdr_len + chunk_len > sizeof(req))
		return -EINVAL;

	wreq = (struct lstp_write_config_req *)req;
	wreq->target_ch_id = ch_id;
	lstp_put_le16((uint8_t *)&wreq->offset, offset);
	wreq->ch_type = ch_type;
	wreq->ch_flags = ch_flags;
	memset(wreq->ch_name, 0, sizeof(wreq->ch_name));
	{
		size_t n = strlen(name);

		if (n > LSTP_CH_NAME_LEN)
			n = LSTP_CH_NAME_LEN;
		memcpy(wreq->ch_name, name, n);
	}
	if (chunk_len && config_chunk)
		memcpy(req + hdr_len, config_chunk, chunk_len);

	req_len = hdr_len + chunk_len;

	ret = lstp_usb_exchange(ctx, LSTP_CH0_ID, LSTP_CH0_CMD_WRITE_CONFIG, req, (uint16_t)req_len,
				rx, sizeof(rx), &payload_len, &lstp_status);
	if (lstp_status_out)
		*lstp_status_out = lstp_status;
	return ret;
}

/* READ_CONFIG_MODE; unsupported sets supported_out false (YAML emits unknown). */

int lstp_usb_read_config_mode(struct lstp_usb_ctx *ctx, uint8_t *mode, uint8_t *lstp_status_out,
			      bool *supported_out)
{
	uint8_t rx[LSTP_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !mode)
		return -EINVAL;
	if (supported_out)
		*supported_out = true;

	ret = lstp_usb_exchange(ctx, LSTP_CH0_ID, LSTP_CH0_CMD_READ_CONFIG_MODE, NULL, 0, rx,
				sizeof(rx), &payload_len, &lstp_status);
	if (lstp_status_out)
		*lstp_status_out = lstp_status;
	if (ret) {
		if (ret == -EOPNOTSUPP) {
			lstp_config_dbg("read_config_mode: unsupported\n");
			if (supported_out)
				*supported_out = false;
			return 0;
		}
		return ret;
	}
	if (payload_len < 1)
		return -EIO;

	*mode = rx[sizeof(struct lstp_header)];
	if (!lstp_config_mode_valid(*mode))
		return -EINVAL;
	return 0;
}

/* WRITE_CONFIG_MODE (spec §4.1.2); irreversible when mode is locked/fused. */

int lstp_usb_write_config_mode(struct lstp_usb_ctx *ctx, uint8_t mode,
			       struct lstp_config_error *err)
{
	uint8_t req[1];
	uint8_t rx[LSTP_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx)
		return -EINVAL;
	if (!lstp_config_mode_valid(mode))
		return -EINVAL;
	if (err)
		lstp_config_error_init(err);

	req[0] = mode;
	lstp_config_dbg("write_config_mode: sending mode 0x%02x (%s)\n", mode,
			lstp_config_mode_str(mode));
	ret = lstp_usb_exchange(ctx, LSTP_CH0_ID, LSTP_CH0_CMD_WRITE_CONFIG_MODE, req, sizeof(req),
				rx, sizeof(rx), &payload_len, &lstp_status);
	if (err && ret) {
		err->err = ret;
		err->ch_id = 0;
		err->offset = 0;
		err->op = LSTP_CFG_OP_WRITE_CONFIG_MODE;
		err->lstp_status = lstp_status;
	}
	return ret;
}

/*
 * Discard stale bulk-IN packets. Bounded: stops
 * after LSTP_USB_DRAIN_QUIET_MS of silence or LSTP_USB_RESPONSE_TIMEOUT_MS in total,
 * so a device streaming IRQ packets cannot hold it forever.
 */

static void drain_bulk_in(struct lstp_usb_ctx *ctx)
{
	uint8_t buf[LSTP_USB_EP_MAX_SIZE];
	uint64_t hard_end = monotonic_cntr_ms_gettime() + LSTP_USB_RESPONSE_TIMEOUT_MS;
	unsigned int drained = 0;
	int ret;

	if (!ctx || !ctx->handle)
		return;

	libusb_clear_halt(ctx->handle, ctx->ep_in);

	for (;;) {
		int transferred = 0;

		if (monotonic_cntr_ms_gettime() >= hard_end) {
			lstp_config_dbg("drain: IN still active after %u ms, giving up\n",
					LSTP_USB_RESPONSE_TIMEOUT_MS);
			break;
		}

		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_in, buf, (int)ctx->bulk_rx_size,
					   &transferred, LSTP_USB_DRAIN_QUIET_MS);
		if (ret == LIBUSB_ERROR_TIMEOUT || transferred == 0)
			break;
		if (ret == LIBUSB_ERROR_PIPE) {
			libusb_clear_halt(ctx->handle, ctx->ep_in);
			continue;
		}
		if (ret)
			break;
		drained++;
	}

	if (drained)
		lstp_config_dbg("open: drained %u stale bulk IN packet(s)\n", drained);
}

/* Open libusb session, claim interface, drain stale IN data. Returns NULL on failure. */

struct lstp_usb_ctx *lstp_usb_open(const struct lstp_usb_identity *id)
{
	struct lstp_usb_ctx *ctx;
	int ret;

	if (!id || !id->interface_id[0])
		return NULL;

	ctx = calloc(1, sizeof(*ctx));
	if (!ctx)
		return NULL;

	ctx->vid = id->vid;
	ctx->pid = id->pid;
	ctx->interface_num = id->interface_num;
	ctx->bulk_rx_size = LSTP_USB_EP_MAX_SIZE;
	strncpy(ctx->interface_id, id->interface_id, sizeof(ctx->interface_id) - 1);
	ctx->interface_id[sizeof(ctx->interface_id) - 1] = '\0';
	lstp_config_dbg("open: vid=%04x pid=%04x interface=%s ifnum=%u\n", id->vid, id->pid,
			ctx->interface_id, ctx->interface_num);

	ret = libusb_init(&ctx->libctx);
	if (ret)
		goto fail;

	ctx->handle = open_matching_device(ctx->libctx, id->vid, id->pid, ctx->interface_id);
	if (!ctx->handle) {
		lstp_config_dbg("open: no matching libusb device for %s\n", ctx->interface_id);
		ret = -ENODEV;
		goto fail;
	}

	ret = discover_endpoints(ctx->handle, ctx->interface_num, &ctx->ep_out, &ctx->ep_in,
				 &ctx->bulk_rx_size);
	if (ret)
		goto fail;
	lstp_config_dbg("open: bulk out=0x%02x in=0x%02x rx_size=%zu\n", ctx->ep_out, ctx->ep_in,
			ctx->bulk_rx_size);

	ret = libusb_kernel_driver_active(ctx->handle, ctx->interface_num);
	if (ret < 0) {
		ret = lstp_libusb_err(ret);
		goto fail;
	}
	if (ret == 1) {
		ret = libusb_detach_kernel_driver(ctx->handle, ctx->interface_num);
		if (ret) {
			ret = lstp_libusb_err(ret);
			goto fail;
		}
		ctx->kernel_driver_detached = true;
	}

	ret = libusb_claim_interface(ctx->handle, ctx->interface_num);
	if (ret) {
		ret = lstp_libusb_err(ret);
		goto fail;
	}
	ctx->interface_claimed = true;

	drain_bulk_in(ctx);

	return ctx;

fail:
	lstp_usb_close(ctx);
	return NULL;
}

/* Release interface, reattach kernel driver if needed, free context. */

void lstp_usb_close(struct lstp_usb_ctx *ctx)
{
	if (!ctx)
		return;
	if (ctx->handle) {
		if (ctx->interface_claimed)
			libusb_release_interface(ctx->handle, ctx->interface_num);
		if (ctx->kernel_driver_detached)
			libusb_attach_kernel_driver(ctx->handle, ctx->interface_num);
		libusb_close(ctx->handle);
	}
	if (ctx->libctx)
		libusb_exit(ctx->libctx);
	free(ctx);
}
