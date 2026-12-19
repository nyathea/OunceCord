// SPDX-License-Identifier: MIT
//
// Turns what whisper heard into what goes in the text box: spoken commands
// ("new line", "question mark", "skull emoji", "scratch that"), filler
// words, and an optional casual style (no capitals at sentence starts, no
// final full stop, like most Discord messages). Platform-free.
#pragma once

#include <functional>
#include <string>

namespace speech {

struct TextStyle {
    bool casual = false;        // lowercase sentence starts, no final "."
    bool drop_fillers = true;   // um, uh, erm...
};

struct Dictated {
    std::string text;
    // "Scratch that" came before anything else: remove the previous
    // dictation too.
    bool scratch_previous = false;
};

// emoji(name) gives ":shortcode:" for an emoji or emote name ("skull",
// "thumbs_up"), or "" when there's none by that name.
Dictated applyTextRules(const std::string &heard, const TextStyle &style,
                        const std::function<std::string(const std::string &)> &emoji);

}  // namespace speech
