# Mapping-only Undo

Right-click a closed Precision CUE disc or MP3 picker, or use Shift+F10, then
choose **Undo last disc mapping change**. This restores one previous explicit
Assign/Clear edit in memory. Selecting a picker entry is not an edit; repeated
no-op Assign/Clear clicks do not replace the last genuine mapping change.

Undo is one-shot. It never restores CUE text, a reviewed export, a History
preview link, edition confirmation or write approval. Preview the restored
mapping and confirm the exact edition again. A new lookup/reset, new release
or closing the workspace discards the Undo state. It is not stored in a foobar
profile or a metadata database.

The saved edit binds exact previous/applied mappings, the complete primary
release and ordered local-file evidence (path, basename, duration and captured
physical identity). Dispatch checks the current mapping/release/controls,
fresh parent eligibility and unchanged physical source observations, then
reuses the canonical partial-mapping validator. A foreign mapping, changed
edition/source, busy lookup or impossible restoration is blocked. Duration
agreement remains a planning constraint, never proof of mastering.

Portable regressions cover Assign/Clear restoration, unknown durations,
unchanged inputs and rejection of stale/no-op/multi-disc/invalid inverses.
Original foobar dialog QA exercises the actual production command and context
menu factory, restores partial and complete mappings, retains the genuine edit
across no-ops, rejects changed source/edition/parent/busy contexts and proves
that a previously confirmed CUE stays discarded. Physical-byte mutation uses
only a disposable synthetic fixture. Installed-owner visual/keyboard acceptance
remains separate from exact-source Win32/x64 CI.

This advances the shared read-only workflow and CUE planning. It adds no media,
tag, CUE or database writer and does not complete the broader Undo/Redo or
productive-write acceptance requirements.
