# LayoutFixer v2

Windows 10/11 background utility.

## Hotkeys
- `\\` — convert selected text to the next installed layout in this order: Ukrainian → Russian → English (US) → German → Ukrainian. Missing layouts are skipped.
- `Ctrl + \\` — insert a literal backslash at the caret (or replace the current selection), without conversion.

The app runs in the system tray, suppresses the hotkey to prevent the Windows beep, does not switch the active Windows layout, and prevents multiple instances.

## GitHub build
Upload all repository files, including `.github/workflows/build.yml`. GitHub Actions builds the Windows x64 executable. Download `LayoutFixer-Windows-x64` from the successful run's Artifacts section.

## Limitations
- All four layouts should be installed for the full requested cycle.
- Detection uses distinguishing characters: Ukrainian і/ї/є/ґ, Russian ы/э/ё/ъ, German ä/ö/ü/ß. Plain Latin text without German-specific letters is ambiguous; the active layout in the foreground application is used as fallback.
- The app remembers the last converted output so repeated presses can continue the cycle.
- Plain-text clipboard contents are restored after paste; rich clipboard formats are not preserved.
- Some apps may block simulated Ctrl+C/Ctrl+V. Test in Notepad first.
- The hotkey uses Windows VK_OEM_5; physical key position can vary by keyboard.
