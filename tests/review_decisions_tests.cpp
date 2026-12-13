#include "djmeta/review_decisions.h"
#include "djmeta/review_confirmation.h"
#include "djmeta/correction_rule_draft.h"
#include "djmeta/rule_profile_preview.h"
#include "djmeta/review_display.h"
#include "../src/foobar/original_tag_receipt.h"

#include <array>
#include <cstdlib>
#include <limits>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool value, const char* msg) {
    if (!value) {
        std::cerr << "FAIL: " << msg << '\n';
        std::exit(1);
    }
}
template<typename F> void should_reject(F action, const char* msg) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    check(false, msg);
}
}

int main() {
    using namespace djmeta;
    // The native guided navigation regression compares the entire captured
    // decision matrix. Equality must preserve shape, action and exact bytes.
    const std::vector<std::vector<ReviewDecision>> decision_matrix{
        {{ReviewAction::Pending,{}},{ReviewAction::Accept,{}}},
        {{ReviewAction::ManualValue,"exact Manual"}}};
    auto decision_candidate=decision_matrix;
    check(decision_candidate==decision_matrix,"identical decision matrix");
    decision_candidate[0][0].action=ReviewAction::Accept;
    decision_candidate[0][1].action=ReviewAction::Pending;
    check(decision_candidate!=decision_matrix,"equal counts do not hide changed proposal decisions");
    decision_candidate=decision_matrix;
    decision_candidate[1][0].manual_value+=" ";
    check(decision_candidate!=decision_matrix,"manual bytes including trailing spaces are significant");
    decision_candidate=decision_matrix;
    decision_candidate[0].pop_back();
    check(decision_candidate!=decision_matrix,"decision matrix shape is significant");
    // Explicit correction drafts are detached and always disabled REVIEW.
    const MetadataDocument alias_original{{{"ARTIST",{"Alias "}},{"CUSTOM",{"keep","ordered"}}}};
    Rule alias_trim; alias_trim.id="qa.alias.trim"; alias_trim.fields={"ARTIST"};
    const std::vector<Rule> alias_rules{alias_trim};
    const auto alias_analysis=Engine{}.analyze(alias_original,alias_rules,"unchanged-revision");
    const std::vector<ReviewDecision> alias_manual{{ReviewAction::ManualValue,"Artist Ω"}};
    const std::vector<Rule> no_alias_rules;
    const auto alias_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,no_alias_rules);
    check(!alias_draft.enabled && alias_draft.safety==SafetyClass::Review &&
          alias_draft.match==MatchKind::Exact && alias_draft.case_sensitive &&
          alias_draft.fields==std::vector<std::string>{"ARTIST"} &&
          alias_draft.match_value=="Alias " && alias_draft.replacement=="Artist Ω" &&
          alias_draft.source_kind=="user_correction",
          "explicit scalar correction creates disabled exact REVIEW draft");
    check(draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,no_alias_rules).id==alias_draft.id,
          "draft IDs are stable and never use a display row number");
    const std::vector<CorrectionRuleSample> alias_samples{
        {alias_original,true}, {{{{"artist",{"Alias "}}}},true},
        {{{{"ARTIST",{"alias "}}}},true}, // exact value is case-sensitive
        {{{{"ARTIST",{"Alias ","Other"}}}},true},
        {{{{"ARTIST",{"Alias "}},{"artist",{"Alias "}}}},true},
        {alias_original,false}, {{{{"TITLE",{"Alias "}}}},true}};
    const auto alias_impact=preview_correction_rule_impact(alias_draft,no_alias_rules,alias_samples);
    check(alias_impact.examined==3 && alias_impact.excluded==4 && alias_impact.exact_matches==2 &&
          alias_impact.effective_changes==2 && alias_impact.shadowed==0 &&
          alias_impact.matching_sources==std::vector<std::size_t>{0,1} &&
          alias_original.fields[1].values==std::vector<std::string>{"keep","ordered"} &&
          alias_analysis.ruleset_revision=="unchanged-revision" && !alias_draft.enabled,
          "same engine impact preserves originals, case, source order and excluded multivalues");
    check(alias_impact.active_non_idempotent==0 && alias_impact.draft_non_idempotent==0 &&
          alias_impact.rows[0].draft_second_pass==alias_impact.rows[0].draft_preview &&
          alias_impact.rows[0].draft_first_rules==std::vector<std::string>{alias_draft.id} &&
          alias_impact.rows[0].draft_second_rules.empty(),
          "stable detached alias has one first-pass trace and no second-pass change");
    Rule later; later.id="qa.reverse"; later.fields={"ARTIST"}; later.match=MatchKind::Exact;
    later.match_value=alias_draft.replacement; later.case_sensitive=true;
    later.transform=TransformKind::ReplaceWith; later.replacement="C";
    later.priority=10;
    const auto reverse_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,{later});
    const auto reverse_impact=preview_correction_rule_impact(reverse_draft,{later},{{alias_original,true}});
    check(reverse_impact.active_non_idempotent==0 && reverse_impact.draft_non_idempotent==1 &&
          reverse_impact.rows[0].draft_preview==alias_draft.replacement &&
          reverse_impact.rows[0].draft_second_pass=="C" &&
          reverse_impact.rows[0].draft_first_rules==std::vector<std::string>{reverse_draft.id} &&
          reverse_impact.rows[0].draft_second_rules==std::vector<std::string>{later.id},
          "reverse-order alias exposes second-pass change and exact rule identities");
    later.replacement=alias_draft.match_value;
    const auto returning=preview_correction_rule_impact(reverse_draft,{later},{{alias_original,true}});
    check(returning.rows[0].draft_second_pass==returning.rows[0].draft_preview &&
          returning.rows[0].draft_second_rules.size()==2,
          "second pass returning to first postimage retains transient rule trace");
    later.enabled=false;
    const auto disabled_repeat=preview_correction_rule_impact(reverse_draft,{later},{{alias_original,true}});
    check(disabled_repeat.draft_non_idempotent==0 &&
          disabled_repeat.rows[0].draft_second_rules.empty(),
          "disabled rule does not execute during second-pass diagnosis");
    // A detached editor must preserve scope and all original review state.
    const auto edit_before_json=serialize_correction_rule_draft(alias_draft);
    const auto edit_candidate=revise_detached_correction_rule(alias_draft,"Revised Ω",no_alias_rules);
    check(edit_candidate.id!=alias_draft.id && edit_candidate.id==
              correction_rule_draft_id(alias_draft.fields[0],alias_draft.match_value,"Revised Ω") &&
          edit_candidate.replacement=="Revised Ω" && edit_candidate.fields==alias_draft.fields &&
          edit_candidate.match_value==alias_draft.match_value && edit_candidate.match==alias_draft.match &&
          edit_candidate.case_sensitive==alias_draft.case_sensitive &&
          edit_candidate.priority==alias_draft.priority && edit_candidate.transform==alias_draft.transform &&
          !edit_candidate.enabled && edit_candidate.safety==SafetyClass::Review &&
          edit_candidate.source_kind==alias_draft.source_kind &&
          edit_candidate.rationale==alias_draft.rationale &&
          edit_candidate.source_reference==alias_draft.source_reference &&
          serialize_correction_rule_draft(alias_draft)==edit_before_json,
          "replacement edit preserves exact scope and provenance, reidentifies only the detached copy");
    const auto edit_json=serialize_correction_rule_draft(edit_candidate);
    check(serialize_correction_rule_draft(parse_correction_rule_draft_transfer(edit_json))==edit_json &&
          serialize_correction_rule_draft(revise_detached_correction_rule(
              alias_draft,alias_draft.replacement,no_alias_rules))==edit_before_json,
          "edited draft canonical round trip and unchanged edit exact no-op");
    const auto edit_impact=preview_correction_rule_impact(edit_candidate,no_alias_rules,alias_samples);
    check(edit_impact.exact_matches==alias_impact.exact_matches &&
          edit_impact.effective_changes==alias_impact.effective_changes &&
          edit_impact.rows[0].original==alias_impact.rows[0].original &&
          edit_impact.rows[0].active_preview==alias_impact.rows[0].active_preview &&
          edit_impact.rows[0].draft_preview==std::optional<std::string>("Revised Ω") &&
          alias_impact.rows[0].draft_preview==std::optional<std::string>("Artist Ω") &&
          Engine{}.analyze(alias_original,{edit_candidate},"detached").canonical_preview==alias_original,
          "revised draft impact uses the same engine; a disabled edited rule is an exact no-op");
    for(const auto& edit_invalid:std::vector<std::string>{"","Alias ","line\nfeed",
            std::string(513,'x'),std::string(1,static_cast<char>(0xC2))})
        should_reject([&]{(void)revise_detached_correction_rule(alias_draft,edit_invalid,no_alias_rules);},
                      "unsafe, malformed, unchanged-original or oversized edited replacement is refused");
    auto edit_conflict=edit_candidate;
    edit_conflict.priority=alias_draft.priority-1;
    should_reject([&]{(void)revise_detached_correction_rule(alias_draft,"Revised Ω",{edit_conflict});},
                  "new content identity cannot collide with an existing rule");
    edit_conflict=alias_draft;
    edit_conflict.id="qa.edit.priority";
    should_reject([&]{(void)revise_detached_correction_rule(alias_draft,"Revised Ω",{edit_conflict});},
                  "edited draft does not silently rebase conflicting priority");
    auto edit_invalid_draft=alias_draft; edit_invalid_draft.enabled=true;
    should_reject([&]{(void)revise_detached_correction_rule(edit_invalid_draft,"Revised Ω",no_alias_rules);},
                  "an enabled rule cannot be smuggled into detached editing");
    check(serialize_correction_rule_draft(alias_draft)==edit_before_json &&
          alias_manual[0].manual_value=="Artist Ω",
          "failed edits preserve captured draft and manual review");
    // Temporary profile comparison reuses the full engine and exact ordered
    // vectors; an unchanged value does not imply unchanged rule evidence.
    const std::string profile_json=R"JSON({
      "schema_version":1,"ruleset_id":"qa.profile","revision":"profile-r1",
      "rules":[
        {"id":"qa.profile.alpha","enabled":true,"priority":10,"fields":["ARTIST"],
         "match":{"kind":"exact","value":"Alias ","case_sensitive":true},
         "transform":{"kind":"replace_with","replacement":"Canonical"},
         "safety":"REVIEW","source":{"kind":"user_correction","rationale":"First","reference":"QA"}},
        {"id":"qa.profile.beta","enabled":true,"priority":20,"fields":["ARTIST"],
         "match":{"kind":"exact","value":"Alias ","case_sensitive":true},
         "transform":{"kind":"replace_with","replacement":"Canonical"},
         "safety":"CONFIDENT","source":{"kind":"user_correction","rationale":"Second","reference":"QA"}},
        {"id":"qa.profile.other","enabled":false,"priority":30,"fields":["ARTIST"],
         "match":{"kind":"exact","value":"Canonical","case_sensitive":true},
         "transform":{"kind":"replace_with","replacement":"Other"},
         "safety":"REVIEW","source":{"kind":"user_correction","rationale":"Third","reference":"QA"}},
        {"id":"qa.profile.cue","enabled":false,"priority":40,"fields":["CUESHEET"],
         "match":{"kind":"always"},"transform":{"kind":"replace_with","replacement":"Never"},
         "safety":"REVIEW","source":{"kind":"user_correction","rationale":"Protected","reference":"QA"}}
      ]
    })JSON";
    const MetadataDocument profile_original{{{"ARTIST",{"Alias ","Keep","Alias "}},
        {"CUSTOM",{"first","second"}},{"CUESHEET",{"FILE sample.mp3 MP3\r\nTRACK 01 AUDIO"}}}};
    const std::vector<CorrectionRuleSample> profile_samples{{profile_original,true},
        {profile_original,false}, {{{{"TITLE",{"Unchanged"}}}},true}};
    using ProfileStatus=RuleProfileImpactStatus;
    const auto profile_noop=preview_rule_profile_impact(profile_json,"profile-r1",
        {{"qa.profile.alpha",true,10,true,10}},profile_samples);
    check(profile_noop.changed_rules==0 && profile_noop.examined==2 &&
          profile_noop.excluded==1 && profile_noop.changed_sources==0 &&
          profile_noop.evidence_only_sources==0 &&
          profile_noop.rows[0].status==ProfileStatus::Unchanged &&
          profile_noop.rows[1].status==ProfileStatus::UnqualifiedSource &&
          !profile_noop.rows[1].original && !profile_noop.rows[1].active &&
          !profile_noop.rows[1].simulated &&
          profile_noop.rows[2].status==ProfileStatus::Unchanged,
          "exact no-op and unqualified source have explicit distinct profile outcomes");
    const auto profile_reorder=preview_rule_profile_impact(profile_json,"profile-r1",
        {{"qa.profile.alpha",true,10,true,25}},profile_samples);
    check(profile_reorder.changed_rules==1 && profile_reorder.changed_sources==0 &&
          profile_reorder.evidence_only_sources==1 &&
          profile_reorder.rows[0].status==ProfileStatus::EvidenceOnly &&
          profile_reorder.rows[0].changed_values==0 &&
          profile_reorder.rows[0].active->canonical_preview==profile_reorder.rows[0].simulated->canonical_preview &&
          profile_reorder.rows[0].active->proposals[0].rule_ids==std::vector<std::string>{"qa.profile.alpha"} &&
          profile_reorder.rows[0].simulated->proposals[0].rule_ids==std::vector<std::string>{"qa.profile.beta"} &&
          profile_reorder.rows[0].active->proposals[0].safety==SafetyClass::Review &&
          profile_reorder.rows[0].simulated->proposals[0].safety==SafetyClass::Confident,
          "priority-only edit with equal values exposes changed provenance and safety");
    const auto profile_toggle=preview_rule_profile_impact(profile_json,"profile-r1",
        {{"qa.profile.other",false,30,true,30},{"qa.profile.cue",false,40,true,40}},profile_samples);
    check(profile_toggle.configured_rules==4 && profile_toggle.changed_rules==2 &&
          profile_toggle.changed_sources==1 && profile_toggle.changed_values==2 &&
          profile_toggle.rows[0].status==ProfileStatus::ValuesChanged &&
          profile_toggle.rows[0].original==std::optional<MetadataDocument>(profile_original) &&
          profile_toggle.rows[0].active->canonical_preview.fields[0].values==
              std::vector<std::string>{"Canonical","Keep","Canonical"} &&
          profile_toggle.rows[0].simulated->canonical_preview.fields[0].values==
              std::vector<std::string>{"Other","Keep","Other"} &&
          profile_toggle.rows[0].simulated->canonical_preview.fields[1]==profile_original.fields[1] &&
          profile_toggle.rows[0].simulated->canonical_preview.fields[2]==profile_original.fields[2] &&
          profile_toggle.rows[0].active->ruleset_revision=="profile-r1" &&
          profile_toggle.rows[0].simulated->ruleset_revision=="detached-rule-profile-preview",
          "temporary activation preserves ordered multivalues, custom and protected CUE metadata");
    const auto profile_disable=preview_rule_profile_impact(profile_json,"profile-r1",
        {{"qa.profile.alpha",true,10,false,10},{"qa.profile.beta",true,20,false,20}},profile_samples);
    check(profile_disable.changed_sources==1 && profile_disable.changed_values==2 &&
          profile_disable.rows[0].simulated->canonical_preview==profile_original &&
          profile_disable.rows[0].simulated->proposals.empty(),
          "disabling all matching rules explains removal of proposals without changing originals");
    const auto profile_tie=preview_rule_profile_impact(profile_json,"profile-r1",
        {{"qa.profile.beta",true,20,true,10}},profile_samples);
    check(profile_tie.changed_rules==1 && profile_tie.changed_sources==0 &&
          profile_tie.evidence_only_sources==0 &&
          profile_tie.rows[0].active->changes==profile_tie.rows[0].simulated->changes,
          "equal priorities keep canonical ID tie-break and do not invent impact");
    for(const auto& bad_overrides:std::vector<std::vector<RuleProfileOverride>>{
            {{"qa.profile.missing",true,10,false,10}},
            {{"qa.profile.alpha",false,10,false,10}},
            {{"qa.profile.alpha",true,11,false,10}},
            {{"qa.profile.alpha",true,10,true,10},{"qa.profile.alpha",true,10,false,10}}})
        should_reject([&]{(void)preview_rule_profile_impact(profile_json,"profile-r1",
            bad_overrides,profile_samples);},"unknown, stale or duplicate override refuses the complete comparison");
    should_reject([&]{(void)preview_rule_profile_impact(profile_json,"old",{},profile_samples);},
                  "stale captured profile revision refuses comparison");
    should_reject([&]{(void)preview_rule_profile_impact("{}", "profile-r1",{},profile_samples);},
                  "invalid rule JSON is refused by the canonical parser");
    auto profile_large_sample=profile_samples[0];
    profile_large_sample.original.fields[0].values[0]=std::string(4097,'x');
    const auto profile_excluded=preview_rule_profile_impact(profile_json,"profile-r1",{}, {profile_large_sample});
    check(profile_excluded.examined==0 && profile_excluded.excluded==1 &&
          profile_excluded.rows[0].status==ProfileStatus::OversizedSource &&
          !profile_excluded.rows[0].original && !profile_excluded.rows[0].active,
          "oversized source is explicitly excluded, never truncated");
    profile_large_sample.original.fields[0].values.assign(256,std::string(4096,'x'));
    const auto profile_oversized=preview_rule_profile_impact(profile_json,"profile-r1",{}, {profile_large_sample});
    check(profile_oversized.excluded==1 && profile_oversized.rows[0].status==ProfileStatus::OversizedSource,
          "oversized per-source vector is explicitly excluded");
    auto profile_budget_sample=profile_samples[0];
    profile_budget_sample.original.fields[0].values.assign(128,std::string(512,'x'));
    should_reject([&]{(void)preview_rule_profile_impact(profile_json,"profile-r1",{},
        std::vector<CorrectionRuleSample>(4,profile_budget_sample));},
        "aggregate budget refuses complete profile preview instead of silently sampling a subset");
    should_reject([&]{(void)preview_rule_profile_impact(profile_json,"profile-r1",{},
        std::vector<CorrectionRuleSample>(129,profile_samples[0]));},
        "profile preview requires bounded captured source count");
    const auto profile_baseline=parse_ruleset_json(profile_json);
    check(profile_baseline.rules[0].enabled && profile_baseline.rules[0].priority==10 &&
          !profile_baseline.rules[2].enabled &&
          profile_samples[0].original==profile_original &&
          alias_manual[0].manual_value=="Artist Ω",
          "all simulations preserve the captured profile, source vectors and explicit review decisions");
    const auto ordered_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,alias_rules);
    const auto shadowed=preview_correction_rule_impact(ordered_draft,alias_rules,alias_samples);
    check(shadowed.exact_matches==2 && shadowed.effective_changes==0 && shadowed.shadowed==2,
          "prior whitespace rule prevents exact alias; impact never claims a correction happened");
    auto alias_chain_rules=alias_rules;
    alias_chain_rules[0].transform=TransformKind::ReplaceWith;
    alias_chain_rules[0].replacement="Alias ";
    const auto alias_chain_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,alias_chain_rules);
    const auto alias_chain_impact=preview_correction_rule_impact(alias_chain_draft,alias_chain_rules,alias_samples);
    check(alias_chain_impact.exact_matches==2 && alias_chain_impact.effective_changes==3 &&
          alias_chain_impact.indirect_matches==1 && alias_chain_impact.affected_sources==std::vector<std::size_t>{0,1,2},
          "impact includes aliases reached only after existing transforms, not just original matches");
    using ImpactStatus=CorrectionRuleImpactStatus;
    check(alias_impact.rows.size()==alias_samples.size() &&
          alias_impact.rows[0].status==ImpactStatus::ExactChange &&
          alias_impact.rows[0].original==std::optional<std::string>("Alias ") &&
          alias_impact.rows[0].active_preview==std::optional<std::string>("Alias ") &&
          alias_impact.rows[0].draft_preview==std::optional<std::string>("Artist Ω") &&
          alias_impact.rows[2].status==ImpactStatus::NoMatch &&
          alias_impact.rows[2].draft_preview==alias_impact.rows[2].original,
          "impact exposes actual per-source original, active and what-if values including exact case misses");
    const std::array<ImpactStatus,4> excluded_statuses{ImpactStatus::NonScalarField,
        ImpactStatus::DuplicateField,ImpactStatus::UnqualifiedSource,ImpactStatus::MissingField};
    for(std::size_t n=0;n<alias_impact.rows.size();++n) {
        check(alias_impact.rows[n].source_index==n,"one explanation per captured source in original order");
        if(n<3) continue;
        check(alias_impact.rows[n].status==excluded_statuses[n-3] &&
              !alias_impact.rows[n].original && !alias_impact.rows[n].active_preview &&
              !alias_impact.rows[n].draft_preview,
              "excluded values are explicitly explained, never flattened or invented");
    }
    check(shadowed.rows[0].status==ImpactStatus::Shadowed &&
          shadowed.rows[0].original==std::optional<std::string>("Alias ") &&
          shadowed.rows[0].active_preview==std::optional<std::string>("Alias") &&
          shadowed.rows[0].draft_preview==shadowed.rows[0].active_preview &&
          alias_chain_impact.rows[2].status==ImpactStatus::IndirectChange &&
          alias_chain_impact.rows[2].original==std::optional<std::string>("alias ") &&
          alias_chain_impact.rows[2].active_preview==std::optional<std::string>("Alias ") &&
          alias_chain_impact.rows[2].draft_preview==std::optional<std::string>("Artist Ω"),
          "explanations distinguish an earlier-rule blocker from an indirect match and retain all three values");
    auto already_rules=alias_chain_rules; already_rules[0].replacement=alias_manual[0].manual_value;
    const auto already_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,already_rules);
    const auto already_impact=preview_correction_rule_impact(already_draft,already_rules,alias_samples);
    check(already_impact.effective_changes==0 && already_impact.shadowed==0 &&
          already_impact.rows[0].status==ImpactStatus::AlreadyDesired &&
          already_impact.rows[0].draft_preview==already_impact.rows[0].active_preview,
          "already satisfied replacement is explained as zero additional effect, not a blocker");
    std::vector<CorrectionRuleSample> invalid_samples;
    CorrectionRuleSample too_many_fields;
    too_many_fields.physical=true;
    too_many_fields.original.fields.assign(129,MetadataField{"CUSTOM",{"keep"}});
    invalid_samples.push_back(too_many_fields);
    CorrectionRuleSample unsafe_sample;
    unsafe_sample.physical=true;
    unsafe_sample.original.fields.push_back({"ARTIST",{std::string(1,static_cast<char>(0xC2))}});
    invalid_samples.push_back(unsafe_sample);
    unsafe_sample.original.fields[0].values[0]=std::string(513,'x'); invalid_samples.push_back(unsafe_sample);
    unsafe_sample.original.fields[0].values.clear(); invalid_samples.push_back(unsafe_sample);
    const auto invalid_impact=preview_correction_rule_impact(alias_draft,no_alias_rules,invalid_samples);
    check(invalid_impact.rows.size()==4 && invalid_impact.excluded==4 && invalid_impact.examined==0 &&
          invalid_impact.rows[0].status==ImpactStatus::TooManyFields &&
          invalid_impact.rows[1].status==ImpactStatus::UnsafeValue &&
          invalid_impact.rows[2].status==ImpactStatus::UnsafeValue &&
          invalid_impact.rows[3].status==ImpactStatus::NonScalarField &&
          !invalid_impact.rows[1].original,
          "oversized, malformed and empty-field sources keep explicit source-order exclusion reasons");
    auto unsafe_active=alias_chain_rules; unsafe_active[0].replacement="unsafe\npreview";
    const auto unsafe_draft=draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,unsafe_active);
    should_reject([&]{(void)preview_correction_rule_impact(unsafe_draft,unsafe_active,alias_samples);},
                  "unsafe active rule output cannot become a plausible partial impact report");
    unsafe_active[0].replacement=std::string(513,'x');
    should_reject([&]{(void)preview_correction_rule_impact(unsafe_draft,unsafe_active,alias_samples);},
                  "overlong active preview output fails atomically");
    unsafe_active[0].replacement=std::string(1,static_cast<char>(0xC2));
    should_reject([&]{(void)preview_correction_rule_impact(unsafe_draft,unsafe_active,alias_samples);},
                  "malformed active preview output cannot be repaired during receipt display");
    const std::vector<CorrectionRuleSample> maximum_samples(128,alias_samples[0]);
    const auto maximum_impact=preview_correction_rule_impact(alias_draft,no_alias_rules,maximum_samples);
    check(maximum_impact.rows.size()==128 && maximum_impact.rows.back().source_index==127 &&
          maximum_impact.effective_changes==128,"maximum captured batch is complete, never silently truncated");
    should_reject([&]{(void)correction_rule_impact_status_label(static_cast<ImpactStatus>(999));},
                  "unknown explanation status fails closed");

    const MetadataDocument alias_multi{{{"ARTIST",{"Alias ","Other"}}}};
    const auto alias_multi_analysis=Engine{}.analyze(alias_multi,alias_rules,"same");
    const std::vector<ReviewDecision> alias_multi_decisions(alias_multi_analysis.proposals.size(),alias_manual[0]);
    should_reject([&]{(void)draft_rule_from_correction(alias_multi,alias_multi_analysis,alias_multi_decisions,0,no_alias_rules);},
                  "a selected multivalue proposal cannot become a scalar alias rule");
    const MetadataDocument alias_duplicate{{{"ARTIST",{"Alias "}},{"artist",{"Alias "}}}};
    const auto alias_duplicate_analysis=Engine{}.analyze(alias_duplicate,alias_rules,"same");
    const std::vector<ReviewDecision> alias_duplicate_decisions(alias_duplicate_analysis.proposals.size(),alias_manual[0]);
    should_reject([&]{(void)draft_rule_from_correction(alias_duplicate,alias_duplicate_analysis,alias_duplicate_decisions,0,no_alias_rules);},
                  "duplicate field names cannot become an alias rule");
    auto alias_bad_manual=alias_manual; alias_bad_manual[0].action=ReviewAction::Accept;
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_bad_manual,0,no_alias_rules);},
                  "Accept is not a request to learn a rule");
    alias_bad_manual=alias_manual; alias_bad_manual[0].manual_value="Alias ";
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_bad_manual,0,no_alias_rules);},
                  "manual original-value no-op cannot create a rule");
    alias_bad_manual[0].manual_value="line\nunsafe";
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_bad_manual,0,no_alias_rules);},
                  "unsafe replacement cannot create a rule");
    alias_bad_manual[0].manual_value=std::string(513,'x');
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_bad_manual,0,no_alias_rules);},
                  "draft replacement bound is enforced");
    auto alias_stale=alias_original; alias_stale.fields[0].values[0]="changed";
    should_reject([&]{(void)draft_rule_from_correction(alias_stale,alias_analysis,alias_manual,0,no_alias_rules);},
                  "stale original cannot create draft");
    auto alias_collision_rules=no_alias_rules; alias_collision_rules.push_back(alias_draft);
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,alias_collision_rules);},
                  "existing stable rule ID cannot be overwritten");
    auto alias_limit_rules=alias_rules; alias_limit_rules[0].priority=(std::numeric_limits<int>::max)();
    should_reject([&]{(void)draft_rule_from_correction(alias_original,alias_analysis,alias_manual,0,alias_limit_rules);},
                  "rule priority overflow is blocked");
    auto alias_bad_draft=alias_draft; alias_bad_draft.enabled=true;
    should_reject([&]{(void)preview_correction_rule_impact(alias_bad_draft,no_alias_rules,alias_samples);},
                  "impact never accepts an installed/enabled draft");
    alias_bad_draft=alias_draft; alias_bad_draft.fields={"*"};
    should_reject([&]{(void)preview_correction_rule_impact(alias_bad_draft,no_alias_rules,alias_samples);},
                  "wildcard field cannot broaden exact scalar scope");
    const std::vector<CorrectionRuleSample> alias_oversize(129,alias_samples[0]);
    should_reject([&]{(void)preview_correction_rule_impact(alias_draft,no_alias_rules,alias_oversize);},
                  "impact fails closed rather than truncating a large batch");

    // Lossless standard-schema transfer; never activates a correction.
    const MetadataDocument transfer_original{{{"ARTIST",{" Alias \\\" name "}}}};
    const auto transfer_analysis=Engine{}.analyze(transfer_original,alias_rules,"producer-revision");
    const std::string transfer_value="DJ \xCE\xA9 \xF0\x9F\x8E\xB5 \\\" ]},\"enabled\":true";
    const std::vector<ReviewDecision> transfer_decisions{{ReviewAction::ManualValue,transfer_value}};
    auto transfer_draft=draft_rule_from_correction(transfer_original,transfer_analysis,transfer_decisions,0,alias_rules);
    transfer_draft.rationale="User's \"quoted\" correction \\ literal";
    const auto transfer_json=serialize_correction_rule_draft(transfer_draft);
    const auto transfer_parsed=parse_ruleset_json(transfer_json);
    check(transfer_parsed.schema_version==1 && transfer_parsed.id=="studio.detached-correction-draft" &&
          transfer_parsed.revision=="draft-only-v1" && transfer_parsed.rules.size()==1,
          "transfer is the canonical shared schema, not a second import format");
    const auto& transferred=transfer_parsed.rules[0];
    check(transferred.id==transfer_draft.id && !transferred.enabled &&
          transferred.priority==transfer_draft.priority && transferred.fields==transfer_draft.fields &&
          transferred.match==MatchKind::Exact && transferred.case_sensitive &&
          transferred.match_value==transfer_draft.match_value && transferred.replacement==transfer_value &&
          transferred.transform==TransformKind::ReplaceWith && transferred.safety==SafetyClass::Review &&
          transferred.rationale==transfer_draft.rationale && transferred.source_kind==transfer_draft.source_kind &&
          transferred.source_reference==transfer_draft.source_reference,
          "round-trip retains exact Unicode, quotes, backslashes, stable identity, scope and provenance");
    const auto transfer_unchanged=Engine{}.analyze(transfer_original,transfer_parsed.rules,transfer_parsed.revision);
    check(transfer_unchanged.proposals.empty() && transfer_unchanged.changes.empty() &&
          transfer_unchanged.canonical_preview==transfer_original &&
          serialize_correction_rule_draft(transferred)==transfer_json,
          "importing the disabled draft into shared analysis is a deterministic exact no-op");
    auto transfer_bad=transfer_draft; transfer_bad.enabled=true;
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"enabled draft cannot be exported");
    transfer_bad=transfer_draft; transfer_bad.safety=SafetyClass::Safe;
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"semantic draft cannot be exported as SAFE");
    transfer_bad=transfer_draft; transfer_bad.id="foreign.rule";
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"forged identity cannot be transferred");
    transfer_bad=transfer_draft; transfer_bad.fields.push_back("TITLE");
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"transfer cannot silently broaden field scope");
    transfer_bad=transfer_draft; transfer_bad.case_sensitive=false;
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"transfer cannot broaden value matching");
    transfer_bad=transfer_draft; transfer_bad.source_kind="builtin";
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"user correction cannot impersonate built-in provenance");
    transfer_bad=transfer_draft; transfer_bad.replacement=std::string(1,static_cast<char>(0xC2));
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"malformed UTF-8 cannot enter JSON transfer");
    transfer_bad=transfer_draft; transfer_bad.rationale=std::string(513,'x');
    should_reject([&]{(void)serialize_correction_rule_draft(transfer_bad);},"unbounded provenance cannot be transferred");

    // Explicit transfer intake accepts exactly the existing detached envelope.
    const auto imported_draft=parse_correction_rule_draft_transfer(transfer_json);
    check(!imported_draft.enabled && imported_draft.safety==SafetyClass::Review &&
          serialize_correction_rule_draft(imported_draft)==transfer_json,
          "clipboard preview round-trips the producer without activating or rewriting its rule");
    const auto mutate_transfer=[&](std::string_view from,std::string_view to) {
        auto text=transfer_json; const auto at=text.find(from);
        check(at!=std::string::npos,"transfer mutation must target a real property");
        text.replace(at,from.size(),to); return text;
    };
    const std::vector<std::string> rejected_transfers{
        std::string{},std::string(16385,' '),transfer_json+"{}",
        mutate_transfer("draft-only-v1","draft-only-v2"),
        mutate_transfer("studio.detached-correction-draft","other.ruleset"),
        mutate_transfer("\"schema_version\": 1","\"schema_version\": 2"),
        mutate_transfer("\"enabled\": false","\"enabled\": true"),
        mutate_transfer("\"safety\": \"REVIEW\"","\"safety\": \"SAFE\""),
        mutate_transfer("user.correction.","foreign.correction."),
        mutate_transfer("\"fields\": [\"ARTIST\"]","\"fields\": [\"ARTIST\",\"TITLE\"]"),
        mutate_transfer("\"case_sensitive\": true","\"case_sensitive\": false"),
        mutate_transfer("\"enabled\": false","\"enabled\": false, \"enabled\": false")};
    for(const auto& text:rejected_transfers)
        should_reject([&]{(void)parse_correction_rule_draft_transfer(text);},
                      "foreign, unsafe, ambiguous, stale-version or oversized transfer cannot enter preview");
    const auto rule_block=[](const std::string& json) {
        const std::string marker="\"rules\": [";
        const auto begin=json.find(marker)+marker.size();
        return json.substr(begin,json.rfind(']')-begin);
    };
    auto second_draft=transfer_draft; second_draft.replacement+=" other";
    second_draft.id=correction_rule_draft_id(second_draft.fields[0],second_draft.match_value,second_draft.replacement);
    const auto second_json=serialize_correction_rule_draft(second_draft);
    const auto first_block=rule_block(transfer_json);
    const auto two_rules=mutate_transfer(first_block,first_block+","+rule_block(second_json));
    check(parse_ruleset_json(two_rules).rules.size()==2,
          "multiple-rule negative fixture must be a valid canonical ruleset with distinct IDs");
    should_reject([&]{(void)parse_correction_rule_draft_transfer(two_rules);},
                  "a multi-rule profile cannot impersonate one detached correction");
    const auto no_rules=mutate_transfer(first_block,"");
    should_reject([&]{(void)parse_correction_rule_draft_transfer(no_rules);},
                  "empty transfer cannot produce a success report");
    const std::vector<Rule> imported_collision{imported_draft};
    should_reject([&]{(void)preview_correction_rule_impact(imported_draft,imported_collision,alias_samples);},
                  "imported stable ID cannot replace an existing active rule");
    auto imported_priority_collision=alias_rules;
    imported_priority_collision[0].priority=imported_draft.priority;
    should_reject([&]{(void)preview_correction_rule_impact(imported_draft,imported_priority_collision,alias_samples);},
                  "imported priority cannot be silently changed to fit new active rules");

    // Collapsed headers are not proposal rows. Expansion preserves the
    // original sorted identities within each safety class.
    std::vector<MetadataDiffRow> grouped_rows(4);
    grouped_rows[0].safety=SafetyClass::Safe;
    grouped_rows[1].safety=SafetyClass::Confident;
    grouped_rows[2].safety=SafetyClass::Review;
    grouped_rows[3].safety=SafetyClass::Safe;
    const std::vector<std::size_t> sorted_rows{3,0,2,1};
    const auto compact=group_review_rows(
        grouped_rows,sorted_rows,{false,false,false});
    const auto header=(std::numeric_limits<std::size_t>::max)();
    check(compact.counts==std::array<std::size_t,3>{1,1,2} &&
          compact.row_order==std::vector<std::size_t>{header,header,header} &&
          compact.group_at_row==std::vector<int>{0,1,2},
          "collapsed review has three non-actionable summary rows");
    const auto expanded=group_review_rows(
        grouped_rows,sorted_rows,{true,false,true});
    check(expanded.row_order==
              std::vector<std::size_t>{header,2,header,header,3,0} &&
          expanded.group_at_row==std::vector<int>{0,-1,1,2,-1,-1},
          "expanded review retains exact proposal indices and sorted ties");
    should_reject([&]{ (void)group_review_rows(
        grouped_rows,{3,0,2,2},{true,true,true}); },
        "duplicate proposal index must not enter native review");
    should_reject([&]{ (void)group_review_rows(
        grouped_rows,{3,0,2,4},{true,true,true}); },
        "out-of-range proposal index must not enter native review");
    should_reject([&]{ (void)group_review_rows(
        grouped_rows,{3,0,2},{true,true,true}); },
        "stale proposal count must not enter native review");

    std::vector<MetadataDiffRow> pending_rows(6);
    for(std::size_t n=0;n<pending_rows.size();++n) {
        pending_rows[n].source_index=0; pending_rows[n].proposal_index=n;
        pending_rows[n].field="CUSTOM"; pending_rows[n].field_index=n<2?0:1;
        pending_rows[n].value_index=n<2?n:0;
        pending_rows[n].original=n==0?"A|B":"Original";
        pending_rows[n].proposed="Proposal";
    }
    std::vector<std::vector<ReviewDecision>> pending_decisions(1,std::vector<ReviewDecision>(6));
    pending_decisions[0][2].action=ReviewAction::Accept;
    pending_decisions[0][3].action=ReviewAction::Reject;
    pending_decisions[0][4]={ReviewAction::ManualValue,"Manual"};
    const auto pending_projection=pending_review_diffs(pending_rows,pending_decisions);
    check(pending_projection.size()==3 && pending_projection[0].proposal_index==0 &&
          pending_projection[1].proposal_index==1 && pending_projection[2].proposal_index==5 &&
          pending_projection[0].original=="A|B" && pending_projection[1].value_index==1 &&
          pending_projection[2].field_index==1 && pending_rows.size()==6 &&
          pending_decisions[0][4].manual_value=="Manual",
          "pending projection preserves occurrence order, duplicate field names, multivalues and full decisions");
    auto unavailable_decisions=pending_decisions;
    unavailable_decisions[0].pop_back();
    should_reject([&]{(void)pending_review_diffs(pending_rows,unavailable_decisions);},
                  "missing decision cannot silently disappear from pending review");
    unavailable_decisions=pending_decisions;
    unavailable_decisions[0][2].action=static_cast<ReviewAction>(99);
    should_reject([&]{(void)pending_review_diffs(pending_rows,unavailable_decisions);},
                  "unknown decision cannot masquerade as reviewed");
    pending_rows[5].source_index=1;
    should_reject([&]{(void)pending_review_diffs(pending_rows,pending_decisions);},
                  "foreign source cannot enter pending review");

    using djmeta_foobar::NativeOriginalTagReceiptRow;
    using djmeta_foobar::native_render_original_tag_receipt;
    const std::vector<NativeOriginalTagReceiptRow> original_tag_receipt_rows{
        {4,L"CUSTOM",{L"A|B",L"second\r\nvalue"}},
        {1,L"CUSTOM",{L"A",L"B"}}, {8,L"EMPTY",{}}};
    const auto original_tag_receipt=native_render_original_tag_receipt(7,original_tag_receipt_rows);
    check(original_tag_receipt && original_tag_receipt->find(L"Physical source #: 8")!=std::wstring::npos &&
          original_tag_receipt->find(L"Original field #5")<original_tag_receipt->find(L"Original field #2") &&
          original_tag_receipt->find(L"Original[1]: A|B")!=std::wstring::npos &&
          original_tag_receipt->find(L"Original[2]: second[CR][LF]value")!=std::wstring::npos &&
          original_tag_receipt->find(L"Original[2]: B")!=std::wstring::npos &&
          original_tag_receipt->find(L"Original value count: 0")!=std::wstring::npos,
          "original textual receipt preserves sorted field ordinals, repeated names and ordered values without splitting pipes");
    const std::vector<NativeOriginalTagReceiptRow> original_tag_empty_rows;
    const std::vector<NativeOriginalTagReceiptRow> original_tag_excess_rows(129,{0,L"TITLE",{L"X"}});
    const std::vector<NativeOriginalTagReceiptRow> original_tag_duplicate_rows{
        {0,L"TITLE",{L"X"}},{0,L"TITLE",{L"Y"}}};
    const std::vector<NativeOriginalTagReceiptRow> original_tag_oversize_rows{
        {0,L"TITLE",{std::wstring(16385,L'x')}}};
    const std::vector<NativeOriginalTagReceiptRow> original_tag_invalid_rows{
        {10000,L"TITLE",{L"X"}}};
    check(!native_render_original_tag_receipt(0,original_tag_empty_rows) &&
          !native_render_original_tag_receipt(0,original_tag_excess_rows) &&
          !native_render_original_tag_receipt(0,original_tag_duplicate_rows) &&
          !native_render_original_tag_receipt(0,original_tag_oversize_rows) &&
          !native_render_original_tag_receipt(0,original_tag_invalid_rows),
          "empty, duplicate, excessive or oversized original inventories never produce truncated receipts");

    check(valid_manual_review_value("Tiësto") &&
          valid_manual_review_value("Artist & Guest") &&
          !valid_manual_review_value("") &&
          !valid_manual_review_value("Bad\nValue") &&
          !valid_manual_review_value(std::string("Bad \xC0\xAF",6)),
          "shared single/bulk manual validation retains Unicode and rejects deletion/injection");
    const MetadataDocument original {{
        {"TITLE", {" Old Title "}},
        {"ARTIST", {"Original Artist"}},
        {"VERSION", {"Mix A"}},
        {"CUSTOM", {"Uno", " Dos "}},
    }};
    AnalysisResult analysis;
    analysis.input_fingerprint = fingerprint(original);
    analysis.ruleset_revision = "test-v1";
    auto proposal = [&](std::size_t field, std::size_t value, const char* target,
                        SafetyClass safety) {
        Proposal p;
        p.field_index = field;
        p.field = original.fields[field].name;
        p.value_index = value;
        p.original_value = original.fields[field].values[value];
        p.proposed_value = target;
        p.safety = safety;
        p.rule_ids.push_back("stable.test.rule");
        return p;
    };
    analysis.proposals = {
        proposal(0, 0, "Old Title", SafetyClass::Safe),
        proposal(1, 0, "Canonical Artist", SafetyClass::Confident),
        proposal(2, 0, "Mix B", SafetyClass::Review),
        proposal(3, 1, "Dos", SafetyClass::Safe),
    };
    const auto automatic = project_review_decisions(original, analysis);
    check(automatic.document.fields[0].values[0] == "Old Title" &&
          automatic.document.fields[1].values[0] == "Original Artist" &&
          automatic.document.fields[2].values[0] == "Mix A" &&
          automatic.document.fields[3].values[0] == "Uno" &&
          automatic.document.fields[3].values[1] == "Dos" &&
          automatic.automatic_safe == 2 &&
          automatic.unresolved_semantic == 2,
          "only SAFE default preview, unrelated fields preserved");

    // The ordinary Review pane may show SAFE as an unapproved suggestion,
    // but physical tags and Title Formatting input use explicit choices ONLY.
    const auto initial_route=project_explicit_review_decisions(original,analysis);
    check(initial_route.document==original &&
          initial_route.automatic_safe==0 &&
          initial_route.explicitly_rejected==0 &&
          initial_route.unresolved_semantic==2,
          "unaccepted SAFE may not silently change initial FileOps filenames");
    auto only_safe=std::vector<ReviewDecision>(analysis.proposals.size());
    only_safe[0].action=ReviewAction::Accept;
    const auto accepted_route=project_explicit_review_decisions(
        original,analysis,only_safe);
    check(accepted_route.document.fields[0].values[0]=="Old Title" &&
          accepted_route.document.fields[3]==original.fields[3] &&
          accepted_route.unresolved_semantic==2 &&
          accepted_route.explicitly_accepted==1 &&
          accepted_route.automatic_safe==0,
          "a single accepted SAFE must not approve any other pending SAFE");
    auto safe_noop=only_safe;
    safe_noop[0].action=ReviewAction::ManualValue;
    safe_noop[0].manual_value=" Old Title ";
    check(project_explicit_review_decisions(original,analysis,safe_noop).document==
              original,
          "manual original value produces identical routing metadata");
    should_reject([&]{(void)project_explicit_review_decisions(
        original,analysis,{ReviewDecision{}});},
        "partial explicit decision snapshot cannot enter file routing");
    auto forged_route=analysis;
    forged_route.proposals[0].field_index=20;
    should_reject([&]{(void)project_explicit_review_decisions(
        original,forged_route);},
        "unmatched proposal index cannot pass explicit routing guard");

    forged_route=analysis;
    forged_route.proposals[0].proposed_value.clear();
    should_reject([&]{(void)project_explicit_review_decisions(
        original,forged_route);},
        "pending forged SAFE deletion remains blocked even without routing changes");
    forged_route=analysis;
    forged_route.proposals[0].proposed_value=std::string("Bad \xC0\xAF",6);
    should_reject([&]{(void)project_explicit_review_decisions(
        original,forged_route);},
        "pending malformed SAFE remains blocked by original preview validation");

    std::vector<ReviewDecision> decisions(analysis.proposals.size());
    decisions[0].action = ReviewAction::Reject;
    decisions[1].action = ReviewAction::Accept;
    decisions[2].action = ReviewAction::ManualValue;
    decisions[2].manual_value = "Custom Edit";
    const auto edited = project_review_decisions(original, analysis, decisions);
    check(edited.document.fields[0].values[0] == " Old Title " &&
          edited.document.fields[1].values[0] == "Canonical Artist" &&
          edited.document.fields[2].values[0] == "Custom Edit" &&
          edited.document.fields[3].values[1] == "Dos" &&
          edited.automatic_safe == 1 &&
          edited.explicitly_accepted == 1 &&
          edited.explicitly_rejected == 1 &&
          edited.manually_replaced == 1 &&
          edited.unresolved_semantic == 0,
          "Accept/Reject/Manual and unchanged SAFE are deterministic");

    // The native "Proposed" column must display the decision's actual
    // staged value, not a discarded change after Reject. Reset is a
    // *preview* and must never be mislabeled as an applied tag.
    check(review_visible_value(" Old Title ", "Old Title", &decisions[0])==
              " Old Title " &&
          review_visible_value("Original Artist","Canonical Artist",
                               &decisions[1])=="Canonical Artist" &&
          review_visible_value("Mix A","Mix B",&decisions[2])=="Custom Edit",
          "native Accept/Reject/Manual readback matches staged semantic choice");
    const ReviewDecision reset_view{ReviewAction::Pending, ""};
    check(review_visible_value("Mix A","Mix B",&reset_view)=="Mix B" &&
          review_visible_value("Mix A","Mix B",nullptr)=="Mix A",
          "Reset displays a pending proposal but missing decision keeps original");
    const ReviewDecision invalid_view{
        static_cast<ReviewAction>(100), "forbidden"};
    check(review_visible_value("Mix A","Mix B",&invalid_view)=="Mix A",
          "unknown review decision must never display a proposed write");
    decisions[2] = ReviewDecision{ReviewAction::Pending, ""};
    const auto pending = project_review_decisions(original, analysis, decisions);
    check(pending.unresolved_semantic == 1 &&
          pending.document.fields[2].values[0] == "Mix A",
          "unresolved REVIEW never leaks into projection");
    check(original.fields[0].values[0] == " Old Title " &&
          original.fields[1].values[0] == "Original Artist",
          "projection never mutates user originals");

    auto stale = original;
    stale.fields[0].values[0] = "Changed elsewhere";
    should_reject([&]{ (void)project_review_decisions(stale, analysis); },
                  "reject stale fingerprints");
    should_reject([&]{ (void)project_review_decisions(original, analysis, {ReviewDecision{}}); },
                  "reject decision cardinality mismatch");
    auto invalid = analysis;
    invalid.proposals[0].original_value = "not the original";
    should_reject([&]{ (void)project_review_decisions(original, invalid); },
                  "reject proposal source mismatch");
    invalid = analysis;
    invalid.proposals.push_back(invalid.proposals[0]);
    should_reject([&]{ (void)project_review_decisions(original, invalid); },
                  "reject colliding field/value proposals");
    decisions[2].action = ReviewAction::ManualValue;
    decisions[2].manual_value.clear();
    should_reject([&]{ (void)project_review_decisions(original, analysis, decisions); },
                  "manual empty value is not an implicit tag deletion");
    decisions[2].manual_value = "Bad\nValue";
    should_reject([&]{ (void)project_review_decisions(original, analysis, decisions); },
                  "unsafe control characters rejected in manual input");

    // The same structural guard is enforced at review-projection time.
    const MetadataDocument structured {{
        {"CUESHEET", {"FILE \"song.mp3\" MP3\r\n  TRACK 01 AUDIO"}},
        {"LYRICS", {"First line\nSecond line"}},
        {"TITLE", {"  Song  "}}
    }};
    AnalysisResult unsafe;
    unsafe.input_fingerprint = fingerprint(structured);
    Proposal forgedCue;
    forgedCue.field_index = 0;
    forgedCue.field = "CUESHEET";
    forgedCue.value_index = 0;
    forgedCue.original_value = structured.fields[0].values[0];
    forgedCue.proposed_value = "broken FILE reference";
    for (auto safety : {SafetyClass::Safe, SafetyClass::Review}) {
        forgedCue.safety = safety;
        unsafe.proposals = {forgedCue};
        should_reject([&]{ (void)project_review_decisions(structured, unsafe); },
                      "generic projection cannot silently replace embedded cuesheet");
        should_reject([&]{ (void)project_review_decisions(structured, unsafe,
            {ReviewDecision{ReviewAction::Accept, ""}}); },
            "manual Accept in generic review does not bypass protected CUE");
    }
    Proposal multiline;
    multiline.field_index = 1;
    multiline.field = "LYRICS";
    multiline.original_value = structured.fields[1].values[0];
    multiline.proposed_value = "one line";
    multiline.safety = SafetyClass::Safe;
    unsafe.proposals = {multiline};
    should_reject([&]{ (void)project_review_decisions(structured, unsafe); },
                  "forged SAFE lyrics flattening cannot enter review projection");
    multiline.safety = SafetyClass::Review;
    unsafe.proposals = {multiline};
    const auto explicitReview = project_review_decisions(structured, unsafe,
        {ReviewDecision{ReviewAction::Accept, ""}});
    check(explicitReview.document.fields[1].values[0] == "one line" &&
          explicitReview.explicitly_accepted == 1,
          "explicit REVIEW lyric replacement remains supported");

    // Malformed legacy source bytes stay immutable, but malformed new text
    // cannot cross accepted or manually entered review boundaries.
    const MetadataDocument malformedOriginal{{
        {"TITLE", {" Original "}},
        {"COMMENT", {std::string("Old \xC2", 5)}}
    }};
    AnalysisResult malformedAnalysis;
    malformedAnalysis.input_fingerprint = fingerprint(malformedOriginal);
    Proposal bad;
    bad.field_index = 0;
    bad.value_index = 0;
    bad.field = "TITLE";
    bad.original_value = " Original ";
    bad.proposed_value = std::string("Bad \xED\xA0\x80", 7);
    bad.safety = SafetyClass::Safe;
    malformedAnalysis.proposals = {bad};
    should_reject([&]{ (void)project_review_decisions(malformedOriginal, malformedAnalysis); },
                  "invalid SAFE postimage must be rejected");
    for (const auto& bad_text : {
        std::string("New\nline"),
        std::string("New\0hidden", 10)}) {
        bad.proposed_value = bad_text;
        malformedAnalysis.proposals = {bad};
        should_reject([&]{
            (void)project_review_decisions(malformedOriginal, malformedAnalysis);
        }, "forged SAFE multiline/NUL postimage entered review");
    }
    bad.proposed_value = std::string("Bad \xED\xA0\x80", 7);
    bad.safety = SafetyClass::Review;
    malformedAnalysis.proposals = {bad};
    should_reject([&]{
        (void)project_review_decisions(malformedOriginal, malformedAnalysis,
             {ReviewDecision{ReviewAction::Accept, ""}});
    }, "explicit Accept cannot authorize invalid UTF-8 postimage");
    for(const auto safety:{SafetyClass::Confident,SafetyClass::Review}) {
        bad.safety=safety;
        bad.proposed_value=std::string("Visible\0hidden",14);
        malformedAnalysis.proposals={bad};
        should_reject([&]{
            (void)project_review_decisions(malformedOriginal,malformedAnalysis,
                {{ReviewAction::Accept,{}}});
        },"semantic Accept cannot approve a NUL-truncated replacement");
        should_reject([&]{
            (void)project_explicit_review_decisions(malformedOriginal,malformedAnalysis,
                {{ReviewAction::Accept,{}}});
        },"explicit routing projector shares the NUL refusal");
        const auto deferred=project_explicit_review_decisions(malformedOriginal,malformedAnalysis);
        const auto rejected=project_review_decisions(malformedOriginal,malformedAnalysis,
            {{ReviewAction::Reject,{}}});
        check(deferred.document==malformedOriginal && rejected.document==malformedOriginal,
            "pending or rejected invalid proposal retains every original byte");
        const auto manual=project_review_decisions(malformedOriginal,malformedAnalysis,
            {{ReviewAction::ManualValue,"Valid Ω replacement"}});
        check(manual.document.fields[0].values[0]=="Valid Ω replacement" &&
            manual.document.fields[1]==malformedOriginal.fields[1],
            "explicit valid Manual can replace the proposal without touching legacy data");
    }
    const auto ignored = project_review_decisions(malformedOriginal, malformedAnalysis,
         {ReviewDecision{ReviewAction::Reject, ""}});
    check(ignored.document == malformedOriginal &&
          ignored.explicitly_rejected == 1,
          "reject malformed proposal preserves byte-exact legacy source");
    bad.proposed_value = "Repaired";
    malformedAnalysis.proposals = {bad};
    should_reject([&]{
        (void)project_review_decisions(malformedOriginal, malformedAnalysis,
             {ReviewDecision{ReviewAction::ManualValue, std::string("Bad \x80", 5)}});
    }, "invalid UTF-8 manual replacement accepted");
    const auto international = project_review_decisions(malformedOriginal, malformedAnalysis,
         {ReviewDecision{ReviewAction::ManualValue, "Tiësto"}});
    check(international.document.fields[0].values[0] == "Tiësto" &&
          international.document.fields[1] == malformedOriginal.fields[1],
          "valid Unicode names accepted without changing unrelated malformed values");

    // Even a forged SAFE proposal is not a generic tag-delete command.
    const MetadataDocument blankSource{{{"TITLE", {"    "}}}};
    AnalysisResult blankAnalysis;
    blankAnalysis.input_fingerprint = fingerprint(blankSource);
    Proposal blank;
    blank.field_index = 0;
    blank.field = "TITLE";
    blank.value_index = 0;
    blank.original_value = "    ";
    blank.proposed_value = "";
    blank.safety = SafetyClass::Safe;
    blankAnalysis.proposals = {blank};
    should_reject([&]{ (void)project_review_decisions(blankSource, blankAnalysis); },
                  "automatic SAFE empty tag must not pass review");
    blank.safety = SafetyClass::Review;
    blankAnalysis.proposals = {blank};
    should_reject([&]{
        (void)project_review_decisions(blankSource, blankAnalysis,
            {ReviewDecision{ReviewAction::Accept, ""}});
    }, "Accept is not an implicit tag delete action");
    const auto kept = project_review_decisions(blankSource, blankAnalysis,
        {ReviewDecision{ReviewAction::Reject, ""}});
    check(kept.document == blankSource && kept.explicitly_rejected == 1,
          "Reject should preserve a blank source tag exactly");

    AnalysisResult none;
    none.input_fingerprint = fingerprint(original);
    const auto zero = project_review_decisions(original, none);
    check(zero.document == original && zero.automatic_safe == 0 &&
          zero.unresolved_semantic == 0,
          "no-op selection and empty proposals retain metadata");

    const ReviewProposalTargets confirmation_targets{{0,0},{0,1}};
    std::vector<std::vector<ReviewDecision>> confirmation_decisions{{
        {ReviewAction::Pending,{}},{ReviewAction::Accept,{}}}};
    const auto confirmation_before=capture_review_decision_preimage(confirmation_targets,confirmation_decisions);
    check(review_decision_preimage_matches(confirmation_before,confirmation_targets,confirmation_decisions),
          "unchanged exact decision preimage qualifies confirmation");
    const auto change_count=count_visible_review_action_changes(
        confirmation_targets,confirmation_decisions,ReviewAction::Accept);
    confirmation_decisions[0][0].action=ReviewAction::Accept;
    confirmation_decisions[0][1].action=ReviewAction::Reject;
    check(count_visible_review_action_changes(confirmation_targets,confirmation_decisions,ReviewAction::Accept)==change_count &&
          !review_decision_preimage_matches(confirmation_before,confirmation_targets,confirmation_decisions),
          "same-count decision exchange cannot inherit bulk confirmation");
    confirmation_decisions[0][0]={ReviewAction::ManualValue,"Old Ω value"};
    const auto manual_confirmation=capture_review_decision_preimage(confirmation_targets,confirmation_decisions);
    confirmation_decisions[0][0].manual_value="New Ω value";
    check(!review_decision_preimage_matches(manual_confirmation,confirmation_targets,confirmation_decisions) &&
          manual_confirmation.decisions[0].manual_value=="Old Ω value",
          "owned preimage detects exact manual bytes without aliasing");
    check(!review_decision_preimage_matches(manual_confirmation,{{0,0}},confirmation_decisions) &&
          !review_decision_preimage_matches(manual_confirmation,{{0,0},{0,2}},confirmation_decisions) &&
          !review_decision_preimage_matches(manual_confirmation,{{0,0},{0,0}},confirmation_decisions),
          "scope shape, stale and duplicate coordinates fail closed");
    should_reject([&]{(void)capture_review_decision_preimage({{0,1},{0,0}},confirmation_decisions);},
                  "confirmation targets must be sorted and unique");
    should_reject([&]{(void)capture_review_decision_preimage({{1,0}},confirmation_decisions);},
                  "confirmation rejects stale source coordinates");
    const std::vector<std::vector<ReviewDecision>> equal_decisions{
        {{ReviewAction::Accept,{}},{ReviewAction::Accept,{}}},
        {{ReviewAction::Accept,{}},{ReviewAction::Accept,{}}}};
    const auto exact_scope=capture_review_decision_preimage({{0,0}},equal_decisions);
    check(review_decision_preimage_matches(exact_scope,{{0,0}},equal_decisions) &&
          !review_decision_preimage_matches(exact_scope,{{1,0}},equal_decisions) &&
          !review_decision_preimage_matches(exact_scope,{{0,1}},equal_decisions),
          "identical decisions at different valid source/proposal coordinates cannot inherit a snapshot");
    ReviewProposalTargets mutable_scope{{0,0}};
    const auto owned_scope=capture_review_decision_preimage(mutable_scope,equal_decisions);
    mutable_scope[0]={1,0};
    check(owned_scope.targets==ReviewProposalTargets{{0,0}} &&
          !review_decision_preimage_matches(owned_scope,mutable_scope,equal_decisions),
          "captured coordinates own their storage and survive caller mutation");
    confirmation_decisions[0][0].action=static_cast<ReviewAction>(99);
    should_reject([&]{(void)capture_review_decision_preimage(confirmation_targets,confirmation_decisions);},
                  "confirmation rejects invalid decision actions");
    confirmation_decisions[0][0]={ReviewAction::ManualValue,std::string(32u*1024u*1024u+1u,'x')};
    should_reject([&]{(void)capture_review_decision_preimage(confirmation_targets,confirmation_decisions);},
                  "confirmation bounds aggregate copied manual bytes");

    std::cout << "PASS: non-writing proposal decisions and atomic stale/conflict/unsafe guards\n";
}
