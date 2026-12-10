#pragma once

#include <string>

namespace djmeta_foobar {

struct loaded_rules_text {
    std::string json;
    std::string source_label;
};

// Returns false only for an absent file/path; all other open/read errors
// throw. Exposed to isolated original-component regression, not a writer.
bool read_shared_rules_file(const std::wstring& path, std::string& out);
loaded_rules_text load_rules_text();

} // namespace djmeta_foobar
