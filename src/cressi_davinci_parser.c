/*
 * libdivecomputer
 *
 * Copyright (C) 2026 Jeff Kreitner
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,
 * MA 02110-1301 USA
 */

#include <math.h>

#include <libdivecomputer/units.h>

#include "cressi_davinci.h"
#include "context-private.h"
#include "parser-private.h"
#include "array.h"
#include "platform.h"

// Preserve the device-local clock. No time zone, gas or mode has
// been verified for the captured log format.
#define SZ_HEADER (DAVINCI_HEADER_SIZE + 4)
#define SZ_RECORD DAVINCI_RECORD_SIZE

#define HEADER_SECOND   12
#define HEADER_MINUTE   13
#define HEADER_HOUR     14
#define HEADER_DAY      16
#define HEADER_MONTH    17
#define HEADER_YEAR     18
#define HEADER_DURATION 28
#define HEADER_MAXDEPTH 40
#define HEADER_AVGDEPTH 44
#define HEADER_MINTEMP  48
#define HEADER_MAXTEMP  52

#define RECORD_TIME   4
#define RECORD_DEPTH  8
#define RECORD_TEMP   10

typedef struct cressi_davinci_parser_t {
	dc_parser_t base;
	unsigned int duration;
	double maxdepth;
	double avgdepth;
	unsigned int temperatures;
	double mintemp;
	double maxtemp;
} cressi_davinci_parser_t;

static dc_status_t cressi_davinci_parser_get_datetime (dc_parser_t *abstract, dc_datetime_t *datetime);
static dc_status_t cressi_davinci_parser_get_field (dc_parser_t *abstract, dc_field_type_t type, unsigned int flags, void *value);
static dc_status_t cressi_davinci_parser_samples_foreach (dc_parser_t *abstract, dc_sample_callback_t callback, void *userdata);

static const dc_parser_vtable_t cressi_davinci_parser_vtable = {
	sizeof(cressi_davinci_parser_t),
	DC_FAMILY_CRESSI_DAVINCI,
	NULL, /* set_clock */
	NULL, /* set_atmospheric */
	NULL, /* set_density */
	cressi_davinci_parser_get_datetime, /* datetime */
	cressi_davinci_parser_get_field, /* fields */
	cressi_davinci_parser_samples_foreach, /* samples_foreach */
	NULL, /* destroy */
};

static dc_status_t
cressi_davinci_validate (const unsigned char *data, size_t size)
{
	if (!data || size < SZ_HEADER)
		return DC_STATUS_DATAFORMAT;
	unsigned int index = array_uint32_le (data);
	unsigned int count = array_uint32_be (data + DAVINCI_HEADER_SIZE);
	if (index == 0 || index > 65535 || count == 0 || count > DAVINCI_MAX_RECORDS ||
		size != SZ_HEADER + count * SZ_RECORD)
		return DC_STATUS_DATAFORMAT;

	unsigned int year = array_uint16_le (data + HEADER_YEAR);
	unsigned int month = data[HEADER_MONTH], day = data[HEADER_DAY];
	static const unsigned char days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	unsigned int leap = month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
	if (year < 2000 || year > 2099 || month < 1 || month > 12 ||
		day < 1 || day > days[month - 1] + leap ||
		data[HEADER_HOUR] >= 24 || data[HEADER_MINUTE] >= 60 || data[HEADER_SECOND] >= 60)
		return DC_STATUS_DATAFORMAT;

	unsigned int previous = 0;
	for (unsigned int i = 0; i < count; ++i) {
		const unsigned char *record = data + SZ_HEADER + i * SZ_RECORD;
		unsigned int seconds = array_uint16_le (record + RECORD_TIME);
		// Only the low depth byte has been verified. Refuse a possible
		// high byte rather than silently wrapping depths at 25.6 metres.
		if (array_uint16_le (record) != index || (i && seconds <= previous) ||
			record[RECORD_DEPTH + 1] != 0)
			return DC_STATUS_DATAFORMAT;
		previous = seconds;
	}
	return DC_STATUS_SUCCESS;
}

