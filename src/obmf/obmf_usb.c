/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

#include "obmf_config.h"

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
static bool obmf_cfg_debug_enabled;

void obmf_config_set_debug(bool enable)
{
	obmf_cfg_debug_enabled = enable;
}

/* Log to stderr when debug enabled (no prefix). */

void obmf_config_debug(const char *fmt, ...)
{
	va_list ap;

	if (!obmf_cfg_debug_enabled)
		return;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* Log to stderr with "obmf_config: " prefix when debug enabled. */

void obmf_config_dbg(const char *fmt, ...)
{
	va_list ap;

	if (!obmf_cfg_debug_enabled)
		return;
	fprintf(stderr, "obmf_config: ");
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
	if (fclose(f) == EOF)
		return -errno;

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

/* True when interface class/subclass/protocol match OBMF-ICP (0xef/0x09/0x01). */

static bool is_obmf_interface_sysfs(const char *interface_id)
{
	char path[OBMF_SYSFS_PATH_MAX];
	uint8_t cls, sub, proto;

	snprintf(path, sizeof(path), "%s/%s/bInterfaceClass", OBMF_USB_SYSFS_DEVICES, interface_id);
	if (sysfs_read_hex8(path, &cls))
		return false;
	snprintf(path, sizeof(path), "%s/%s/bInterfaceSubClass", OBMF_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &sub))
		return false;
	snprintf(path, sizeof(path), "%s/%s/bInterfaceProtocol", OBMF_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &proto))
		return false;

	return cls == OBMF_USB_CLASS && sub == OBMF_USB_SUBCLASS && proto == OBMF_USB_PROTOCOL;
}

/* Fill obmf_usb_identity from sysfs; -ENODEV if not OBMF-compatible. */

static int fill_identity(const char *interface_id, struct obmf_usb_identity *out)
{
	char dev[OBMF_INTERFACE_ID_MAX];
	char path[OBMF_SYSFS_PATH_MAX];
	int ret;

	if (!interface_id || !interface_id[0] || !out)
		return -EINVAL;
	if (!is_obmf_interface_sysfs(interface_id))
		return -ENODEV;
	if (strlen(interface_id) >= OBMF_INTERFACE_ID_MAX)
		return -ENAMETOOLONG;

	strncpy(out->interface_id, interface_id, OBMF_INTERFACE_ID_MAX);
	out->interface_id[OBMF_INTERFACE_ID_MAX - 1] = '\0';

	ret = device_name_from_interface(interface_id, dev, sizeof(dev));
	if (ret)
		return ret;

	snprintf(path, sizeof(path), "%s/%s/idVendor", OBMF_USB_SYSFS_DEVICES, dev);
	if (sysfs_read_hex16(path, &out->vid))
		return -EIO;

	snprintf(path, sizeof(path), "%s/%s/idProduct", OBMF_USB_SYSFS_DEVICES, dev);
	if (sysfs_read_hex16(path, &out->pid))
		return -EIO;

	snprintf(path, sizeof(path), "%s/%s/bInterfaceNumber", OBMF_USB_SYSFS_DEVICES,
		 interface_id);
	if (sysfs_read_hex8(path, &out->interface_num))
		return -EIO;

	return 0;
}

/* Write interface id to driver bind/unbind sysfs node. */

static int driver_sysfs_write(const char *driver_dir, const char *iface, const char *op)
{
	char path[OBMF_SYSFS_PATH_MAX];

	snprintf(path, sizeof(path), "%s/%s", driver_dir, op);

	return sysfs_write(path, iface);
}

/* Classify kernel driver owning interface, or OBMF_DRV_NONE if unbound. */

enum obmf_bound_driver obmf_get_bound_driver(const char *interface_id)
{
	char path[OBMF_SYSFS_PATH_MAX];
	char link[OBMF_SYSFS_PATH_MAX];
	char driver_name[64];
	ssize_t n;

	if (!interface_id || !interface_id[0])
		return OBMF_DRV_NONE;

