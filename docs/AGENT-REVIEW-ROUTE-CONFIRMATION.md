# AGENT review: route candidates versus reentrant metadata review

Reviewed parent `49f5f5541f31c534f20aab71930be49f6aadd0df`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106` at review entry. No new donor delta; previous AGENT corrections remain in this branch. No CHAT or controller write.

## Confirmed finding (MMS-WF-05/06, MMS-FILE-01)

File locations builds candidate PreviewEntry copies before its multi-source default-No confirmation. Their staged metadata was not revalidated afterwards. A reentrant native Manual review could change decisions and live staged metadata while the dialog pumped messages. The original source/rules/settings/selection checks could all still pass, after which swapping in an old candidate overwrote the new staged document while keeping the new ReviewDecision. This separated the raw route from its authoritative reviewed metadata.

After excluding exact route no-ops, the original path now captures exact scoped review decisions using the bounded preimage helper. Immediately before publication it regenerates the source/proposal target scope and verifies its exact actions/manual bytes, and compares each candidate's staged document with its live entry. Conflicts reject the outer route operation and preserve the newer review, its undo and its staged metadata. No extra metadata-document clone is needed: candidate copies already contain the old staged document. Existing source/rules/selection/settings gates remain. No-op routes still return before snapshot allocation and before any modal dialog.

## Original qualification and exchange

The existing native modal QA hook now accepts a scoped expected title. Two distinct physical synthetic fixtures exercise the actual multi-source route MessageBox: default-No, stable Yes, a production Manual review while that modal is active, and repeated exact no-op without another dialog/history event. The race must report the new specific guard, retain the newer decision and staged data, and leave route intent unstaged. Physical WAV bytes remain unchanged. Bulk metadata-review modal tests remain in the same suite. Portable preimage tests continue to apply; exact receiving SHA Win32/x64/core CI and artifact evidence are in the source result.

The receiving commit containing this receipt is the outgoing review candidate for independent CHAT import against its own current source. No new product feature, writer, API/OAuth action, binary, installation, merge or release; Owner/visual/screenreader/protected acceptance remains separate.
