/* Copyright 2014 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#ifndef AppPrefs_h
#define AppPrefs_h

/* enum from windowState */
enum {
    WIN_STATE_NORMAL = 1, /* use remembered position and size */
    WIN_STATE_MAXIMIZED,  /* ignore position and size, maximize the window */
    WIN_STATE_FULLSCREEN,
    WIN_STATE_MINIMIZED,
};

#include "DisplayState.h"

extern GlobalPrefs *gGlobalPrefs;
// the file history, stored in SumatraPDF-history.txt
extern FileHistoryPrefs *gHistoryPrefs;

void DeleteGlobalPrefs(GlobalPrefs *globalPrefs);
void DeleteHistoryPrefs(FileHistoryPrefs *historyPrefs);

namespace prefs {

WCHAR *GetSettingsPath();
WCHAR *GetHistoryPath();

bool Load();
// saves both the settings and the file history
bool Save();
bool Reload();
bool ReloadHistory();

// while suspended, external changes to the history file aren't reloaded
// (ResumeHistoryReload picks them up); calls can be nested
void SuspendHistoryReload();
void ResumeHistoryReload();

void RegisterForFileChanges();
void UnregisterForFileChanges();

namespace conv {

const WCHAR *   FromDisplayMode(DisplayMode mode);
DisplayMode     ToDisplayMode(const WCHAR *s, DisplayMode defVal=DM_AUTOMATIC);
void            FromZoom(char **dst, float zoom, DisplayState *stateForIssue2140=NULL);
float           ToZoom(const char *s, float defVal=ZOOM_FIT_PAGE);

};

};

#endif
