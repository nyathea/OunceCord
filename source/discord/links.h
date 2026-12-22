// SPDX-License-Identifier: MIT
//
// Links to places in Discord: https://discord.com/channels/<server>/<channel>
// and .../<message>, as copied from its apps. Platform-free.
#pragma once

#include <string_view>

#include "discord/types.h"

namespace discord {

struct PlaceLink {
    Snowflake guild = 0;    // 0: a DM ("@me")
    Snowflake channel = 0;  // 0: the server itself
    Snowflake message = 0;  // 0: the channel itself
};

// False when url isn't one (invites, the website...).
bool parsePlaceLink(std::string_view url, PlaceLink &out);

}  // namespace discord