	snprintf(path, sizeof(path), "%s/%s/driver", OBMF_USB_SYSFS_DEVICES, interface_id);
	n = readlink(path, link, sizeof(link) - 1);
	if (n < 0)
		return OBMF_DRV_NONE;
	link[n] = '\0';

	strncpy(driver_name, link, sizeof(driver_name) - 1);
	driver_name[sizeof(driver_name) - 1] = '\0';

	if (strcmp(basename(driver_name), "obmf") == 0)
		return OBMF_DRV_MAIN;

	return OBMF_DRV_BLOCKING;
}

/* Validate usb_path and populate obmf_usb_identity from sysfs. */

int obmf_discover(const char *usb_path, struct obmf_usb_identity *out)
{
	int ret;

	if (!out)
		return -EINVAL;
	if (!usb_path || !usb_path[0])
		return -EINVAL;

	ret = fill_identity(usb_path, out);
	if (ret)
		return ret;

	obmf_config_debug("obmf_config: using interface %s\n", out->interface_id);
	return 0;
}

/* Unbind obmf when bound; sets had_main_driver for restore on exit. */

int obmf_prepare_for_userspace(const char *interface_id, bool *had_main_driver)
{
	enum obmf_bound_driver owner;
	int ret;

	if (!interface_id || !had_main_driver)
		return -EINVAL;

	*had_main_driver = false;
	owner = obmf_get_bound_driver(interface_id);
	obmf_config_debug("obmf_config: prepare: interface %s current driver owner=%d\n",
			  interface_id, (int)owner);

	if (owner == OBMF_DRV_BLOCKING)
		return -EBUSY;

	if (owner == OBMF_DRV_MAIN) {
		obmf_config_debug("obmf_config: prepare: unbinding obmf driver\n");
		ret = obmf_main_driver_unbind(interface_id);
		if (ret)
			return ret;
		*had_main_driver = true;
	}

	return 0;
}

/* Unbind obmf kernel driver from interface_id. */

int obmf_main_driver_unbind(const char *interface_id)
{
	return driver_sysfs_write(OBMF_DRIVER_SYSFS_OBMF, interface_id, "unbind");
}

/* Re-bind obmf kernel driver after userspace session. */

int obmf_main_driver_bind(const char *interface_id)
{
	return driver_sysfs_write(OBMF_DRIVER_SYSFS_OBMF, interface_id, "bind");
}

/* True when OBMF header bit 7 (RqResp) marks a response packet. */

