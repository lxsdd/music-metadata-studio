# Explicit correction rule draft

In Review, manually correct one scalar proposal, select that proposal and
right-click **Create rule from my correction**. The command copies a
human-readable disabled REVIEW rule draft and its captured-batch impact.
It does not install a rule, change a ruleset revision or approve metadata.

The draft retains an exact case-sensitive original value and replacement,
one field name, a deterministic ID, rationale and a priority after the
current rules. The same normalizer engine evaluates a temporary enabled copy
against all captured sources, including tracks hidden by display filters.
Counts distinguish exact original matches, effective changes, aliases only
reached after earlier transformations and original matches shadowed by those
transformations. Every captured source also has one source-ordered explanation
with its original value, current-rule result and temporary-draft result. Exact
effects, indirect effects, earlier-rule blockers, already-satisfied replacements
and case-sensitive misses remain distinct. Missing, duplicate, empty/multivalue,
unsafe, oversized and nonphysical fields receive concrete exclusion reasons;
their omitted values are never presented as empty replacements or flattened. Source ordinals identify matches and effects without
copying local paths.

The operation requires fresh source/rules evidence and one explicit Manual
decision. It fails closed for stale/changed selection, unchanged corrections,
existing rule-ID collisions, priority overflow and oversized batches. Limits:
128 captured sources, 128 fields/proposals on the correction source, 512 active
rules and 512-byte scalar values. It never truncates a batch into a claimed
complete impact result. The copied report is not an importable ruleset.

For lossless transfer, the same Review context menu also offers **Copy correction
rule JSON**. It repeats the fresh source/impact checks and copies one disabled
REVIEW rule in the existing schema-v1 envelope. Exact UTF-8 values, stable ID,
priority, field/match scope and provenance survive the canonical strict parser.
The envelope is explicitly named `studio.detached-correction-draft` with revision
`draft-only-v1`; it is not the active ruleset or a replacement for it. No import,
installation, automatic enabling or profile setting mutation is performed.
The report and JSON are separate explicit clipboard actions, never background
learning or a persisted approval.

To check a transferred draft against a fresh batch, explicitly choose **Copy
impact of clipboard rule draft** from the Review context menu. This reads the
supported single-rule JSON envelope and replaces the clipboard with its fresh
per-source impact report. It works without a selected proposal or a local Manual
decision. The report marks the clipboard origin as unverified and does not claim
that the current track was the source of the correction. Active rule-ID or
priority conflicts block the preview; the rule is never silently reprioritized.
Foreign versions/profiles, enabled/non-REVIEW rules, multi-rule payloads, malformed
or oversized input are rejected. Intake is limited to 16 KiB UTF-8. Captured
sources, rules, Review context and clipboard input are rechecked before output;
the final clipboard comparison and replacement share one Windows clipboard lock.
No rule or profile is imported, installed, enabled or staged by this action.

Portable regression covers immutable originals, REVIEW/disabled defaults,
exact Unicode values, multivalue/duplicate exclusion, ordering in both
directions, ID collisions, no-ops and bounds. Original foobar dialog QA dispatches
the production command, checks the real clipboard, menu and row tooltip,
preserves identities across sorting and rejects stale/wrong-view/non-Manual/
multiple/invalid selections without replacing the clipboard. The JSON command
uses that same production path and rejects the same queued invalid commands.
Portable round-trip cases include Unicode, quotes, backslashes and JSON-shaped
literal tag text; enabled/SAFE/foreign-ID/broadened-scope/malformed/oversized
exports are rejected. Per-source regressions cover all effect/exclusion classes, exact
three-value samples, complete 128-source coverage and atomic refusal of malformed,
multiline or overlong existing-rule output. The copied report is bounded to
256 Ki UTF-16 code units and fails closed rather than returning a partial report.
Producer output is also passed through the unchanged
shared native C ABI: a disabled draft is an exact no-op, a deliberately enabled
synthetic in-memory QA copy proves the fixture can produce a REVIEW proposal,
and an unsupported schema returns an ABI error. This is ABI compatibility
coverage, not an installed DJ Library application acceptance claim.

This advances MMS-NRM-07 and the read-only staged-validation portion of MMS-CFG-08
for explicit detached drafting, transfer intake and impact review.
The graphical editor, validated installation/import and complete requirement
remain open. Installed-owner visual acceptance is separate from exact-source
CI. Productive writers remain disabled.
