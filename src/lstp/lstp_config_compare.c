/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lstp_config.h"

#include <stdio.h>
#include <string.h>

static unsigned int compare_count;

static void report_mismatch(FILE *output, bool suppress_log, unsigned int channel_id,
			    const char *detail)
{
	if (!detail)
		return;
	compare_count++;
	if (suppress_log || !output)
		return;
	fprintf(output, "lstp_config: verify channel %u: %s\n", channel_id, detail);
}

static void compare_config_blob(FILE *output, bool suppress_log, unsigned int channel_id,
				uint8_t channel_type, const uint8_t *expected_config,
				size_t expected_len, const uint8_t *actual_config,
				size_t actual_len)
{
	size_t config_offset;
	size_t common_len;
	char field[64];
	char detail[160];

	common_len = expected_len < actual_len ? expected_len : actual_len;
	for (config_offset = 0; config_offset < common_len; config_offset++) {
		if (expected_config[config_offset] == actual_config[config_offset])
			continue;

		lstp_describe_config_offset(channel_type, config_offset, field, sizeof(field));
		snprintf(detail, sizeof(detail), "%s expected 0x%02x, read back 0x%02x", field,
			 expected_config[config_offset], actual_config[config_offset]);
		report_mismatch(output, suppress_log, channel_id, detail);
	}

	if (actual_len == expected_len)
		return;

	if (actual_len > expected_len) {
		snprintf(detail, sizeof(detail), "config length expected %zu, read back %zu",
			 expected_len, actual_len);
		report_mismatch(output, suppress_log, channel_id, detail);
		return;
	}

	snprintf(detail, sizeof(detail), "config length received=%zu (min expected %zu)",
		 actual_len, expected_len);
	report_mismatch(output, suppress_log, channel_id, detail);
}

static void compare_one_channel(FILE *output, bool suppress_log, unsigned int channel_id,
				const struct lstp_channel *expected_channel,
				const struct lstp_channel *actual_channel)
{
	char detail[160];

	if (!expected_channel->present && !actual_channel->present)
		return;

	if (expected_channel->present != actual_channel->present) {
		snprintf(detail, sizeof(detail), "presence expected %s, read back %s",
			 expected_channel->present ? "present" : "missing",
			 actual_channel->present ? "present" : "missing");
		report_mismatch(output, suppress_log, channel_id, detail);
		return;
	}

	if (expected_channel->ch_type != actual_channel->ch_type) {
		snprintf(detail, sizeof(detail), "type expected %s (0x%02x), read back %s (0x%02x)",
			 lstp_channel_type_str(expected_channel->ch_type),
			 expected_channel->ch_type, lstp_channel_type_str(actual_channel->ch_type),
			 actual_channel->ch_type);
		report_mismatch(output, suppress_log, channel_id, detail);
	}

	if (expected_channel->enabled != actual_channel->enabled) {
		snprintf(detail, sizeof(detail), "enabled expected %s, read back %s",
			 expected_channel->enabled ? "true" : "false",
			 actual_channel->enabled ? "true" : "false");
		report_mismatch(output, suppress_log, channel_id, detail);
	}

	if (strcmp(expected_channel->name, actual_channel->name) != 0) {
		snprintf(detail, sizeof(detail), "name expected '%s', read back '%s'",
			 expected_channel->name, actual_channel->name);
		report_mismatch(output, suppress_log, channel_id, detail);
	}

	compare_config_blob(output, suppress_log, channel_id, expected_channel->ch_type,
			    expected_channel->config, expected_channel->config_len,
			    actual_channel->config, actual_channel->config_len);
}

/*
 * Compare expected config with device read-back.
 * Ignores lock_state on channel 0. Prints each mismatch unless suppress_log is set.
 * Returns the mismatch count either way.
 */

unsigned int lstp_config_compare_written(const struct lstp_config *expected,
					 const struct lstp_config *actual, FILE *output,
					 bool suppress_log)
{
	struct lstp_mgmt_config *mgmt;
	unsigned int channel_id;

	compare_count = 0;

	if (!expected || !actual)
		return 0;

	if (!expected->channels[0].present || expected->channels[0].config_len < sizeof(*mgmt)) {
		report_mismatch(output, suppress_log, LSTP_CH0_ID,
				"expected config missing management channel 0");
		return compare_count;
	}

	mgmt = (struct lstp_mgmt_config *)expected->channels[0].config;
	compare_one_channel(output, suppress_log, LSTP_CH0_ID, &expected->channels[LSTP_CH0_ID],
			    &actual->channels[LSTP_CH0_ID]);

	for (channel_id = 1; channel_id <= mgmt->num_channels; channel_id++)
		compare_one_channel(output, suppress_log, channel_id,
				    &expected->channels[channel_id], &actual->channels[channel_id]);

	return compare_count;
}

/*
 * True when both management channels report a config mode and the modes are equal.
 * Unknown mode (READ_CONFIG_MODE unsupported) is not a match.
 */

bool lstp_config_check_lock_state(const struct lstp_config *expected,
				  const struct lstp_config *actual)
{
	const struct lstp_channel *expected_channel;
	const struct lstp_channel *actual_channel;

	if (!expected || !actual)
		return false;

	expected_channel = &expected->channels[LSTP_CH0_ID];
	actual_channel = &actual->channels[LSTP_CH0_ID];
	if (!expected_channel->lock_known || !actual_channel->lock_known)
		return false;
	return expected_channel->config_mode == actual_channel->config_mode;
}
