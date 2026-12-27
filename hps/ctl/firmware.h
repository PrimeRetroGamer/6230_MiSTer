// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef N6230_FIRMWARE_H
#define N6230_FIRMWARE_H

// Make nor.bin and content.bin in `dir` from the three files of the RH-12 05.50 package there: the phone's program, a
// language pack and its content pack (.ucp_x). NULL, or what to tell the user
const char *firmware_make(const char *dir);

#endif