static bool obmf_is_response(uint8_t status_rqresp)
{
	return (status_rqresp & OBMF_MSG_RQRESP_BIT) != 0;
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
		return obmf_libusb_err(n);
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

/*
 * Find the OCP_OBMF_FUNCTIONAL descriptor (spec 5.2) in a block of class-specific descriptors
 * and record the transfer limits. Returns 0 when found.
 */

static int scan_func_desc(const unsigned char *extra, int extra_len, struct obmf_usb_ctx *ctx)
{
	while (extra && extra_len >= 2) {
		const struct obmf_usb_func_desc *fd = (const struct obmf_usb_func_desc *)extra;

		if (extra[0] < 2 || extra[0] > extra_len)
			break;
		if (extra[0] == sizeof(*fd) && extra[1] == OBMF_USB_CS_INTERFACE &&
		    extra[2] == OBMF_USB_FUNC_SUBTYPE) {
			/* Only one message per transfer is defined; other values are reserved. */
			if (fd->multimessage_support != 0)
				return -EINVAL;
			ctx->max_wr_transfer = obmf_le16(fd->max_wr_transfer);
			ctx->max_rd_transfer = obmf_le16(fd->max_rd_transfer);
			return 0;
		}
		extra_len -= extra[0];
		extra += extra[0];
	}
	return -ENOENT;
}

/* Locate bulk IN/OUT endpoints and transfer limits for OBMF interface number. */

static int discover_endpoints(struct obmf_usb_ctx *ctx)
{
	libusb_device *dev = libusb_get_device(ctx->handle);
	struct libusb_config_descriptor *cfg;
	const struct libusb_interface *interface;
	const struct libusb_interface_descriptor *alt;
	int ret;
	unsigned int i, j, k;
	bool have_out = false, have_in = false, have_func = false;

	ret = libusb_get_active_config_descriptor(dev, &cfg);
	if (ret)
		return obmf_libusb_err(ret);

	/* Match interface_num across all altsettings; collect bulk IN/OUT endpoints. */
	for (i = 0; i < cfg->bNumInterfaces; i++) {
		interface = &cfg->interface[i];
		for (j = 0; j < (unsigned int)interface->num_altsetting; j++) {
			alt = &interface->altsetting[j];
			if ((int)alt->bInterfaceNumber != ctx->interface_num)
				continue;

			if (alt->bNumEndpoints < OBMF_USB_NUM_ENDPOINTS_MIN ||
			    alt->bNumEndpoints > OBMF_USB_NUM_ENDPOINTS_MAX)
				continue;

			/* The functional descriptor follows the interface descriptor. */
			if (!have_func && !scan_func_desc(alt->extra, alt->extra_length, ctx))
				have_func = true;

			for (k = 0; k < alt->bNumEndpoints; k++) {
				const struct libusb_endpoint_descriptor *ep = &alt->endpoint[k];
				uint8_t addr = ep->bEndpointAddress;

				/* Tolerate it being placed after an endpoint descriptor. */
				if (!have_func && !scan_func_desc(ep->extra, ep->extra_length, ctx))
					have_func = true;

				/* Interrupt endpoints are optional and unused here. */
				if ((ep->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
				    LIBUSB_TRANSFER_TYPE_BULK)
					continue;

				if (addr & LIBUSB_ENDPOINT_IN) {
					ctx->ep_in = addr;
					ctx->bulk_rx_size = ep->wMaxPacketSize;
					have_in = true;
				} else {
					ctx->ep_out = addr;
					ctx->bulk_tx_size = ep->wMaxPacketSize;
					have_out = true;
				}
			}
		}
	}

	libusb_free_config_descriptor(cfg);

	if (!have_out || !have_in)
		return -ENOENT;
	if (!have_func)
		return -ENOENT;
	if (ctx->bulk_rx_size < OBMF_USB_EP_MIN_SIZE || ctx->bulk_tx_size < OBMF_USB_EP_MIN_SIZE)
		return -EINVAL;
	if (ctx->bulk_rx_size > OBMF_USB_EP_MAX_SIZE || ctx->bulk_tx_size > OBMF_USB_EP_MAX_SIZE)
		return -EINVAL;
	/* Channel 0 must carry OBMF_CH0_PAYLOAD_MIN payload bytes in each direction. */
	if (ctx->max_rd_transfer < sizeof(struct obmf_msg_header) + OBMF_CH0_PAYLOAD_MIN ||
	    ctx->max_wr_transfer < sizeof(struct obmf_msg_header) + OBMF_CH0_PAYLOAD_MIN)
		return -EINVAL;
	return 0;
}

/* Open libusb handle for vid/pid, optionally matching sysfs topology. */

static libusb_device_handle *open_matching_device(libusb_context *libctx, uint16_t vid,
						  uint16_t pid, const char *interface_id)
{
	libusb_device **list = NULL;
	libusb_device_handle *handle = NULL;
	char want_dev[OBMF_INTERFACE_ID_MAX];
	ssize_t n;
	int ret;
	ssize_t i;

	interface_device_name(interface_id, want_dev, sizeof(want_dev));

	n = libusb_get_device_list(libctx, &list);
	if (n < 0)
		return NULL;

	for (i = 0; i < n; i++) {
		struct libusb_device_descriptor desc;
		char devname[OBMF_INTERFACE_ID_MAX];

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

static void drain_bulk_in(struct obmf_usb_ctx *ctx);

/* Monotonic milliseconds for deadlines. */

uint64_t monotonic_cntr_ms_gettime(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* Send the zero-length packet that ends a message of exactly N * wMaxPacketSize (spec 6.1). */

static int obmf_usb_send_zlp(struct obmf_usb_ctx *ctx)
{
	uint8_t none = 0;
	int transferred = 0;
	int ret;

	ret = libusb_bulk_transfer(ctx->handle, ctx->ep_out, &none, 0, &transferred,
				   OBMF_USB_TIMEOUT_MS);
	return ret ? obmf_libusb_err(ret) : 0;
}

/* Consume the zero-length packet the device sends after such a message. */

static int obmf_usb_recv_zlp(struct obmf_usb_ctx *ctx, uint64_t deadline)
{
	uint8_t buf[OBMF_USB_EP_MAX_SIZE];
	uint64_t now = monotonic_cntr_ms_gettime();
	int transferred = 0;
	int ret;

	if (now >= deadline)
		return -ETIMEDOUT;

	ret = libusb_bulk_transfer(ctx->handle, ctx->ep_in, buf, (int)ctx->bulk_rx_size,
				   &transferred, (unsigned int)(deadline - now));
	if (ret)
		return obmf_libusb_err(ret);
	return transferred ? -EIO : 0;
}

/*
 * Read bulk IN until one complete OBMF message of any channel is assembled. The transfer ends
 * on a short packet; a message that is an exact multiple of wMaxPacketSize is followed by a
 * zero-length packet, which is consumed here. Returns -ETIMEDOUT once deadline
 * (monotonic_cntr_ms_gettime) passes.
 */

static int obmf_usb_recv_one_packet(struct obmf_usb_ctx *ctx, uint8_t *rx, size_t rx_cap,
				    size_t *pkt_len, uint64_t deadline)
{
	struct obmf_msg_header *hdr;
	size_t received = 0;
	size_t need = 0;
	int transferred = 0;
	int ret;

	for (;;) {
		uint64_t now = monotonic_cntr_ms_gettime();

		/* One full packet is requested at a time so message ends stay unambiguous. */
		if (received + ctx->bulk_rx_size > rx_cap)
			return -EMSGSIZE;
		if (now >= deadline)
			return -ETIMEDOUT;

		transferred = 0;
		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_in, rx + received,
					   (int)ctx->bulk_rx_size, &transferred,
					   (unsigned int)(deadline - now));

		if (ret)
			return obmf_libusb_err(ret);
		if (transferred == 0) {
			/* Stale terminator of an earlier message; mid-message it is truncation. */
			if (received)
				return -EIO;
			continue;
		}

		received += (size_t)transferred;

		if (received >= sizeof(*hdr)) {
			hdr = (struct obmf_msg_header *)rx;
			need = sizeof(*hdr) + obmf_le16(hdr->size);
			if (need > rx_cap)
				return -EMSGSIZE;
		}
		if (need && received >= need)
			break;
		/* A short packet ends the transfer, so the message is truncated. */
		if ((size_t)transferred < ctx->bulk_rx_size)
			return -EIO;
	}

	if (need % ctx->bulk_rx_size == 0) {
		ret = obmf_usb_recv_zlp(ctx, deadline);
		if (ret)
			return ret;
	}

	*pkt_len = need;
	return 0;
}

/*
 * Read bulk IN until a channel-0 response arrives. Every other message
 * (device-initiated requests and any traffic from other channels) that
 * interleaves with the response is dropped, not treated as an error. The
 * deadline covers the whole wait, so such traffic cannot extend it.
 */

static int obmf_usb_recv_packet(struct obmf_usb_ctx *ctx, uint8_t *rx, size_t rx_cap,
				size_t *pkt_len)
{
	uint64_t deadline = monotonic_cntr_ms_gettime() + OBMF_USB_RESPONSE_TIMEOUT_MS;
	struct obmf_msg_header *hdr = (struct obmf_msg_header *)rx;
	int ret;

	for (;;) {
		ret = obmf_usb_recv_one_packet(ctx, rx, rx_cap, pkt_len, deadline);
		if (ret)
			return ret;

		/* A channel-0 response ends the wait; any other message is dropped. */
		if (hdr->channel == OBMF_CH0_ID && obmf_is_response(hdr->status_rqresp))
			return 0;

		obmf_config_dbg("rx: dropped message ch=%u status_rqresp=0x%02x len=%zu\n",
				hdr->channel, hdr->status_rqresp, *pkt_len);
	}
}

/*
 * OBMF request/response on bulk OUT/IN via channel 0.
 * Builds request in tx, reads full response message into rx.
 * On failure or bad status, drains stale IN data before returning.
 * Retries transient USB errors; sets *payload_len and optional *obmf_status_out.
 */

static int obmf_usb_exchange(struct obmf_usb_ctx *ctx, uint8_t ch_id, const void *req,
			     uint16_t req_len, uint8_t *rx, size_t rx_cap, size_t *payload_len,
			     uint8_t *obmf_status_out)
{
	uint8_t tx[OBMF_USB_EP_MAX_SIZE];
	size_t tx_len = sizeof(struct obmf_msg_header) + req_len;
	size_t pkt_len = 0;
	unsigned int attempt;
	int transferred = 0;
	int ret;
	struct obmf_msg_header *hdr;
	size_t plen;
	uint8_t status;

	if (!ctx || !ctx->handle || !rx || !payload_len || tx_len > sizeof(tx))
		return -EINVAL;
	if (req_len && !req)
		return -EINVAL;
	if (tx_len > ctx->max_wr_transfer)
		return -EINVAL;
	if (rx_cap < sizeof(struct obmf_msg_header))
		return -EINVAL;
	if (obmf_status_out)
		*obmf_status_out = OBMF_STATUS_NONE;

	hdr = (struct obmf_msg_header *)tx;
	hdr->channel = ch_id;
	hdr->status_rqresp = 0;
	obmf_put_le16(hdr->size, req_len);
	if (req_len)
		memcpy(tx + sizeof(*hdr), req, req_len);

	ret = -ETIMEDOUT;
	for (attempt = 0; attempt < OBMF_USB_EXCHANGE_RETRIES; attempt++) {
		if (attempt > 0) {
			obmf_config_dbg("exchange: retry %u after %s\n", attempt, strerror(-ret));
			drain_bulk_in(ctx);
		}

		transferred = 0;
		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_out, tx, (int)tx_len, &transferred,
					   OBMF_USB_TIMEOUT_MS);
		if (ret) {
			ret = obmf_libusb_err(ret);
		} else if (transferred != (int)tx_len) {
			ret = -EIO;
		} else {
			/* An exact multiple of wMaxPacketSize is terminated by a ZLP (spec 6.1). */
			ret = tx_len % ctx->bulk_tx_size ? 0 : obmf_usb_send_zlp(ctx);
			if (!ret)
				ret = obmf_usb_recv_packet(ctx, rx, rx_cap, &pkt_len);
		}

		if (!ret)
			break;
		if (!obmf_usb_error_retriable(ret))
			break;
	}

	if (ret) {
		drain_bulk_in(ctx);
		return ret;
	}

	/* Already checked for only Channel-0 responses*/
	hdr = (struct obmf_msg_header *)rx;

	status = hdr->status_rqresp & OBMF_MSG_STATUS_MASK;
	if (obmf_status_out)
		*obmf_status_out = status;
	ret = obmf_status_to_errno(status);
	if (ret) {
		drain_bulk_in(ctx);
		return ret;
	}

	plen = obmf_le16(hdr->size);
	if (sizeof(struct obmf_msg_header) + plen > pkt_len)
		return -EIO;

	*payload_len = plen;
	return 0;
}

/* Max Short Read data bytes per chunk for this session. */

size_t obmf_usb_read_chunk_max(const struct obmf_usb_ctx *ctx)
{
	size_t max_chunk;
	size_t overhead = sizeof(struct obmf_msg_header) + OBMF_MMIO_SHORT_READ_RESP_OVERHEAD;

	if (!ctx || ctx->max_rd_transfer <= overhead)
		return 0;
	/* Channel 0 only guarantees OBMF_CH0_PAYLOAD_MIN payload bytes per transaction. */
	max_chunk = OBMF_CH0_PAYLOAD_MIN - OBMF_MMIO_SHORT_READ_RESP_OVERHEAD;
	if (max_chunk > ctx->max_rd_transfer - overhead)
		max_chunk = ctx->max_rd_transfer - overhead;
	return max_chunk;
}

/* Max Short Write data bytes per chunk for this session. */

size_t obmf_usb_write_chunk_max(const struct obmf_usb_ctx *ctx)
{
	size_t max_chunk;
	size_t overhead = sizeof(struct obmf_msg_header) + OBMF_MMIO_SHORT_WRITE_OVERHEAD;

	if (!ctx || ctx->max_wr_transfer <= overhead)
		return 0;
	max_chunk = OBMF_CH0_PAYLOAD_MIN - OBMF_MMIO_SHORT_WRITE_OVERHEAD;
	if (max_chunk > ctx->max_wr_transfer - overhead)
		max_chunk = ctx->max_wr_transfer - overhead;
	return max_chunk;
}

/* True when USB errno is worth retrying in exchange loop. */

bool obmf_usb_error_retriable(int err)
{
	return err == -ETIMEDOUT || err == -EIO;
}

/* One Channel 0 MMIO Short Read; copies len bytes into buf. */

int obmf_usb_read_config(struct obmf_usb_ctx *ctx, uint32_t addr, uint8_t *buf, size_t len,
			 uint8_t *obmf_status_out)
{
	uint8_t req[sizeof(struct obmf_mmio_short_read_req)];
	struct obmf_mmio_short_read_req *rreq = (struct obmf_mmio_short_read_req *)req;
	uint8_t rx[OBMF_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	size_t data_off = sizeof(struct obmf_msg_header);
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!ctx || !buf || !len)
		return -EINVAL;
	if (len > obmf_usb_read_chunk_max(ctx))
		return -EINVAL;

	rreq->hdr.txn = OBMF_MMIO_SHORT_READ;
	rreq->hdr.reserved = 0;
	obmf_put_le32(rreq->addr, addr);
	obmf_put_le16(rreq->len, (uint16_t)len);

	ret = obmf_usb_exchange(ctx, OBMF_CH0_ID, req, sizeof(req), rx, sizeof(rx), &payload_len,
				&obmf_status);
	if (obmf_status_out)
		*obmf_status_out = obmf_status;
	if (ret)
		return ret;

	/*
	 * The response normally repeats the 2 byte MMIO header (Table 5); some devices may send
	 * the data alone (Table 9 lists only Data), so accept either.
	 */
	if (payload_len == len + sizeof(struct obmf_mmio_hdr)) {
		data_off += sizeof(struct obmf_mmio_hdr);
	} else if (payload_len != len) {
		obmf_config_dbg("read_config: addr=0x%x want %zu got payload %zu\n", addr, len,
				payload_len);
		return -EIO;
	}
	memcpy(buf, rx + data_off, len);
	return 0;
}

/* One Channel 0 MMIO Short Write; rejects oversize len. */

int obmf_usb_write_config(struct obmf_usb_ctx *ctx, uint32_t addr, const uint8_t *buf, size_t len,
			  uint8_t *obmf_status_out)
{
	uint8_t req[OBMF_CH0_PAYLOAD_MIN];
	struct obmf_mmio_short_write_req *wreq;
	size_t hdr_len = sizeof(struct obmf_mmio_short_write_req);
	size_t req_len;
	size_t max_chunk;
	uint8_t rx[OBMF_USB_EP_MAX_SIZE];
	size_t payload_len = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!ctx || !buf || !len)
		return -EINVAL;

	max_chunk = obmf_usb_write_chunk_max(ctx);
	if (len > max_chunk)
		return -EINVAL;
	if (hdr_len + len > sizeof(req))
		return -EINVAL;

	wreq = (struct obmf_mmio_short_write_req *)req;
	wreq->hdr.txn = OBMF_MMIO_SHORT_WRITE;
	wreq->hdr.reserved = 0;
	obmf_put_le32(wreq->addr, addr);
	memcpy(req + hdr_len, buf, len);

	req_len = hdr_len + len;

	ret = obmf_usb_exchange(ctx, OBMF_CH0_ID, req, (uint16_t)req_len, rx, sizeof(rx),
				&payload_len, &obmf_status);
	if (obmf_status_out)
		*obmf_status_out = obmf_status;
	return ret;
}

/* Read the Channel 0 identity registers (Table 64) into info. */

int obmf_usb_read_device_info(struct obmf_usb_ctx *ctx, struct obmf_device_info *info,
			      struct obmf_config_error *err)
{
	struct obmf_ch0_regs_wire regs;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!ctx || !info)
		return -EINVAL;
	if (err)
		obmf_config_error_init(err);

	ret = obmf_usb_read_config(ctx, 0, (uint8_t *)&regs, sizeof(regs), &obmf_status);
	if (ret) {
		if (err) {
			err->err = ret;
			err->ch_id = OBMF_CH0_ID;
			err->ch_type = OBMF_CH_TYPE_CONFIG;
			err->offset = 0;
			err->chunk_len = sizeof(regs);
			err->op = OBMF_CFG_OP_READ_DEVICE_INFO;
			err->obmf_status = obmf_status;
		}
		return ret;
	}

	memset(info, 0, sizeof(*info));
	info->version_major_bcd = regs.version_major_bcd;
	info->version_minor_bcd = regs.version_minor_bcd;
	info->vendor_id = obmf_le16(regs.vendor_id);
	info->device_id = obmf_le16(regs.device_id);
	obmf_copy_name(info->name, sizeof(info->name), regs.device_name, sizeof(regs.device_name));
	info->num_channels = regs.num_channels;
	info->config_status = obmf_le16(regs.config_status);
	info->vendor_cfg_offset = obmf_le32(regs.vendor_cfg_offset);
	return 0;
}

int obmf_usb_read_reg16(struct obmf_usb_ctx *ctx, uint32_t addr, uint16_t *value,
			uint8_t *obmf_status_out)
{
	uint8_t raw[2];
	int ret;

	if (!ctx || !value)
		return -EINVAL;
	ret = obmf_usb_read_config(ctx, addr, raw, sizeof(raw), obmf_status_out);
	if (!ret)
		*value = obmf_le16(raw);
	return ret;
}

int obmf_usb_write_reg16(struct obmf_usb_ctx *ctx, uint32_t addr, uint16_t value,
			 uint8_t *obmf_status_out)
{
	uint8_t raw[2];

	if (!ctx)
		return -EINVAL;
	obmf_put_le16(raw, value);
	return obmf_usb_write_config(ctx, addr, raw, sizeof(raw), obmf_status_out);
}

/* Read CONFIG_STATUS (2 bytes). */
int obmf_usb_read_config_status(struct obmf_usb_ctx *ctx, uint16_t *config_status,
				uint8_t *obmf_status_out)
{
	return obmf_usb_read_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_status),
				   config_status, obmf_status_out);
}

