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
transformations. Missing, duplicate, multivalue, unsafe and nonphysical fields
are explicitly excluded. Source ordinals identify matches and effects without
copying local paths.

The operation requires fresh source/rules evidence and one explicit Manual
decision. It fails closed for stale/changed selection, unchanged corrections,
existing rule-ID collisions, priority overflow and oversized batches. Limits:
128 captured sources, 128 fields/proposals on the correction source, 512 active
rules and 512-byte scalar values. It never truncates a batch into a claimed
complete impact result. The copied report is not an importable ruleset.

Portable regression covers immutable originals, REVIEW/disabled defaults,
exact Unicode values, multivalue/duplicate exclusion, ordering in both
directions, ID collisions, no-ops and bounds. Original foobar dialog QA dispatches
the production command, checks the real clipboard, menu and row tooltip,
preserves identities across sorting and rejects stale/wrong-view/non-Manual/
multiple/invalid selections without replacing the clipboard.

This advances MMS-NRM-07 only for explicit detached drafting and impact review.
The graphical editor, validated installation/import and complete requirement
remain open. Installed-owner visual acceptance is separate from exact-source
CI. Productive writers remain disabled.
