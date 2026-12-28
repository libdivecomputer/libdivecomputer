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

#include <string.h> // memcpy, memset, memcmp, strspn

#include <libdivecomputer/ble.h>

#include "cressi_davinci.h"
#include "context-private.h"
#include "device-private.h"
#include "checksum.h"
#include "array.h"

/*
 * A command is a register number, length, arguments and CRC. The reply
 * echoes the register, followed by the length, status, payload and CRC.
 * The register, length and CRC are 16-bit big-endian values. Lengths
 * include the entire frame. Each command is followed by an explicit read
 * on a second characteristic. No notification subscription is needed.
 */
static const dc_ble_uuid_t cressi_davinci_uuid_write =
	{0x03, 0xd9, 0x7c, 0x10, 0x00, 0x1f, 0x11, 0xee, 0xbe, 0x56, 0x02, 0x42, 0xac, 0x12, 0x00, 0x02};
static const dc_ble_uuid_t cressi_davinci_uuid_read =
	{0x03, 0xd9, 0x7d, 0x1e, 0x00, 0x1f, 0x11, 0xee, 0xbe, 0x56, 0x02, 0x42, 0xac, 0x12, 0x00, 0x02};

#define ADDR_SERIAL   0x0012
#define ADDR_FIRMWARE 0x0014
#define ADDR_NAME     0x0016
#define ADDR_COUNT    0x0600
#define ADDR_HEADER   0x0601
#define ADDR_SELECT   0x0610
#define ADDR_SAMPLES  0x0612

#define SZ_RECORD   DAVINCI_RECORD_SIZE
#define SZ_PAGE     (5 * SZ_RECORD)
#define SZ_HEADER   DAVINCI_HEADER_SIZE

#define MAX_DIVES 65535u
#define NSTEPS    1000u
#define FP_SIZE 13 /* timestamp, sample count and profile checksum */

typedef struct cressi_davinci_device_t {
	dc_device_t base;
	dc_iostream_t *iostream;
	unsigned char fingerprint[FP_SIZE];
} cressi_davinci_device_t;

static dc_status_t cressi_davinci_device_set_fingerprint (dc_device_t *abstract, const unsigned char data[], unsigned int size);
static dc_status_t cressi_davinci_device_foreach (dc_device_t *abstract, dc_dive_callback_t callback, void *userdata);

static const dc_device_vtable_t cressi_davinci_device_vtable = {
	sizeof(cressi_davinci_device_t),
	DC_FAMILY_CRESSI_DAVINCI,
	cressi_davinci_device_set_fingerprint, /* set_fingerprint */
	NULL, /* read */
	NULL, /* write */
	NULL, /* dump */
	cressi_davinci_device_foreach, /* foreach */
	NULL, /* timesync */
	NULL, /* close */
};

dc_status_t
cressi_davinci_device_open (dc_device_t **out, dc_context_t *context, dc_iostream_t *iostream)
{
	dc_status_t status = DC_STATUS_SUCCESS;
	cressi_davinci_device_t *device = NULL;

	if (out == NULL || iostream == NULL)
		return DC_STATUS_INVALIDARGS;

	if (dc_iostream_get_transport (iostream) != DC_TRANSPORT_BLE)
		return DC_STATUS_UNSUPPORTED;

	// Allocate memory.
	device = (cressi_davinci_device_t *) dc_device_allocate (context, &cressi_davinci_device_vtable);
	if (device == NULL) {
		ERROR (context, "Failed to allocate memory.");
		return DC_STATUS_NOMEMORY;
	}

	// Set the default values.
	device->iostream = iostream;
	memset (device->fingerprint, 0, sizeof (device->fingerprint));

	// Set the timeout for receiving data.
	status = dc_iostream_set_timeout (device->iostream, 5000);
	if (status != DC_STATUS_SUCCESS) {
		ERROR (context, "Failed to set the timeout.");
		goto error_free;
	}

	dc_iostream_purge (device->iostream, DC_DIRECTION_ALL);

	*out = (dc_device_t *) device;

	return DC_STATUS_SUCCESS;

error_free:
	dc_device_deallocate ((dc_device_t *) device);
	return status;
}

