#include "djmeta/c_api.h"
#include "djmeta/correction_rule_draft.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

void test_success() {
    const char* metadata =
        R"([{"name":"TITLE","values":["  A   Title  "]},{"name":"ARTIST","values":["Artist"]}])";
    const char* rules =
        R"({"schema_version":1,"ruleset_id":"test","revision":"r1","rules":[)"
        R"({"id":"safe.trim","enabled":true,"priority":10,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"trim"}},)"
        R"({"id":"safe.collapse","enabled":true,"priority":20,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"collapse_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"collapse"}}]})";

    char* output = nullptr;
    char* error = nullptr;
    const int status = djmeta_analyze_json_v1(metadata, rules, &output, &error);
    require(status == DJMETA_STATUS_OK, "C ABI analysis failed");
    require(output != nullptr, "C ABI did not return preview JSON");
    require(error == nullptr, "C ABI returned error on success");

    const std::string json(output);
    require(json.find("\"schema_version\":1") != std::string::npos, "analysis JSON schema missing");
    require(json.find("\"ruleset_revision\":\"r1\"") != std::string::npos, "analysis JSON revision missing");
    require(json.find("\"original\":\"  A   Title  \"") != std::string::npos, "analysis JSON original missing");
    require(json.find("\"proposed\":\"A Title\"") != std::string::npos, "analysis JSON proposal missing");
    require(json.find("\"rule_ids\":[\"safe.trim\",\"safe.collapse\"]") != std::string::npos,
            "analysis JSON rule provenance missing");
    require(json.find("\"canonical_preview\":[{\"name\":\"TITLE\",\"values\":[\"A Title\"]}") != std::string::npos,
            "analysis JSON canonical preview missing");

    djmeta_free_string_v1(output);
}

void test_schema_v2_unicode_whitespace() {
    const char* metadata =
        R"([{"name":"TITLE","values":["\u00a0A\u202f  B\u3000"]}])";
    const char* rules =
        R"({"schema_version":2,"ruleset_id":"test-v2","revision":"r2","rules":[)"
        R"({"id":"safe.unicode","enabled":true,"priority":5,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"normalize_unicode_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"unicode whitespace"}},)"
        R"({"id":"safe.trim","enabled":true,"priority":10,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"trim"}},)"
        R"({"id":"safe.collapse","enabled":true,"priority":20,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"collapse_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"collapse"}}]})";

    char* output = nullptr;
    char* error = nullptr;
    const int status = djmeta_analyze_json_v1(metadata, rules, &output, &error);
    require(status == DJMETA_STATUS_OK, "C ABI schema-v2 analysis failed");
    require(output != nullptr && error == nullptr, "C ABI schema-v2 output contract failed");

    const std::string json(output);
    require(json.find("\"ruleset_revision\":\"r2\"") != std::string::npos,
            "schema-v2 revision missing from analysis JSON");
    require(json.find("\"proposed\":\"A B\"") != std::string::npos,
            "schema-v2 unicode whitespace proposal missing");
    require(json.find("safe.unicode") != std::string::npos,
            "schema-v2 unicode rule provenance missing");
    djmeta_free_string_v1(output);
}

void test_structured_fields_preserved_through_shared_native_abi() {
    const char* metadata =
        R"([{"name":"CUESHEET","values":["FILE \"X.flac\" WAVE\n  TRACK 01 AUDIO"]},)"
        R"({"name":"LYRICS","values":["  First\n  Second  "]},)"
        R"({"name":"TITLE","values":["  Normal  Title  "]}])";
    const char* rules =
        R"({"schema_version":2,"ruleset_id":"cue-guard","revision":"r2","rules":[)"
        R"({"id":"safe.unicode","enabled":true,"priority":5,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"normalize_unicode_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"unicode"}},)"
        R"({"id":"safe.trim","enabled":true,"priority":10,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"trim"}},)"
        R"({"id":"safe.collapse","enabled":true,"priority":20,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"collapse_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"collapse"}}]})";
    char* output = nullptr;
    char* error = nullptr;
    const int status = djmeta_analyze_json_v1(metadata, rules, &output, &error);
    require(status == DJMETA_STATUS_OK && output && !error,
            "shared DJ Library native ABI failed structured field case");
    const std::string json(output);
    require(json.find("\"field\":\"CUESHEET\"") == std::string::npos &&
            json.find("\"field\":\"LYRICS\"") == std::string::npos,
            "native ABI incorrectly proposed structural field edits");
    require(json.find("\"field\":\"TITLE\"") != std::string::npos,
            "native ABI lost valid scalar TITLE proposal");
    require(json.find("TRACK 01 AUDIO") != std::string::npos &&
            json.find("First") != std::string::npos,
            "native ABI must retain original structural values in canonical preview");
    djmeta_free_string_v1(output);
}

