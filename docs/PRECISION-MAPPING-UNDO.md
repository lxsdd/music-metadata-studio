# Mapping-only Undo/Redo

Right-click a closed Precision CUE disc or MP3 picker, or use Shift+F10, then
choose **Undo last disc mapping change** or **Redo last disc mapping change**.
The pair restores or reapplies one explicit Assign/Clear edit in memory. Only
one direction is available at a time. A genuine new Assign/Clear edit invalidates
Redo; selecting a picker entry, no-op clicks and previewing do not discard it.

Each direction is one-shot until the opposite direction succeeds. Neither
restores CUE text, a reviewed export, a History preview link, edition confirmation
or write approval. Even Redo after a fresh approved preview discards that review.
Preview the resulting mapping and confirm the exact edition again. A new lookup/
reset, new release or closing the workspace discards both directions. Nothing
is stored in a foobar profile or a metadata database.

The saved edit binds exact previous/applied mappings, the complete primary
release and ordered local-file evidence (path, basename, duration and captured
physical identity). Dispatch checks the current mapping/release/controls,
fresh parent eligibility and unchanged physical source observations, then
reuses the canonical partial-mapping validator. A foreign mapping, changed
edition/source, busy lookup or impossible restoration is blocked. Duration
agreement remains a planning constraint, never proof of mastering.

Portable regressions cover both directions of Assign/Clear restoration, unknown durations,
unchanged inputs and rejection of stale/no-op/multi-disc/invalid inverses.
Original foobar dialog QA exercises the actual production command and context
menu factory, restores partial and complete mappings, retains the genuine edit
across no-ops, rejects changed source/edition/parent/busy contexts and proves
that a previously confirmed CUE stays discarded. Redo regressions cover queued
replay, pending/stale/foreign contexts, new-edit invalidation, no-op preservation
and changed physical bytes in the forward direction. Physical-byte mutation uses
only a disposable synthetic fixture. Installed-owner visual/keyboard acceptance
remains separate from exact-source Win32/x64 CI.

This advances the shared read-only workflow and CUE planning. It adds no media,
tag, CUE or database writer and does not complete the broader Undo/Redo or
multi-level history or broader productive-write acceptance requirements.
