/* Copyright 2014 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/* File -> Manage History dialog

   Lists all entries of the file history in a list view (report mode) with
   the columns Last Opened, Path, Open Count, Exists and Pinned. Columns can
   be sorted by clicking their header (clicking again reverses the order).

   Whether the files still exist is determined on a background thread so
   that the dialog stays responsive. Network paths (\\server\share or mapped
   network drives), removable drives and CD/DVD drives aren't checked since
   accessing them can take a long time. The check can be cancelled.
*/

#include "BaseUtil.h"
#include "HistoryDialog.h"

#include "AppPrefs.h"
#include "DialogSizer.h"
#include "DisplayState.h"
#include "FileHistory.h"
#include "FileThumbnails.h"
#include "resource.h"
#include "SumatraPDF.h"
#include "WinUtil.h"

// these require _WIN32_WINNT >= 0x0501 in commctrl.h
// (the values are supported by Common Controls 6 which we use via manifest)
#ifndef HDF_SORTUP
#define HDF_SORTUP   0x0400
#define HDF_SORTDOWN 0x0200
#endif
#ifndef LVS_EX_DOUBLEBUFFER
#define LVS_EX_DOUBLEBUFFER 0x00010000
#endif

// posted by the checking thread: wParam = row id, lParam = ExistsState
#define WM_HISTORY_EXISTS_RESULT (WM_APP + 0x31)
// posted by the checking thread when it's done (or was cancelled)
#define WM_HISTORY_CHECK_DONE    (WM_APP + 0x32)

enum {
    COL_LAST_OPENED = 0,
    COL_PATH,
    COL_OPEN_COUNT,
    COL_EXISTS,
    COL_PINNED,
    COL_COUNT
};

enum ExistsState {
    Exists_Checking = 0,  // not checked yet
    Exists_Yes,
    Exists_No,            // missing (incl. paths on a drive letter that doesn't exist)
    Exists_Network,       // skipped: \\server\share or a mapped network drive
    Exists_Removable,     // skipped: USB stick, card reader, ...
    Exists_CdDvd,         // skipped: CD/DVD drive
    Exists_Unknown,       // not checked (cancelled) or couldn't be determined
};

static const WCHAR *ExistsStateText(ExistsState state)
{
    switch (state) {
    case Exists_Checking:  return L"checking...";
    case Exists_Yes:       return L"Yes";
    case Exists_No:        return L"No";
    case Exists_Network:   return L"network";
    case Exists_Removable: return L"removable";
    case Exists_CdDvd:     return L"CD/DVD";
    default:               return L"?";
    }
}

// a copy of the data of one history entry (so that the dialog doesn't
// depend on DisplayState pointers which might be freed in the meantime)
struct HistoryRow {
    int         id;
    size_t      order;      // position in the history (most recently used first)
    WCHAR *     path;
    WCHAR *     lastOpened; // NULL if the entry has no date
    int         openCount;
    bool        pinned;
    ExistsState exists;
    WCHAR       openCountStr[16];

    HistoryRow() : id(0), order(0), path(NULL), lastOpened(NULL), openCount(0),
                   pinned(false), exists(Exists_Checking) { openCountStr[0] = 0; }
    ~HistoryRow() { free(path); free(lastOpened); }
};

// data shared between the dialog and the checking thread. It's reference
// counted so that the dialog can be closed without waiting for the thread
// (which might be stuck in a slow file system call)
struct ExistsCheckJob {
    LONG            refCount;
    volatile LONG   cancelled;
    HWND            hwnd;
    size_t          count;
    int *           ids;
    WCHAR **        paths;
};

static void ReleaseJob(ExistsCheckJob *job)
{
    if (InterlockedDecrement(&job->refCount) != 0)
        return;
    for (size_t i = 0; i < job->count; i++) {
        free(job->paths[i]);
    }
    free(job->paths);
    free(job->ids);
    free(job);
}

static bool StartsWith(const WCHAR *s, const WCHAR *prefix)
{
    return 0 == wcsncmp(s, prefix, wcslen(prefix));
}

