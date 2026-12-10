Custom build of SumatraPDF 3.0 - changes from the official version
==================================================================

Defaults
- Automatic update checks are off
- Tabs are off (classic menu bar visible)
- Document restrictions are ignored (printing and copying are always allowed)

Colors
- Custom Colors (toolbar button, View menu, Ctrl+Shift+C) switches between
  your own text/background colors and the document's original colors

File history
- The history is kept in its own file, SumatraPDF-history.txt, next to
  SumatraPDF-settings.txt
- Each entry records when the file was last opened; old entries are removed
  automatically (FileHistoryMaxAgeDays = 90 and FileHistoryMaxCount = 200,
  set at the top of the history file)
- File > Manage History lists the history and lets you delete entries,
  including files that no longer exist

Windows and instances
- Settings > Allow Only Single Instance: files opened from Explorer go to
  the running SumatraPDF; without tabs, the current document is replaced
- Settings > Use Tabs: documents open as tabs, shown below the toolbar with
  the normal Windows title bar
- Opening several files at once from the command line switches to tabs
- Shift+double-click a file in Explorer to open it in a new window
- New windows open where the last window was (not per document) and are
  always kept fully on a visible monitor

Navigation and help
- Ctrl+Shift+PgUp / Ctrl+Shift+PgDn open the previous / next file in the
  same folder (same as Ctrl+Shift+Left / Right)
- Help > Keyboard Shortcuts (F1) shows a searchable list of all keyboard
  and mouse shortcuts
- Settings > Explore Settings Folder opens the folder containing the
  settings and history files

==================================================================

SumatraPDF is a multi-format (PDF, EPUB, MOBI, FB2, CHM, XPS, DjVu) reader
for Windows under (A)GPLv3 license, with some code under BSD license (see
AUTHORS).

The main source repository is at http://code.google.com/p/sumatrapdf/ ,
a read-only git mirror is at https://github.com/kjk/sumatrapdf .

Want to join the project and contribute code? Read
https://code.google.com/p/sumatrapdf/wiki/JoinTheProject

To compile you need Visual Studio 2008, 2010, 2012 or 2013 (Express).
Either open the right solution from vs directory or call nmake from a
Visual Studio command prompt. For creating (pre)release builds and the
installer, call scripts/build-release.bat (requires Python).
