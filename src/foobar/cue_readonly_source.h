#pragma once

#include "djmeta/cue_metadata.h"

#include <SDK/foobar2000.h>

#include <string>

namespace djmeta_foobar {

struct CueReadOnlySource {
    std::string raw_text;   // Exact bytes copied from read-only source.
    djmeta::CueCarrierKind carrier = djmeta::CueCarrierKind::ExternalText;
    std::string diagnostic; // Source type only; never personal metadata.
};

// Resolve an external CUE through foobar's canonical/native filesystem mapper.
// This grants no write eligibility; the native sink enforces its own policy.
std::wstring resolve_native_external_cue_path(const std::string& source_path);

#ifdef MMS_DIALOG_DISPATCH_QA
void cue_read_handle_regression_qa(const std::string& path);
#endif

// Intentional read-only, explicit user click:
// - External .cue: resolve via foobar filesystem and open with GENERIC_READ;
//   bind the opened regular-file identity and version to the observed source,
//   hold read sharing only, retain physical source_guard before and after.
// - Embedded textual cue: require physical subsong 0, exactly one existing
//   CUESHEET field from that physical handle. Never use virtual file_info as
//   a writer or infer a new CUE carrier.
// No copying, renaming, target touching, metadata updates or network.
CueReadOnlySource read_cue_raw_on_demand(
    const metadb_handle_ptr& handle, const std::string& source_path);

} // namespace djmeta_foobar
