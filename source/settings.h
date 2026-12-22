// SPDX-License-Identifier: MIT
//
// What the user picked in the settings pane, kept in settings.json.
// Platform-free.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "util/datefmt.h"

enum class Theme { Dark, Light, Amoled };
// Which Joy-Con 2 may work as the mouse.
enum class MouseHand { Right, Left, Either };

struct Settings {
    Theme theme = Theme::Dark;
    // Sizes in percent. Not offered for now (meant for the Switch 1 port):
    // true brings back their rows in Settings > Appearance. While false,
    // saved sizes are ignored, so everything stays at 100%.
    static constexpr bool kScaleOptions = false;
    static constexpr int kUiScales[] = {90, 100, 110, 125, 150};         // everything
    static constexpr int kTextScales[] = {90, 100, 115, 130, 150};       // the text of messages
    static constexpr int kAvatarScales[] = {75, 100, 125, 150, 175};     // profile pictures in chat
    int ui_scale = 100, text_scale = 100, avatar_scale = 100;
    bool mouse = true;     // the Joy-Con 2 mouse mode
    MouseHand mouse_hand = MouseHand::Right;
    bool touch = true;     // the touch screen
    bool qr_login = false; // experimental: log in by scanning a QR code
    bool videos = false;   // experimental: play videos in chat, send album clips
    int video_cache_mb = 1024;  // SD space for videos played before; 0 keeps none
    int boost = 1;              // faster clocks for heavy work: 0 off, 1 light, 2 full (perf::Level)
    std::string speech_model = "base.en";  // dictation's model (speech/models.h ids)
    int dict_silence_ms = 1500;  // quiet this long after speech ends dictation
    bool dict_casual = false;    // lowercase sentence starts, no final full stop
    bool dict_fillers = true;    // leave out um, uh...
    bool dict_context = true;    // give the model the chat's names, emotes and recent messages
    bool dict_gpu = true;        // run the speech model on the GPU (Vulkan)
    int log_window = 2;          // develop builds, the log on screen: 0 off, 1 left, 2 right
    std::string dict_language = "auto";  // for multilingual models: a whisper code, "auto" detects
    bool sidebar_collapsed = false;  // the server/channel list hidden beside the chat
    bool clock24 = true;   // 24-hour times (else 12-hour with AM/PM)
    DateFormat date_format = DateFormat::YMD;
    // Kept between launches: the status picked in the user panel ("online",
    // "idle", "dnd", "invisible"; empty until one is picked, which keeps the
    // account's own) and the mute and deafen buttons.
    std::string status;
    bool self_mute = false;
    bool self_deaf = false;
    std::vector<int64_t> open_folders;  // server folders left open in the bar

    static const char *themeName(Theme t);  // "Dark", "Light", "AMOLED"
    static const char *dateFormatName(DateFormat f);  // "YYYY-MM-DD"...
    static const char *mouseHandName(MouseHand h);    // "Right", "Left", "Either"

    std::string toJson() const;
    // Unknown or missing fields keep their defaults.
    static Settings fromJson(const std::string &text);

    static Settings load();
    bool save() const;
};
