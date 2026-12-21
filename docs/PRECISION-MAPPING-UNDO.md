# Mapping-only Undo/Redo

Right-click a closed Precision CUE disc or MP3 picker, or use Shift+F10, then
choose **Undo last disc mapping change** or **Redo last disc mapping change**.
The pair restores or reapplies one explicit Assign/Clear/Swap edit in memory. Only
one direction is available at a time. A genuine new Assign/Clear/Swap edit invalidates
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
unchanged inputs and rejection of stale/no-op/arbitrary multi-disc/invalid inverses. Exact two-disc exchanges have reversible history; arbitrary bulk replacements do not.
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

## Explicit disc exchange

Choose an already assigned disc and select an MP3 currently assigned to a different disc. Right-click either closed picker (or Shift+F10) and choose **Swap this disc with the disc using the selected MP3**. Both assignments change atomically; the remaining discs, including unassigned ones, stay untouched. Assign continues to reject a file already used elsewhere. Selecting a free MP3 or an unassigned current disc requires ordinary Assign instead.

The context action is enabled only for a valid current exchange. The existing canonical validator must accept both endpoints and a duration-compatible completion. Unknown duration remains REVIEW, never mastering/edition evidence. Dispatch pins exact selectors, full release, mappings and source observations, checks fresh Studio eligibility and physical identity, then validates the same context again. Rejected exchanges preserve mapping, report and confirmation. A successful exchange invalidates CUE/export/report navigation/History binding and edition confirmation. Preview and confirm again; Undo/Redo restores only assignments. The chooser follows its new assigned file, so a queued repeated exchange cannot silently reverse the edit.

Portable and original Win32/x64 regressions cover full and partial swaps, duration incompatibility, unknown lengths, unchanged other discs, invalid/unassigned/same-file selectors, arbitrary multi-disc history rejection, Undo/Redo, stale parent, busy lookup, mid-dispatch release/selection changes and changed disposable physical bytes. No files are modified by Swap and no approval or writer is added. Installed-owner visual/keyboard acceptance remains separate.
