/* Copyright 2014 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/* Help -> Keyboard Shortcuts dialog (F1)

   Shows gShortcuts in a list view (report mode) with the columns Keys and
   Description. Typing into "Filter keys" or "Filter description" only shows
   the rows containing that text (case-insensitive; spaces are ignored for
   the keys filter). Both filters apply at the same time. Columns can be
   sorted by clicking their header (clicking again reverses the order).
*/

#include "BaseUtil.h"
#include "ShortcutsDialog.h"

#include "DialogSizer.h"
#include "resource.h"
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

struct ShortcutInfo {
    const WCHAR *keys;
    const WCHAR *description;
};

// The list of shortcuts shown in the dialog. Keys doing the same or the
// opposite thing are combined into one row, but each combination is written
// out in full so that filtering for e.g. "ctrl+shift+pgdn" finds it.
// NOTE: this list is maintained by hand - when changing keyboard shortcuts
// (accelerators in SumatraPDF.rc, FrameOnKeydown/FrameOnChar in
// SumatraPDF.cpp, mouse handling in Canvas.cpp), update it as well
static ShortcutInfo gShortcuts[] = {
    // common commands
    { L"Ctrl+O",                    L"Open a document" },
    { L"Ctrl+S",                    L"Save a copy of the document (Save As)" },
    { L"Ctrl+P",                    L"Print" },
    { L"Ctrl+W, Ctrl+F4",           L"Close the document" },
    { L"Ctrl+Q",                    L"Exit SumatraPDF" },
    { L"Ctrl+C, Ctrl+Insert",       L"Copy the selection" },
    { L"Ctrl+A",                    L"Select all" },
    { L"Ctrl+F, /",                 L"Find" },

    // single keys
    { L"q",                         L"Close the current document/tab (exits if it's the last window)" },
    { L"r",                         L"Reload the document" },
    { L"g, Ctrl+G",                 L"Go to page" },
    { L"n, p",                      L"Next / previous page" },
    { L"j, k",                      L"Scroll down / up" },
    { L"z",                         L"Cycle zoom: fit page, fit width, fit content" },
    { L"c",                         L"Toggle continuous view" },
    { L"b, Shift+B",                L"Flip a single page forward / back (facing or book view)" },
    { L"+, =, -",                   L"Zoom in / out" },
    { L"i",                         L"Show the current page number (when the toolbar is hidden or in fullscreen)" },
    { L"m",                         L"Show the cursor position in cm / in / pt" },
    { L"Backspace, Shift+Backspace", L"Navigate back / forward (link history)" },
    { L"Enter, Shift+Enter",        L"Next / previous screen (like Space)" },
    { L"Numpad *, Numpad /",        L"Rotate right / left" },
    { L"Esc",                       L"Cancel a search, leave presentation mode or fullscreen, clear the search highlight (exits if EscToExit is set)" },

    // Ctrl/Shift/Alt combinations
    { L"Ctrl+Shift+Left, Ctrl+Shift+Right, Ctrl+Shift+PgUp, Ctrl+Shift+PgDn", L"Previous / next file in the same folder" },
    { L"Alt+Left, Alt+Right",       L"Navigate back / forward (link history)" },
    { L"Ctrl+Up, Ctrl+Down",        L"Previous / next screen" },
    { L"Ctrl+Plus, Ctrl+Minus",     L"Zoom in / out" },
    { L"Ctrl+Shift+Plus, Ctrl+Shift+Minus", L"Rotate right / left" },
    { L"Ctrl+0, Ctrl+1, Ctrl+2, Ctrl+3", L"Zoom: fit page / actual size / fit width / fit content" },
    { L"Ctrl+6, Ctrl+7, Ctrl+8",    L"View: single page / facing / book view" },
    { L"Ctrl+Y",                    L"Custom zoom" },
    { L"Ctrl+Shift+C",              L"Toggle custom colors (your text/background colors vs. the document's own)" },
    { L"Ctrl+D",                    L"Document properties" },
    { L"Ctrl+Shift+S",              L"Save a shortcut to the current view" },
    { L"Ctrl+Tab, Ctrl+Shift+Tab",  L"Next / previous tab (tabs mode)" },

    // function keys
    { L"F1",                        L"Show this list of keyboard shortcuts" },
    { L"F2",                        L"Rename the file" },
    { L"F3, Shift+F3",              L"Find next / previous" },
    { L"Ctrl+F3, Ctrl+Shift+F3",    L"Find next / previous occurrence of the selected text" },
    { L"F5, Ctrl+L, Shift+F11",     L"Presentation mode" },
    { L"F11, Ctrl+Shift+L",         L"Fullscreen" },
    { L"F6",                        L"Move the keyboard focus between panes" },
    { L"F8",                        L"Show / hide the toolbar" },
    { L"F9",                        L"Show / hide the menu bar" },
    { L"F12",                       L"Show / hide the bookmarks" },

    // presentation mode
    { L"b, .",                      L"Black screen (presentation mode; any key returns)" },
    { L"w",                         L"White screen (presentation mode; any key returns)" },
    { L"Left click, Shift+Left click", L"Next / previous page (presentation mode)" },
    { L"Right click, Shift+Right click", L"Previous / next page (presentation mode)" },
    { L"Ctrl+Right click",          L"Context menu (presentation mode)" },

    // mouse
    { L"Ctrl+Wheel, Right button+Wheel", L"Zoom in / out" },
    { L"Middle click",              L"Auto-scroll (move the mouse to scroll)" },
    { L"Left drag (on text)",       L"Select text" },
    { L"Left drag (off text), Shift+Left drag, Right drag", L"Pan / scroll the page" },
    { L"Ctrl+Left drag (on text), Ctrl+Alt+Left drag", L"Rectangular selection" },
    { L"Alt+Left drag",             L"Select text starting anywhere" },
    { L"Double-click (on text)",    L"Select a word" },

    // Explorer
    { L"Shift+Double-click (in Explorer)", L"Open the file in a new window (when single instance or tabs is on)" },
};

