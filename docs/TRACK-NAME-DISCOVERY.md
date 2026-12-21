# Review queue filename discovery

Studio Review and Original tags share a native **Name contains** EDIT and **Clear** button in the existing workspace. The literal substring matches captured filenames, combined with the Tracks status filter and current sort. ASCII case is ignored; non-ASCII UTF-8 bytes match exactly. Wildcards and regex have no special meaning. The query is limited to 128 UTF-16 code units (512 UTF-8 bytes) and stays in this window only.

Filtering preserves only explicitly marked visible source IDs. Hidden selections are dropped, and clearing a query does not reselect them. A detail/focus fallback is not batch or CUE selection. Clear preserves the status filter. Targeted navigation and snapshot refresh that reset the status filter also clear the name query so their source can be revealed. Find, File locations, History and Precision CUE do not show this toolbar; hidden, stale and wrong-HWND notifications cannot alter its queue.

No network lookup, normalizer decision, source metadata or consent changes occur. Original metadata remains available without flattening its values. MMS-UI-07 is advanced; installed-owner visual, DPI and accessibility acceptance remains separate.

Portable regressions cover literal/ASCII/Unicode matching, sorted duplicate filenames, composed scopes, empty results, clear, stale and duplicate source IDs and query bounds. Original Studio HWND regressions exercise EDIT notifications, selection retention/removal, no automatic reselection, status composition, wrong-origin/hidden/Find/stale command rejection and unchanged Manual decisions, provider generation and physical tagged-WAV bytes. Win32/x64 execution is qualified only by exact-head CI.
