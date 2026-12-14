# Captured-duration disc choices

Before a reviewed CUE is active, selecting an MP3 in the existing Precision
CUE picker displays a read-only assignment report. Each disc lists its catalog
total, current explicit assignment and every captured MP3 in original selection
order, with its measured duration and signed `MP3 minus catalog` difference in
integer milliseconds. Unknown durations remain unknown.

The report uses the same partial-mapping validator as **Assign**. It distinguishes
a possible complete mapping, a file already assigned to another disc, an
incompatible duration and a locally plausible choice that leaves no complete
mapping. Equal or unknown durations never choose between files automatically.
Duration compatibility is not evidence of edition identity, mastering, frame
accuracy or permission to write. The report describes captured observations;
the existing explicit Preview and dispatch guards retain their fresh-source
responsibility.

Selecting a picker entry changes neither mapping nor edition confirmation and
never creates a CUE preview or History event. Once a reviewed CUE is active,
picker selection preserves its report, navigation offsets, mapping and consent;
only an explicit Assign/Clear action retires that review. The richer report is
also used after those explicit mapping actions. Busy lookup, unavailable/stale
Studio context, missing selection and inconsistent native controls block the
inspection without replacing the existing report.

Portable regression covers reversed and ambiguous choices, unknown durations,
signed differences, already-used files, impossible completions, invalid context
and immutable one/eight-disc mappings. Original foobar dialog QA sends the real
picker notification, checks numeric report content, tooltips, focus and blocked
states, and proves that an active reviewed report is retained. Exact-source
Win32/x64 CI and installed-owner visual acceptance remain separate gates.

This advances MMS-CUE-07 and MMS-UI-07 for read-only planning. It adds no automatic
assignment, source probe, provider request or writer permission. Productive
media/tag/CUE/database writes remain disabled.
