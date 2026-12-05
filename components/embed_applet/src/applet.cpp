#include "embed_applet/applet.hpp"

namespace embed::applet {

bool isValidName(std::string_view name)
{
    if (name.empty() || name.size() > kMaxNameLen) {
        return false;
    }
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace embed::applet
