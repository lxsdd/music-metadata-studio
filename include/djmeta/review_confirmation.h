#pragma once

#include "djmeta/review_decisions.h"
#include <stdexcept>
#include <utility>
#include <vector>

namespace djmeta {
using ReviewProposalTargets=std::vector<std::pair<std::size_t,std::size_t>>;
struct ReviewDecisionPreimage {
    ReviewProposalTargets targets;
    std::vector<ReviewDecision> decisions;
};
// Own exact source/proposal coordinates AND their decisions. Identical values
// in another scope cannot inherit a captured preimage. Never consent, a hash,
// or a full-library copy. UI confirmation may pump native messages.
inline ReviewDecisionPreimage capture_review_decision_preimage(
    const ReviewProposalTargets& targets,
    const std::vector<std::vector<ReviewDecision>>& decisions) {
    if(targets.size()>1000000 || decisions.size()>100000)
        throw std::invalid_argument("Review confirmation scope exceeds its limit.");
    constexpr std::size_t manual_byte_limit=32u*1024u*1024u;
    std::size_t manual_bytes=0;
    ReviewDecisionPreimage preimage;
    preimage.targets.reserve(targets.size());
    preimage.decisions.reserve(targets.size());
    for(std::size_t i=0;i<targets.size();++i) {
        const auto [source,proposal]=targets[i];
        if((i && targets[i-1]>=targets[i]) || source>=decisions.size() ||
           proposal>=decisions[source].size())
            throw std::invalid_argument("Review confirmation proposal identities changed.");
        const auto& decision=decisions[source][proposal];
        if(decision.action!=ReviewAction::Pending && decision.action!=ReviewAction::Accept &&
           decision.action!=ReviewAction::Reject && decision.action!=ReviewAction::ManualValue)
            throw std::invalid_argument("Review confirmation decision is invalid.");
        if(decision.manual_value.size()>manual_byte_limit-manual_bytes)
            throw std::invalid_argument("Review confirmation manual values exceed the limit; use a smaller scope.");
        manual_bytes+=decision.manual_value.size();
        preimage.targets.push_back(targets[i]);
        preimage.decisions.push_back(decision);
    }
    return preimage;
}

inline bool review_decision_preimage_matches(const ReviewDecisionPreimage& preimage,
    const ReviewProposalTargets& targets,
    const std::vector<std::vector<ReviewDecision>>& decisions) {
    if(preimage.targets!=targets || preimage.decisions.size()!=targets.size() ||
       targets.size()>1000000 || decisions.size()>100000) return false;
    for(std::size_t i=0;i<targets.size();++i) {
        const auto [source,proposal]=targets[i];
        if((i && targets[i-1]>=targets[i]) || source>=decisions.size() ||
           proposal>=decisions[source].size()) return false;
        const auto& current=decisions[source][proposal];
        if(preimage.decisions[i].action!=current.action ||
           preimage.decisions[i].manual_value!=current.manual_value) return false;
    }
    return true;
}
} // namespace djmeta