// driveTypes caches GetDriveType results per drive letter (-1 = not cached)
static ExistsState CheckFileExists(const WCHAR *path, int driveTypes[26])
{
    if (!path || !*path)
        return Exists_Unknown;

    const WCHAR *p = path;
    if (StartsWith(p, L"\\\\?\\UNC\\"))
        return Exists_Network;
    if (StartsWith(p, L"\\\\?\\"))
        p += 4; // \\?\C:\... is a local path with the long path prefix
    else if (StartsWith(p, L"\\\\"))
        return Exists_Network; // \\server\share\...

    WCHAR letter = towupper(p[0]);
    if (letter < L'A' || letter > L'Z' || p[1] != L':')
        return Exists_Unknown; // no drive letter (shouldn't happen)

    int idx = letter - L'A';
    if (driveTypes[idx] < 0) {
        WCHAR root[4] = { letter, L':', L'\\', 0 };
        driveTypes[idx] = (int)GetDriveType(root);
    }
    switch (driveTypes[idx]) {
    case DRIVE_REMOTE:      return Exists_Network;
    case DRIVE_REMOVABLE:   return Exists_Removable;
    case DRIVE_CDROM:       return Exists_CdDvd;
    case DRIVE_NO_ROOT_DIR: return Exists_No; // the drive letter doesn't exist (anymore)
    }

    DWORD attr = GetFileAttributes(path);
    if (attr != INVALID_FILE_ATTRIBUTES)
        return Exists_Yes;
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_PATHNAME:
        return Exists_No;
    default:
        return Exists_Unknown;
    }
}

typedef BOOL (WINAPI *SetThreadErrorModeProc)(DWORD dwNewMode, LPDWORD lpOldMode);

static DWORD WINAPI ExistsCheckThread(LPVOID data)
{
    ExistsCheckJob *job = (ExistsCheckJob *)data;

    // don't let Windows show "There is no disk in the drive" message boxes
    // (SetThreadErrorMode is only available since Windows 7)
    SetThreadErrorModeProc setThreadErrorMode = (SetThreadErrorModeProc)
        GetProcAddress(GetModuleHandle(L"kernel32.dll"), "SetThreadErrorMode");
    if (setThreadErrorMode)
        setThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, NULL);

    int driveTypes[26];
    for (int i = 0; i < 26; i++) {
        driveTypes[i] = -1;
    }

    for (size_t i = 0; i < job->count && !job->cancelled; i++) {
        ExistsState state = CheckFileExists(job->paths[i], driveTypes);
        if (!job->cancelled)
            PostMessage(job->hwnd, WM_HISTORY_EXISTS_RESULT, (WPARAM)job->ids[i], (LPARAM)state);
    }
    if (!job->cancelled)
        PostMessage(job->hwnd, WM_HISTORY_CHECK_DONE, 0, 0);

    ReleaseJob(job);
    return 0;
}

struct HistoryDialogData {
    HWND                hwnd;
    HWND                hwndList;
    Vec<HistoryRow *>   rows;
    ExistsCheckJob *    job;
    bool                checking;
    int                 sortColumn;
    bool                sortAscending;

    HistoryDialogData() : hwnd(NULL), hwndList(NULL), job(NULL), checking(false),
                          sortColumn(COL_LAST_OPENED), sortAscending(false) { }
    ~HistoryDialogData() { DeleteVecMembers(rows); }
};

static int ScaleForDpi(HWND hwnd, int value)
{
    HDC hdc = GetDC(hwnd);
    int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(hwnd, hdc);
    return MulDiv(value, dpi, 96);
}

static HistoryRow *FindRowById(HistoryDialogData *data, int id)
{
    for (size_t i = 0; i < data->rows.Count(); i++) {
        if (data->rows.At(i)->id == id)
            return data->rows.At(i);
    }
    return NULL;
}

static int FindListItem(HistoryDialogData *data, HistoryRow *row)
{
    LVFINDINFO fi = { 0 };
    fi.flags = LVFI_PARAM;
    fi.lParam = (LPARAM)row;
    return ListView_FindItem(data->hwndList, -1, &fi);
}