void test_malformed_utf8_value_has_no_partial_safe_proposals() {
    // The shared native C ABI can receive malformed bytes from an old or
    // misencoded Bridge snapshot. Its JSON parser currently preserves them;
    // the normalization engine must never label a partial edit SAFE.
    const char* rules =
        R"({"schema_version":2,"ruleset_id":"utf8-guard","revision":"r2","rules":[)"
        R"({"id":"safe.trim","enabled":true,"priority":10,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"trim"}},)"
        R"({"id":"safe.collapse","enabled":true,"priority":20,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"collapse_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"collapse"}}]})";
    const std::string malformed = std::string(
        R"([{"name":"TITLE","values":["  A   )") + std::string("\xC2", 1) +
        R"(   B  "]},{"name":"ARTIST","values":["  Valid   Artist  "]}])";
    char* output = nullptr;
    char* error = nullptr;
    const int status = djmeta_analyze_json_v1(malformed.c_str(), rules, &output, &error);
    require(status == DJMETA_STATUS_OK && output != nullptr && error == nullptr,
            "native ABI should preserve malformed input and still return analysis");
    const std::string json(output);
    require(json.find("\"field\":\"TITLE\"") == std::string::npos &&
            json.find("\"field\":\"ARTIST\"") != std::string::npos,
            "malformed UTF-8 input must not produce partial SAFE TITLE proposals");
    djmeta_free_string_v1(output);
}

void test_native_abi_no_implicit_blank_tag_deletion() {
    const char* input =
        R"([{"name":"TITLE","values":["    "]},{"name":"ARTIST","values":["  Artist  "]}])";
    const char* rules =
        R"({"schema_version":2,"ruleset_id":"no-delete","revision":"r2","rules":[)"
        R"({"id":"safe.trim","enabled":true,"priority":10,"fields":["*"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"SAFE","source":{"kind":"builtin","rationale":"trim"}}]})";
    char* output = nullptr;
    char* error = nullptr;
    const int status = djmeta_analyze_json_v1(input, rules, &output, &error);
    require(status == DJMETA_STATUS_OK && output && !error,
            "native no-delete analysis failed");
    const std::string json(output);
    require(json.find("\"field\":\"TITLE\"") == std::string::npos &&
            json.find("\"field\":\"ARTIST\"") != std::string::npos,
            "native ABI cannot recommend an empty SAFE tag value");
    require(json.find("\"name\":\"TITLE\",\"values\":[\"    \"]") != std::string::npos,
            "native ABI must preserve original whitespace-only tag");
    djmeta_free_string_v1(output);
}

