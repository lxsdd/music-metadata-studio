# R2-008 D — exact CHAT donor transfer to AGENT draft

Receiver parent dc7a049b51b3fd5fea0fecd284be8b0936ee63e0, tree a9dd4cb7673189b441d82c41aebcf117ef955c05. Donor 8decdffa6d844855e64d2ebab793ed38b2579034, tree 9b49bb3f808959177b47c5014ead2dac434eca54; donor parent 690da6a1a80c7393722362b2c831b18d5435ebd7, tree 9adb1649c9e0fa92f93cb17d9bef6e162bf5110a. Controller 6e6a9538fdd7f8aa8f7b685c6824a83a0e421b68, MANUAL_FULL_SCOPE. Donor exact PR Core 48547290887 / Native 48547290914: six mandatory jobs successful, including original Studio/Precision CUE dialog dispatch Win32 and x64; zero artifacts; optional physical/protected/package jobs skipped. Receiver parent exact PR Core 48546138865 / Native 48546139054: same six mandatory jobs successful and zero artifacts. Separate donor Discogs central OAuth health 48547291064 failed with CENTRAL_DISCOGS_EVIDENCE=UNAVAILABLE; no credential diagnosis or protected action.

Transfer only the donor R2-008 D delta: bounded explicit offline Spotify/Amazon reference import, edition compatibility, evidence retirement/freshness, review-only duration/position findings and original portable/native tests. Exact unchanged preimages use existing donor blobs; component.rc, resource.h and static audit receive only the donor hunks, preserving receiver-specific content. Full non-truncated commit trees and original UTF-8 bytes verified independently against Git SHA-1 and tree metadata; no source normalization. Donor documentation retained as provenance. No change to production write gates, canonical CUE clock, network/authentication or persistent data. No local full checkout or new test execution before publication; recipient CI pending, independent second review and performance NOT_MEASURED. Installed-owner visual/runtime acceptance separate.

- docs/CHAT-REVIEW-II-R2-008-D-OFFLINE-REFERENCES.md — exact donor blob — 5328f2ea3c6dbb53be6b5a4c8b6fc8da8bdca4b4
- include/djmeta/precision_cue_optional_provider_import.h — exact donor blob — 03dda773b8556d67ad4814916c6fbd3f664ff1b8
- include/djmeta/precision_cue_optional_provider_review.h — exact donor blob — 4d346d19b13fd5928e287cd608d756b45bfd5033
- include/djmeta/precision_cue_studio_handoff.h — exact donor blob — 20a0a61609314558a6921a9c033f29ea53ca4b37
- src/foobar/precision_cue_workspace.cpp — exact donor blob — ad486eb3eb9916afda8d519f5f6664207ffa8d3e
- tests/precision_cue_optional_provider_tests.cpp — exact donor blob — 58d100feea661236d1eb4f7f355034fff4b4a39b
- tests/precision_original_dialog_qa.inl — exact donor blob — 9d0739de93f5f837731966aa9acb68f74a756e88
- src/foobar/component.rc — receiver-preserving donor hunks — 251ccae93f0446fdba244b520feadc37dc6b8c4e
- src/foobar/resource.h — receiver-preserving donor hunks — 25d91b1af1c4f12e4bdcab5de84545023ea0196f
- tests/static_foobar_audit.py — receiver-preserving donor hunks — 12b871c3e74dd95e5fd94d2ec368de6820abd5db