static void UpdateStatusText(HistoryDialogData *data)
{
    size_t total = data->rows.Count(), checked = 0, missing = 0, skipped = 0;
    for (size_t i = 0; i < total; i++) {
        ExistsState state = data->rows.At(i)->exists;
        if (state != Exists_Checking)
            checked++;
        if (Exists_No == state)
            missing++;
        else if (state != Exists_Yes && state != Exists_Checking)
            skipped++;
    }

    ScopedMem<WCHAR> text;
    if (data->checking)
        text.Set(str::Format(L"Checking files... %d of %d", (int)checked, (int)total));
    else
        text.Set(str::Format(L"%d files checked: %d missing, %d skipped (network/removable/CD/DVD/unknown)",
                             (int)total, (int)missing, (int)skipped));
    SetDlgItemText(data->hwnd, IDC_HISTORY_STATUS, text);
}

static void UpdateButtons(HistoryDialogData *data)
{
    EnableWindow(GetDlgItem(data->hwnd, IDC_HISTORY_CANCEL_CHECK), data->checking);
    // missing files are only known once checking is done (or was cancelled)
    EnableWindow(GetDlgItem(data->hwnd, IDC_HISTORY_DELETE_MISSING), !data->checking);
}

static int CALLBACK CompareRows(LPARAM lp1, LPARAM lp2, LPARAM lpSort)
{
    HistoryRow *a = (HistoryRow *)lp1;
    HistoryRow *b = (HistoryRow *)lp2;
    HistoryDialogData *data = (HistoryDialogData *)lpSort;

    int res = 0;
    switch (data->sortColumn) {
    case COL_LAST_OPENED:
        // entries without a date are considered the oldest
        if (!a->lastOpened || !b->lastOpened)
            res = (a->lastOpened ? 1 : 0) - (b->lastOpened ? 1 : 0);
        else
            res = wcscmp(a->lastOpened, b->lastOpened);
        break;
    case COL_PATH:
        res = _wcsicmp(a->path, b->path);
        break;
    case COL_OPEN_COUNT:
        res = a->openCount < b->openCount ? -1 : a->openCount > b->openCount ? 1 : 0;
        break;
    case COL_EXISTS:
        res = _wcsicmp(ExistsStateText(a->exists), ExistsStateText(b->exists));
        break;
    case COL_PINNED:
        res = (a->pinned ? 1 : 0) - (b->pinned ? 1 : 0);
        break;
    }
    if (!data->sortAscending)
        res = -res;
    if (0 == res) {
        // keep the history order for otherwise equal entries
        res = a->order < b->order ? -1 : a->order > b->order ? 1 : 0;
    }
    return res;
}

static void SortList(HistoryDialogData *data)
{
    ListView_SortItems(data->hwndList, CompareRows, (LPARAM)data);

    // show the sort arrow on the sorted column only
    HWND hwndHeader = ListView_GetHeader(data->hwndList);
    for (int i = 0; i < COL_COUNT; i++) {
        HDITEM hdi = { 0 };
        hdi.mask = HDI_FORMAT;
        Header_GetItem(hwndHeader, i, &hdi);
        hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == data->sortColumn)
            hdi.fmt |= data->sortAscending ? HDF_SORTUP : HDF_SORTDOWN;
        Header_SetItem(hwndHeader, i, &hdi);
    }
}

static void OnColumnClick(HistoryDialogData *data, int column)
{
    if (column == data->sortColumn) {
        data->sortAscending = !data->sortAscending;
    } else {
        data->sortColumn = column;
        // dates, open counts and pinned entries are most useful with the
        // newest/highest/pinned ones first
        data->sortAscending = (COL_PATH == column || COL_EXISTS == column);
    }
    SortList(data);
}