static dc_status_t
cressi_davinci_device_set_fingerprint (dc_device_t *abstract, const unsigned char data[], unsigned int size)
{
	cressi_davinci_device_t *device = (cressi_davinci_device_t *) abstract;

	if (size && (!data || size != sizeof (device->fingerprint)))
		return DC_STATUS_INVALIDARGS;

	if (size)
		memcpy (device->fingerprint, data, sizeof (device->fingerprint));
	else
		memset (device->fingerprint, 0, sizeof (device->fingerprint));

	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_transfer (cressi_davinci_device_t *device, unsigned int addr,
	const unsigned char input[], unsigned int isize,
	unsigned char output[], unsigned int osize)
{
	dc_device_t *abstract = (dc_device_t *) device;

	if (device_is_cancelled (abstract))
		return DC_STATUS_CANCELLED;

	if (isize > 8 || osize > SZ_HEADER)
		return DC_STATUS_INVALIDARGS;

	// The ioctl buffer starts with the characteristic UUID.
	unsigned char request[sizeof(dc_ble_uuid_t) + 4 + 8 + 2];
	memcpy (request, cressi_davinci_uuid_write, sizeof(dc_ble_uuid_t));
	unsigned char *cmd = request + sizeof(dc_ble_uuid_t);
	array_uint16_be_set (cmd, addr);
	array_uint16_be_set (cmd + 2, 4 + isize + 2);
	if (isize)
		memcpy (cmd + 4, input, isize);
	unsigned short crc = checksum_crc16_ccitt (cmd, 4 + isize, 0xFFFF, 0);
	array_uint16_be_set (cmd + 4 + isize, crc);

	dc_status_t rc = dc_iostream_ioctl (device->iostream, DC_IOCTL_BLE_CHARACTERISTIC_WRITE,
		request, sizeof(dc_ble_uuid_t) + 4 + isize + 2);
	if (rc != DC_STATUS_SUCCESS) {
		ERROR (abstract->context, "Failed to write register %#06x.", addr);
		return rc;
	}

	if (device_is_cancelled (abstract))
		return DC_STATUS_CANCELLED;

	// The size is fixed for each register, including the last sample page.
	// Request the exact size so the BLE backend can enforce a complete read.
	unsigned char response[sizeof(dc_ble_uuid_t) + 5 + SZ_HEADER + 2] = {0};
	memcpy (response, cressi_davinci_uuid_read, sizeof(dc_ble_uuid_t));
	rc = dc_iostream_ioctl (device->iostream, DC_IOCTL_BLE_CHARACTERISTIC_READ,
		response, sizeof(dc_ble_uuid_t) + 5 + osize + 2);
	if (rc != DC_STATUS_SUCCESS) {
		ERROR (abstract->context, "Failed to read register %#06x.", addr);
		return rc;
	}

	if (device_is_cancelled (abstract))
		return DC_STATUS_CANCELLED;

	const unsigned char *packet = response + sizeof(dc_ble_uuid_t);
	unsigned int reg = array_uint16_be (packet);
	unsigned int length = array_uint16_be (packet + 2);
	if (reg != addr || length != 5 + osize + 2) {
		ERROR (abstract->context, "Unexpected response register (%#06x) or size (%u).", reg, length);
		return DC_STATUS_PROTOCOL;
	}

	unsigned short received = array_uint16_be (packet + 5 + osize);
	unsigned short calculated = checksum_crc16_ccitt (packet, 5 + osize, 0xFFFF, 0);
	if (received != calculated) {
		ERROR (abstract->context, "Unexpected response checksum (%04x %04x).", received, calculated);
		return DC_STATUS_PROTOCOL;
	}

	if (packet[4] != 0x06) {
		ERROR (abstract->context, "Unexpected response status (%#04x).", packet[4]);
		return DC_STATUS_PROTOCOL;
	}

	memcpy (output, packet + 5, osize);
	return DC_STATUS_SUCCESS;
}

static unsigned int
cressi_davinci_firmware (const unsigned char *data, unsigned int size)
{
	// Pack the three decimal components into one byte each.
	unsigned int version = 0, pos = 0;
	for (unsigned int i = 0; i < 3; ++i) {
		if (i && (pos == size || data[pos++] != '.'))
			return 0;
		unsigned int start = pos;
		unsigned int part = 0;
		while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
			part = 10 * part + (data[pos++] - '0');
			if (part > 255)
				return 0;
		}
		if (pos == start)
			return 0;
		version = (version << 8) | part;
	}
	return (pos == size || data[pos] == 0) ? version : 0;
}

