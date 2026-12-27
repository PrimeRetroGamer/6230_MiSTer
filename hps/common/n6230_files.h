// SPDX-License-Identifier: GPL-3.0-or-later
// The files through which MiSTer_6230 (hps/main) and n6230ctl work together.
#ifndef N6230_FILES_H
#define N6230_FILES_H

#define F_CTL       "/media/fat/games/6230/bin/n6230ctl"
#define F_LOG       "/tmp/n6230watch.log"
#define F_LOCKFILE  "/tmp/n6230ctl.lock"        // locked while the controller runs
#define F_PID       "/tmp/n6230ctl.pid"
#define F_INSTALL   "/tmp/n6230install"         // the path of a Java program to install, from Main
#define F_INFO      "/tmp/n6230info"            // a message for the screen, from the controller
#define F_FINAL     "/tmp/n6230final"           // how the last save went: saved, none, failed or lost

#endif
