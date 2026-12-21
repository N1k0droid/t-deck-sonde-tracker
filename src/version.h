// T-Deck SondeTracker - version of the firmware (read also by tools/merge_bin.py and tools/web_gz.py)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#define FW_VERSION "0.97"
// Build number of the beta: a new one for every firmware handed out, never two files with the same name
// (user's rule, 24/11/2026). 0 = none (from 1.0.0). Shown everywhere as FW_NAME, e.g. "0.93-beta2".
#define FW_BETA 1
#define FW_STR2(x) #x
#define FW_STR(x) FW_STR2(x)
#if FW_BETA > 0
#define FW_NAME_B FW_VERSION "-beta" FW_STR(FW_BETA)
#else
#define FW_NAME_B FW_VERSION
#endif
