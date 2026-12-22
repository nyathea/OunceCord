// SPDX-License-Identifier: MIT
#include "settings.h"

#include <algorithm>
#include <cstdlib>

#include "config.h"
#include "util/json.h"

const char *Settings::themeName(Theme t)
{
    switch (t) {
    case Theme::Light: return "Light";
    case Theme::Amoled: return "AMOLED";
    default: return "Dark";
    }
}

const char *Settings::mouseHandName(MouseHand h)
{
    switch (h) {
    case MouseHand::Left: return "Left";
    case MouseHand::Either: return "Either";
    default: return "Right";
    }
}

const char *Settings::dateFormatName(DateFormat f)
{
    switch (f) {
    case DateFormat::MDY: return "MM-DD-YYYY";
    case DateFormat::DMY: return "DD-MM-YYYY";
    default: return "YYYY-MM-DD";
    }
}

std::string Settings::toJson() const
{
    json::Value v = json::Value::object();
    v.set("theme", json::Value::string(theme == Theme::Light ? "light" : theme == Theme::Amoled ? "amoled" : "dark"));
    v.set("ui_scale", json::Value::number((int64_t)ui_scale));
    v.set("text_scale", json::Value::number((int64_t)text_scale));
    v.set("avatar_scale", json::Value::number((int64_t)avatar_scale));
    v.set("mouse", json::Value::boolean(mouse));
    v.set("mouse_hand", json::Value::string(mouse_hand == MouseHand::Left     ? "left"
                                            : mouse_hand == MouseHand::Either ? "either"
                                                                              : "right"));
    v.set("touch", json::Value::boolean(touch));
    v.set("qr_login", json::Value::boolean(qr_login));
    v.set("videos", json::Value::boolean(videos));
    v.set("video_cache_mb", json::Value::number((int64_t)video_cache_mb));
    v.set("boost", json::Value::number((int64_t)boost));
    v.set("speech_model", json::Value::string(speech_model));
    v.set("dict_silence_ms", json::Value::number((int64_t)dict_silence_ms));
    v.set("dict_casual", json::Value::boolean(dict_casual));
    v.set("dict_fillers", json::Value::boolean(dict_fillers));
    v.set("dict_context", json::Value::boolean(dict_context));
    v.set("dict_gpu", json::Value::boolean(dict_gpu));
    v.set("log_window", json::Value::number((int64_t)log_window));
    {
        // As strings: folder ids can be past what a JSON number keeps exactly.
        json::Value folders = json::Value::array();
        for (int64_t id : open_folders)
            folders.push(json::Value::string(std::to_string(id)));
        v.set("open_folders", std::move(folders));
    }
    v.set("dict_language", json::Value::string(dict_language));
    v.set("sidebar_collapsed", json::Value::boolean(sidebar_collapsed));
    v.set("clock24", json::Value::boolean(clock24));
    v.set("date_format", json::Value::string(date_format == DateFormat::MDY   ? "mdy"
                                             : date_format == DateFormat::DMY ? "dmy"
                                                                              : "ymd"));
    v.set("status", json::Value::string(status));
    v.set("self_mute", json::Value::boolean(self_mute));
    v.set("self_deaf", json::Value::boolean(self_deaf));
    return v.dump();
}

Settings Settings::fromJson(const std::string &text)
{
    Settings s;
    json::Value v;
    if (!json::parse(text, v) || !v.isObject())
        return s;
    std::string theme = v["theme"].str();
    if (theme == "light")
        s.theme = Theme::Light;
    else if (theme == "amoled")
        s.theme = Theme::Amoled;
    auto scale = [&](const char *key, const auto &choices, int &out) {
        // Only the sizes offered: anything else keeps 100%.
        for (int c : choices)
            if (kScaleOptions && v[key].isNumber() && v[key].asInt() == c)
                out = c;
    };
    scale("ui_scale", kUiScales, s.ui_scale);
    scale("text_scale", kTextScales, s.text_scale);
    scale("avatar_scale", kAvatarScales, s.avatar_scale);
    if (v["mouse"].isBool())
        s.mouse = v["mouse"].asBool();
    std::string hand = v["mouse_hand"].str();
    if (hand == "left")
        s.mouse_hand = MouseHand::Left;
    else if (hand == "either")
        s.mouse_hand = MouseHand::Either;
    if (v["touch"].isBool())
        s.touch = v["touch"].asBool();
    if (v["qr_login"].isBool())
        s.qr_login = v["qr_login"].asBool();
    if (v["videos"].isBool())
        s.videos = v["videos"].asBool();
    if (v["video_cache_mb"].isNumber())
        s.video_cache_mb = (int)std::clamp<int64_t>(v["video_cache_mb"].asInt(), 0, 8192);
    if (v["boost"].isNumber())
        s.boost = (int)std::clamp<int64_t>(v["boost"].asInt(), 0, 2);
    if (!v["speech_model"].str().empty())
        s.speech_model = v["speech_model"].str();
    if (v["dict_silence_ms"].isNumber())
        s.dict_silence_ms = (int)std::clamp<int64_t>(v["dict_silence_ms"].asInt(), 500, 5000);
    if (v["dict_casual"].isBool())
        s.dict_casual = v["dict_casual"].asBool();
    if (v["dict_fillers"].isBool())
        s.dict_fillers = v["dict_fillers"].asBool();
    if (v["dict_context"].isBool())
        s.dict_context = v["dict_context"].asBool();
    if (v["dict_gpu"].isBool())
        s.dict_gpu = v["dict_gpu"].asBool();
    if (v["log_window"].isNumber())
        s.log_window = (int)std::clamp<int64_t>(v["log_window"].asInt(), 0, 2);
    for (const auto &f : v["open_folders"].items())
        if (!f.str().empty() && s.open_folders.size() < 200)
            s.open_folders.push_back(strtoll(f.str().c_str(), nullptr, 10));
    if (!v["dict_language"].str().empty())
        s.dict_language = v["dict_language"].str();
    if (v["sidebar_collapsed"].isBool())
        s.sidebar_collapsed = v["sidebar_collapsed"].asBool();
    if (v["clock24"].isBool())
        s.clock24 = v["clock24"].asBool();
    std::string df = v["date_format"].str();
    if (df == "mdy")
        s.date_format = DateFormat::MDY;
    else if (df == "dmy")
        s.date_format = DateFormat::DMY;
    std::string st = v["status"].str();
    if (st == "online" || st == "idle" || st == "dnd" || st == "invisible")
        s.status = st;
    if (v["self_mute"].isBool())
        s.self_mute = v["self_mute"].asBool();
    if (v["self_deaf"].isBool())
        s.self_deaf = v["self_deaf"].asBool();
    return s;
}

Settings Settings::load()
{
    std::string text;
    if (!config::readText(config::kSettingsPath, text))
        return Settings();
    return fromJson(text);
}

bool Settings::save() const
{
    config::ensureDir();
    return config::writeText(config::kSettingsPath, toJson());
}
