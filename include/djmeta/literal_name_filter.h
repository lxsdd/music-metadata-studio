#pragma once

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace djmeta {
// Literal UTF-8 byte matching. Fold only ASCII letters; never normalize
// original metadata, interpret patterns or use process locale case rules.
inline bool literal_name_contains(std::string_view name,std::string_view query) {
    if(query.size()>512) throw std::invalid_argument("LITERAL_NAME_QUERY_TOO_LONG");
    const auto fold=[](unsigned char c) {
        return c>='A' && c<='Z' ? static_cast<unsigned char>(c-'A'+'a') : c;
    };
    const auto found=std::search(name.begin(),name.end(),query.begin(),query.end(),
        [&](unsigned char a,unsigned char b) {return fold(a)==fold(b);});
    return query.empty() || found!=name.end();
}
} // namespace djmeta
