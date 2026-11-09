/*
 * libdivecomputer
 *
 * Copyright (C) 2008 Jef Driesen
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

#ifndef EXAMPLES_UTILS_H
#define EXAMPLES_UTILS_H

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifdef _MSC_VER
#define snprintf _snprintf
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 199901L)
#define FUNCTION __func__
#else
#define FUNCTION __FUNCTION__
#endif

#if defined(__GNUC__) || defined(__clang__)
#define DC_ATTR_FORMAT(fmt,a,b) __attribute__((format(fmt, a, b)))
#else
#define DC_ATTR_FORMAT(fmt,a,b)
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

#define WARNING(expr) message("WARNING: %s [in %s:%d (%s)]\n", expr, __FILE__, __LINE__, FUNCTION)
#define ERROR(expr)   message("ERROR: %s [in %s:%d (%s)]\n", expr, __FILE__, __LINE__, FUNCTION)

int message (const char* fmt, ...) DC_ATTR_FORMAT(DC_FORMAT_PRINTF, 1, 2);

void message_set_logfile (const char* filename);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* EXAMPLES_UTILS_H */