enum { COL_KEYS = 0, COL_DESCRIPTION, COL_COUNT };

struct ShortcutsDialogData {
    HWND    hwnd;
    HWND    hwndList;
    int     sortColumn;     // -1 = the order of gShortcuts
    bool    sortAscending;

    ShortcutsDialogData() : hwnd(NULL), hwndList(NULL), sortColumn(-1), sortAscending(true) { }
};

// returns a lower-case copy of s, without spaces if removeSpaces is set
static WCHAR *NormalizeForFilter(const WCHAR *s, bool removeSpaces)
{
    WCHAR *res = str::Dup(s ? s : L"");
    CharLowerBuff(res, (DWORD)str::Len(res));
    if (removeSpaces) {
        WCHAR *dst = res;
        for (WCHAR *src = res; *src; src++) {
            if (*src != L' ')
                *dst++ = *src;
        }
        *dst = 0;
    }
    return res;
}

static bool MatchesFilter(const WCHAR *text, const WCHAR *normalizedFilter, bool removeSpaces)
{
    if (!*normalizedFilter)
        return true;
    ScopedMem<WCHAR> normalized(NormalizeForFilter(text, removeSpaces));
    return wcsstr(normalized, normalizedFilter) != NULL;
}

static int CALLBACK CompareShortcuts(LPARAM lp1, LPARAM lp2, LPARAM lpSort)
{
    ShortcutsDialogData *data = (ShortcutsDialogData *)lpSort;
    int res = 0;
    if (COL_KEYS == data->sortColumn)
        res = _wcsicmp(gShortcuts[lp1].keys, gShortcuts[lp2].keys);
    else if (COL_DESCRIPTION == data->sortColumn)
        res = _wcsicmp(gShortcuts[lp1].description, gShortcuts[lp2].description);
    if (!data->sortAscending)
        res = -res;
    if (0 == res) // keep the list order for otherwise equal rows
        res = (int)(lp1 - lp2);
    return res;
}

