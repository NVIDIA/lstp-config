/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

#include "obmf_config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Decode little-endian uint16 from wire bytes. */

uint16_t obmf_le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

/* Decode little-endian uint32 from wire bytes. */

uint32_t obmf_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

/* Encode uint16 little-endian to two bytes. */

void obmf_put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)(v >> 8);
}

/* Encode uint32 little-endian to four bytes. */

void obmf_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)(v >> 24);
}

/* Copy fixed-width wire name into NUL-terminated dst. */

void obmf_copy_name(char *dst, size_t dst_len, const char *src, size_t src_len)
{
	size_t n;

	if (!dst || !dst_len)
		return;

	n = src_len < dst_len - 1 ? src_len : dst_len - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

/*
 * When run via sudo, output files are created as root. Give ownership back to
 * the invoking user so the YAML can be edited without sudo. Uses fchown on the
 * open descriptor to avoid a path-based TOCTOU race after close.
 */
void obmf_restore_file_to_invoker(int fd, const char *path)
{
	const char *uid_s;
	const char *gid_s;
	char *end;
	unsigned long uid;
	unsigned long gid;

	if (fd < 0)
		return;

	uid_s = getenv("SUDO_UID");
	gid_s = getenv("SUDO_GID");
	if (!uid_s || !gid_s || !uid_s[0] || !gid_s[0])
		return;

	uid = strtoul(uid_s, &end, 10);
	if (*end != '\0')
		return;
	gid = strtoul(gid_s, &end, 10);
	if (*end != '\0')
		return;

	if (fchown(fd, (uid_t)uid, (gid_t)gid) != 0) {
		if (path)
			fprintf(stderr, "warning: could not restore ownership of %s: %s\n", path,
				strerror(errno));
		else
			fprintf(stderr, "warning: could not restore output file ownership: %s\n",
				strerror(errno));
	}
}
