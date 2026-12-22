// SPDX-License-Identifier: MIT
#include "discord/links.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace discord {

static bool parseId(std::string_view s, Snowflake &out)
{
    if (s.empty() || s.size() > 20)
        return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9')
            return false;
        uint64_t digit = (uint64_t)(c - '0');
        if (v > (UINT64_MAX - digit) / 10)
            return false;
        v = v * 10 + digit;
    }
    out = v;
    return v != 0;
}

bool parsePlaceLink(std::string_view url, PlaceLink &out)
{
    for (std::string_view scheme : {"https://", "http://"})
        if (url.substr(0, scheme.size()) == scheme) {
            url.remove_prefix(scheme.size());
            break;
        }
    url = url.substr(0, url.find_first_of("?#"));
    size_t slash = url.find('/');
    if (slash == std::string_view::npos)
        return false;
    std::string host;
    for (char c : url.substr(0, slash))
        host += c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    // The stable, PTB and Canary apps copy links to their own sites.
    for (const char *sub : {"www.", "ptb.", "canary."})
        if (host.rfind(sub, 0) == 0) {
            host.erase(0, std::string_view(sub).size());
            break;
        }
    if (host != "discord.com" && host != "discordapp.com")
        return false;

    std::vector<std::string_view> parts;
    for (size_t at = slash + 1; at <= url.size();) {
        size_t end = std::min(url.find('/', at), url.size());
        if (end > at)
            parts.push_back(url.substr(at, end - at));
        at = end + 1;
    }
    if (parts.size() < 2 || parts[0] != "channels")
        return false;
    PlaceLink p;
    const bool dm = parts[1] == "@me";
    if (!dm && !parseId(parts[1], p.guild))
        return false;
    // .../<channel>/threads/<thread>: the thread open beside its channel.
    if (parts.size() >= 5 && parts[3] == "threads")
        parts.erase(parts.begin() + 2, parts.begin() + 4);
    // Pages like "customize-community" go to the server.
    if (parts.size() >= 3 && parseId(parts[2], p.channel) && parts.size() >= 4)
        parseId(parts[3], p.message);
    if (dm && !p.channel)
        return false;
    out = p;
    return true;
}

}  // namespace discord
