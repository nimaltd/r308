/**
 * @file        r308_version.h
 * @brief       The version of r308, written by libNIMA from libnima.yml.
 *
 * Change version: in libnima.yml, not this file. libNIMA writes it again on every
 * install, and its editor whenever it saves libnima.yml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef R308_VERSION_H
#define R308_VERSION_H

#define R308_VERSION_MAJOR      2
#define R308_VERSION_MINOR      0
#define R308_VERSION_PATCH      0

/** The version as one number, for #if R308_VERSION >= R308_VERSION_OF(1, 2, 0). */
#define R308_VERSION_OF(major, minor, patch)  ((major) * 65536UL + (minor) * 256UL + (patch))
#define R308_VERSION            R308_VERSION_OF(R308_VERSION_MAJOR, R308_VERSION_MINOR, R308_VERSION_PATCH)

/** The version as text, such as "1.2.0", made from the three numbers. */
#define R308_VERSION_STRING     R308_VERSION_TEXT(R308_VERSION_MAJOR) "." \
                                R308_VERSION_TEXT(R308_VERSION_MINOR) "." \
                                R308_VERSION_TEXT(R308_VERSION_PATCH)
#define R308_VERSION_TEXT(x)    R308_VERSION_TEXT_(x)
#define R308_VERSION_TEXT_(x)   #x

#endif /* R308_VERSION_H */