static void SortList(ShortcutsDialogData *data)
{
    if (data->sortColumn >= 0)
        ListView_SortItems(data->hwndList, CompareShortcuts, (LPARAM)data);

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

// (re)fills the list with the shortcuts matching both filters
static void FillList(ShortcutsDialogData *data)
{
    ScopedMem<WCHAR> keysFilter(win::GetText(GetDlgItem(data->hwnd, IDC_SHORTCUTS_FILTER_KEYS)));
    ScopedMem<WCHAR> descFilter(win::GetText(GetDlgItem(data->hwnd, IDC_SHORTCUTS_FILTER_DESC)));
    ScopedMem<WCHAR> keysNorm(NormalizeForFilter(keysFilter, true));
    ScopedMem<WCHAR> descNorm(NormalizeForFilter(descFilter, false));

    SendMessage(data->hwndList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(data->hwndList);
    int shown = 0;
    for (int i = 0; i < (int)dimof(gShortcuts); i++) {
        if (!MatchesFilter(gShortcuts[i].keys, keysNorm, true) ||
            !MatchesFilter(gShortcuts[i].description, descNorm, false))
            continue;
        LVITEM item = { 0 };
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = shown;
        item.pszText = (WCHAR *)gShortcuts[i].keys;
        item.lParam = (LPARAM)i;
        int idx = ListView_InsertItem(data->hwndList, &item);
        ListView_SetItemText(data->hwndList, idx, COL_DESCRIPTION, (WCHAR *)gShortcuts[i].description);
        shown++;
    }
    SortList(data);
    SendMessage(data->hwndList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(data->hwndList, NULL, TRUE);

    ScopedMem<WCHAR> count(str::Format(L"%d of %d shortcuts", shown, (int)dimof(gShortcuts)));
    SetDlgItemText(data->hwnd, IDC_SHORTCUTS_COUNT, count);
}

static void InitColumns(ShortcutsDialogData *data)
{
    RECT rc;
    GetClientRect(data->hwndList, &rc);
    int width = rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL);
    int keysWidth = width * 2 / 5;

    LVCOLUMN lvc = { 0 };
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    lvc.pszText = L"Keys";
    lvc.cx = keysWidth;
    lvc.iSubItem = COL_KEYS;
    ListView_InsertColumn(data->hwndList, COL_KEYS, &lvc);
    lvc.pszText = L"Description";
    lvc.cx = width - keysWidth;
    lvc.iSubItem = COL_DESCRIPTION;
    ListView_InsertColumn(data->hwndList, COL_DESCRIPTION, &lvc);
}

static void OnColumnClick(ShortcutsDialogData *data, int column)
{
    if (column == data->sortColumn) {
        data->sortAscending = !data->sortAscending;
    } else {
        data->sortColumn = column;
        data->sortAscending = true;
    }
    SortList(data);
}

static INT_PTR CALLBACK Dialog_KeyboardShortcuts_Proc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    ShortcutsDialogData *data;

    if (WM_INITDIALOG == msg) {
        data = (ShortcutsDialogData *)lParam;
        SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)data);
        data->hwnd = hDlg;
        data->hwndList = GetDlgItem(hDlg, IDC_SHORTCUTS_LIST);

        DIALOG_SIZER_START(sz)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_LIST, DS_SizeX | DS_SizeY)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_KEYS_LABEL, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_FILTER_KEYS, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_DESC_LABEL, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_FILTER_DESC, DS_MoveY | DS_SizeX)
            DIALOG_SIZER_ENTRY(IDC_SHORTCUTS_COUNT, DS_MoveY)
            DIALOG_SIZER_ENTRY(IDCANCEL, DS_MoveX | DS_MoveY)
        DIALOG_SIZER_END()
        // also shows the sizing grip in the lower right corner and
        // prevents the dialog from becoming smaller than its initial size
        DialogSizer_Set(hDlg, sz, TRUE);

        ListView_SetExtendedListViewStyle(data->hwndList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
        InitColumns(data);
        FillList(data);

        CenterDialog(hDlg);
        // start with the keyboard focus in "Filter keys" so that typing filters right away
        SetFocus(GetDlgItem(hDlg, IDC_SHORTCUTS_FILTER_KEYS));
        return FALSE;
    }

    data = (ShortcutsDialogData *)GetWindowLongPtr(hDlg, GWLP_USERDATA);
    if (!data)
        return FALSE;

    switch (msg) {
    case WM_NOTIFY: {
        NMHDR *hdr = (NMHDR *)lParam;
        if (hdr->hwndFrom == data->hwndList && LVN_COLUMNCLICK == hdr->code) {
            OnColumnClick(data, ((NMLISTVIEW *)hdr)->iSubItem);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_SHORTCUTS_FILTER_KEYS:
        case IDC_SHORTCUTS_FILTER_DESC:
            if (EN_CHANGE == HIWORD(wParam)) {
                FillList(data);
                return TRUE;
            }
            break;
        case IDOK:
            // ignore Enter (there's no default button)
            return TRUE;
        case IDCANCEL:
            // Close button and Esc
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void Dialog_KeyboardShortcuts(HWND hwndParent)
{
    // the filters aren't remembered: each time the dialog starts unfiltered
    ShortcutsDialogData data;
    DialogBoxParam(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_DIALOG_SHORTCUTS),
                   hwndParent, Dialog_KeyboardShortcuts_Proc, (LPARAM)&data);
}
