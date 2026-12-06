#pragma once

// Detached mapping-only history; reversing the endpoints implements Redo. Never contains CUE text, consent or write authority.
#include "djmeta/precision_cue_assemble.h"
#include <stdexcept>

namespace djmeta {
inline std::vector<std::size_t> restore_precision_cue_disc_mapping(
    const std::vector<std::int64_t>& totals,const std::vector<PrecisionCuePhysicalDisc>& files,
    const std::vector<std::size_t>& current,const std::vector<std::size_t>& previous,
    const std::vector<std::size_t>& applied) {
    if(totals.empty() || totals.size()>8 || files.size()!=totals.size() ||
       current.size()!=totals.size() || previous.size()!=totals.size() || applied.size()!=totals.size() ||
       current!=applied || previous==applied)
        throw std::invalid_argument("Last disc mapping change is no longer current.");
    std::size_t changed=0;
    for(std::size_t disc=0;disc<previous.size();++disc)
        if(previous[disc]!=applied[disc]) ++changed;
    if(changed!=1 ||
       validate_precision_cue_partial_disc_mapping(totals,files,previous).state!=PrecisionCueMatchState::Review ||
       validate_precision_cue_partial_disc_mapping(totals,files,applied).state!=PrecisionCueMatchState::Review)
        throw std::invalid_argument("Disc mapping history is invalid or no longer duration-compatible.");
    return previous;
}
} // namespace djmeta
