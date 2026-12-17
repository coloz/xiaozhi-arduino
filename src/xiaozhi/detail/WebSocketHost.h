#pragma once
#include <algorithm>
#include <string>

namespace xiaozhi {
namespace detail {
// Copy DNS names only. Leave IP literals, userinfo and unusual URL forms
// entirely to the transport. Never pass paths or tokens to the resolver.
inline std::string dnsHost(const std::string& url) {
    const size_t start = url.compare(0,6,"wss://")==0 ? 6 :
                         url.compare(0,5,"ws://")==0 ? 5 : 0;
    if (!start) return {};
    const auto end = url.find_first_of("/?#",start);
    const auto at = url.find('@',start);
    if (at < end) return {};
    const auto stop = std::min(url.find(':',start),end);
    const auto length = (stop == std::string::npos ? url.size() : stop) - start;
    if (!length || length > 253) return {};
    bool letter = false;
    for (size_t i=start; i<start+length; ++i) {
        const char c = url[i];
        if ((c>='a' && c<='z') || (c>='A' && c<='Z')) letter = true;
        else if ((c<'0' || c>'9') && c!='-' && c!='.') return {};
    }
    return letter ? url.substr(start,length) : std::string{};
}
}
}