// Original producer -> existing shared DLL consumer. This does not install
// or qualify a DJ Library application; it verifies its unchanged ABI contract.
void test_detached_correction_transfer_through_native_abi() {
    const djmeta::MetadataDocument original{{{"ARTIST",{" Alias \\\" "}},
        {"CUSTOM",{"first","second"}},{"CUESHEET",{"FILE \"X.mp3\" MP3\n  TRACK 01 AUDIO"}}}};
    djmeta::Rule trim; trim.id="qa.transfer.trim"; trim.fields={"ARTIST"};
    const std::vector<djmeta::Rule> active{trim};
    const auto analysis=djmeta::Engine{}.analyze(original,active,"active-revision-unchanged");
    const std::string replacement="DJ \xCE\xA9 \\\" ]},\"enabled\":true";
    const std::vector<djmeta::ReviewDecision> decisions{{djmeta::ReviewAction::ManualValue,replacement}};
    const auto draft=djmeta::draft_rule_from_correction(original,analysis,decisions,0,active);
    const auto rules_json=djmeta::serialize_correction_rule_draft(draft);
    const char* metadata=R"([{"name":"ARTIST","values":[" Alias \\\" "]},{"name":"CUSTOM","values":["first","second"]},{"name":"CUESHEET","values":["FILE \"X.mp3\" MP3\n  TRACK 01 AUDIO"]}])";
    require(djmeta::parse_metadata_vectors_json(metadata)==original,
            "native transfer fixture must be byte-identical to producer source");
    char* output=nullptr; char* error=nullptr;
    const int status=djmeta_analyze_json_v1(metadata,rules_json.c_str(),&output,&error);
    require(status==DJMETA_STATUS_OK && output && !error,
            "unchanged native ABI must accept the producer's standard-schema transfer");
    const std::string result(output); djmeta_free_string_v1(output);
    require(result.find("\"trace\":[]")!=std::string::npos &&
            result.find("\"proposals\":[]")!=std::string::npos &&
            result.find("\"ruleset_revision\":\"draft-only-v1\"")!=std::string::npos &&
            result.find("\"name\":\"CUSTOM\",\"values\":[\"first\",\"second\"]")!=std::string::npos,
            "disabled transfer must cause no proposals or changes and preserve ordered custom values");
    // Make the no-op assertion non-vacuous: only a deliberately enabled
    // in-memory QA copy may produce the expected semantic REVIEW proposal.
    auto enabled_json=rules_json;
    const auto enabled_at=enabled_json.find("\"enabled\": false");
    require(enabled_at!=std::string::npos,"transfer must explicitly contain disabled state");
    enabled_json.replace(enabled_at,std::string("\"enabled\": false").size(),"\"enabled\": true");
    output=nullptr; error=nullptr;
    require(djmeta_analyze_json_v1(metadata,enabled_json.c_str(),&output,&error)==DJMETA_STATUS_OK && output && !error,
            "synthetic enabled copy should reach the same native consumer");
    const std::string enabled_result(output); djmeta_free_string_v1(output);
    require(enabled_result.find("\"field\":\"ARTIST\"")!=std::string::npos &&
            enabled_result.find("\"safety\":\"REVIEW\"")!=std::string::npos &&
            enabled_result.find("\"field\":\"CUSTOM\"")==std::string::npos &&
            enabled_result.find("\"field\":\"CUESHEET\"")==std::string::npos,
            "enabled QA-only rule must change only its exact ARTIST field and remain REVIEW");
    auto invalid_transfer=rules_json;
    const auto schema_at=invalid_transfer.find("\"schema_version\": 1");
    require(schema_at!=std::string::npos,"transfer must retain the shared schema marker");
    invalid_transfer.replace(schema_at,std::string("\"schema_version\": 1").size(),"\"schema_version\": 999");
    output=nullptr; error=nullptr;
    require(djmeta_analyze_json_v1(metadata,invalid_transfer.c_str(),&output,&error)==DJMETA_STATUS_ANALYSIS_ERROR &&
            !output && error,"unsupported transferred schema must fail closed at the native boundary");
    djmeta_free_string_v1(error);
    require(analysis.ruleset_revision=="active-revision-unchanged" && !draft.enabled &&
            decisions[0].manual_value==replacement && djmeta_abi_version()==1u,
            "transfer cannot change producer revision, decisions or ABI");
}

void test_new_rule_utf8_contract() {
    const char* metadata=R"([{"name":"LABEL","values":["A"]}])";
    const auto rules=[](const std::string& value) {
        return std::string(R"({"schema_version":1,"ruleset_id":"unicode","revision":"r1","rules":[{"id":"review.alias","enabled":true,"priority":1,"fields":["LABEL"],"match":{"kind":"exact","value":"A"},"transform":{"kind":"replace_with","replacement":")")+
            value+R"("},"safety":"REVIEW","source":{"kind":"manual","rationale":"alias"}}]})";
    };
    for(const std::string& value: {std::string("\xff",1),std::string("\x80",1),
            std::string("\xc0\xaf",2),std::string("\xed\xa0\x80",3),
            std::string("\xe2\x82",2),std::string("\xf4\x90\x80\x80",4)}) {
        char* output=nullptr; char* error=nullptr;
        const auto text=rules(value);
        require(djmeta_analyze_json_v1(metadata,text.c_str(),&output,&error)==DJMETA_STATUS_ANALYSIS_ERROR &&
                !output && error && std::string(error).find("UTF-8")!=std::string::npos,
                "malformed newly authored rule must fail before ABI analysis");
        djmeta_free_string_v1(error);
    }
    for(const auto& value:{std::string("Ti\xc3\xabsto"),std::string(R"(Ti\u00ebsto)")}) {
        char* output=nullptr; char* error=nullptr;
        const auto text=rules(value);
        require(djmeta_analyze_json_v1(metadata,text.c_str(),&output,&error)==DJMETA_STATUS_OK &&
            output && !error && std::string(output).find("Ti\xc3\xabsto")!=std::string::npos,
            "valid raw and escaped Unicode rule remains usable through ABI");
        djmeta_free_string_v1(output);
    }
}

