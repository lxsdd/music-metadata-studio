#pragma once
// Read-only, transient CUE FILE inspection queue. Exact plan evidence,
// not an SDK File Operations resolver, CUE writer or execution approval.
#include "djmeta/cue_raw_route_impact.h"
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
namespace djmeta {
struct CueQueuePlanRow {
    std::string physical_key,source_guard,destination_root,raw_filename;
    FileAction action=FileAction::None;
    bool explicitly_staged=false,physical_qualified=false;
    bool pending_review=false,raw_collision=false;
    bool operator==(const CueQueuePlanRow&) const = default;
};
// Path-free FILE evidence only; never retain private raw candidates or IDs.
struct CueQueueFileReceipt {
    std::size_t file_index=0;
    std::size_t selected_source_row=cue_unselected_source_row;
    FileAction action=FileAction::None;
    std::string code;
};
struct CueQueueReceipt {
    std::size_t epoch=0,files=0,unselected=0,blocked=0;
    bool qualified_graph=false,raw_only=false,original_kept=false;
    std::vector<CueQueueFileReceipt> references;
    std::string sidecar_code;
    std::string raw_reference_code="CUE_RAW_REFERENCE_NOT_PREVIEWED";
    std::string raw_target_code="CUE_RAW_TARGET_NOT_PREVIEWED";
};
enum class CueQueueStage { Missing, Stale, Blocked, RawOnly, OriginalKept };
inline const char* cue_queue_label(CueQueueStage s) {
    switch(s) {
    case CueQueueStage::Missing:return "NOT_INSPECTED";
    case CueQueueStage::Stale:return "STALE_REINSPECT";
    case CueQueueStage::Blocked:return "BLOCKED";
    case CueQueueStage::RawOnly:return "RAW_ONLY_FINAL_CUE_UNQUALIFIED";
    case CueQueueStage::OriginalKept:return "ORIGINAL_CUE_KEPT";
    }
    return "INVALID";
}
struct CueQueueCounts {
    std::size_t total=0,missing=0,stale=0,blocked=0,raw_only=0,kept=0;
    std::size_t literal_changed=0,literal_noop=0;
    std::size_t literal_targets_missing=0,literal_targets_blocked=0;
    std::size_t literal_reference_blocked=0,literal_targets_unchecked=0;
};
// Exactly the fixed producer vocabulary. Never export arbitrary user text.
inline bool valid_cue_raw_reference_code(std::string_view code) noexcept {
    return code=="CUE_RAW_REFERENCE_NOT_PREVIEWED" ||
        code=="CUE_RAW_REFERENCE_GRAPH_UNQUALIFIED" ||
        code=="CUE_RAW_REFERENCE_CARRIER_MISMATCH" ||
        code=="CUE_RAW_REFERENCE_EXPLICIT_EXTENSION_REQUIRED" ||
        code=="CUE_RAW_REFERENCE_SOURCE_SYNTAX_UNQUALIFIED" ||
        code=="CUE_RAW_REFERENCE_AUDIO_ACTION_NOT_EXPLICIT" ||
        code=="CUE_RAW_REFERENCE_AUDIO_ROUTE_UNQUALIFIED" ||
        code=="CUE_RAW_REFERENCE_LITERAL_COLLISION" ||
        code=="CUE_RAW_REFERENCE_PARENT_UNQUALIFIED" ||
        code=="CUE_RAW_REFERENCE_BYTE_PREVIEW_UNQUALIFIED" ||
        code=="CUE_RAW_REFERENCE_BYTES_CHANGED" ||
        code=="CUE_RAW_REFERENCE_EXACT_NOOP";
}

inline bool valid_cue_raw_target_code(std::string_view code) noexcept {
    return code=="CUE_RAW_TARGET_NOT_PREVIEWED" ||
        code=="CUE_RAW_TARGET_GRAPH_UNQUALIFIED" ||
        code=="CUE_RAW_TARGET_REFERENCE_UNQUALIFIED" ||
        code=="CUE_RAW_TARGET_HOST_UNQUALIFIED" ||
        code=="CUE_RAW_TARGET_CHANGED_DURING_INSPECTION" ||
        code=="CUE_RAW_TARGET_COLLISION" ||
        code=="CUE_RAW_TARGET_SOURCE_ALIAS" ||
        code=="CUE_RAW_TARGET_EXISTS" ||
        code=="CUE_RAW_TARGET_ALL_MISSING_STABLE";
}
inline bool cue_literal_reference_ready(std::string_view code) noexcept {
    return code=="CUE_RAW_REFERENCE_BYTES_CHANGED" ||
           code=="CUE_RAW_REFERENCE_EXACT_NOOP";
}
struct CueInspectionQueue {
    std::vector<CueQueuePlanRow> plan;
    std::map<std::size_t,CueQueueReceipt> receipts;
    std::size_t epoch=1;
    void observe(const std::vector<CueQueuePlanRow>& next) {
        if(next.size()>100000)throw std::invalid_argument("CUE_QUEUE_LIMIT");
        if(next==plan)return;
        if(epoch==static_cast<std::size_t>(-1))
            throw std::invalid_argument("CUE_QUEUE_EPOCH_EXHAUSTED");
        plan=next;++epoch; // all old receipts visibly STALE
    }
    void record(std::size_t id,const CueRawRouteImpact& graph,
                const CueSidecarRawImpact& sidecar,
                std::string_view raw_reference_code="CUE_RAW_REFERENCE_NOT_PREVIEWED",
                std::string_view raw_target_code="CUE_RAW_TARGET_NOT_PREVIEWED") {
        if(id>=plan.size() || graph.references.size()>128)
            throw std::invalid_argument("CUE_QUEUE_RECEIPT_INVALID");
        const auto safe_code=[](std::string_view code) {
            if(code.empty() || code.size()>96) return false;
            for(unsigned char ch:code)
                if(!((ch>='A'&&ch<='Z') ||
                     (ch>='0'&&ch<='9') || ch=='_')) return false;
            return true;
        };
        if(!valid_cue_raw_target_code(raw_target_code) ||
           (raw_target_code!="CUE_RAW_TARGET_NOT_PREVIEWED" &&
            raw_reference_code!="CUE_RAW_REFERENCE_BYTES_CHANGED" &&
            raw_reference_code!="CUE_RAW_REFERENCE_EXACT_NOOP"))
            throw std::invalid_argument("CUE_QUEUE_UNSAFE_RAW_TARGET_CODE");
        if(!valid_cue_raw_reference_code(raw_reference_code) ||
           ((raw_reference_code=="CUE_RAW_REFERENCE_BYTES_CHANGED" ||
             raw_reference_code=="CUE_RAW_REFERENCE_EXACT_NOOP") &&
            (!sidecar.raw_only_candidate || !graph.source_graph_qualified ||
             graph.references.empty() || graph.unselected || graph.selected_blocked)))
            throw std::invalid_argument("CUE_QUEUE_UNSAFE_RAW_REFERENCE_CODE");
        if(!safe_code(sidecar.code))
            throw std::invalid_argument("CUE_QUEUE_UNSAFE_SIDECAR_CODE");
        CueQueueReceipt receipt;
        receipt.epoch=epoch;
        receipt.files=graph.references.size();
        receipt.unselected=graph.unselected;
        receipt.blocked=graph.selected_blocked;
        receipt.qualified_graph=graph.source_graph_qualified;
        receipt.raw_only=sidecar.raw_only_candidate;
        receipt.original_kept=
            sidecar.code=="CUE_SIDECAR_AND_ORIGINAL_FILE_LINKS_UNCHANGED";
        receipt.sidecar_code=sidecar.code;
        receipt.raw_reference_code=raw_reference_code;
        receipt.raw_target_code=raw_target_code;
        receipt.references.reserve(graph.references.size());
        // Validate the entire FILE graph before replacing an earlier receipt.
        for(std::size_t i=0;i<graph.references.size();++i) {
            const auto& file=graph.references[i];
            if(file.reference_index!=i || !safe_code(file.code) ||
               (file.selected_source_row!=cue_unselected_source_row &&
                file.selected_source_row>=plan.size()) ||
               (file.requested_action!=FileAction::None &&
                file.requested_action!=FileAction::Move &&
                file.requested_action!=FileAction::Copy &&
                file.requested_action!=FileAction::Rename))
                throw std::invalid_argument("CUE_QUEUE_FILE_FINDING_INVALID");
            receipt.references.push_back({i,file.selected_source_row,
                file.requested_action,file.code});
        }
        receipts[id]=std::move(receipt);
    }
    CueQueueStage stage(std::size_t id) const {
        if(id>=plan.size())throw std::invalid_argument("CUE_QUEUE_SOURCE_INVALID");
        auto it=receipts.find(id);
        if(it==receipts.end())return CueQueueStage::Missing;
        const auto& r=it->second;
        if(r.epoch!=epoch)return CueQueueStage::Stale;
        if(!r.qualified_graph || !r.files || r.unselected || r.blocked)
            return CueQueueStage::Blocked;
        // A provisional sidecar action is not the same as a complete
        // literal postimage with a successful target observation. Failed
        // or absent checks must remain reachable through Next CUE.
        if(r.raw_only) {
            if(!valid_cue_raw_reference_code(r.raw_reference_code) ||
               !valid_cue_raw_target_code(r.raw_target_code))
                throw std::invalid_argument("CUE_QUEUE_UNSAFE_LITERAL_FINDING");
            return cue_literal_reference_ready(r.raw_reference_code) &&
                r.raw_target_code=="CUE_RAW_TARGET_ALL_MISSING_STABLE"
                ? CueQueueStage::RawOnly : CueQueueStage::Blocked;
        }
        if(r.original_kept)return CueQueueStage::OriginalKept;
        return CueQueueStage::Blocked;
    }
    // Only the current receipt may provide a concrete path-free blocker.
    // In particular a stale receipt must not leak its old target verdict.
    std::string_view literal_finding(std::size_t id) const {
        if(stage(id)!=CueQueueStage::Blocked) return {};
        const auto& r=receipts.at(id);
        if(!r.raw_only || !r.qualified_graph || !r.files ||
           r.unselected || r.blocked) return {};
        if(!cue_literal_reference_ready(r.raw_reference_code))
            return r.raw_reference_code;
        return r.raw_target_code;
    }
    CueQueueCounts counts(const std::vector<std::size_t>& carriers) const {
        if(carriers.size()>100000)throw std::invalid_argument("CUE_QUEUE_ROWS");
        CueQueueCounts c;
        std::size_t previous=0;
        for(std::size_t i=0;i<carriers.size();++i) {
            const auto id=carriers[i];
            if(id>=plan.size() || (i && id<=previous))
                throw std::invalid_argument("CUE_QUEUE_SOURCE_ORDER_INVALID");
            previous=id;++c.total;
            const auto current=stage(id);
            switch(current) {
            case CueQueueStage::Missing:++c.missing;break;
            case CueQueueStage::Stale:++c.stale;break;
            case CueQueueStage::Blocked:++c.blocked;break;
            case CueQueueStage::RawOnly:++c.raw_only;break;
            case CueQueueStage::OriginalKept:++c.kept;break;
            }
            // Keep the byte-preview metrics independent of the overall
            // stage: a valid byte postimage may have a blocked destination.
            if(current!=CueQueueStage::Blocked && current!=CueQueueStage::RawOnly)
                continue;
            const auto& receipt=receipts.at(id);
            if(!receipt.raw_only || !receipt.qualified_graph ||
               !receipt.files || receipt.unselected || receipt.blocked) continue;
            const auto& code=receipt.raw_reference_code;
            const auto& target=receipt.raw_target_code;
            if(!valid_cue_raw_reference_code(code) ||
               !valid_cue_raw_target_code(target))
                throw std::invalid_argument("CUE_QUEUE_UNSAFE_LITERAL_FINDING");
            if(code=="CUE_RAW_REFERENCE_BYTES_CHANGED") ++c.literal_changed;
            else if(code=="CUE_RAW_REFERENCE_EXACT_NOOP") ++c.literal_noop;
            else ++c.literal_reference_blocked;
            if(cue_literal_reference_ready(code)) {
                if(target=="CUE_RAW_TARGET_ALL_MISSING_STABLE") ++c.literal_targets_missing;
                else if(target=="CUE_RAW_TARGET_NOT_PREVIEWED") ++c.literal_targets_unchecked;
                else ++c.literal_targets_blocked;
            }
        }
        return c;
    }
    std::size_t next_attention(const std::vector<std::size_t>& carriers,
                               std::size_t cursor) const {
        (void)counts(carriers);
        const auto pending=[&](std::size_t id) {
            const auto value=stage(id);
            return value==CueQueueStage::Missing ||
                   value==CueQueueStage::Stale ||
                   value==CueQueueStage::Blocked;
        };
        for(auto id:carriers)if(id>cursor && pending(id))return id;
        for(auto id:carriers)if(pending(id))return id;
        return plan.size();
    }
    std::string export_tsv(const std::vector<std::size_t>& carriers,
                           bool issues_only=false) const {
        const auto c=counts(carriers);
        std::string out="CUE dependency queue\tREAD_ONLY_NOT_FILEOPS_APPROVAL\r\n";
        out+="Carriers\t"+std::to_string(c.total)+
            "\tNot inspected\t"+std::to_string(c.missing)+
            "\tStale\t"+std::to_string(c.stale)+
            "\tBlocked\t"+std::to_string(c.blocked)+
            "\tRAW only\t"+std::to_string(c.raw_only)+
            "\tOriginal kept\t"+std::to_string(c.kept)+"\r\n";
        out+="Literal reference blockers\t"+std::to_string(c.literal_reference_blocked)+
            "\tLiteral target unchecked\t"+std::to_string(c.literal_targets_unchecked)+
            "\tLiteral target findings\t"+std::to_string(c.literal_targets_blocked)+
            "\tLiteral target all missing (prior inspection only)\t"+
            std::to_string(c.literal_targets_missing)+"\r\n";
        out+="Source row\tCUE stage\tFinal FILE links\r\n";
        for(auto id:carriers) {
            const auto state=stage(id);
            if(issues_only && state==CueQueueStage::OriginalKept)continue;
            out+="#"+std::to_string(id+1)+"\t"+cue_queue_label(state)+
                 "\tNOT_QUALIFIED\r\n";
            // Never export stale FILE detail after a hidden source changed.
            const auto found=receipts.find(id);
            if(found!=receipts.end() && found->second.epoch==epoch) {
                const auto& receipt=found->second;
                if(receipt.references.size()!=receipt.files)
                    throw std::invalid_argument("CUE_QUEUE_FILE_RECEIPT_STALE");
                out+="FILE reference\tCaptured audio row\tFile action\tRisk code\tFinal foobar FILE target\r\n";
                for(std::size_t j=0;j<receipt.references.size();++j) {
                    const auto& file=receipt.references[j];
                    if(file.file_index!=j || file.code.empty() ||
                       file.code.size()>96 ||
                       (file.selected_source_row!=cue_unselected_source_row &&
                        file.selected_source_row>=plan.size()))
                        throw std::invalid_argument("CUE_QUEUE_FILE_RECEIPT_INVALID");
                    for(unsigned char ch:file.code)
                        if(!((ch>='A'&&ch<='Z') ||
                             (ch>='0'&&ch<='9') || ch=='_'))
                            throw std::invalid_argument("CUE_QUEUE_FILE_CODE_UNSAFE");
                    out+="#"+std::to_string(id+1)+"/FILE#"+
                        std::to_string(j+1)+"\t"+
                        (file.selected_source_row==cue_unselected_source_row
                            ? std::string("NOT_SELECTED")
                            : "#"+std::to_string(file.selected_source_row+1))+
                        "\t"+std::string(file_action_label(file.action))+
                        "\t"+file.code+"\tNOT_RESOLVED\r\n";
                }
                out+="Sidecar finding\t"+receipt.sidecar_code+
                    "\tFinal CUE references\tNOT_QUALIFIED\r\n";
                if(!valid_cue_raw_reference_code(receipt.raw_reference_code))
                    throw std::invalid_argument("CUE_QUEUE_UNSAFE_RAW_REFERENCE_CODE");
                out+="Literal reference preview\t"+receipt.raw_reference_code+
                    "\tFINAL_HOST_TARGET_NOT_QUALIFIED\r\n";
                if(!valid_cue_raw_target_code(receipt.raw_target_code))
                    throw std::invalid_argument("CUE_QUEUE_UNSAFE_RAW_TARGET_CODE");
                out+="Literal destination graph\t"+receipt.raw_target_code+
                    "\tFINAL_HOST_TARGET_NOT_QUALIFIED\r\n";
            }
            if(out.size()>8u*1024u*1024u)
                throw std::invalid_argument("CUE_QUEUE_EXPORT_TOO_LARGE");
        }
        return out;
    }
};
// Project only the existing full-source CUE receipt queue onto an existing
// complete sorted permutation. No path resolver, CUE writer or approval.
inline std::vector<std::size_t> filter_cue_queue_view(
    const CueInspectionQueue& queue,
    const std::vector<std::size_t>& cue_sources,
    const std::vector<std::size_t>& sorted_full_source_ids,
    BatchLocationQueue filter) {
    if(filter!=BatchLocationQueue::CueAll &&
       filter!=BatchLocationQueue::CueAttention &&
       filter!=BatchLocationQueue::CueRawOnly &&
       filter!=BatchLocationQueue::CueOriginalKept)
        throw std::invalid_argument("CUE_QUEUE_FILTER_KIND");
    (void)queue.counts(cue_sources);
    const auto n=queue.plan.size();
    if(n>100000 || sorted_full_source_ids.size()!=n)
        throw std::invalid_argument("CUE_QUEUE_FILTER_SHAPE");
    std::vector<unsigned char> cue(n,0),seen(n,0);
    for(auto id:cue_sources)cue[id]=1;
    std::vector<std::size_t> visible;
    visible.reserve(cue_sources.size());
    for(const auto id:sorted_full_source_ids) {
        if(id>=n || seen[id]++)
            throw std::invalid_argument("CUE_QUEUE_FILTER_SORTED_ID");
        if(!cue[id])continue;
        const auto s=queue.stage(id);
        const bool yes=filter==BatchLocationQueue::CueAll ||
            (filter==BatchLocationQueue::CueAttention &&
             (s==CueQueueStage::Missing || s==CueQueueStage::Stale ||
              s==CueQueueStage::Blocked)) ||
            (filter==BatchLocationQueue::CueRawOnly &&
             s==CueQueueStage::RawOnly) ||
            (filter==BatchLocationQueue::CueOriginalKept &&
             s==CueQueueStage::OriginalKept);
        if(yes)visible.push_back(id);
    }
    return visible;
}
// Reverse navigation is derived ONLY from a current, previously inspected
// physical FILE graph. A basename guess, raw route or stale receipt cannot
// become an audio-to-CUE link. Multiple carriers remain distinct; the UI
// must not silently choose one or treat any of these as FileOps approval.
struct CueRelatedCarrier {
    std::size_t carrier_source_row=0;
    std::size_t referenced_files=0;
    CueQueueStage stage=CueQueueStage::Missing;
};
inline std::vector<CueRelatedCarrier> related_inspected_cue_carriers(
    const CueInspectionQueue& queue,
    const std::vector<std::size_t>& carrier_ids,
    std::size_t audio_source_row) {
    const auto n=queue.plan.size();
    if(n==0 || n>100000 || audio_source_row>=n)
        throw std::invalid_argument("CUE_REVERSE_SOURCE_SHAPE");
    (void)queue.counts(carrier_ids); // strictly increasing complete source IDs
    const auto& audio=queue.plan[audio_source_row];
    if(!audio.physical_qualified || audio.physical_key.empty() ||
       audio.source_guard.empty())
        return {};
    std::vector<CueRelatedCarrier> result;
    for(const auto carrier:carrier_ids) {
        if(carrier==audio_source_row ||
           queue.plan[carrier].physical_key.empty() ||
           queue.plan[carrier].source_guard.empty() ||
           queue.plan[carrier].physical_key==audio.physical_key)
            continue;
        const auto found=queue.receipts.find(carrier);
        if(found==queue.receipts.end() ||
           found->second.epoch!=queue.epoch ||
           !found->second.qualified_graph)
            continue;
        const auto& receipt=found->second;
        if(receipt.files==0 || receipt.files>128 ||
           receipt.references.size()!=receipt.files)
            throw std::invalid_argument("CUE_REVERSE_RECEIPT_SHAPE");
        std::size_t linked=0;
        for(std::size_t i=0;i<receipt.references.size();++i) {
            const auto& file=receipt.references[i];
            if(file.file_index!=i ||
               (file.selected_source_row!=cue_unselected_source_row &&
                file.selected_source_row>=n))
                throw std::invalid_argument("CUE_REVERSE_FILE_IDENTITY");
            if(file.selected_source_row==audio_source_row) ++linked;
        }
        if(linked)
            result.push_back({carrier,linked,queue.stage(carrier)});
    }
    return result;
}
} // namespace djmeta
