#pragma once

// Detached mapping-only history; reversing the endpoints implements Redo. Never contains CUE text, consent or write authority.
#include "djmeta/precision_cue_assemble.h"
#include <algorithm>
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
    std::vector<std::size_t> changed;
    for(std::size_t disc=0;disc<previous.size();++disc)
        if(previous[disc]!=applied[disc]) changed.push_back(disc);
    // Two changes are valid history only for an exact exchange of two
    // assigned files, never a bulk replacement or unassigned sentinel swap.
    const bool swapped=changed.size()==2 &&
        previous[changed[0]]<files.size() && previous[changed[1]]<files.size() &&
        previous[changed[0]]==applied[changed[1]] &&
        previous[changed[1]]==applied[changed[0]];
    if((changed.size()!=1 && !swapped) ||
       validate_precision_cue_partial_disc_mapping(totals,files,previous).state!=PrecisionCueMatchState::Review ||
       validate_precision_cue_partial_disc_mapping(totals,files,applied).state!=PrecisionCueMatchState::Review)
        throw std::invalid_argument("Disc mapping history is invalid or no longer duration-compatible.");
    return previous;
}
// An explicit exchange changes exactly two assigned discs atomically. Both
// before and after must retain a duration-compatible complete continuation.
inline std::vector<std::size_t> swap_precision_cue_disc_mapping(
    const std::vector<std::int64_t>& totals,const std::vector<PrecisionCuePhysicalDisc>& files,
    const std::vector<std::size_t>& current,std::size_t disc,std::size_t selected_file) {
    if(totals.empty() || totals.size()>8 || files.size()!=totals.size() ||
       current.size()!=totals.size() || disc>=current.size() || selected_file>=files.size() ||
       current[disc]>=files.size() || current[disc]==selected_file)
        throw std::invalid_argument("Choose an assigned disc and an MP3 assigned to a different disc.");
    const auto other=std::find(current.begin(),current.end(),selected_file);
    if(other==current.end())
        throw std::invalid_argument("Selected MP3 is not assigned to another disc; use Assign instead.");
    auto proposed=current;
    const auto other_disc=static_cast<std::size_t>(other-current.begin());
    std::swap(proposed[disc],proposed[other_disc]);
    (void)restore_precision_cue_disc_mapping(totals,files,proposed,current,proposed);
    return proposed;
}
} // namespace djmeta
