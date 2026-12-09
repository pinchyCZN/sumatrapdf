/* Copyright 2014 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#ifndef FileHistory_h
#define FileHistory_h

#include "DisplayState.h"
#include "FileUtil.h"

/* Handling of file history list.

   We keep a mostly infinite list of all (still existing in the file system)
   files that a user has ever opened. For each file we also keep a bunch of
   attributes describing the display state at the time the file was closed.

   We persist this list in its own file (SumatraPDF-history.txt, see
   AppPrefs.cpp) to something looking like this:

FileStates [
   FilePath =  C:\path\to\file.pdf
   DisplayMode = single page
   PageNo =  1
   ZoomVirtual = 123.4567
   Window State = 2
   ...
]
etc...

    We deserialize this info at startup and serialize when the application
    quits.
*/

// number of most recently used files that will be shown in the menu
// (and remembered in the preferences file, if just filenames are
//  to be remembered and not individual view settings per document)
#define FILE_HISTORY_MAX_RECENT     10

// maximum number of most frequently used files that will be shown on the
// Frequent Read list (space permitting)
#define FILE_HISTORY_MAX_FREQUENT   10

// the maximum number of files to remember in total and the maximum age
// of an entry are configured by FileHistoryMaxCount and FileHistoryMaxAgeDays
// in SumatraPDF-history.txt (cf. FileHistoryPrefs)

// format of FileState::lastOpened (local time), e.g. "2026-12-09 13:45:00"
#define FILE_HISTORY_DATE_FMT "%04d-%02d-%02d %02d:%02d:%02d"

class FileHistory {
    // owned by gHistoryPrefs->fileStates
    Vec<DisplayState *> *states;

    // sorts the most often used files first
    static int cmpOpenCount(const void *a, const void *b) {
        DisplayState *dsA = *(DisplayState **)a;
        DisplayState *dsB = *(DisplayState **)b;
        // sort pinned documents before unpinned ones
        if (dsA->isPinned != dsB->isPinned)
            return dsA->isPinned ? -1 : 1;
        // sort pinned documents alphabetically
        if (dsA->isPinned)
            return str::CmpNatural(path::GetBaseName(dsA->filePath), path::GetBaseName(dsB->filePath));
        // sort often opened documents first
        if (dsA->openCount != dsB->openCount)
            return dsB->openCount - dsA->openCount;
        // use recency as the criterion in case of equal open counts
        return dsA->index < dsB->index ? -1 : 1;
    }