/*
 * Discard stale bulk-IN data. Bounded: stops
 * after OBMF_USB_DRAIN_QUIET_MS of silence or OBMF_USB_RESPONSE_TIMEOUT_MS in total,
 * so a device streaming traffic cannot hold it forever.
 */

static void drain_bulk_in(struct obmf_usb_ctx *ctx)
{
	uint8_t buf[OBMF_USB_EP_MAX_SIZE];
	uint64_t hard_end = monotonic_cntr_ms_gettime() + OBMF_USB_RESPONSE_TIMEOUT_MS;
	unsigned int drained = 0;
	int ret;

	if (!ctx || !ctx->handle)
		return;

	libusb_clear_halt(ctx->handle, ctx->ep_in);

	for (;;) {
		int transferred = 0;

		if (monotonic_cntr_ms_gettime() >= hard_end) {
			obmf_config_dbg("drain: IN still active after %u ms, giving up\n",
					OBMF_USB_RESPONSE_TIMEOUT_MS);
			break;
		}

		ret = libusb_bulk_transfer(ctx->handle, ctx->ep_in, buf, (int)ctx->bulk_rx_size,
					   &transferred, OBMF_USB_DRAIN_QUIET_MS);
		if (ret == LIBUSB_ERROR_TIMEOUT)
			break;
		if (ret == LIBUSB_ERROR_PIPE) {
			libusb_clear_halt(ctx->handle, ctx->ep_in);
			continue;
		}
		if (ret)
			break;
		/* A zero-length packet is a message terminator, not the end of the data. */
		if (transferred == 0)
			continue;
		drained++;
	}

	if (drained)
		obmf_config_dbg("open: drained %u stale bulk IN packet(s)\n", drained);
}