static dc_status_t
cressi_davinci_identify (cressi_davinci_device_t *device)
{
	dc_device_t *abstract = (dc_device_t *) device;
	unsigned char serial[32], firmware[16], name[32];

	dc_status_t rc = cressi_davinci_transfer (device, ADDR_SERIAL, NULL, 0, serial, sizeof(serial));
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	rc = cressi_davinci_transfer (device, ADDR_FIRMWARE, NULL, 0, firmware, sizeof(firmware));
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	rc = cressi_davinci_transfer (device, ADDR_NAME, NULL, 0, name, sizeof(name));
	if (rc != DC_STATUS_SUCCESS)
		return rc;

	// The Bluetooth name contains the same five digits as the serial.
	if (serial[5] != 0 || strspn ((const char *) serial, "0123456789") != 5 ||
		memcmp (name, "DAV", 3) != 0 || memcmp (name + 3, serial, 5) != 0 || name[8] != 0) {
		ERROR (abstract->context, "Unexpected device identification.");
		return DC_STATUS_PROTOCOL;
	}

	dc_event_devinfo_t info = {0};
	info.model = 0;
	info.firmware = cressi_davinci_firmware (firmware, sizeof(firmware));
	info.serial = array_convert_str2num (serial, 5);
	device_event_emit (abstract, DC_EVENT_DEVINFO, &info);
	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_dive (cressi_davinci_device_t *device, unsigned int index, dc_buffer_t *buffer, dc_event_progress_t *progress)
{
	dc_device_t *abstract = (dc_device_t *) device;
	unsigned char arg[8], header[SZ_HEADER], nsamples[4];
	array_uint32_be_set (arg, index);
	dc_status_t rc = cressi_davinci_transfer (device, ADDR_HEADER, arg, 4, header, sizeof(header));
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	if (array_uint32_le (header) != index) {
		ERROR (abstract->context, "Unexpected dive number in the header.");
		return DC_STATUS_PROTOCOL;
	}

	rc = cressi_davinci_transfer (device, ADDR_SELECT, arg, 4, nsamples, sizeof(nsamples));
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	unsigned int count = array_uint32_be (nsamples);
	if (!count || count > DAVINCI_MAX_RECORDS) {
		ERROR (abstract->context, "Missing or invalid sample count (%u).", count);
		return DC_STATUS_DATAFORMAT;
	}

	// Retain the complete device header and sample count. The register
	// arguments are big-endian but the dive records are little-endian.
	if (!dc_buffer_resize (buffer, SZ_HEADER + 4 + count * SZ_RECORD))
		return DC_STATUS_NOMEMORY;
	unsigned char *data = dc_buffer_get_data (buffer);
	memcpy (data, header, SZ_HEADER);
	memcpy (data + SZ_HEADER, nsamples, 4);

	unsigned int base = progress->current;
	for (unsigned int cursor = 0; cursor < count; ) {
		array_uint32_be_set (arg + 4, cursor);
		unsigned char page[SZ_PAGE];
		rc = cressi_davinci_transfer (device, ADDR_SAMPLES, arg, sizeof(arg), page, sizeof(page));
		if (rc != DC_STATUS_SUCCESS)
			return rc;

		// Each page has five slots. Only discard unused, zero-filled slots.
		unsigned int n = count - cursor < 5 ? count - cursor : 5;
		if (n < 5 && !array_isequal (page + n * SZ_RECORD, (5 - n) * SZ_RECORD, 0)) {
			ERROR (abstract->context, "Unexpected final page padding.");
			return DC_STATUS_PROTOCOL;
		}
		for (unsigned int i = 0; i < n; ++i) {
			if (array_uint16_le (page + i * SZ_RECORD) != index) {
				ERROR (abstract->context, "Unexpected dive number in the profile.");
				return DC_STATUS_PROTOCOL;
			}
		}
		memcpy (data + SZ_HEADER + 4 + cursor * SZ_RECORD, page, n * SZ_RECORD);
		cursor += n;
		progress->current = base + NSTEPS * cursor / count;
		device_event_emit (abstract, DC_EVENT_PROGRESS, progress);
	}
	return DC_STATUS_SUCCESS;
}

static dc_status_t
cressi_davinci_device_foreach (dc_device_t *abstract, dc_dive_callback_t callback, void *userdata)
{
	cressi_davinci_device_t *device = (cressi_davinci_device_t *) abstract;
	dc_event_progress_t progress = EVENT_PROGRESS_INITIALIZER;
	device_event_emit (abstract, DC_EVENT_PROGRESS, &progress);

	dc_status_t rc = cressi_davinci_identify (device);
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	unsigned char ndives[4];
	rc = cressi_davinci_transfer (device, ADDR_COUNT, NULL, 0, ndives, sizeof(ndives));
	if (rc != DC_STATUS_SUCCESS)
		return rc;
	unsigned int count = array_uint32_be (ndives);
	if (count > MAX_DIVES) {
		ERROR (abstract->context, "Invalid Da Vinci dive count (%u).", count);
		return DC_STATUS_PROTOCOL;
	}

	progress.maximum = (count + 1) * NSTEPS;
	progress.current = NSTEPS;
	device_event_emit (abstract, DC_EVENT_PROGRESS, &progress);
	if (count == 0)
		return DC_STATUS_SUCCESS;

	dc_buffer_t *buffer = dc_buffer_new (0);
	if (!buffer)
		return DC_STATUS_NOMEMORY;

	// Headers observed on 1.2.2 are numbered from 1, oldest first. Walk
	// backwards so the host can acknowledge the newest completed profile.
	for (unsigned int index = count; index; --index) {
		rc = cressi_davinci_dive (device, index, buffer, &progress);
		if (rc != DC_STATUS_SUCCESS)
			break;
		if (device_is_cancelled (abstract)) {
			rc = DC_STATUS_CANCELLED;
			break;
		}
		const unsigned char *data = dc_buffer_get_data (buffer);
		unsigned int size = (unsigned int) dc_buffer_get_size (buffer);

		// Exclude the log position (it can change). The ending bytes of
		// samples are often identical, so cover the entire profile.
		unsigned char fp[FP_SIZE];
		// The first seven bytes encode local year, month, day, hour,
		// minute and second, followed by the sample count and checksum.
		array_uint16_be_set (fp, array_uint16_le (data + 18));
		fp[2] = data[17];
		fp[3] = data[16];
		fp[4] = data[14];
		fp[5] = data[13];
		fp[6] = data[12];
		memcpy (fp + 7, data + SZ_HEADER, 4);
		unsigned short crc = 0xFFFF;
		for (unsigned int pos = SZ_HEADER + 4; pos < size; pos += SZ_RECORD)
			crc = checksum_crc16_ccitt (data + pos + 2, SZ_RECORD - 2, crc, 0);
		array_uint16_be_set (fp + 11, crc);
		if (memcmp (fp, device->fingerprint, sizeof (fp)) == 0)
			break;
		if (callback && !callback (data, size, fp, sizeof (fp), userdata))
			break;
	}

	dc_buffer_free (buffer);
	return rc;
}
