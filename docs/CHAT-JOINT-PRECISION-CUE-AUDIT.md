# Joint Studio batch and Precision CUE audit

MMS-WF-02/06, MMS-CUE-07/08: explicit native Audit, Copy audit and Copy issues now include current Precision CUE review status from the existing child dispatch decision. It distinguishes absent/pending/blocked review, a verified selected disc, and the complete reviewed disc set (including a single-disc set). Status is fixed path-free text, not provider text, file paths, CUE bytes or permission. No background scan, new engine or writer enablement. Existing batch-only publication still requires more than one disc and its separate operation fence. The common decision owns its parent callback and rejects a retired child before accessing it; control and copy consumers check live identity.

Original host QA calls the actual parent workflow audit with the live child: unconfirmed, verified, hidden page, blocked parent, restored parent, wrong owner. Multi-disc original HWND QA changes the nonselected cached postimage and verifies that selected-disc readiness cannot claim the full set. Existing no-write and publication holds remain mandatory.

Base CHAT `24815d50bda8d0d20365dde3616540d8fbb57ee1`, AGENT donor `eb2be7c4f786e7e487a19f5c29e9a5f88fefccb0` already integrated. Independent receiving exact-SHA CI is required; this is source preparation, not final product acceptance.