/* Open libusb session, claim interface, drain stale IN data. Returns NULL on failure. */

struct obmf_usb_ctx *obmf_usb_open(const struct obmf_usb_identity *id)
{
	struct obmf_usb_ctx *ctx;
	int ret;

	if (!id || !id->interface_id[0])
		return NULL;

	ctx = calloc(1, sizeof(*ctx));
	if (!ctx)
		return NULL;

	ctx->vid = id->vid;
	ctx->pid = id->pid;
	ctx->interface_num = id->interface_num;
	ctx->bulk_rx_size = OBMF_USB_EP_MAX_SIZE;
	strncpy(ctx->interface_id, id->interface_id, sizeof(ctx->interface_id) - 1);
	ctx->interface_id[sizeof(ctx->interface_id) - 1] = '\0';
	obmf_config_dbg("open: vid=%04x pid=%04x interface=%s ifnum=%u\n", id->vid, id->pid,
			ctx->interface_id, ctx->interface_num);

	ret = libusb_init(&ctx->libctx);
	if (ret)
		goto fail;

	ctx->handle = open_matching_device(ctx->libctx, id->vid, id->pid, ctx->interface_id);
	if (!ctx->handle) {
		obmf_config_dbg("open: no matching libusb device for %s\n", ctx->interface_id);
		ret = -ENODEV;
		goto fail;
	}

