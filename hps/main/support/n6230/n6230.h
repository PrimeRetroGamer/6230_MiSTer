// SPDX-License-Identifier: GPL-3.0-or-later
// 6230 core support for Main_MiSTer (MiSTer_6230): starts the phone's controller and shows its messages.
#ifndef N6230_H
#define N6230_H

void n6230_init(const char *core_name);
void n6230_poll(void);
// "Install Java app": 1 if the picked file was for the phone, and so not for the core
int n6230_install(const char *path);
// Call before loading another core. 1 once the controller and monitor are stopped and core 1 is quiet; 0 if that
// can't be confirmed, and then the switch must not go on (the monitor may still use the DDR).
int n6230_leave(void);
// tells the user a core switch was refused (n6230_leave gave 0)
void n6230_refused(void);

#endif
