# AGENT review: exact bulk decision confirmation

Reviewed AGENT parent: `26995f161217e5cda7cec73230eef0f05d3e9364`. CHAT Draft #67 was still `e17999e9e291ce6f69a34b68e600082e5783d106` at review entry; its changes were already contained in the AGENT ancestry, with no new donor delta. The prior outgoing filter correction remains in the AGENT branch. No CHAT source/ref or controller was modified.

## Confirmed concurrency defect (MMS-WF-05 / MMS-NRM-08)

Bulk Review uses a real default-No MessageBox, which pumps native messages. The original implementation rechecked scope, proposal coordinates, changed-decision COUNT, manual input, source snapshots and rules. It did not retain the exact preexisting decisions. For ACCEPT, `[Pending, Accept]` and `[Accept, Reject]` both have one changing decision. Exchanging these states during confirmation therefore passed the count check and overwrote a newly changed decision. Changing an existing Manual string while preserving its action/count was likewise invisible.

The production path now captures an owned exact action/manual-value preimage for the sorted target scope before showing confirmation. After scope revalidation it compares every scoped action and exact manual byte string before any staging. Existing count, source, field, manual-input and rules guards remain. A conflict rejects the outer operation; it preserves the decisions that changed during the modal interval. No hash collision, aliased string reference or whole-library copy is used. Capture is bounded to the existing one-million proposal / 100,000 source limits and 32 MiB aggregate manual bytes; oversized scopes fail before prompting and can be reviewed in smaller batches.

## Qualification and exchange scope

Portable tests distinguish equal-count exchanged actions, changed Manual bytes, unchanged state, stale/duplicate/unsorted coordinates, invalid action and resource bounds. The original Studio HWND regression opens the actual production bulk MessageBox and uses a thread-local disposable CBT hook to exercise default-No, stable Yes, equal-count races and Manual-byte races while that modal dialog is active. The hook exists only in the QA include, catches callback exceptions, removes itself and never replaces the production consent implementation. The fixture uses generated tagged WAV metadata; complete source bytes are reread unchanged after the stable Yes in-memory action.

The receiving commit containing this receipt is the source to review/import. Exact receiving CI, original-host results and zero-artifact evidence are in its task result. CHAT may independently import the correction by exact SHA after checking its own current source and overlaps. No new feature, rule revision, writer, productive tag/media/CUE/database operation, binary publication or release. Installed Owner, screenreader and protected/product acceptance remain separate.
