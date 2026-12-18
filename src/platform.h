/*
 * libdivecomputer
 *
 * Copyright (C) 2017 Jef Driesen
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

#ifndef DC_PLATFORM_H
#define DC_PLATFORM_H

#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#if defined(__GNUC__) || defined(__clang__)
#define DC_ATTR_FORMAT(fmt,a,b) __attribute__((format(fmt, a, b)))
#define DC_ATTR_UNUSED          __attribute__((unused))
#else
#define DC_ATTR_FORMAT(fmt,a,b)
#define DC_ATTR_UNUSED
#endif

#if defined(__MINGW32__) || defined(__MINGW64__)
	#if defined(__clang__)
		#define DC_FORMAT_PRINTF printf
	#elif defined(_UCRT) || __USE_MINGW_ANSI_STDIO
		#define DC_FORMAT_PRINTF gnu_printf
	#else
		#define DC_FORMAT_PRINTF ms_printf
	#endif
#else
	#define DC_FORMAT_PRINTF printf
#endif

#if defined(__MINGW32__) || defined(__MINGW64__)
	#if defined(_UCRT) || __USE_MINGW_ANSI_STDIO
		#define DC_FORMAT_MODIFIER_I64  "ll"
		#define DC_FORMAT_MODIFIER_SIZE "z"
	#else
		/* Using msvcrt runtime */
		#define DC_FORMAT_MODIFIER_I64  "I64"
		#if defined(_WIN64)
			#define DC_FORMAT_MODIFIER_SIZE "I64"
		#else
			#define DC_FORMAT_MODIFIER_SIZE "l"
		#endif
	#endif
#elif defined(_MSC_VER)
	#if _MSC_VER >= 1900
		#define DC_FORMAT_MODIFIER_I64  "ll"
		#define DC_FORMAT_MODIFIER_SIZE "z"
	#else
		/* MSVC 2013 and older */
		#define DC_FORMAT_MODIFIER_I64  "I64"
		#if defined(_WIN64)
			#define DC_FORMAT_MODIFIER_SIZE "I64"
		#else
			#define DC_FORMAT_MODIFIER_SIZE "l"
		#endif
	#endif
#else
	#define DC_FORMAT_MODIFIER_I64  "ll"
	#define DC_FORMAT_MODIFIER_SIZE "z"
#endif

#define DC_FORMAT_INT64  "%" DC_FORMAT_MODIFIER_I64  "i"
#define DC_FORMAT_UINT64 "%" DC_FORMAT_MODIFIER_I64  "u"
#define DC_FORMAT_SIZE   "%" DC_FORMAT_MODIFIER_SIZE "u"

#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#if _MSC_VER < 1800
// The rint() function is only available in MSVC 2013 and later
// versions. Our replacement macro isn't entirely correct, because the
// rounding rules for halfway cases are slightly different (away from
// zero vs to even). But for our use-case, that's not a problem.
#define rint(x) ((x) >= 0.0 ? floor((x) + 0.5): ceil((x) - 0.5))
#endif
#endif

int dc_platform_sleep(unsigned int milliseconds);

/*
 * A wrapper for the vsnprintf function, which will always null terminate the
 * string and returns a negative value if the destination buffer is too small.
 */
int dc_platform_snprintf (char *str, size_t size, const char *format, ...) DC_ATTR_FORMAT(DC_FORMAT_PRINTF, 3, 4);
int dc_platform_vsnprintf (char *str, size_t size, const char *format, va_list ap) DC_ATTR_FORMAT(DC_FORMAT_PRINTF, 3, 0);

#ifdef __cplusplus
}
#endif /* __cplusplus */
#endif /* DC_PLATFORM_H */