void test_errors_do_not_cross_abi() {
    char* output = nullptr;
    char* error = nullptr;
    int status = djmeta_analyze_json_v1("not-json", "{}", &output, &error);
    require(status == DJMETA_STATUS_ANALYSIS_ERROR, "invalid JSON should return analysis error");
    require(output == nullptr, "invalid input returned analysis output");
    require(error != nullptr && std::string(error).find("ruleset JSON") != std::string::npos,
            "invalid input did not return diagnostic text");
    djmeta_free_string_v1(error);

    error = nullptr;
    status = djmeta_analyze_json_v1(nullptr, "{}", &output, &error);
    require(status == DJMETA_STATUS_INVALID_ARGUMENT, "null input should return invalid argument");
    require(error != nullptr, "null input should return diagnostic text");
    djmeta_free_string_v1(error);

    // Invalid required arguments cannot leave stale output pointers, even
    // when the optional diagnostic pointer is absent. Exercise the exported
    // native ABI, not a C++ replacement for its error path.
    char stale_abi_value[]="stale";
    output=stale_abi_value;
    require(djmeta_analyze_json_v1(nullptr,"{}",&output,nullptr)==DJMETA_STATUS_INVALID_ARGUMENT &&
        output==nullptr,"null metadata with omitted diagnostic must clear preview output");
    output=stale_abi_value; error=stale_abi_value;
    require(djmeta_analyze_json_v1("[]",nullptr,&output,&error)==DJMETA_STATUS_INVALID_ARGUMENT &&
        !output && error && std::string(error)=="null required argument",
        "null rules must replace stale outputs with an owned native diagnostic");
    djmeta_free_string_v1(error);
    error=stale_abi_value;
    require(djmeta_analyze_json_v1("[]","{}",nullptr,&error)==DJMETA_STATUS_INVALID_ARGUMENT &&
        error && std::string(error)=="null required argument",
        "null preview-output parameter retains diagnostic ownership contract");
    djmeta_free_string_v1(error);
    require(djmeta_analyze_json_v1(nullptr,nullptr,nullptr,nullptr)==DJMETA_STATUS_INVALID_ARGUMENT,
        "all-null call with no diagnostic is a nonthrowing invalid argument");
    output=stale_abi_value;
    require(djmeta_analyze_json_v1("not-json","{}",&output,nullptr)==DJMETA_STATUS_ANALYSIS_ERROR &&
        !output,"parse failure without diagnostic cannot leave stale analysis output");
    // Recover through the same actual DLL after all error variants.
    output=nullptr; error=nullptr;
    require(djmeta_analyze_json_v1("[]",
        R"({"schema_version":1,"ruleset_id":"recovery","revision":"r","rules":[]})",
        &output,&error)==DJMETA_STATUS_OK && output && !error,
        "native ABI must recover after invalid arguments and parse failure");
    djmeta_free_string_v1(output);
}

} // namespace

int main() {
    require(djmeta_abi_version() == 1u, "unexpected native ABI version");
    test_success();
    test_schema_v2_unicode_whitespace();
    test_structured_fields_preserved_through_shared_native_abi();
    test_native_abi_no_implicit_blank_tag_deletion();
    test_malformed_utf8_value_has_no_partial_safe_proposals();
    test_detached_correction_transfer_through_native_abi();
    test_new_rule_utf8_contract();
    test_errors_do_not_cross_abi();
    std::cout << "PASS: djmeta native analysis ABI\n";
    return 0;
}