// DiveSync reports the summary values, not the sampled extrema. Firmware
// 1.2.2 on an imperial unit uses feet and Fahrenheit for the summary but
// decimetres and tenths of a degree Celsius for the samples. Treat the two
// unit choices independently. Fall back to the samples or leave the field
// unavailable if neither interpretation is corroborated by the profile.
static void
cressi_davinci_summary (cressi_davinci_parser_t *parser, const unsigned char data[])
{
	const unsigned int count = array_uint32_be (data + DAVINCI_HEADER_SIZE);
	unsigned int peak = 0, low = 0xffff, high = 0;
	for (unsigned int i = 0; i < count; ++i) {
		const unsigned char *record = data + SZ_HEADER + i * SZ_RECORD;
		unsigned int depth = record[RECORD_DEPTH];
		unsigned int temp = array_uint16_le (record + RECORD_TEMP);
		if (depth > peak)
			peak = depth;
		if (temp < low)
			low = temp;
		if (temp > high)
			high = temp;
	}

	unsigned int last = array_uint16_le (data + SZ_HEADER + (count - 1) * SZ_RECORD + RECORD_TIME);
	unsigned int duration = array_uint32_le (data + HEADER_DURATION);
	parser->duration = (duration >= last && duration <= last + 60) ? duration : last;

	const double sampled = peak / 10.0;
	const double maximum = array_float_le (data + HEADER_MAXDEPTH);
	const double average = array_float_le (data + HEADER_AVGDEPTH);
	const int metric = maximum >= sampled - 0.1 && maximum <= sampled + 3.0;
	const int imperial = maximum * FEET >= sampled - 0.1 && maximum * FEET <= sampled + 3.0;
	parser->maxdepth = sampled;
	parser->avgdepth = 0;
	if (peak && metric != imperial) {
		const double unit = imperial ? FEET : 1.0;
		parser->maxdepth = maximum * unit;
		if (average > 0 && average <= maximum)
			parser->avgdepth = average * unit;
	}

	parser->temperatures = 0;
	const double tmin = array_float_le (data + HEADER_MINTEMP);
	const double tmax = array_float_le (data + HEADER_MAXTEMP);
	if (high == 0 || high > 600 || !(tmin <= tmax))
		return;

	const double cmin = (tmin - 32.0) / 1.8;
	const double cmax = (tmax - 32.0) / 1.8;
	const int celsius = fabs (tmin - low / 10.0) <= 0.5 && fabs (tmax - high / 10.0) <= 0.5;
	const int fahrenheit = fabs (cmin - low / 10.0) <= 0.5 && fabs (cmax - high / 10.0) <= 0.5;
	if (celsius != fahrenheit) {
		parser->mintemp = fahrenheit ? cmin : tmin;
		parser->maxtemp = fahrenheit ? cmax : tmax;
		parser->temperatures = 1;
	}
}

dc_status_t
cressi_davinci_parser_create (dc_parser_t **out, dc_context_t *context, const unsigned char data[], size_t size)
{
	cressi_davinci_parser_t *parser = NULL;

	if (out == NULL)
		return DC_STATUS_INVALIDARGS;

	if (cressi_davinci_validate (data, size) != DC_STATUS_SUCCESS) {
		ERROR (context, "Invalid Da Vinci profile (" DC_FORMAT_SIZE ").", size);
		return DC_STATUS_DATAFORMAT;
	}

	// Allocate memory.
	parser = (cressi_davinci_parser_t *) dc_parser_allocate (context, &cressi_davinci_parser_vtable, data, size);
	if (parser == NULL) {
		ERROR (context, "Failed to allocate memory.");
		return DC_STATUS_NOMEMORY;
	}

	cressi_davinci_summary (parser, data);
	*out = (dc_parser_t *) parser;

	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_parser_get_datetime (dc_parser_t *abstract, dc_datetime_t *datetime)
{
	const unsigned char *header = abstract->data;

	if (datetime) {
		datetime->year   = array_uint16_le (header + HEADER_YEAR);
		datetime->month  = header[HEADER_MONTH];
		datetime->day    = header[HEADER_DAY];
		datetime->hour   = header[HEADER_HOUR];
		datetime->minute = header[HEADER_MINUTE];
		datetime->second = header[HEADER_SECOND];
		datetime->timezone = DC_TIMEZONE_NONE;
	}

	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_parser_get_field (dc_parser_t *abstract, dc_field_type_t type, unsigned int flags, void *value)
{
	(void) flags;
	const cressi_davinci_parser_t *parser = (const cressi_davinci_parser_t *) abstract;
	switch (type) {
	case DC_FIELD_DIVETIME:
		if (value)
			*((unsigned int *) value) = parser->duration;
		break;
	case DC_FIELD_MAXDEPTH:
		if (value)
			*((double *) value) = parser->maxdepth;
		break;
	case DC_FIELD_AVGDEPTH:
		if (!parser->avgdepth)
			return DC_STATUS_UNSUPPORTED;
		if (value)
			*((double *) value) = parser->avgdepth;
		break;
	case DC_FIELD_TEMPERATURE_MINIMUM:
	case DC_FIELD_TEMPERATURE_MAXIMUM:
		if (!parser->temperatures)
			return DC_STATUS_UNSUPPORTED;
		if (value)
			*((double *) value) = type == DC_FIELD_TEMPERATURE_MINIMUM ? parser->mintemp : parser->maxtemp;
		break;
	default:
		return DC_STATUS_UNSUPPORTED;
	}
	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_parser_samples_foreach (dc_parser_t *abstract, dc_sample_callback_t callback, void *userdata)
{
	const cressi_davinci_parser_t *parser = (const cressi_davinci_parser_t *) abstract;
	const unsigned char *data = abstract->data + SZ_HEADER;
	unsigned int nrecords = (unsigned int) ((abstract->size - SZ_HEADER) / SZ_RECORD);

	for (unsigned int i = 0; i < nrecords; ++i) {
		const unsigned char *record = data + i * SZ_RECORD;
		dc_sample_value_t sample = {0};

		// Time (milliseconds). The raw record stores elapsed seconds.
		sample.time = array_uint16_le (record + RECORD_TIME) * 1000;
		if (callback) callback (DC_SAMPLE_TIME, &sample, userdata);

		// Depth (1/10 m).
		sample.depth = record[RECORD_DEPTH] / 10.0;
		if (callback) callback (DC_SAMPLE_DEPTH, &sample, userdata);

		if (parser->temperatures) {
			sample.temperature = array_uint16_le (record + RECORD_TEMP) / 10.0;
			if (callback) callback (DC_SAMPLE_TEMPERATURE, &sample, userdata);
		}
	}

	return DC_STATUS_SUCCESS;
}