	ret = discover_endpoints(ctx);
	if (ret)
		goto fail;
	obmf_config_dbg("open: bulk out=0x%02x in=0x%02x rx_size=%zu tx_size=%zu max_rd=%zu max_wr=%zu\n",
			ctx->ep_out, ctx->ep_in, ctx->bulk_rx_size, ctx->bulk_tx_size,
			ctx->max_rd_transfer, ctx->max_wr_transfer);

	ret = libusb_kernel_driver_active(ctx->handle, ctx->interface_num);
	if (ret < 0) {
		ret = obmf_libusb_err(ret);
		goto fail;
	}
	if (ret == 1) {
		ret = libusb_detach_kernel_driver(ctx->handle, ctx->interface_num);
		if (ret) {
			ret = obmf_libusb_err(ret);
			goto fail;
		}
		ctx->kernel_driver_detached = true;
	}

	ret = libusb_claim_interface(ctx->handle, ctx->interface_num);
	if (ret) {
		ret = obmf_libusb_err(ret);
		goto fail;
	}
	ctx->interface_claimed = true;

	drain_bulk_in(ctx);

	return ctx;

fail:
	obmf_usb_close(ctx);
	return NULL;
}

/* Release interface, reattach kernel driver if needed, free context. */

void obmf_usb_close(struct obmf_usb_ctx *ctx)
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