static void InitColumns(HistoryDialogData *data)
{
    struct { const WCHAR *title; int width; int fmt; } cols[COL_COUNT] = {
        { L"Last Opened", 120, LVCFMT_LEFT  },
        { L"Path",        0,   LVCFMT_LEFT  }, // gets the remaining width
        { L"Open Count",  70,  LVCFMT_RIGHT },
        { L"Exists",      75,  LVCFMT_LEFT  },
        { L"Pinned",      50,  LVCFMT_LEFT  },
    };

    RECT rc;
    GetClientRect(data->hwndList, &rc);
    int fixedWidth = 0;
    for (int i = 0; i < COL_COUNT; i++) {
        cols[i].width = ScaleForDpi(data->hwnd, cols[i].width);
        fixedWidth += cols[i].width;
    }
    int pathWidth = rc.right - rc.left - fixedWidth - GetSystemMetrics(SM_CXVSCROLL);
    int minPathWidth = ScaleForDpi(data->hwnd, 150);
    cols[COL_PATH].width = pathWidth > minPathWidth ? pathWidth : minPathWidth;

    for (int i = 0; i < COL_COUNT; i++) {
        LVCOLUMN lvc = { 0 };
        lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        lvc.fmt = cols[i].fmt;
        lvc.cx = cols[i].width;
        lvc.pszText = (WCHAR *)cols[i].title;
        lvc.iSubItem = i;
        ListView_InsertColumn(data->hwndList, i, &lvc);
    }
}

static void FillList(HistoryDialogData *data)
{
    int nextId = 1;
    for (size_t i = 0; gFileHistory.Get(i); i++) {
        DisplayState *ds = gFileHistory.Get(i);
        if (!ds->filePath)
            continue;
        HistoryRow *row = new HistoryRow();
        row->id = nextId++;
        row->order = i;
        row->path = str::Dup(ds->filePath);
        row->lastOpened = ds->lastOpened ? str::conv::FromUtf8(ds->lastOpened) : NULL;
        row->openCount = ds->openCount;
        row->pinned = ds->isPinned;
        str::BufSet(row->openCountStr, dimof(row->openCountStr), ScopedMem<WCHAR>(str::Format(L"%d", ds->openCount)));
        data->rows.Append(row);

        // all texts are provided on demand through LVN_GETDISPINFO
        LVITEM item = { 0 };
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = (int)data->rows.Count() - 1;
        item.pszText = LPSTR_TEXTCALLBACK;
        item.lParam = (LPARAM)row;
        int idx = ListView_InsertItem(data->hwndList, &item);
        for (int col = 1; col < COL_COUNT; col++) {
            ListView_SetItemText(data->hwndList, idx, col, LPSTR_TEXTCALLBACK);
        }
    }
}

static void StartExistsCheck(HistoryDialogData *data)
{
    size_t count = data->rows.Count();
    ExistsCheckJob *job = AllocStruct<ExistsCheckJob>();
    job->refCount = 2; // one reference for the dialog, one for the thread
    job->hwnd = data->hwnd;
    job->count = count;
    job->ids = AllocArray<int>(count);
    job->paths = AllocArray<WCHAR *>(count);
    for (size_t i = 0; i < count; i++) {
        job->ids[i] = data->rows.At(i)->id;
        job->paths[i] = str::Dup(data->rows.At(i)->path);
    }

    HANDLE hThread = CreateThread(NULL, 0, ExistsCheckThread, job, 0, NULL);
    if (!hThread) {
        ReleaseJob(job);
        ReleaseJob(job);
        for (size_t i = 0; i < count; i++) {
            data->rows.At(i)->exists = Exists_Unknown;
        }
        data->checking = false;
        return;
    }
    CloseHandle(hThread);
    data->job = job;
    data->checking = true;
}

// stops the checking thread (it finishes the file it's currently checking
// on its own and then exits without reporting back)
static void StopExistsCheck(HistoryDialogData *data)
{
    if (!data->job)
        return;
    InterlockedExchange(&data->job->cancelled, 1);
    ReleaseJob(data->job);
    data->job = NULL;
}

static void OnCheckDone(HistoryDialogData *data)
{
    StopExistsCheck(data);
    data->checking = false;
    // entries which weren't checked because of cancelling
    for (size_t i = 0; i < data->rows.Count(); i++) {
        if (Exists_Checking == data->rows.At(i)->exists)
            data->rows.At(i)->exists = Exists_Unknown;
    }
    InvalidateRect(data->hwndList, NULL, FALSE);
    UpdateButtons(data);
    UpdateStatusText(data);
}