    // returns true if the entry has a valid LastOpened date which is
    // more than maxAgeDays days in the past
    static bool IsExpired(DisplayState *state, int maxAgeDays, const FILETIME& now) {
        if (maxAgeDays <= 0 || !state->lastOpened)
            return false;
        SYSTEMTIME st = { 0 };
        int year, month, day, hour, minute, second;
        if (sscanf_s(state->lastOpened, "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6)
            return false; // unparsable dates are treated like missing dates
        st.wYear = (WORD)year; st.wMonth = (WORD)month; st.wDay = (WORD)day;
        st.wHour = (WORD)hour; st.wMinute = (WORD)minute; st.wSecond = (WORD)second;
        FILETIME ft;
        if (!SystemTimeToFileTime(&st, &ft))
            return false;
        ULARGE_INTEGER then, curr;
        then.LowPart = ft.dwLowDateTime; then.HighPart = ft.dwHighDateTime;
        curr.LowPart = now.dwLowDateTime; curr.HighPart = now.dwHighDateTime;
        if (curr.QuadPart <= then.QuadPart)
            return false;
        // FILETIME is in 100 nanosecond units
        ULONGLONG ageDays = (curr.QuadPart - then.QuadPart) / (10000000ULL * 60 * 60 * 24);
        return ageDays > (ULONGLONG)maxAgeDays;
    }

public:
    FileHistory() : states(NULL) { }
    ~FileHistory() { }

    void Clear(bool keepFavorites) {
        if (!states)
            return;
        Vec<DisplayState *> keep;
        for (size_t i = 0; i < states->Count(); i++) {
            if (keepFavorites && states->At(i)->favorites->Count() > 0) {
                states->At(i)->openCount = 0;
                keep.Append(states->At(i));
            }
            else
                DeleteDisplayState(states->At(i));
        }
        *states = keep;
    }

    void Append(DisplayState *state) { states->Append(state); }
    void Remove(DisplayState *state) { states->Remove(state); }

    DisplayState *Get(size_t index) const {
        if (index < states->Count())
            return states->At(index);
        return NULL;
    }

    DisplayState *Find(const WCHAR *filePath, size_t *idxOut=NULL) const {
        for (size_t i = 0; i < states->Count(); i++) {
            if (str::EqI(states->At(i)->filePath, filePath)) {
                if (idxOut)
                    *idxOut = i;
                return states->At(i);
            }
        }
        return NULL;
    }

    DisplayState *MarkFileLoaded(const WCHAR *filePath) {
        CrashIf(!filePath);
        // if a history entry with the same name already exists,
        // then reuse it. That way we don't have duplicates and
        // the file moves to the front of the list
        DisplayState *state = Find(filePath);
        if (!state) {
            state = NewDisplayState(filePath);
            state->useDefaultState = true;
        }
        else {
            states->Remove(state);
            state->isMissing = false;
        }
        states->InsertAt(0, state);
        state->openCount++;
        // remember when the file was last opened (local time)
        SYSTEMTIME now;
        GetLocalTime(&now);
        free(state->lastOpened);
        state->lastOpened = str::Format(FILE_HISTORY_DATE_FMT, now.wYear, now.wMonth, now.wDay,
                                        now.wHour, now.wMinute, now.wSecond);
        return state;
    }

    bool MarkFileInexistent(const WCHAR *filePath, bool hide=false) {
        assert(filePath);
        DisplayState *state = Find(filePath);
        if (!state)
            return false;
        // move the file history entry to the end of the list
        // of recently opened documents (if it exists at all),
        // so that the user could still try opening it again
        // and so that we don't completely forget the settings,
        // should the file reappear later on
        int newIdx = hide ? INT_MAX : FILE_HISTORY_MAX_RECENT - 1;
        int idx = states->Find(state);
        if (idx < newIdx && state != states->Last()) {
            states->Remove(state);
            if (states->Count() <= (size_t)newIdx)
                states->Append(state);
            else
                states->InsertAt(newIdx, state);
        }
        // also delete the thumbnail and move the link towards the
        // back in the Frequently Read list
        delete state->thumbnail;
        state->thumbnail = NULL;
        state->openCount >>= 2;
        state->isMissing = hide;
        return true;
    }

    // returns a shallow copy of the file history list, sorted
    // by open count (which has a pre-multiplied recency factor)
    // and with all missing states filtered out
    // caller needs to delete the result (but not the contained states)
    void GetFrequencyOrder(Vec<DisplayState *>& list) {
        CrashIf(list.Count() > 0);
        size_t i = 0;
        for (DisplayState **ds = states->IterStart(); ds; ds = states->IterNext()) {
            (*ds)->index = i++;
            if (!(*ds)->isMissing || (*ds)->isPinned)
                list.Append(*ds);
        }
        list.Sort(cmpOpenCount);
    }

    // removes file history entries which shouldn't be saved anymore
    // (see the loop below for the details)
    // maxAgeDays: entries with a LastOpened date older than this are removed (0 = no age limit)
    // maxCount: at most this many entries are kept (0 = no limit)
    // pinned documents and documents with favorites or a saved password are
    // never removed (but they count towards maxCount)
    void Purge(bool alwaysUseDefaultState, int maxAgeDays, int maxCount) {
        if (!states)
            return;
        // the "current" time for age comparisons is the local time
        // interpreted as UTC, matching how LastOpened is parsed
        SYSTEMTIME nowSt;
        GetLocalTime(&nowSt);
        FILETIME now;
        SystemTimeToFileTime(&nowSt, &now);

        // minOpenCount is set to the number of times a file must have been
        // opened to be kept (provided that there is no other valuable
        // information about the file to be remembered)
        int minOpenCount = 0;
        if (alwaysUseDefaultState) {
            Vec<DisplayState *> frequencyList;
            GetFrequencyOrder(frequencyList);
            if (frequencyList.Count() > FILE_HISTORY_MAX_RECENT)
                minOpenCount = frequencyList.At(FILE_HISTORY_MAX_FREQUENT)->openCount / 2;
        }

        // walk the list in most recently used order so that the count limit
        // keeps the most recently opened documents
        size_t kept = 0;
        for (size_t j = 0; j < states->Count(); ) {
            DisplayState *state = states->At(j);
            bool remove = false;
            // never forget pinned documents, documents we've remembered a password for and
            // documents for which there are favorites
            if (state->isPinned || state->decryptionKey != NULL || state->favorites->Count() > 0)
                remove = false;
            // forget about missing documents without valuable state
            else if (state->isMissing && (alwaysUseDefaultState || state->useDefaultState))
                remove = true;
            // forget about documents not opened for more than maxAgeDays
            // (documents without a LastOpened date only expire by count)
            else if (IsExpired(state, maxAgeDays, now))
                remove = true;
            // forget about documents beyond the newest maxCount ones
            else if (maxCount > 0 && kept >= (size_t)maxCount)
                remove = true;
            // forget about files that were hardly used (and without valuable state)
            else if (alwaysUseDefaultState && state->openCount < minOpenCount && j >= FILE_HISTORY_MAX_RECENT)
                remove = true;

            if (remove) {
                states->RemoveAt(j);
                DeleteDisplayState(state);
            } else {
                kept++;
                j++;
            }
        }
    }

    void UpdateStatesSource(Vec<DisplayState *> *states) {
        this->states = states;
    }
};

#endif
