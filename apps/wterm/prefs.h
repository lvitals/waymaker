/*
 * prefs.h -- the Preferences window of wterm
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_PREFS_H
#define WTERM_PREFS_H

#include "termview.h"

/* shows it (made the first time): changes go to cfg, the terminal and the WTerm file */
void PrefsShow(WMScreen *scr, TermView *tv, TermConfig *cfg);

#endif