// removes the given rows from the file history, the list view and data->rows
static void DeleteRows(HistoryDialogData *data, Vec<HistoryRow *>& toDelete)
{
    if (0 == toDelete.Count())
        return;

    SendMessage(data->hwndList, WM_SETREDRAW, FALSE, 0);
    for (size_t i = 0; i < toDelete.Count(); i++) {
        HistoryRow *row = toDelete.At(i);
        // the entry might already be gone (e.g. purged by another window)
        DisplayState *ds = gFileHistory.Find(row->path);
        if (ds) {
            gFileHistory.Remove(ds);
            DeleteDisplayState(ds);
        }
        int idx = FindListItem(data, row);
        if (idx >= 0)
            ListView_DeleteItem(data->hwndList, idx);
        data->rows.Remove(row);
        delete row;
    }
    SendMessage(data->hwndList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(data->hwndList, NULL, TRUE);

    CleanUpThumbnailCache(gFileHistory);
    prefs::Save();
    UpdateStatusText(data);
}

static void OnDeleteSelected(HistoryDialogData *data)
{
    Vec<HistoryRow *> selected;
    int idx = -1;
    while ((idx = ListView_GetNextItem(data->hwndList, idx, LVNI_SELECTED)) >= 0) {
        LVITEM item = { 0 };
        item.mask = LVIF_PARAM;
        item.iItem = idx;
        if (ListView_GetItem(data->hwndList, &item))
            selected.Append((HistoryRow *)item.lParam);
    }
    if (0 == selected.Count())
        return;

    if (selected.Count() > 1) {
        ScopedMem<WCHAR> msg(str::Format(L"Delete %d entries from the history?", (int)selected.Count()));
        if (IDYES != MessageBox(data->hwnd, msg, L"Manage History", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2))
            return;
    }
    DeleteRows(data, selected);
}

static void OnDeleteMissing(HistoryDialogData *data)
{
    Vec<HistoryRow *> missing;
    for (size_t i = 0; i < data->rows.Count(); i++) {
        if (Exists_No == data->rows.At(i)->exists)
            missing.Append(data->rows.At(i));
    }
    if (0 == missing.Count()) {
        MessageBox(data->hwnd, L"No missing files were found.", L"Manage History", MB_OK | MB_ICONINFORMATION);
        return;
    }

    ScopedMem<WCHAR> msg(str::Format(L"Delete %d missing files from the history?", (int)missing.Count()));
    if (IDYES != MessageBox(data->hwnd, msg, L"Manage History", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2))
        return;
    DeleteRows(data, missing);
}

static void OnGetDispInfo(NMLVDISPINFO *di)
{
    if (!(di->item.mask & LVIF_TEXT))
        return;
    HistoryRow *row = (HistoryRow *)di->item.lParam;
    if (!row)
        return;
    const WCHAR *text = L"";
    switch (di->item.iSubItem) {
    case COL_LAST_OPENED: text = row->lastOpened ? row->lastOpened : L""; break;
    case COL_PATH:        text = row->path; break;
    case COL_OPEN_COUNT:  text = row->openCountStr; break;
    case COL_EXISTS:      text = ExistsStateText(row->exists); break;
    case COL_PINNED:      text = row->pinned ? L"Yes" : L""; break;
    }
    // the list view owns the buffer, we must copy into it
    str::BufSet(di->item.pszText, di->item.cchTextMax, text);
}

static INT_PTR OnNotify(HistoryDialogData *data, NMHDR *hdr)
{
    if (hdr->hwndFrom != data->hwndList)
        return FALSE;

    switch (hdr->code) {
    case LVN_GETDISPINFO:
        OnGetDispInfo((NMLVDISPINFO *)hdr);
        return TRUE;

    case LVN_COLUMNCLICK:
        OnColumnClick(data, ((NMLISTVIEW *)hdr)->iSubItem);
        return TRUE;

    case LVN_KEYDOWN: {
        NMLVKEYDOWN *kd = (NMLVKEYDOWN *)hdr;
        if (VK_DELETE == kd->wVKey) {
            OnDeleteSelected(data);
            return TRUE;
        }
        // the list view doesn't support Ctrl+A on its own
        if ('A' == kd->wVKey && IsCtrlPressed()) {
            ListView_SetItemState(data->hwndList, -1, LVIS_SELECTED, LVIS_SELECTED);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

static INT_PTR CALLBACK Dialog_ManageHistory_Proc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HistoryDialogData *data;

    if (WM_INITDIALOG == msg) {
        data = (HistoryDialogData *)lParam;
        SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)data);
        data->hwnd = hDlg;
        data->hwndList = GetDlgItem(hDlg, IDC_HISTORY_LIST);

        DIALOG_SIZER_START(sz)
            DIALOG_SIZER_ENTRY(IDC_HISTORY_LIST, DS_SizeX | DS_SizeY)
            DIALOG_SIZER_ENTRY(IDC_HISTORY_STATUS, DS_MoveY | DS_SizeX)
            DIALOG_SIZER_ENTRY(IDC_HISTORY_CANCEL_CHECK, DS_MoveX | DS_MoveY)
            DIALOG_SIZER_ENTRY(IDC_HISTORY_DELETE, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDC_HISTORY_DELETE_MISSING, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDCANCEL, DS_MoveX | DS_MoveY)
        DIALOG_SIZER_END()
        // also shows the sizing grip in the lower right corner and
        // prevents the dialog from becoming smaller than its initial size
        DialogSizer_Set(hDlg, sz, TRUE);

        ListView_SetExtendedListViewStyle(data->hwndList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        InitColumns(data);
        FillList(data);
        SortList(data);
        if (data->rows.Count() > 0)
            ListView_SetItemState(data->hwndList, 0, LVIS_FOCUSED, LVIS_FOCUSED);

        StartExistsCheck(data);
        UpdateButtons(data);
        UpdateStatusText(data);

        CenterDialog(hDlg);
        SetFocus(data->hwndList);
        return FALSE;
    }

    data = (HistoryDialogData *)GetWindowLongPtr(hDlg, GWLP_USERDATA);
    if (!data)
        return FALSE;

    switch (msg) {
    case WM_NOTIFY: {
        INT_PTR res = OnNotify(data, (NMHDR *)lParam);
        if (res)
            SetWindowLongPtr(hDlg, DWLP_MSGRESULT, 0);
        return res;
    }

    case WM_HISTORY_EXISTS_RESULT: {
        HistoryRow *row = FindRowById(data, (int)wParam);
        if (row) { // the row might have been deleted in the meantime
            row->exists = (ExistsState)lParam;
            int idx = FindListItem(data, row);
            if (idx >= 0)
                ListView_Update(data->hwndList, idx);
        }
        UpdateStatusText(data);
        return TRUE;
    }

    case WM_HISTORY_CHECK_DONE:
        OnCheckDone(data);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_HISTORY_DELETE:
            OnDeleteSelected(data);
            return TRUE;
        case IDC_HISTORY_DELETE_MISSING:
            OnDeleteMissing(data);
            return TRUE;
        case IDC_HISTORY_CANCEL_CHECK:
            OnCheckDone(data);
            return TRUE;
        case IDOK:
            // ignore Enter (there's no default button)
            return TRUE;
        case IDCANCEL:
            // Close button and Esc
            StopExistsCheck(data);
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void Dialog_ManageHistory(HWND hwndParent)
{
    // the dialog shows a snapshot of the history, so don't reload it while
    // the dialog is shown (changes by other processes are picked up after)
    prefs::SuspendHistoryReload();
    HistoryDialogData data;
    DialogBoxParam(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_DIALOG_MANAGE_HISTORY),
                   hwndParent, Dialog_ManageHistory_Proc, (LPARAM)&data);
    StopExistsCheck(&data);
    prefs::ResumeHistoryReload();
}
