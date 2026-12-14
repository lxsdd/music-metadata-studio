#pragma once

// Read-only inspection of alternatives to one explicit disc choice. Reuse
// the canonical partial-mapping validator; never infer or commit a mapping.
#include "djmeta/precision_cue_assemble.h"
#include <algorithm>
#include <optional>
#include <stdexcept>

namespace djmeta {
enum class PrecisionCueDiscChoiceStatus { Reviewable, UsedByOtherDisc,
    DurationIncompatible, NoCompletion };
struct PrecisionCueDiscChoice {
    std::size_t physical_index=0;
    PrecisionCueDiscChoiceStatus status=PrecisionCueDiscChoiceStatus::Reviewable;
    std::optional<std::size_t> assigned_disc_index;
    std::optional<std::int64_t> measured_minus_catalog_ms;
};
inline const char* precision_cue_disc_choice_label(PrecisionCueDiscChoiceStatus status) {
    switch(status) {
    case PrecisionCueDiscChoiceStatus::Reviewable:return "Possible completion; disc identity still requires review";
    case PrecisionCueDiscChoiceStatus::UsedByOtherDisc:return "Blocked: MP3 already assigned to another disc";
    case PrecisionCueDiscChoiceStatus::DurationIncompatible:return "Blocked: incompatible captured duration";
    case PrecisionCueDiscChoiceStatus::NoCompletion:return "Blocked: leaves no complete duration-compatible mapping";
    }
    throw std::invalid_argument("Unknown disc-choice status");
}
inline std::vector<PrecisionCueDiscChoice> inspect_precision_cue_disc_choices(
    const std::vector<std::int64_t>& totals,const std::vector<PrecisionCuePhysicalDisc>& files,
    const std::vector<std::size_t>& chosen,std::size_t disc) {
    if(disc>=totals.size() || validate_precision_cue_partial_disc_mapping(totals,files,chosen).state
        !=PrecisionCueMatchState::Review)
        throw std::invalid_argument("Current disc mapping or captured durations are invalid; review the album again.");
    std::vector<PrecisionCueDiscChoice> choices;
    choices.reserve(files.size());
    for(std::size_t file=0;file<files.size();++file) {
        PrecisionCueDiscChoice choice; choice.physical_index=file;
        // The validator has already bounded known durations to one day.
        if(files[file].measured_duration_ms!=0)
            choice.measured_minus_catalog_ms=files[file].measured_duration_ms-totals[disc];
        for(std::size_t other=0;other<chosen.size();++other)
            if(other!=disc && chosen[other]==file) {
                choice.assigned_disc_index=other;
                choice.status=PrecisionCueDiscChoiceStatus::UsedByOtherDisc;
                break;
            }
        if(!choice.assigned_disc_index) {
            auto proposed=chosen; proposed[disc]=file;
            const auto checked=validate_precision_cue_partial_disc_mapping(totals,files,proposed);
            if(checked.state!=PrecisionCueMatchState::Review) {
                const auto has=[&](const char* reason) {
                    return std::find(checked.diagnostics.begin(),checked.diagnostics.end(),reason)!=checked.diagnostics.end();
                };
                if(has("PARTIAL_DISC_MAPPING_NO_COMPLETION"))
                    choice.status=PrecisionCueDiscChoiceStatus::NoCompletion;
                else if(has("PARTIAL_DISC_MAPPING_DURATION_INCOMPATIBLE"))
                    choice.status=PrecisionCueDiscChoiceStatus::DurationIncompatible;
                else throw std::invalid_argument("Disc-choice validation changed unexpectedly.");
            }
        }
        choices.push_back(std::move(choice));
    }
    return choices;
}
} // namespace djmeta
