// SPDX-License-Identifier: MIT
#include "ui/app.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "config.h"
#include "settings.h"
#include "discord/cdn.h"
#include "discord/emoji.h"
#include "discord/emotes.h"
#include "discord/markdown.h"
#include "discord/reactions.h"
#include "discord/syntax.h"
#include "discord/rest.h"
#include "util/assets.h"
#include "util/keymap.h"
#include "util/sysinfo.h"
#include "util/util.h"

namespace {

namespace col {
// The current theme's colours (see applyTheme).
Color bg_guilds, bg_channels, bg_messages, bg_panel, bg_input, selected, hover, accent, accent_hover, text, bright,
    muted, faint, danger, online, warn, link;
Color on_accent = Color::hex(0xffffff);  // text on accent/danger fills
Color overlay;                           // a faint wash over rows: lighter on dark themes, darker on light
Color mention_fg, mention_bg;
Color scrim;                             // behind full-screen panels
Color bg_card;                           // floating panels (settings, emoji picker...)
Color syntax[discord::syntax::kKindCount];  // code block colours, by syntax::Kind

void applyTheme(Theme t)
{
    // Dark first; the others change what differs.
    bg_guilds = Color::hex(0x1b1c20);
    bg_channels = Color::hex(0x26282d);
    bg_messages = Color::hex(0x303238);
    bg_panel = Color::hex(0x202226);
    bg_card = Color::hex(0x26282d);
    bg_input = Color::hex(0x3a3d44);
    selected = Color::hex(0x41444b);
    hover = Color::hex(0x373a40);
    accent = Color::hex(0x5b6af0);
    accent_hover = Color::hex(0x4752c4);
    text = Color::hex(0xdcdee3);
    bright = Color::hex(0xf4f5f7);
    muted = Color::hex(0x959ba5);
    faint = Color::hex(0x6d727c);
    danger = Color::hex(0xf0484b);
    online = Color::hex(0x2fb164);
    warn = Color::hex(0xf0b232);
    link = Color::hex(0x00a8fc);
    overlay = Color(255, 255, 255, 14);
    mention_fg = Color::hex(0xc9cdfb);
    mention_bg = Color(88, 101, 242, 77);
    scrim = Color(17, 18, 20, 245);
    // Code colours (One Dark / One Light, as Discord's highlighting uses).
    {
        using namespace discord::syntax;
        const uint32_t dark[kKindCount] = {0, 0xc678dd, 0xe5c07b, 0xd19a66, 0x98c379, 0xd19a66, 0x7f848e,
                                           0x61afef, 0x56b6c2, 0xe06c75, 0xd19a66, 0xe06c75, 0x98c379, 0xe06c75};
        const uint32_t light[kKindCount] = {0, 0xa626a4, 0xc18401, 0x986801, 0x50a14f, 0x986801, 0xa0a1a7,
                                            0x4078f2, 0x0184bc, 0xe45649, 0x986801, 0xe45649, 0x50a14f, 0xe45649};
        for (int k = 0; k < kKindCount; k++)
            syntax[k] = Color::hex(t == Theme::Light ? light[k] : dark[k]);
    }
    if (t == Theme::Light) {
        bg_guilds = Color::hex(0xe3e5e8);
        bg_channels = Color::hex(0xf2f3f5);
        bg_messages = Color::hex(0xffffff);
        bg_panel = Color::hex(0xebedef);
        bg_card = Color::hex(0xf2f3f5);
        bg_input = Color::hex(0xebedef);
        selected = Color::hex(0xd4d7dc);
        hover = Color::hex(0xe3e5e8);
        accent = Color::hex(0x5865f2);
        text = Color::hex(0x313338);
        bright = Color::hex(0x060607);
        muted = Color::hex(0x5c5e66);
        faint = Color::hex(0x80848e);
        danger = Color::hex(0xda373c);
        online = Color::hex(0x23a55a);
        warn = Color::hex(0xd59a00);
        link = Color::hex(0x006ce7);
        overlay = Color(0, 0, 0, 12);
        mention_fg = Color::hex(0x4752c4);
        mention_bg = Color(88, 101, 242, 38);
        scrim = Color(242, 243, 245, 248);
    } else if (t == Theme::Amoled) {
        bg_guilds = Color::hex(0x000000);
        bg_channels = Color::hex(0x000000);
        bg_messages = Color::hex(0x000000);
        bg_panel = Color::hex(0x0b0b0c);
        // Very dark gray: panels (settings, pickers) stand out a little from
        // the black behind them.
        bg_card = Color::hex(0x0b0b0c);
        bg_input = Color::hex(0x1a1b1e);
        selected = Color::hex(0x26272b);
        hover = Color::hex(0x17181a);
        scrim = Color(0, 0, 0, 250);
    }
}
}  // namespace col

static Color mixColor(Color a, Color b, float t)
{
    auto m = [t](uint8_t x, uint8_t y) { return (uint8_t)(x + (y - x) * t); };
    return Color(m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255);
}

constexpr float kGuildBarW = 76;
constexpr float kChannelW = 248;
constexpr float kRowH = 34;
constexpr float kHeaderH = 48;
constexpr float kHintsH = 30;
constexpr float kInputH = 66;  // text box plus the typing line under it
constexpr float kInputBoxH = 40;
constexpr float kReplyBarH = 28;  // "Replying to" strip above the text box
constexpr float kChipH = 26, kChipGap = 6, kChipEmoji = 18;
// Messages: avatar radius, its centre and the text column, from the pane's left edge.
constexpr float kMsgAvatarR = 22, kMsgAvatarX = 38, kMsgTextX = 74;
constexpr float kUserPanelH = 56;
constexpr float kVoicePanelH = 60;  // call status above the user panel
// How far the focus outline reaches outside what it surrounds (gap 2,
// thickness 3, antialiased edge), plus a little room: scrolling lists keep
// this much space at their edges so the outline isn't cut off.
constexpr float kFocusPad = 8;
// Settings > About: app version, build date, branch, commit, HOS, platform,
// environment. Release builds leave out the build date, branch and commit.
constexpr int kAboutAll = 7;
int aboutRows() { return SystemInfo::get().release ? kAboutAll - 3 : kAboutAll; }

constexpr float kTextSize = 17;
constexpr float kSmallSize = 14;
constexpr float kThreadBoxH = 46;
// Emote-only messages: emotes are drawn 48 px tall, like Discord's jumbo emoji.
constexpr float kJumboTextSize = 48 / Renderer::kInlineSize;

// Mouse mode: optical travel (logical px) that engages it, idle time that
// ends it, and logical px scrolled per wheel step of the Joy-Con stick.
constexpr float kMouseEngageTravel = 24;
constexpr uint64_t kMouseIdleMs = 5000;
constexpr float kMouseWheelStep = 6;
// USB keyboard: a held key repeats after this, then this often.
constexpr uint64_t kKeyRepeatDelayMs = 420;
constexpr uint64_t kKeyRepeatMs = 33;
// Scrolling with the mouse Joy-Con's stick.
constexpr float kStickDeadZone = 0.15f;
constexpr float kStickScrollMin = 60;     // px/s just past the dead zone
constexpr float kStickScrollMax = 2400;   // px/s pushed all the way
#if defined(__SWITCH2__)
// The mouse Joy-Con's shoulders and stick, which aren't pad input in mouse mode.
constexpr u64 kLeftMouseButtons = HidNpadButton_L | HidNpadButton_ZL | HidNpadButton_StickL | HidNpadButton_StickLLeft |
                                  HidNpadButton_StickLRight | HidNpadButton_StickLUp | HidNpadButton_StickLDown;
constexpr u64 kRightMouseButtons = HidNpadButton_R | HidNpadButton_ZR | HidNpadButton_StickR |
                                   HidNpadButton_StickRLeft | HidNpadButton_StickRRight | HidNpadButton_StickRUp |
                                   HidNpadButton_StickRDown;
#endif

constexpr u64 kRepeatKeys = HidNpadButton_AnyUp | HidNpadButton_AnyDown;

// Messages from the same author within this many ms are grouped.
constexpr uint64_t kGroupWindowMs = 7 * 60 * 1000;

Color avatarColor(Snowflake id)
{
    static const uint32_t palette[] = {0x5b6af0, 0x3ba55c, 0xed4245, 0xfaa61a, 0xeb459e, 0x747f8d, 0x1abc9c, 0x9b59b6};
    return Color::hex(palette[(id >> 22) % (sizeof(palette) / sizeof(palette[0]))]);
}

std::string initials(const std::string &name)
{
    // First letter of up to three words, as the official client does for icons.
    std::string out;
    bool word_start = true;
    int letters = 0;
    size_t i = 0;
    while (i < name.size() && letters < 3) {
        size_t start = i;
        uint32_t cp = utf8Next(name, i);
        if (cp == ' ') {
            word_start = true;
            continue;
        }
        if (word_start) {
            out.append(name, start, i - start);
            word_start = false;
            letters++;
        }
    }
    return out.empty() ? "?" : out;
}

}  // namespace

bool App::init()
{
    m_settings = Settings::load();
    col::applyTheme(m_settings.theme);
    if (!m_r.init())
        return false;
    m_images.init();
    m_videoCache.setLimit((uint64_t)m_settings.video_cache_mb << 20);
    m_videoCache.init();
    m_booster.start((perf::Level)m_settings.boost);
    if (speech::gpuCrashedLastTime() && m_settings.dict_gpu) {
        // The app died while dictation first used the GPU: stay on the CPU.
        m_settings.dict_gpu = false;
        m_settings.save();
        toast("Dictation crashed on the GPU last time, so it uses the CPU now (Settings > Dictation).", false);
    }
    m_saver.start();
    discord::emoji::load(assets::get("emoji/table"));
    m_images.setLocalLoader([this](const std::string &path, std::string &data) {
        // "local:asset/..." (icons, Twemoji) are built in; other local images are album thumbnails.
        if (path.compare(0, 12, "local:asset/") == 0) {
            std::string_view a = assets::get(std::string_view(path).substr(12));
            data.assign(a.data(), a.size());
            return !a.empty();
        }
        return m_album.loadThumbnail(path, data);
    });
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&m_pad);
    hidInitializeTouchScreen();
    hidInitializeKeyboard();  // a USB keyboard types into the message box
#if defined(__SWITCH2__)
    // The pointer area matches the UI's logical space.
    Result prc = padPointerInitialize(&m_pointer, (s32)Renderer::width(), (s32)Renderer::height());
    m_pointerReady = R_SUCCEEDED(prc);
    if (!m_pointerReady)
        logf("app: padPointerInitialize failed 0x%x; mouse mode unavailable", prc);
#endif

    m_client.onError = [this](const std::string &msg) { toast(msg, false); };
    m_client.onTokenRefresh = [this](const std::string &token) {
        m_token = token;
        config::saveToken(token);
        logf("app: token refreshed and saved");
    };

    appletHook(&m_appletHook, onAppletHook, this);

    // Where the user was last time, reopened once the client is ready.
    {
        std::string text;
        json::Value v;
        if (config::readText(config::kLastPlacePath, text) && json::parse(text, v) && v.isObject()) {
            m_place.user = v["user"].asId();
            m_place.guild = v["guild"].asId();
            m_place.channel = v["channel"].asId();
            m_place.parent = v["parent"].asId();
            m_place.ret = v["return"].asId();
            m_place.name = v["name"].str();
        }
    }

    m_token = config::loadToken();
    if (!m_token.empty())
        startClient();
    return true;
}

void App::onAppletHook(AppletHookType type, void *param)
{
    if (type == AppletHookType_OnResume)
        static_cast<App *>(param)->m_woke = true;
}

void App::trackPlace()
{
    Snowflake ch = m_openChannel ? m_openChannel : m_openForum;
    Snowflake ret = m_openChannel ? m_threadReturn : 0;
    if (!ch || m_restorePending || !m_client.ready())
        return;
    if (ch == m_place.channel && ret == m_place.ret && m_client.me().id == m_place.user)
        return;
    Channel *c = m_client.findChannel(ch);
    if (!c)
        return;
    LastPlace p;
    p.user = m_client.me().id;
    p.guild = c->guild_id;
    p.channel = ch;
    p.parent = c->isThread() ? c->parent_id : 0;
    p.ret = ret;
    p.name = c->isThread() ? c->name : "";
    m_place = p;
    json::Value v = json::Value::object();
    v.set("user", json::Value::string(std::to_string(p.user)));
    v.set("guild", json::Value::string(std::to_string(p.guild)));
    v.set("channel", json::Value::string(std::to_string(p.channel)));
    v.set("parent", json::Value::string(std::to_string(p.parent)));
    v.set("return", json::Value::string(std::to_string(p.ret)));
    v.set("name", json::Value::string(p.name));
    config::ensureDir();
    if (!config::writeText(config::kLastPlacePath, v.dump()))
        logf("app: couldn't save the last channel");
}

void App::restorePlace()
{
    uint64_t now = nowMs();
    if (!m_restoreSince)
        m_restoreSince = now;
    const LastPlace p = m_place;
    if (!p.channel || p.user != m_client.me().id || m_openChannel || m_openForum) {
        m_restorePending = false;
        return;
    }
    Channel *c = m_client.findChannel(p.channel);
    if (!c && p.parent && m_client.findChannel(p.parent)) {
        // A thread or forum post that READY didn't list: add it back.
        m_client.ensureThread(p.channel, p.parent, p.guild, p.name);
        c = m_client.findChannel(p.channel);
    }
    if (!c) {
        if (now - m_restoreSince < 5000)
            return;  // the server may still be arriving
        c = m_client.findChannel(p.ret ? p.ret : p.parent);
    }
    m_restorePending = false;
    if (!c)
        return;

    int guild_index = 0;
    if (c->guild_id) {
        guild_index = -1;
        auto &guilds = m_client.guilds();
        for (size_t i = 0; i < guilds.size(); i++)
            if (guilds[i].id == c->guild_id)
                guild_index = (int)i + 1;
        if (guild_index < 0)
            return;
    }
    m_guildIndex = guild_index;
    rebuildRows();
    // Highlight its row: the channel itself, else the channel or forum it's in.
    for (Snowflake want : {c->id, c->isThread() ? c->parent_id : 0, p.ret}) {
        bool found = false;
        for (size_t i = 0; want && i < m_rows.size(); i++)
            if (m_rows[i].id == want && m_rows[i].selectable()) {
                m_channelIndex = (int)i;
                found = true;
                break;
            }
        if (found)
            break;
    }
    Snowflake id = c->id;
    openChannel(id);
    if (!m_openChannel && !m_openForum)
        return;
    if (m_openChannel == id && p.ret && c->id == p.channel && !m_openForum && m_client.findChannel(p.ret))
        m_threadReturn = p.ret;
    if (m_openForum)
        m_client.loadForum(m_openForum);  // for B back to the posts
    m_pane = Pane::Messages;
    m_channelsEntered = true;
    logf("app: reopened the last channel");
}

void App::refreshAfterReconnect()
{
    // READY starts the client's state over (messages, subscriptions, threads
    // it didn't list), and a resume may have skipped events: refetch what's shown.
    if (m_openChannel) {
        if (!m_client.findChannel(m_openChannel) && m_place.channel == m_openChannel && m_place.parent)
            m_client.ensureThread(m_place.channel, m_place.parent, m_place.guild, m_place.name);
        m_client.focusChannel(m_openChannel);
        m_client.reloadMessages(m_openChannel, true);
        m_layoutVersion = ~0u;
        logf("app: reconnected, refreshing the open channel");
    } else if (inForum()) {
        m_client.focusChannel(m_openForum);
        m_client.reloadForum(m_openForum);
        logf("app: reconnected, refreshing the open forum");
    }
}

void App::exit()
{
    m_booster.stop();  // the system's clocks back
    appletUnhook(&m_appletHook);
    closeVideo();
    m_client.stop();
#if defined(__SWITCH2__)
    if (m_pointerReady)
        padPointerExit(&m_pointer);
    m_pointerReady = false;
#endif
    m_saver.stop();
    m_images.exit();
    m_album.exit();
    m_r.exit();
}

void App::startClient()
{
    m_remote.stop();
    m_remoteStarted = false;
    m_loginError.clear();
    m_screen = Screen::Main;
    m_pane = Pane::Guilds;
    m_guildIndex = 0;
    m_channelIndex = 0;
    m_openChannel = 0;
    m_openForum = 0;
    m_threadReturn = 0;
    m_rowsVersion = ~0u;
    m_layoutVersion = ~0u;
    m_restorePending = true;
    m_restoreSince = 0;
    m_statusMenuOpen = false;
    m_client.start(m_token);
    // What the user had last time: the status and the mute/deafen buttons.
    m_client.setPresence(m_settings.status, false);
    m_client.setVoiceMuted(m_settings.self_mute);
    m_client.setVoiceDeafened(m_settings.self_deaf);
}

bool App::promptText(const char *header, const char *guide, std::string &out, Kbd kind,
                     int max_len)
{
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0)))
        return false;
    if (kind == Kbd::Password)
        swkbdConfigMakePresetPassword(&kbd);
    else
        swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, header);
    swkbdConfigSetGuideText(&kbd, guide);
    swkbdConfigSetInitialText(&kbd, out.c_str());
    switch (kind) {
    case Kbd::Message:
        // The keyboard with word predictions above the keys: the normal type
        // (the console's own input languages, not QWERTY only) with the
        // dictionary on. Messages are longer than 32 characters, so it is
        // always the multi-line box (the one-line layout only exists up to 32).
        swkbdConfigSetType(&kbd, SwkbdType_Normal);
        swkbdConfigSetDicFlag(&kbd, 1);
        swkbdConfigSetStringLenMax(&kbd, max_len ? max_len : 2000);
        swkbdConfigSetReturnButtonFlag(&kbd, 1);  // allow newlines
        swkbdConfigSetTextDrawType(&kbd, SwkbdTextDrawType_Box);
        break;
    case Kbd::Line:
        swkbdConfigSetType(&kbd, SwkbdType_QWERTY);
        swkbdConfigSetStringLenMax(&kbd, max_len ? max_len : 200);
        swkbdConfigSetDicFlag(&kbd, 0);
        break;
    case Kbd::Password:
        swkbdConfigSetStringLenMax(&kbd, max_len ? max_len : 128);
        break;
    case Kbd::Digits:
        swkbdConfigSetType(&kbd, SwkbdType_NumPad);
        swkbdConfigSetStringLenMax(&kbd, max_len ? max_len : 8);
        break;
    }
    std::vector<char> buf(8192, 0);
    Result rc = swkbdShow(&kbd, buf.data(), buf.size());
    swkbdClose(&kbd);
    m_frameTime = nowMs();  // time typing isn't a sleep (frame() checks the gap)
    if (R_FAILED(rc)) {
        memset(buf.data(), 0, buf.size());
        return false;
    }
    out = buf.data();
    memset(buf.data(), 0, buf.size());  // may hold a password
    return true;
}

// --- Login -------------------------------------------------------------------

namespace {
// QR-code login (discord/remoteauth). Off for now: Discord answers the
// ticket exchange with a captcha, which we can't show. Worth trying again
// once the client identity (identity.json) carries current build numbers.

constexpr float kLoginFormW = 480;  // left column; the QR panel takes the right
constexpr float kLoginCardWQr = 920, kLoginCardWPlain = kLoginFormW + 96, kLoginCardH = 480;
constexpr float kLoginRowH = 52, kLoginRowGap = 12;

Rect loginCard(bool qr)
{
    float w = qr ? kLoginCardWQr : kLoginCardWPlain;
    return {Renderer::width() / 2 - w / 2, Renderer::height() / 2 - kLoginCardH / 2, w, kLoginCardH};
}

// Keeps characters a code may contain; drops spaces and dashes.
std::string cleanCode(const std::string &in)
{
    std::string out;
    for (char c : in)
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            out.push_back((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    return out;
}

void wipe(std::string &s)
{
    s.assign(s.size(), '\0');
    s.clear();
}
}  // namespace

std::vector<App::LoginItem> App::loginItems() const
{
    std::vector<LoginItem> items;
    bool busy = m_auth.busy();
    if (m_loginStep == LoginStep::Credentials) {
        LoginItem name{LoginAction::EditLogin, {}, "EMAIL OR PHONE NUMBER", m_loginName, true};
        LoginItem pass{LoginAction::EditPassword, {}, "PASSWORD", std::string(m_loginPassword.size(), '*'), true};
        LoginItem go{LoginAction::Submit, {}, busy ? "Logging in..." : "Log in", {}, false, true};
        go.enabled = !busy && !m_loginName.empty() && !m_loginPassword.empty();
        items = {name, pass, go};
    } else {
        if (m_mfaTotp)
            items.push_back({LoginAction::Totp, {}, "Use a code from your authenticator app", {}, false, true});
        if (m_mfaSms)
            items.push_back({LoginAction::Sms, {}, m_smsSent ? "Enter the code we texted you" : "Text me a code", {},
                             false, true});
        if (m_mfaBackup)
            items.push_back({LoginAction::Backup, {}, "Use a backup code", {}, false, true});
        items.push_back({LoginAction::Back, {}, "Back", {}, false, false});
        for (auto &it : items)
            if (it.action != LoginAction::Back)
                it.enabled = !busy;
    }

    Rect card = loginCard(m_settings.qr_login);
    float y = card.y + 124;
    for (auto &it : items) {
        float h = it.field ? kLoginRowH + 20 : kLoginRowH - 6;
        it.rect = {card.x + 48, y + (it.field ? 20 : 0), kLoginFormW, h - (it.field ? 20 : 0)};
        y += h + kLoginRowGap;
    }
    return items;
}

void App::handleLoginInput(u64 down)
{
    auto items = loginItems();
    int n = (int)items.size();
    m_loginFocus = std::clamp(m_loginFocus, 0, n - 1);
    if (down & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) {
        int dir = (down & HidNpadButton_AnyUp) ? -1 : 1;
        m_loginFocus = std::clamp(m_loginFocus + dir, 0, n - 1);
    }
    if (m_settings.qr_login && (down & HidNpadButton_Y))
        m_remote.refresh();
    if (down & HidNpadButton_A)
        loginActivate(items[m_loginFocus].action);
    else if ((down & HidNpadButton_B) && m_loginStep == LoginStep::Mfa)
        loginActivate(LoginAction::Back);
}

void App::loginActivate(LoginAction action)
{
    if (m_auth.busy() && action != LoginAction::Back)
        return;
    switch (action) {
    case LoginAction::EditLogin:
        if (promptText("Email or phone number", "The email or phone number of your Discord account",
                       m_loginName, Kbd::Line, 320)) {
            while (!m_loginName.empty() && m_loginName.back() == ' ')
                m_loginName.pop_back();
            while (!m_loginName.empty() && m_loginName.front() == ' ')
                m_loginName.erase(0, 1);
            if (!m_loginName.empty())
                m_loginFocus = m_loginPassword.empty() ? 1 : 2;
        }
        break;
    case LoginAction::EditPassword: {
        std::string pw = m_loginPassword;
        if (promptText("Password", "Your Discord password", pw, Kbd::Password)) {
            wipe(m_loginPassword);
            m_loginPassword = std::move(pw);
            if (!m_loginPassword.empty())
                m_loginFocus = m_loginName.empty() ? 0 : 2;
        }
        wipe(pw);
        break;
    }
    case LoginAction::Submit:
        submitLogin();
        break;
    case LoginAction::Totp: {
        std::string code;
        if (promptText("Authenticator code", "The 6-digit code from your authenticator app", code, Kbd::Digits, 6)) {
            code = cleanCode(code);
            if (!code.empty()) {
                m_loginError.clear();
                m_loginInfo = "Checking the code...";
                m_auth.submitMfa("totp", code, [this](const discord::AuthResult &r) { onAuthResult(r); });
            }
        }
        break;
    }
    case LoginAction::Sms:
        if (!m_smsSent) {
            m_loginError.clear();
            m_loginInfo = "Sending a text message...";
            m_auth.sendSms([this](const discord::AuthResult &r) { onAuthResult(r); });
        } else {
            std::string code;
            if (promptText("Text message code", "The 6-digit code we texted you", code, Kbd::Digits, 6)) {
                code = cleanCode(code);
                if (!code.empty()) {
                    m_loginError.clear();
                    m_loginInfo = "Checking the code...";
                    m_auth.submitMfa("sms", code, [this](const discord::AuthResult &r) { onAuthResult(r); });
                }
            }
        }
        break;
    case LoginAction::Backup: {
        std::string code;
        if (promptText("Backup code", "One of your 8-character backup codes", code, Kbd::Line, 16)) {
            code = cleanCode(code);
            if (!code.empty()) {
                m_loginError.clear();
                m_loginInfo = "Checking the code...";
                m_auth.submitMfa("backup", code, [this](const discord::AuthResult &r) { onAuthResult(r); });
            }
        }
        break;
    }
    case LoginAction::Back:
        m_auth.reset();
        m_loginStep = LoginStep::Credentials;
        m_loginFocus = 1;
        m_loginError.clear();
        m_loginInfo.clear();
        m_smsSent = false;
        break;
    }
}

void App::submitLogin()
{
    if (m_auth.busy() || m_loginName.empty() || m_loginPassword.empty())
        return;
    m_loginError.clear();
    m_loginInfo.clear();
    m_auth.login(m_loginName, m_loginPassword, [this](const discord::AuthResult &r) { onAuthResult(r); });
}

void App::onAuthResult(const discord::AuthResult &r)
{
    using Kind = discord::AuthResult::Kind;
    m_loginInfo.clear();
    switch (r.kind) {
    case Kind::Token:
        finishLogin(r.token);
        break;
    case Kind::Mfa:
        // The password is no longer needed.
        wipe(m_loginPassword);
        m_loginStep = LoginStep::Mfa;
        m_loginFocus = 0;
        m_loginError.clear();
        m_mfaTotp = r.mfa_totp;
        m_mfaSms = r.mfa_sms;
        m_mfaBackup = r.mfa_backup;
        m_mfaWebauthn = r.mfa_webauthn;
        m_smsSent = false;
        if (!m_mfaTotp && !m_mfaSms && !m_mfaBackup)
            m_loginError = "This account only allows security keys, which OunceCord can't use.";
        break;
    case Kind::SmsSent:
        m_smsSent = true;
        m_loginInfo = r.phone.empty() ? "Code sent." : "Code sent to " + r.phone + ".";
        break;
    case Kind::Captcha:
        m_loginError = "Discord asked for a captcha, which can't be shown here. "
                       "Try again later, or check your email for a login alert.";
        break;
    case Kind::Error:
        m_loginError = r.message;
        if (r.ticket_expired && m_loginStep == LoginStep::Mfa) {
            m_loginStep = LoginStep::Credentials;
            m_loginFocus = 1;
            m_smsSent = false;
        }
        break;
    }
}

void App::finishLogin(const std::string &token)
{
    wipe(m_loginPassword);
    m_loginStep = LoginStep::Credentials;
    m_loginFocus = 0;
    m_loginError.clear();
    m_loginInfo.clear();
    m_smsSent = false;
    m_token = token;
    if (!config::saveToken(token))
        logf("app: could not save the session token");
    logf("app: logged in");
    startClient();
}

void App::logOut(const std::string &message)
{
    m_viewerOpen = false;
    m_client.stop();
    config::clearToken();
    m_token.clear();
    m_screen = Screen::Login;
    m_loginStep = LoginStep::Credentials;
    m_loginFocus = m_loginName.empty() ? 0 : 1;
    m_loginError = message;
    m_loginInfo.clear();
}

bool App::composeMessage()
{
    if (!m_openChannel)
        return false;
    discord::Client &c = m_client;
    Channel *ch = c.findChannel(m_openChannel);
    if (!ch || !c.canSend(*ch))
        return false;  // during slowmode you can still write; sending waits
    std::string text = m_drafts[m_openChannel].text;
    const Draft &dr = m_drafts[m_openChannel];
    std::string header = "Message " + ch->label();
    std::string guide = dr.reply_to ? "Replying to " + dr.reply_name : "Type a message";
    if (!promptText(header.c_str(), guide.c_str(), text, Kbd::Message))
        return false;  // cancelled: keep the draft as it was
    m_drafts[m_openChannel].text = text;
    return true;
}

void App::replyWithKeyboard(size_t layout)
{
    Draft &d = m_drafts[m_openChannel];
    const Snowflake prev = d.reply_to;
    const std::string prev_name = d.reply_name;
    startReply(layout);
    if (!replying())
        return;
    if (!composeMessage()) {
        // Cancelled: as it was before (A) was pressed.
        Draft &d2 = m_drafts[m_openChannel];
        d2.reply_to = prev;
        d2.reply_name = prev_name;
        return;
    }
    // Written: the text box has the focus, so (Y) or (A) on Send sends it.
    clearMessageSelection();
    m_composeFocus = true;
    m_composeSel = ComposeItem::Text;
}

int App::menuLayout() const
{
    if (!m_menuMessage)
        return -1;
    for (size_t i = 0; i < m_layout.size(); i++)
        if (m_layout[i].id == m_menuMessage)
            return (int)i;
    return -1;
}

void App::openMessageMenu(size_t layout, Rect anchor)
{
    if (layout >= m_layout.size() || !m_layout[layout].id)
        return;
    m_menuMessage = m_layout[layout].id;
    m_menuAnchor = anchor;
    if (composeActions().empty()) {
        m_menuMessage = 0;
        return;
    }
    m_composeMenuOpen = true;
    m_composeMenuIndex = 0;
}

void App::openLink(const std::string &link)
{
    // Only web pages; a bare "example.com" gets https.
    std::string url = link;
    if (url.find("://") == std::string::npos)
        url = "https://" + url;
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        toast("Can't open this kind of link.", false);
        return;
    }
    logf("app: opening a link in the browser (%zu chars)", url.size());
    Result rc;
    // The full browser when running as a title, and always on Ounce
    // (Switch 2): kaiHEN has no applet mode, so the Wi-Fi browser isn't
    // needed there.
    const bool ounce = SystemInfo::get().platform == "Ounce";
    if (ounce || appletGetAppletType() == AppletType_Application) {
        WebCommonConfig config;
        WebCommonReply reply;
        rc = webPageCreate(&config, url.c_str());
        if (R_SUCCEEDED(rc)) {
            webConfigSetWhitelist(&config, "^http");  // links on the page work too
            webConfigSetBootLoadingIcon(&config, true);
            rc = webConfigShow(&config, &reply);
        }
    } else {
        // From the album (an applet) on Switch 1: only the Wi-Fi sign-in
        // browser runs.
        WebWifiConfig config;
        WebWifiReturnValue reply{};
        webWifiCreate(&config, nullptr, url.c_str(), Uuid{}, 0);
        rc = webWifiShow(&config, &reply);
    }
    m_frameTime = nowMs();  // time in the browser isn't a sleep (frame() checks the gap)
    if (R_FAILED(rc)) {
        logf("app: the browser failed (0x%x)", rc);
        toast("Couldn't open the browser.", false);
    }
}

App::Draft *App::currentDraft()
{
    auto it = m_openChannel ? m_drafts.find(m_openChannel) : m_drafts.end();
    return it == m_drafts.end() ? nullptr : &it->second;
}

bool App::draftHasContent(const Draft *d) const
{
    return d && (d->has_image || d->text.find_first_not_of(" \n") != std::string::npos);
}

Rect App::attachButtonRect() const
{
    Rect in = inputBoxRect();
    return {in.x + 4, in.y + in.h - 36, 32, 32};
}

Rect App::removeImageRect() const
{
    Rect in = inputBoxRect();
    return {in.x + 42 + 53 + 1, in.y + in.h - 31, 22, 22};
}

std::vector<App::ComposeAction> App::composeActions()
{
    std::vector<ComposeAction> a;
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    if (!ch)
        return a;
    if (m_menuMessage) {
        int li = menuLayout();
        if (li < 0)
            return a;
        const MessageLayout &L = m_layout[li];
        const bool can_send = m_client.canSend(*ch);
        if (L.can_reply && can_send)
            a.push_back(ComposeAction::Reply);
        if (L.can_reply)
            a.push_back(ComposeAction::React);
        if (L.author_id)
            a.push_back(ComposeAction::Profile);
        if (L.thread_id)
            a.push_back(ComposeAction::Thread);
        return a;
    }
    if (!m_client.canSend(*ch))
        return a;
    a.push_back(ComposeAction::Write);
    a.push_back(ComposeAction::Dictate);
    a.push_back(ComposeAction::Emoji);
    a.push_back(ComposeAction::Attach);
    Draft *d = currentDraft();
    if (d && !d->text.empty())
        a.push_back(ComposeAction::Clear);
    if (d && d->has_image)
        a.push_back(ComposeAction::Remove);
    if (d && d->reply_to)
        a.push_back(ComposeAction::CancelReply);
    return a;
}

Rect App::composeMenuRect(size_t count) const
{
    Rect in = inputBoxRect();
    if (replying())
        in.y -= kReplyBarH;
    float h = count * 44.0f + 12;
    if (m_menuMessage) {
        // On the right, grown out of the message's "..." button: its top
        // right corner on the button's (or, near the bottom, its bottom
        // right corner), kept between the header and the text box.
        const float w = 260, top = kHeaderH + 8, bottom = in.y - 8;
        const Rect &a = m_menuAnchor;
        float x = a.x + a.w - w;
        float y = a.y + h > bottom ? a.y + a.h - h : a.y;
        x = std::clamp(x, chatX() + 8, Renderer::width() - w - 8);
        y = std::clamp(y, top, std::max(top, bottom - h));
        return {x, y, w, h};
    }
    return {in.x, in.y - 8 - h, 340, h};
}

void App::openComposeMenu()
{
    m_menuMessage = 0;  // the text box's menu
    if (!m_openChannel || composeActions().empty())
        return;
    m_composeMenuOpen = true;
    m_composeMenuIndex = 0;
}

void App::drawChip(Rect r, const MessageLayout::Chip &c, bool focus)
{
    const Color tint(col::accent.r, col::accent.g, col::accent.b, 60);
    if (c.reaction.me) {
        m_r.fillRoundRect(r, 8, col::accent);
        m_r.fillRoundRect({r.x + 1.5f, r.y + 1.5f, r.w - 3, r.h - 3}, 7, col::bg_messages);
    }
    m_r.fillRoundRect({r.x + 1.5f, r.y + 1.5f, r.w - 3, r.h - 3}, 7,
                      c.reaction.me ? tint : hovering(r) ? col::hover : col::bg_input);
    Rect e{r.x + 8, r.y + (r.h - kChipEmoji) / 2, kChipEmoji, kChipEmoji};
    bool failed = false;
    GLuint tex = c.image.empty() ? 0 : m_images.get(c.image, &failed);
    if (tex) {
        m_r.drawImage(tex, e, Shape::Rect);
    } else if (failed || c.image.empty()) {
        // No picture: the emote's name, or a placeholder for an emoji.
        std::string name = c.reaction.emoji_id ? ":" + c.reaction.emoji_name + ":" : "?";
        m_r.drawText(e.x, r.y + 5, m_r.ellipsize(name, 12, kChipEmoji + 4), 12, col::muted);
    }
    m_r.drawText(e.x + kChipEmoji + 6, r.y + 5, c.count, 13, c.reaction.me ? col::bright : col::text);
}

bool App::replying() const
{
    auto it = m_openChannel ? m_drafts.find(m_openChannel) : m_drafts.end();
    return it != m_drafts.end() && it->second.reply_to;
}

Rect App::replyBarRect() const
{
    Rect in = inputBoxRect();
    return {in.x, in.y - 4 - kReplyBarH, in.w, kReplyBarH};
}

Rect App::cancelReplyRect() const
{
    Rect b = replyBarRect();
    return {b.x + b.w - 32, b.y + 2, 26, b.h - 4};
}

void App::startReply(size_t layout)
{
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    if (layout >= m_layout.size() || !m_layout[layout].can_reply || !ch || !m_client.canSend(*ch))
        return;
    Draft &d = m_drafts[m_openChannel];
    d.reply_to = m_layout[layout].id;
    d.reply_name = m_layout[layout].author;
}

void App::toggleReaction(size_t layout, size_t chip)
{
    if (layout >= m_layout.size() || chip >= m_layout[layout].chips.size() || !m_layout[layout].id)
        return;
    m_client.toggleReaction(m_openChannel, m_layout[layout].id, m_layout[layout].chips[chip].reaction);
}

// --- Emote picker ------------------------------------------------------------

namespace {
constexpr float kEmojiCell = 44, kEmojiGap = 6, kEmojiHeaderH = 30, kEmojiTopH = 52, kEmojiFootH = 46;
const char *kSmileUrl = "local:asset/twemoji/1f642";

bool containsNoCase(std::string_view hay, std::string_view needle)
{
    if (needle.empty())
        return true;
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
    });
    return it != hay.end();
}
}  // namespace

Rect App::emojiButtonRect() const
{
    Rect send = sendButtonRect();
    return {send.x - 36, send.y, 32, send.h};
}

// --- Dictation -----------------------------------------------------------------

speech::TextStyle App::dictationStyle() const
{
    speech::TextStyle st;
    st.casual = m_settings.dict_casual;
    st.drop_fillers = m_settings.dict_fillers;
    return st;
}

std::string App::dictationEmoji(Snowflake channel, const std::string &name)
{
    if (name.empty())
        return {};
    if (discord::emoji::byName(name))
        return ":" + name + ":";
    // The server's emotes, by name in any case ("kekw" for KEKW).
    Channel *ch = m_client.findChannel(channel);
    Guild *g = ch && ch->guild_id ? m_client.findGuild(ch->guild_id) : nullptr;
    if (g)
        for (const auto &e : g->emojis)
            if (e.name.size() == name.size() &&
                std::equal(e.name.begin(), e.name.end(), name.begin(), [](char a, char b) {
                    return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
                }))
                return ":" + e.name + ":";
    return {};
}

std::string App::dictationPrompt(Snowflake channel)
{
    if (!m_settings.dict_context)
        return {};
    Channel *ch = m_client.findChannel(channel);
    if (!ch)
        return {};
    Guild *g = ch->guild_id ? m_client.findGuild(ch->guild_id) : nullptr;
    const auto &msgs = m_client.messages(channel).messages;
    // Message text as it reads: <@id> and <:name:id> markup out.
    auto plain = [](const std::string &s) {
        std::string out;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '<') {
                size_t e = s.find('>', i);
                if (e != std::string::npos && e - i < 80) {
                    std::string inner = s.substr(i + 1, e - i - 1);
                    size_t c1 = inner.find(':'), c2 = inner.rfind(':');
                    if (c1 != std::string::npos && c2 > c1)
                        out += inner.substr(c1 + 1, c2 - c1 - 1);  // an emote's name
                    i = e;
                    continue;
                }
            }
            out += s[i] == '\n' ? ' ' : s[i];
        }
        return out;
    };
    // People: who has spoken lately (newest first), then mentions.
    std::vector<std::string> names;
    auto addName = [&](const std::string &n) {
        if (!n.empty() && names.size() < 25 && std::find(names.begin(), names.end(), n) == names.end())
            names.push_back(n);
    };
    for (auto it = msgs.rbegin(); it != msgs.rend() && names.size() < 25; ++it) {
        addName(g ? g->nameFor(it->author) : it->author.displayName());
        for (const auto &m : it->mention_names)
            addName(m.second);
    }
    std::string p = "Discord chat in #" + ch->name + (g ? " on " + g->name : std::string()) + ".";
    if (!names.empty()) {
        p += " People: ";
        for (size_t i = 0; i < names.size(); i++)
            p += (i ? ", " : "") + names[i];
        p += ".";
    }
    if (g && !g->emojis.empty()) {
        p += " Emotes:";
        for (size_t i = 0; i < g->emojis.size() && i < 25; i++)
            p += " " + g->emojis[i].name;
        p += ".";
    }
    // The latest messages last: whisper keeps the end of a long prompt, and
    // they set the style (slang, capitals, punctuation).
    std::vector<std::string> recent;
    size_t chars = 0;
    for (auto it = msgs.rbegin(); it != msgs.rend() && recent.size() < 10 && chars < 500; ++it) {
        std::string t = plain(it->content);
        if (t.empty() || t.compare(0, 4, "http") == 0)
            continue;
        if (t.size() > 140)
            t = t.substr(0, 140);
        chars += t.size();
        recent.push_back(t);
    }
    for (auto it = recent.rbegin(); it != recent.rend(); ++it)
        p += " " + *it;
    if (p.size() > 1000)
        p = p.substr(p.size() - 1000);
    return p;
}

void App::toggleDictation()
{
    if (m_dictAsk) {
        m_dictAsk = false;
        startDictation(true);
        return;
    }
    switch (m_dictation.state()) {
    case speech::Dictation::State::Listening: m_dictation.stop(); return;
    case speech::Dictation::State::Downloading: m_dictation.cancel(); return;
    case speech::Dictation::State::Transcribing: return;
    default: startDictation(); return;
    }
}

void App::startDictation(bool confirmed)
{
    if (!m_openChannel)
        return;
    Channel *ch = m_client.findChannel(m_openChannel);
    if (!ch || !m_client.canSend(*ch))
        return;
    const speech::ModelInfo *model = speech::findModel(m_settings.speech_model);
    if (!model)
        model = speech::findModel(speech::kDefaultModel);
    m_composeMenuOpen = false;
    m_emojiOpen = false;
    m_dictChannel = m_openChannel;
    if (!speech::modelPresent(*model) && !confirmed) {
        // Ask before a download that big.
        m_dictAsk = true;
        return;
    }
    if (m_speechTest.busy())
        m_speechTest.cancel();
    speech::DictationOptions opt;
    opt.model_id = model->id;
    opt.silence_ms = m_settings.dict_silence_ms;
    opt.gpu = m_settings.dict_gpu;
    opt.language = m_settings.dict_language;
    opt.prompt = dictationPrompt(m_openChannel);
    opt.external_audio = m_client.inVoice();
    if (opt.external_audio) {
        m_client.setVoiceDictating(true);
        m_dictVoice = true;
    }
    m_dictation.start(opt);
}

void App::updateDictation()
{
    if (m_dictation.active()) {
        if (m_dictation.externalAudio()) {
            if (!m_client.inVoice()) {
                m_dictation.stop();  // the call ended: use what was heard
            } else {
                std::vector<int16_t> pcm;
                m_client.takeDictationAudio(pcm);
                m_dictation.feed(pcm);
            }
        } else if (m_client.inVoice() && m_dictation.state() == speech::Dictation::State::Listening) {
            m_dictation.stop();  // joined a call: it needs the microphone
        }
    }
    // The call gets its microphone back as soon as listening ends.
    if (m_dictVoice && m_dictation.state() != speech::Dictation::State::Listening &&
        m_dictation.state() != speech::Dictation::State::Downloading) {
        m_client.setVoiceDictating(false);
        m_dictVoice = false;
    }
    std::string text, error;
    if (m_dictation.takeResult(text, error)) {
        speech::Dictated d = speech::applyTextRules(
            text, dictationStyle(), [&](const std::string &n) { return dictationEmoji(m_dictChannel, n); });
        if (d.scratch_previous && m_lastDict.channel == m_dictChannel) {
            // "Scratch that" first: the previous dictation goes, if it's
            // still there as it was put in.
            std::string &t = m_drafts[m_dictChannel].text;
            const LastDictation &l = m_lastDict;
            if (l.at <= t.size() && t.compare(l.at, l.text.size(), l.text) == 0) {
                t.erase(l.at, l.text.size());
                if (m_kbdTyping && m_kbdChannel == m_dictChannel && m_caret > l.at)
                    m_caret = m_caret >= l.at + l.text.size() ? m_caret - l.text.size() : l.at;
                logf("dictation: scratched the previous %zu characters", l.text.size());
            }
            m_lastDict = {};
        }
        if (!d.text.empty())
            insertDictated(m_dictChannel, d.text);
        else if (!error.empty())
            toast(error, false);
    }
}

void App::insertDictated(Snowflake channel, const std::string &said)
{
    Draft &d = m_drafts[channel];
    std::string &t = d.text;
    const bool kbd = m_kbdTyping && m_kbdChannel == channel;
    size_t at = kbd ? std::min(m_caret, t.size()) : t.size();
    std::string add = said;
    // Mid-sentence, whisper's capital first letter is wrong (but not for
    // "I", or a word in capitals).
    size_t back = at;
    while (back > 0 && t[back - 1] == ' ')
        back--;
    const bool mid = back > 0 && !strchr(".!?\n", t[back - 1]) && !m_settings.dict_casual;
    if (mid && add.size() > 1 && std::isupper((unsigned char)add[0]) && std::islower((unsigned char)add[1]) &&
        !(add[0] == 'I' && (add[1] == ' ' || add[1] == '\'')))
        add[0] = (char)std::tolower((unsigned char)add[0]);
    if (at > 0 && t[at - 1] != ' ' && t[at - 1] != '\n' && add[0] != '\n')
        add.insert(add.begin(), ' ');
    if (at < t.size() && t[at] != ' ' && t[at] != '\n' && add.back() != '\n')
        add += ' ';
    t.insert(at, add);
    m_lastDict = {channel, at, add};
    if (kbd)
        m_caret = at + add.size();
    logf("dictation: %zu characters into the draft", add.size());
}

bool App::handleDictationInput(u64 down)
{
    if (m_dictAsk) {
        if (down & HidNpadButton_A) {
            m_dictAsk = false;
            startDictation(true);
        } else if (down & (HidNpadButton_B | HidNpadButton_X)) {
            m_dictAsk = false;
        }
        return true;
    }
    using S = speech::Dictation::State;
    const u64 stop = HidNpadButton_A | HidNpadButton_B | HidNpadButton_StickR;
    switch (m_dictation.state()) {
    case S::Listening:
        if (down & stop)
            m_dictation.stop();
        return true;
    case S::Downloading:
    case S::Transcribing:
        if (down & HidNpadButton_B)
            m_dictation.cancel();
        return true;
    default: return false;
    }
}

void App::drawDictation(const Rect &area)
{
    using S = speech::Dictation::State;
    m_r.fillRoundRect(area, 6, col::bg_input);
    const S st = m_dictation.state();
    float x = area.x + 8, mid = area.y + area.h / 2;
    // A little level meter while listening, three dots while busy.
    if (st == S::Listening) {
        float lv = m_dictation.level();
        for (int i = 0; i < 5; i++) {
            float shape = 1.0f - std::abs(i - 2) * 0.25f;
            float h = 4 + 16 * std::clamp(lv * shape * 1.3f, 0.0f, 1.0f);
            m_r.fillRoundRect({x + i * 5, mid - h / 2, 3, h}, 1.5f, col::danger);
        }
        x += 32;
    } else if (!m_dictAsk) {
        for (int d = 0; d < 3; d++) {
            float phase = (float)((m_frameTime + d * 150) % 900) / 900.0f;
            float a = 0.4f + 0.6f * std::max(0.0f, std::sin(phase * 6.2832f));
            m_r.fillCircle(x + 3 + d * 8, mid, 2.6f, Color(col::text.r, col::text.g, col::text.b, (uint8_t)(a * 255)));
        }
        x += 32;
    }
    std::string text, hint;
    Color tc = col::muted;
    if (m_dictAsk) {
        const speech::ModelInfo *m = speech::findModel(m_settings.speech_model);
        if (!m)
            m = speech::findModel(speech::kDefaultModel);
        text = "Dictation needs its speech model (" + std::to_string((m->size + (1 << 19)) >> 20) + " MB). Download it?";
        hint = m_mouseMode ? "Tap the mic: download" : "(A) Download   (B) Cancel";
        tc = col::text;
    } else if (st == S::Downloading) {
        text = "Downloading the speech model: " + std::to_string(m_dictation.downloaded() >> 20) + " of " +
               std::to_string(m_dictation.downloadTotal() >> 20) + " MB";
        hint = m_mouseMode ? "Tap the mic: cancel" : "(B) Cancel";
    } else {
        std::string p = m_dictation.partial();
        if (!p.empty()) {
            p = speech::applyTextRules(p, dictationStyle(), [&](const std::string &n) {
                    return dictationEmoji(m_dictChannel, n);
                }).text;
            for (size_t i; (i = p.find('\n')) != std::string::npos;)
                p.replace(i, 1, " / ");
            text = p;
            tc = col::text;
        } else {
            text = st == S::Transcribing ? "Writing it down..." : m_dictation.heardSpeech() ? "Listening..." : "Speak now...";
        }
        hint = st == S::Transcribing ? (m_mouseMode ? "" : "(B) Cancel")
                                     : m_mouseMode ? "Tap the mic: done" : "(A/B) Done";
    }
    float hw = hint.empty() ? 0 : m_r.measureText(hint, 13) + 12;
    if (!hint.empty())
        m_r.drawText(area.x + area.w - hw, mid - 8, hint, 13, col::faint);
    // Long live text: keep its end in view.
    float room = area.x + area.w - hw - 8 - x;
    if (m_r.measureText(text, 16) > room) {
        while (text.size() > 1 && m_r.measureText("..." + text, 16) > room) {
            size_t sp = text.find(' ', 1);
            text.erase(0, sp == std::string::npos ? 1 : sp);
        }
        text = "..." + text;
    }
    m_r.drawText(x, mid - 10, text, 16, tc);
}

Rect App::micButtonRect() const
{
    Rect e = emojiButtonRect();
    return {e.x - 36, e.y, 32, e.h};
}

Rect App::emojiCardRect() const
{
    // A popup like Discord's: about eight emoji across. For the text box it
    // sits on the right above it, by the emoji button; for a reaction, by
    // the message's "..." button (under it, or over it near the bottom).
    const float top = 56, bottom = inputBoxRect().y - 8 - (replying() ? kReplyBarH : 0);
    const float right = Renderer::width() - 16;
    const float w = std::min(440.0f, right - (chatX() + 16)), h = std::min(470.0f, bottom - top);
    float x = right - w, y = bottom - h;
    if (m_reactTo) {
        const Rect &a = m_menuAnchor;
        x = a.x + a.w - w;
        y = a.y + a.h + 6 + h <= bottom ? a.y + a.h + 6 : a.y - 6 - h;
    }
    x = std::clamp(x, chatX() + 16, right - w);
    y = std::clamp(y, top, std::max(top, bottom - h));
    return {x, y, w, h};
}

Rect App::emojiGridRect() const
{
    Rect c = emojiCardRect();
    return {c.x + 12, c.y + kEmojiTopH, c.w - 24, c.h - kEmojiTopH - kEmojiFootH};
}

std::string App::convertShortcodes(const std::string &text, const Channel &ch)
{
    Guild *here = ch.guild_id ? m_client.findGuild(ch.guild_id) : nullptr;
    auto custom = [&](std::string_view name) -> std::string {
        auto find = [&](Guild &g) -> std::string {
            for (const GuildEmoji &e : g.emojis)
                if (e.name == name && m_client.canUseEmoji(g, e, &ch))
                    return std::string(e.animated ? "<a:" : "<:") + e.name + ":" + std::to_string(e.id) + ">";
            return {};
        };
        // This server's emotes first, then (with Nitro) the others'.
        if (here)
            if (std::string r = find(*here); !r.empty())
                return r;
        if (m_client.hasNitro())
            for (Guild &g : m_client.guilds())
                if (&g != here)
                    if (std::string r = find(g); !r.empty())
                        return r;
        return {};
    };
    return discord::emoji::replaceShortcodes(text, custom);
}

void App::buildEmojiSections()
{
    m_emojiSections.clear();
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    if (!ch)
        return;
    Guild *here = ch->guild_id ? m_client.findGuild(ch->guild_id) : nullptr;
    auto addGuild = [&](Guild &g) {
        EmojiSection sec{g.name, {}};
        for (const GuildEmoji &e : g.emojis) {
            if (!m_client.canUseEmoji(g, e, ch) || !containsNoCase(e.name, m_emojiQuery))
                continue;
            discord::Emote em;
            em.id = e.id;
            em.name = e.name;  // a still picture, even for animated ones
            sec.items.push_back({":" + e.name + ":", discord::emotePath(em, 64), ":" + e.name + ":", e.id, e.animated});
        }
        if (!sec.items.empty())
            m_emojiSections.push_back(std::move(sec));
    };
    if (here)
        addGuild(*here);
    if (m_client.hasNitro())
        for (Guild &g : m_client.guilds())
            if (&g != here)
                addGuild(g);
    const auto &cats = discord::emoji::categoryNames();
    std::vector<EmojiSection> standard(cats.size());
    for (size_t c = 0; c < cats.size(); c++)
        standard[c].title = cats[c];
    for (const auto &e : discord::emoji::all()) {
        if (e.category >= standard.size() || e.names.empty())
            continue;
        bool match = m_emojiQuery.empty() || containsNoCase(e.tags, m_emojiQuery);
        for (size_t n = 0; n < e.names.size() && !match; n++)
            match = containsNoCase(e.names[n], m_emojiQuery);
        if (!match)
            continue;
        discord::Emote em;
        em.unicode = e.chars;
        standard[e.category].items.push_back({e.chars, discord::emotePath(em, 64), ":" + e.names[0] + ":"});
    }
    for (auto &sec : standard)
        if (!sec.items.empty())
            m_emojiSections.push_back(std::move(sec));
    layoutEmojiGrid();
}

void App::layoutEmojiGrid()
{
    m_emojiCells.clear();
    m_emojiHeaders.clear();
    Rect g = emojiGridRect();
    const float stride = kEmojiCell + kEmojiGap;
    int cols = std::max(1, (int)((g.w + kEmojiGap) / stride));
    float y = 0;
    for (size_t s = 0; s < m_emojiSections.size(); s++) {
        m_emojiHeaders.push_back({y, m_emojiSections[s].title});
        y += kEmojiHeaderH;
        const auto &items = m_emojiSections[s].items;
        for (size_t i = 0; i < items.size(); i++) {
            int col = (int)(i % cols), row = (int)(i / cols);
            m_emojiCells.push_back({{col * stride, y + row * stride, kEmojiCell, kEmojiCell}, s, i});
        }
        y += ((items.size() + cols - 1) / cols) * stride + 6;
    }
    m_emojiContentH = y;
    m_emojiIndex = std::clamp(m_emojiIndex, 0, std::max(0, (int)m_emojiCells.size() - 1));
}

void App::openEmojiPicker(Snowflake react_to)
{
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    if (!ch || (!react_to && !m_client.canSend(*ch)))
        return;
    m_reactTo = react_to;
    m_composeMenuOpen = false;
    m_emojiOpen = true;
    m_emojiQuery.clear();
    m_emojiIndex = 0;
    m_emojiScroll = 0;
    m_emojiScroller.stop();
    buildEmojiSections();
}

void App::emojiInsert(int index)
{
    if (index < 0 || (size_t)index >= m_emojiCells.size() || !m_openChannel)
        return;
    const EmojiCell &c = m_emojiCells[index];
    if (m_reactTo) {
        // A reaction: added once (picking one that's already yours does
        // nothing), and the picker closes.
        const EmojiItem &it = m_emojiSections[c.section].items[c.item];
        Reaction r;
        r.emoji_id = it.emoji_id;
        r.emoji_name = it.emoji_id ? it.insert.substr(1, it.insert.size() - 2) : it.insert;
        r.animated = it.animated;
        bool mine = false;
        for (const MessageLayout &L : m_layout)
            if (L.id == m_reactTo)
                for (const auto &chip : L.chips)
                    if (chip.reaction.me && chip.reaction.emoji_id == r.emoji_id &&
                        (r.emoji_id || chip.reaction.emoji_name == r.emoji_name))
                        mine = true;
        if (!mine)
            m_client.toggleReaction(m_openChannel, m_reactTo, r);
        m_emojiOpen = false;
        m_reactTo = 0;
        return;
    }
    std::string &text = m_drafts[m_openChannel].text;
    // Custom emotes go in as :name: (turned into the emote when sent) with
    // a space so the next one doesn't run into it.
    const std::string &ins = m_emojiSections[c.section].items[c.item].insert;
    if (ins[0] == ':' && !text.empty() && text.back() != ' ' && text.back() != '\n')
        text += ' ';
    text += ins;
    if (ins[0] == ':')
        text += ' ';
}

void App::emojiMove(int dx, int dy)
{
    if (m_emojiCells.empty())
        return;
    int i = std::clamp(m_emojiIndex, 0, (int)m_emojiCells.size() - 1);
    if (dx)
        i = std::clamp(i + dx, 0, (int)m_emojiCells.size() - 1);
    if (dy) {
        // The nearest cell (by column) in the next/previous row.
        const Rect cur = m_emojiCells[i].rect;
        float row_y = dy > 0 ? 1e9f : -1e9f;
        for (const auto &c : m_emojiCells)
            if (dy > 0 ? (c.rect.y > cur.y + 1 && c.rect.y < row_y) : (c.rect.y < cur.y - 1 && c.rect.y > row_y))
                row_y = c.rect.y;
        if (std::fabs(row_y) < 1e8f) {
            int best = i;
            float best_d = 1e9f;
            for (size_t k = 0; k < m_emojiCells.size(); k++) {
                const Rect &r = m_emojiCells[k].rect;
                if (std::fabs(r.y - row_y) > 1)
                    continue;
                float d = std::fabs(r.x - cur.x);
                if (d < best_d)
                    best_d = d, best = (int)k;
            }
            i = best;
        }
    }
    m_emojiIndex = i;
    m_emojiScrollPending = true;
}

void App::handleEmojiInput(u64 down)
{
    u64 held = padGetButtons(&m_pad);
    if (down & HidNpadButton_B) {
        m_emojiOpen = false;
        return;
    }
    if ((down & HidNpadButton_Y) && !m_reactTo) {
        m_emojiOpen = false;
        sendDraft();
        return;
    }
    if (down & HidNpadButton_A)
        emojiInsert(m_emojiIndex);
    if (down & HidNpadButton_X) {
        std::string q = m_emojiQuery;
        if (promptText("Search emoji", "Name or word", q, Kbd::Line, 40)) {
            m_emojiQuery = q;
            m_emojiIndex = 0;
            m_emojiScroll = 0;
            m_emojiScroller.stop();
            buildEmojiSections();
        }
    }
    // L/R: previous/next section.
    if ((down & (HidNpadButton_L | HidNpadButton_R)) && !m_emojiCells.empty()) {
        size_t sec = m_emojiCells[std::clamp(m_emojiIndex, 0, (int)m_emojiCells.size() - 1)].section;
        int want = (int)sec + ((down & HidNpadButton_R) ? 1 : -1);
        if (want >= 0 && (size_t)want < m_emojiSections.size())
            for (size_t k = 0; k < m_emojiCells.size(); k++)
                if ((int)m_emojiCells[k].section == want) {
                    m_emojiIndex = (int)k;
                    m_emojiScrollPending = true;
                    break;
                }
    }
    if (down & (HidNpadButton_ZL | HidNpadButton_ZR))
        for (int n = 0; n < 6; n++)
            emojiMove(0, (down & HidNpadButton_ZR) ? 1 : -1);
    // Arrows, with key repeat.
    const u64 dirs = HidNpadButton_AnyUp | HidNpadButton_AnyDown | HidNpadButton_AnyLeft | HidNpadButton_AnyRight;
    u64 dir = held & dirs;
    bool step = false;
    if (dir) {
        if (dir != m_repeatKey) {
            m_repeatKey = dir;
            m_repeatAt = m_frameTime + 300;
            step = true;
        } else if (m_frameTime >= m_repeatAt) {
            m_repeatAt = m_frameTime + 70;
            step = true;
        }
    } else {
        m_repeatKey = 0;
    }
    if (step)
        emojiMove((dir & HidNpadButton_AnyRight) ? 1 : (dir & HidNpadButton_AnyLeft) ? -1 : 0,
                  (dir & HidNpadButton_AnyDown) ? 1 : (dir & HidNpadButton_AnyUp) ? -1 : 0);
}

void App::drawEmojiPicker()
{
    Rect c = emojiCardRect();
    m_r.fillRoundRect({c.x - 1, c.y - 1, c.w + 2, c.h + 2}, 11, col::bg_guilds);
    m_r.fillRoundRect(c, 10, col::bg_card);
    // Top: title and the search.
    {
        Renderer::Bold b(m_r);
        m_r.drawText(c.x + 16, c.y + 15, m_reactTo ? "React" : "Emoji", 18, col::bright);
    }
    Rect search{c.x + 90, c.y + 10, c.w - 104, 32};
    m_r.fillRoundRect(search, 6, col::bg_panel);
    std::string q = m_emojiQuery.empty() ? (m_mouseMode || m_touching ? "Search" : "(X) Search") : m_emojiQuery;
    m_r.drawText(search.x + 12, search.y + 7, m_r.ellipsize(q, 15, search.w - 24), 15,
                 m_emojiQuery.empty() ? col::faint : col::text);

    Rect g = emojiGridRect();
    if (m_emojiCells.empty()) {
        const char *msg = m_emojiQuery.empty() ? "No emoji available." : "Nothing matches that.";
        m_r.drawText(g.x + g.w / 2 - m_r.measureText(msg, 15) / 2, g.y + 40, msg, 15, col::muted);
    }
    // Keep the focused cell in view, then scroll physics.
    float max_scroll = std::max(0.0f, m_emojiContentH - g.h);
    if (m_emojiScrollPending && !m_emojiCells.empty()) {
        m_emojiScrollPending = false;
        const Rect &r = m_emojiCells[std::clamp(m_emojiIndex, 0, (int)m_emojiCells.size() - 1)].rect;
        float top = r.y - (r.y < kEmojiHeaderH + 1 ? kEmojiHeaderH : 0);
        // Show the section title above the first row too.
        for (const auto &h : m_emojiHeaders)
            if (std::fabs(h.first + kEmojiHeaderH - r.y) < 1)
                top = h.first;
        if (top < m_emojiScroll)
            m_emojiScroll = top;
        if (r.y + r.h + 8 > m_emojiScroll + g.h)
            m_emojiScroll = r.y + r.h + 8 - g.h;
        m_emojiScroll = std::clamp(m_emojiScroll, 0.0f, max_scroll);
        m_emojiScroller.stop();
    }
    m_emojiScroller.update(m_emojiScroll, 0, max_scroll, g.h, m_frameDt);

    m_r.pushClip(g);
    for (const auto &h : m_emojiHeaders) {
        float y = g.y + h.first - m_emojiScroll;
        if (y + kEmojiHeaderH < g.y || y > g.y + g.h)
            continue;
        std::string t = h.second;
        for (auto &ch : t)
            if (ch >= 'a' && ch <= 'z')
                ch = (char)(ch - 'a' + 'A');
        Renderer::Bold b(m_r);
        m_r.drawText(g.x + 2, y + 8, m_r.ellipsize(t, 12, g.w), 12, col::muted);
    }
    for (size_t k = 0; k < m_emojiCells.size(); k++) {
        const EmojiCell &cell = m_emojiCells[k];
        Rect r{g.x + cell.rect.x, g.y + cell.rect.y - m_emojiScroll, cell.rect.w, cell.rect.h};
        if (r.y + r.h < g.y || r.y > g.y + g.h)
            continue;
        bool focus = !m_mouseMode && (int)k == m_emojiIndex;
        if (hovering(r))
            m_r.fillRoundRect(r, 6, col::selected);
        if (focus)
            drawFocusRing({r.x + 4, r.y + 4, r.w - 8, r.h - 8}, 4);
        const EmojiItem &it = m_emojiSections[cell.section].items[cell.item];
        if (GLuint tex = m_images.get(it.image))
            m_r.drawImage(tex, {r.x + 6, r.y + 6, r.w - 12, r.h - 12}, Shape::Rect);
    }
    m_r.popClip();

    // Footer: the focused emoji and the controls.
    Rect f{c.x, c.y + c.h - kEmojiFootH, c.w, kEmojiFootH};
    m_r.fillRect({f.x + 12, f.y, f.w - 24, 1}, col::bg_input);
    if (!m_emojiCells.empty() && !m_mouseMode) {
        const EmojiCell &cell = m_emojiCells[std::clamp(m_emojiIndex, 0, (int)m_emojiCells.size() - 1)];
        const EmojiItem &it = m_emojiSections[cell.section].items[cell.item];
        if (GLuint tex = m_images.get(it.image))
            m_r.drawImage(tex, {f.x + 16, f.y + 9, 28, 28}, Shape::Rect);
        Renderer::Bold b(m_r);
        drawLabel(f.x + 52, f.y + 13, it.name, 15, col::text, f.w - 68);
    } else {
        // The controls are in the hints bar; with touch or the mouse, just this.
        const char *hint = m_reactTo ? "Tap to react, outside to close" : "Tap to add, outside to close";
        m_r.drawText(f.x + f.w / 2 - m_r.measureText(hint, 13) / 2, f.y + 15, hint, 13, col::faint);
    }
}

// --- Focus within messages and the text box row ------------------------------

std::vector<App::Part> App::messageParts(size_t li) const
{
    // In reading order: avatar, links, images, thread, reactions.
    std::vector<Part> parts;
    if (li >= m_layout.size())
        return parts;
    const MessageLayout &L = m_layout[li];
    if (L.show_header)
        parts.push_back({PartKind::Avatar});
    if (L.id && L.can_reply)
        parts.push_back({PartKind::More});  // the "..." button: the message's menu
    for (size_t i = 0; i < L.links.size(); i++)
        parts.push_back({PartKind::Link, i});
    for (size_t i = 0; i < L.images.size(); i++)
        parts.push_back({PartKind::Image, i});
    if (L.thread_id)
        parts.push_back({PartKind::Thread});
    if (L.id)
        for (size_t i = 0; i < L.chips.size(); i++)
            parts.push_back({PartKind::Reaction, i});
    return parts;
}

bool App::partFocused(size_t li, PartKind kind, size_t index) const
{
    return !m_mouseMode && m_pane == Pane::Messages && !m_composeFocus && (int)li == selectedIndex() &&
           m_selPart == Part{kind, index};
}

// Left/right within one row of spots (sorted by x): the index to go to, or -1.
int App::stepInRow(const std::vector<NavSpot> &spots, size_t at, int dir)
{
    int best = -1;
    for (size_t i = 0; i < spots.size(); i++) {
        if (i == at || spots[i].row != spots[at].row)
            continue;
        float d = (spots[i].x - spots[at].x) * dir;
        if (d > 0 && (best < 0 || d < (spots[best].x - spots[at].x) * dir))
            best = (int)i;
    }
    return best;
}

// The spot in a row nearest to column x, or -1 if the row is empty.
int App::nearestInRow(const std::vector<NavSpot> &spots, int row, float x)
{
    int best = -1;
    for (size_t i = 0; i < spots.size(); i++)
        if (spots[i].row == row && (best < 0 || std::abs(spots[i].x - x) < std::abs(spots[best].x - x)))
            best = (int)i;
    return best;
}

std::vector<App::NavSpot> App::messageSpots(size_t li) const
{
    std::vector<NavSpot> spots;
    if (li >= m_layout.size())
        return spots;
    const MessageLayout &L = m_layout[li];
    const float vx = chatX(), tx = vx + kMsgTextX;
    auto add = [&](Part p, float x, int row) {
        NavSpot n;
        n.part = p;
        n.x = x;
        n.row = row;
        spots.push_back(n);
    };
    // The top row: avatar, the message itself, then its "..." button on
    // the right.
    if (L.show_header)
        add({PartKind::Avatar}, vx + kMsgAvatarX, 0);
    add({}, tx + 100, 0);
    if (L.id && L.can_reply)
        add({PartKind::More}, Renderer::width() - 34, 0);
    // Then links (a row per line of text they're on), pictures (one per
    // row), the thread box and the reaction rows.
    int row = 1;
    {
        std::vector<float> line_ys;
        std::vector<std::pair<float, float>> at(L.links.size(), {-1.0f, 0.0f});  // y, x
        for (const auto &run : L.runs)
            if (run.link >= 0 && (size_t)run.link < at.size() && at[run.link].first < 0)
                at[run.link] = {run.y, tx + run.x + std::min(run.w, 200.0f) / 2};
        for (const auto &a : at)
            if (a.first >= 0 && std::find(line_ys.begin(), line_ys.end(), a.first) == line_ys.end())
                line_ys.push_back(a.first);
        std::sort(line_ys.begin(), line_ys.end());
        for (size_t i = 0; i < at.size(); i++)
            if (at[i].first >= 0)
                add({PartKind::Link, i}, at[i].second,
                    row + (int)(std::find(line_ys.begin(), line_ys.end(), at[i].first) - line_ys.begin()));
        row += (int)line_ys.size();
    }
    for (size_t i = 0; i < L.images.size(); i++)
        add({PartKind::Image, i}, tx + L.images[i].w / 2, row++);
    if (L.thread_id)
        add({PartKind::Thread}, tx + 150, row++);
    if (L.id && !L.chips.empty()) {
        int last = 0;
        for (size_t i = 0; i < L.chips.size(); i++) {
            add({PartKind::Reaction, i}, tx + L.chips[i].x + L.chips[i].w / 2, row + L.chips[i].row);
            last = std::max(last, L.chips[i].row);
        }
        row += last + 1;
    }
    return spots;
}

std::vector<App::NavSpot> App::composeSpots()
{
    // Row 0: "Replying to" (its x); row 1: the text box row.
    std::vector<NavSpot> spots;
    for (ComposeItem item : composeItems()) {
        NavSpot n;
        n.item = item;
        n.row = 1;
        Rect r{};
        switch (item) {
        case ComposeItem::CancelReply: r = cancelReplyRect(); n.row = 0; break;
        case ComposeItem::Attach: r = attachButtonRect(); break;
        case ComposeItem::RemoveImage: r = removeImageRect(); break;
        case ComposeItem::Mic: r = micButtonRect(); break;
        case ComposeItem::Emoji: r = emojiButtonRect(); break;
        case ComposeItem::Send: r = sendButtonRect(); break;
        case ComposeItem::Text: {
            // Where the typed text starts, a little in.
            Draft *d = currentDraft();
            Rect a = d && d->has_image ? removeImageRect() : attachButtonRect();
            r = {a.x + a.w + 10, 0, 200, 0};
            break;
        }
        }
        n.x = r.x + r.w / 2;
        spots.push_back(n);
    }
    return spots;
}

App::NavKey App::navKey() const
{
    NavKey k;
    k.compose = m_composeFocus;
    k.item = m_composeSel;
    int sel = selectedIndex();
    k.message = sel >= 0 ? m_layout[sel].id : 0;
    k.part = m_selPart;
    return k;
}

float App::focusX()
{
    if (m_composeFocus) {
        for (const auto &n : composeSpots())
            if (n.item == m_composeSel)
                return n.x;
    } else if (int sel = selectedIndex(); sel >= 0) {
        for (const auto &n : messageSpots((size_t)sel))
            if (n.part == m_selPart)
                return n.x;
    }
    // Nothing focused: the start of the text box.
    for (const auto &n : composeSpots())
        if (n.item == ComposeItem::Text)
            return n.x;
    return chatX() + kMsgTextX + 100;
}

int App::newestVisibleMessage() const
{
    if (m_layout.empty())
        return -1;
    int i = (int)m_layout.size() - 1;
    float bottom_from_end = m_msgScroll + 12;  // layout px below the view's bottom
    float end = m_layoutHeight;
    while (i > 0 && end - (m_layout[i].top + m_layout[i].height) < bottom_from_end - 1)
        i--;
    return i;
}

void App::selectMessageAt(int i, Part part)
{
    m_composeFocus = false;
    m_selActive = true;
    m_selId = m_layout[i].id;
    m_selHint = (size_t)i;
    m_selPart = part;
    m_selScrollPending = true;
}

void App::moveSpatial(int dir)
{
    if (!m_navValid || !(m_navAt == navKey()))
        m_navX = focusX();
    // Lands on the spot of `spots` in `row` nearest the column.
    auto land = [&](const std::vector<NavSpot> &spots, int row, NavSpot &out) {
        int i = nearestInRow(spots, row, m_navX);
        if (i >= 0)
            out = spots[i];
        return i >= 0;
    };
    auto lastRow = [](const std::vector<NavSpot> &spots) {
        int r = 0;
        for (const auto &n : spots)
            r = std::max(r, n.row);
        return r;
    };
    auto enterMessage = [&](int li, bool from_below) {
        auto spots = messageSpots((size_t)li);
        NavSpot n;
        if (land(spots, from_below ? lastRow(spots) : 0, n))
            selectMessageAt(li, n.part);
        else
            selectMessageAt(li, {});
    };
    auto enterCompose = [&](int row) {
        auto spots = composeSpots();
        NavSpot n;
        bool has_row0 = false;
        for (const auto &c : spots)
            has_row0 |= c.row == 0;
        if (row == 0 && !has_row0)
            row = 1;
        if (!land(spots, row, n))
            return false;
        if (m_selActive)
            clearMessageSelection();
        m_composeFocus = true;
        m_composeSel = n.item;
        return true;
    };

    if (m_composeFocus) {
        int row = 1;
        for (const auto &c : composeSpots())
            if (c.item == m_composeSel)
                row = c.row;
        bool has_row0 = false;
        for (const auto &c : composeSpots())
            has_row0 |= c.row == 0;
        if (dir > 0) {
            if (row == 0)
                enterCompose(1);
        } else if (row == 1 && has_row0) {
            enterCompose(0);  // up to "Replying to"
        } else if (int li = newestVisibleMessage(); li >= 0) {
            enterMessage(li, true);
        }
    } else if (int sel = selectedIndex(); sel < 0) {
        // Following the newest messages: up picks the newest on screen,
        // down goes to the text box.
        if (dir < 0) {
            if (int li = newestVisibleMessage(); li >= 0)
                enterMessage(li, true);
        } else {
            enterCompose(0);
        }
    } else {
        auto spots = messageSpots((size_t)sel);
        int row = 0;
        for (const auto &n : spots)
            if (n.part == m_selPart)
                row = n.row;
        NavSpot n;
        if (row + dir >= 0 && row + dir <= lastRow(spots) && land(spots, row + dir, n)) {
            m_selPart = n.part;
            m_selScrollPending = true;
        } else if (dir < 0) {
            if (sel > 0)
                enterMessage(sel - 1, true);
        } else if (sel + 1 < (int)m_layout.size()) {
            enterMessage(sel + 1, false);
        } else if (!enterCompose(0)) {
            clearMessageSelection();  // back to following the newest
        }
    }
    m_navAt = navKey();
    m_navValid = true;
}

bool App::stepPart(int dir)
{
    int sel = selectedIndex();
    if (sel < 0)
        return false;
    auto spots = messageSpots((size_t)sel);
    for (size_t i = 0; i < spots.size(); i++) {
        if (!(spots[i].part == m_selPart))
            continue;
        int to = stepInRow(spots, i, dir);
        if (to < 0)
            return false;
        m_selPart = spots[to].part;
        m_navX = spots[to].x;
        m_navAt = navKey();
        m_navValid = true;
        return true;
    }
    return false;
}

void App::activatePart()
{
    int sel = selectedIndex();
    if (sel < 0)
        return;
    const MessageLayout &L = m_layout[sel];
    switch (m_selPart.kind) {
    case PartKind::Avatar: openProfile((size_t)sel); break;
    case PartKind::More: {
        Rect anchor{Renderer::width() - 36 - 16, kHeaderH + 8, 36, 26};
        if (m_moreButtonLayout == sel)
            anchor = m_moreButton;
        openMessageMenu((size_t)sel, anchor);
        break;
    }
    case PartKind::Image:
        if (m_selPart.index < L.images.size()) {
            const ImageBlock &img = L.images[m_selPart.index];
            if (img.spoiler && !m_revealed.count(img.source))
                m_revealed.insert(img.source);
            else
                openViewer((size_t)sel, m_selPart.index);
        }
        break;
    case PartKind::Thread: openThread(L.thread_id, m_openChannel, L.thread_name); break;
    case PartKind::Link:
        if (m_selPart.index < L.links.size())
            openLink(L.links[m_selPart.index]);
        break;
    case PartKind::Reaction: toggleReaction((size_t)sel, m_selPart.index); break;
    case PartKind::None: break;
    }
}

std::vector<App::ComposeItem> App::composeItems()
{
    std::vector<ComposeItem> items;
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    if (!ch || !m_client.canSend(*ch))
        return items;
    Draft *d = currentDraft();
    items.push_back(ComposeItem::Attach);
    if (d && d->has_image)
        items.push_back(ComposeItem::RemoveImage);
    items.push_back(ComposeItem::Text);
    items.push_back(ComposeItem::Mic);
    items.push_back(ComposeItem::Emoji);
    items.push_back(ComposeItem::Send);
    if (d && d->reply_to)
        items.push_back(ComposeItem::CancelReply);
    return items;
}

bool App::composeFocused(ComposeItem item) const
{
    return !m_mouseMode && m_pane == Pane::Messages && m_composeFocus && !m_composeMenuOpen &&
           m_composeSel == item;
}

bool App::stepCompose(int dir)
{
    auto spots = composeSpots();
    for (size_t i = 0; i < spots.size(); i++) {
        if (spots[i].item != m_composeSel)
            continue;
        int to = stepInRow(spots, i, dir);
        if (to < 0)
            return false;
        m_composeSel = spots[to].item;
        m_navX = spots[to].x;
        m_navAt = navKey();
        m_navValid = true;
        return true;
    }
    m_composeSel = ComposeItem::Text;
    return true;
}

void App::composeActivate(ComposeItem item)
{
    Draft *d = currentDraft();
    switch (item) {
    case ComposeItem::Attach: openPicker(); break;
    case ComposeItem::RemoveImage:
        if (d)
            d->has_image = false;
        m_composeSel = ComposeItem::Attach;
        break;
    case ComposeItem::Text: composeMessage(); break;
    case ComposeItem::Mic: toggleDictation(); break;
    case ComposeItem::Emoji: openEmojiPicker(); break;
    case ComposeItem::Send: sendDraft(); break;
    case ComposeItem::CancelReply:
        if (d)
            d->reply_to = 0;
        m_composeSel = ComposeItem::Text;
        break;
    }
}

void App::drawFocusCircle(float cx, float cy, float radius)
{
    drawFocusShape({cx - radius, cy - radius, radius * 2, radius * 2}, Shape::Circle);
}

void App::drawFocusRing(Rect r, float radius)
{
    drawFocusShape(r, Shape::Rounded, radius);
}

void App::drawFocusShape(Rect r, Shape shape, float radius)
{
    // Like the console's own cursor: an outline a few pixels outside the
    // shape, following it exactly, in a cyan-to-blue gradient whose bright
    // side travels round, gently pulsing.
    if (SystemInfo::get().platform == "Ounce") {
        // Switch 2: its own cursor (as sphaira draws it, after Ultrahand):
        // blue, ice, periwinkle and pink a quarter turn apart, the wheel
        // turning clockwise once every 6 s, ice and pink pulsing between a
        // bright and a deep value four times a turn. The same on light and
        // dark themes.
        const double t = (double)(m_frameTime % 6000) / 6000.0;
        const float ice = (float)((std::cos(2 * M_PI * (4 * t)) + 1) * 0.5);
        const float pink = (float)((std::cos(2 * M_PI * (4 * t - 0.2)) + 1) * 0.5);
        auto mix = [](Color a, Color b, float f) {
            return Color((uint8_t)(a.r + (b.r - a.r) * f), (uint8_t)(a.g + (b.g - a.g) * f),
                         (uint8_t)(a.b + (b.b - a.b) * f));
        };
        const Color wheel[4] = {Color::hex(0x0066ff), mix(Color::hex(0xeeffff), Color::hex(0xaaeeff), ice),
                                Color::hex(0x8877ff), mix(Color::hex(0xffdddd), Color::hex(0xffbbbb), pink)};
        m_r.drawWheelOutline(r, shape, radius, 1, 3, wheel, (float)t, 0, Color(0, 0, 0, 0));  // no glow
        return;
    }
    const float gap = 2, thick = 3;
    float secs = (float)(m_frameTime % 600000) / 1000.0f;
    float phase = secs * 2.4f;                        // about one turn every 2.6 s
    float pulse = 0.82f + 0.18f * sinf(secs * 4.2f);  // brightness, about 0.7 Hz
    auto shade = [pulse](int r, int g, int b) {
        return Color((uint8_t)(r * pulse), (uint8_t)(g * pulse), (uint8_t)(b * pulse));
    };
    m_r.drawOutline(r, shape, radius, gap, thick, shade(40, 236, 255), shade(70, 110, 255), phase);
}

// --- Profile card ------------------------------------------------------------

void App::openProfile(size_t li)
{
    if (li >= m_layout.size())
        return;
    const MessageLayout &L = m_layout[li];
    Channel *ch = m_client.findChannel(m_openChannel);
    m_profile = {};
    m_profile.id = L.author_id;
    m_profile.guild = ch ? ch->guild_id : 0;
    m_profile.name = L.author;
    m_profile.username = L.username;
    m_profile.avatar = L.avatar;
    m_profile.color = L.author_color;
    m_profile.bot = L.bot;
    m_profile.webhook = L.webhook;
    m_profileOpen = true;
    m_profileScroll = 0;
    m_profileContentH = 0;
}

Rect App::profileCardRect() const
{
    return {Renderer::width() / 2 - 250, 40, 500, Renderer::height() - 80};
}

void App::drawProfile()
{
    const float W = Renderer::width(), H = Renderer::height();
    m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, 150));
    Rect c = profileCardRect();
    bool failed = false;
    const discord::UserProfile *p =
        m_profile.webhook ? nullptr : m_client.profile(m_profile.id, m_profile.guild, &failed);

    // Nitro profile colours tint the card.
    Color card = col::bg_channels, panel = col::bg_panel;
    if (p && !p->theme_colors.empty()) {
        Color theme = Color::hex(p->theme_colors[0]);
        card = mixColor(col::bg_channels, theme, 0.35f);
        panel = mixColor(col::bg_panel, theme, 0.2f);
    }
    m_r.fillRoundRect(c, 12, card);
    const float footer = 36;
    Rect view{c.x, c.y, c.w, c.h - footer};
    m_profileScroller.update(m_profileScroll, 0.0f, std::max(0.0f, m_profileContentH - view.h), view.h, m_frameDt);
    m_r.pushClip(view);
    const float top = c.y - m_profileScroll;
    float y = top;
    const float pad = 20, inner = c.w - 2 * pad;

    // Banner: the picture, else the accent colour.
    Rect banner{c.x + 8, y + 8, c.w - 16, (c.w - 16) / 2.5f};
    // Animated banners play (a_ hashes come as GIFs); the still one shows
    // while the GIF loads.
    GLuint btex = 0;
    if (p && !p->banner.empty()) {
        std::string anim = discord::cdn::animatedPath(p->banner);
        btex = m_images.get(anim);
        if (!btex && anim != p->banner)
            btex = m_images.get(p->banner);
    }
    if (!p || p->banner.empty() || !btex)
        banner.h = 110;
    if (btex) {
        m_r.drawImage(btex, banner, Shape::Rounded);
    } else {
        Color bc = p && p->has_banner_color ? Color::hex(p->banner_color)
                   : p && !p->theme_colors.empty() ? Color::hex(p->theme_colors[0])
                                                   : mixColor(m_profile.color, col::bg_guilds, 0.6f);
        m_r.fillRoundRect(banner, 10, bc);
    }
    y = banner.y + banner.h;

    // Avatar overlapping the banner's bottom edge, with a ring in the card colour.
    const float ar = 44, acx = c.x + pad + ar + 4, acy = y;
    m_r.fillShape({acx - ar - 6, acy - ar - 6, (ar + 6) * 2, (ar + 6) * 2}, Shape::Circle, card);
    std::string big = m_profile.avatar;
    if (size_t q = big.find("?size="); q != std::string::npos)
        big = big.substr(0, q) + "?size=128";
    std::string anim = discord::cdn::animatedPath(big);  // GIF avatars play here
    if (anim != big && m_images.get(anim))
        drawAvatar(acx, acy, ar, m_profile.name, m_profile.id, anim);
    else if (m_images.get(big))
        drawAvatar(acx, acy, ar, m_profile.name, m_profile.id, big);
    else
        drawAvatar(acx, acy, ar, m_profile.name, m_profile.id, m_profile.avatar);

    // Their status on the avatar's corner, as on Discord.
    const bool is_me = m_profile.id == m_client.me().id;
    const discord::Presence *presence =
        m_profile.webhook || is_me ? nullptr : m_client.presenceOf(m_profile.id, m_profile.guild, p);
    std::string status = is_me ? m_client.presence() : presence ? presence->status : std::string();
    if (!status.empty()) {
        float sx = acx + ar * 0.72f, sy = acy + ar * 0.72f, sr = 9;
        m_r.fillShape({sx - sr - 5, sy - sr - 5, (sr + 5) * 2, (sr + 5) * 2}, Shape::Circle, card);
        drawStatusDot(sx, sy, sr, status, card);
    }

    // Badges, right of the avatar.
    if (p && !p->badges.empty()) {
        float bx = c.x + c.w - pad, by = y + 10;
        Rect box{0, by - 4, 0, 30};
        float total = 0;
        for (const auto &b : p->badges)
            if (!b.icon.empty())
                total += 26;
        if (total > 0) {
            box.w = total + 6;
            box.x = bx - box.w;
            m_r.fillRoundRect(box, 8, panel);
            float x = box.x + 5;
            for (const auto &b : p->badges) {
                if (b.icon.empty())
                    continue;
                if (GLuint t = m_images.get(b.icon))
                    m_r.drawImage(t, {x, by, 22, 22}, Shape::Rect);
                x += 26;
            }
        }
    }
    y += ar + 14;

    // Name, tag, username and pronouns.
    float nw;
    {
        Renderer::Bold b(m_r);
        nw = drawLabel(c.x + pad, y, m_profile.name, 22, m_profile.color, inner - 80);
    }
    std::string tag = m_profile.webhook ? "WEBHOOK" : m_profile.bot ? "APP" : "";
    if (!tag.empty()) {
        Renderer::Bold b(m_r);
        bool check = m_profile.bot;
        float tw = m_r.measureText(tag, 11) + 10 + (check ? 14 : 0);
        Rect t{c.x + pad + nw + 8, y + 6, tw, 18};
        m_r.fillRoundRect(t, 4, col::accent);
        if (check)
            drawIcon("check", {t.x + 3, t.y + 2, 14, 14}, col::on_accent);
        m_r.drawText(t.x + 5 + (check ? 13 : 0), t.y + 2, tag, 11, col::on_accent);
    }
    y += 30;
    std::string sub = m_profile.webhook ? std::string() : m_profile.username;
    if (p && !p->pronouns.empty())
        sub += (sub.empty() ? "" : "  \xC2\xB7  ") + p->pronouns;
    if (!sub.empty()) {
        m_r.drawText(c.x + pad, y, m_r.ellipsize(sub, 15, inner), 15, col::muted);
        y += 24;
    }
    // Their custom status, wrapped to the card's width.
    if (presence && !presence->custom.empty()) {
        for (const auto &line : m_r.wrapText(presence->custom, 14, inner)) {
            m_r.drawText(c.x + pad, y, line, 14, col::text);
            y += m_r.lineHeight(14);
        }
        y += 4;
    }
    y += 10;

    // The details, on a panel.
    const float px = c.x + pad + 14, pw = inner - 28;
    Rect pr{c.x + pad, y, inner, 0};
    const float panel_top = y;
    // Two passes: measure the panel (to draw its background first), then draw.
    for (int pass = 0; pass < 2; pass++) {
        bool draw = pass == 1;
        if (draw) {
            pr.h = y - panel_top;
            m_r.fillRoundRect(pr, 10, panel);
        }
        y = panel_top + 14;
        auto heading = [&](const char *t) {
            Renderer::Bold b(m_r);
            if (draw)
                m_r.drawText(px, y, t, 12, col::faint);
            y += 20;
        };
        bool first = true;
        auto gap = [&]() {
            if (!first)
                y += 12;
            first = false;
        };
        if (!p && !m_profile.webhook) {
            gap();
            if (draw)
                m_r.drawText(px, y, failed ? "Couldn't load the full profile." : "Loading profile...", 14,
                             failed ? col::danger : col::muted);
            y += 22;
        }
        if (p && !p->bio.empty()) {
            gap();
            heading("ABOUT ME");
            // Markup stripped line by line (bios keep their line breaks).
            std::string bio;
            for (size_t at = 0; at <= p->bio.size();) {
                size_t nl = p->bio.find('\n', at);
                std::string part = p->bio.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
                bio += (at ? "\n" : "") + discord::md::plainText(part);
                if (nl == std::string::npos)
                    break;
                at = nl + 1;
            }
            // Emotes and emoji as pictures, wrapped with the text.
            discord::EmoteText et = discord::extractEmotes(
                discord::resolveMentions(bio, mentionLookup(nullptr), false).text, Renderer::kInlineFirst,
                Renderer::kInlineLast);
            auto lines = m_r.wrapText(et.text, 14, pw);
            for (const auto &line : lines) {
                if (draw)
                    drawEmoteText(px, y, et, line, 14, col::text);
                y += m_r.lineHeight(14);
            }
        }
        if (!m_profile.webhook) {
            gap();
            heading("MEMBER SINCE");
            std::string since = discord::snowflakeDate(m_profile.id, m_settings.date_format);
            std::string joined = p ? discord::formatIsoDate(p->joined_server, m_settings.date_format) : std::string();
            if (draw) {
                float w = m_r.drawText(px, y, "Discord  ", 14, col::muted);
                w += m_r.drawText(px + w, y, since, 14, col::text);
                if (!joined.empty()) {
                    // The server's name, cut short to leave room for the date.
                    const Guild *jg = m_profile.guild ? m_client.findGuild(m_profile.guild) : nullptr;
                    std::string server = jg && !jg->name.empty() ? jg->name : "This server";
                    w += m_r.measureText("     ", 14);
                    float room = pw - w - m_r.measureText("  " + joined, 14);
                    w += drawLabel(px + w, y, server, 14, col::muted, std::max(40.0f, room));
                    w += m_r.measureText("  ", 14);
                    m_r.drawText(px + w, y, joined, 14, col::text);
                }
            }
            y += 22;
        }
        if (p && p->mutual_servers > 0 && m_profile.id != m_client.me().id) {
            gap();
            heading("MUTUAL SERVERS");
            if (draw)
                m_r.drawText(px, y, std::to_string(p->mutual_servers), 14, col::text);
            y += 22;
        }
        // Server roles, highest first.
        const Guild *g = m_profile.guild ? m_client.findGuild(m_profile.guild) : nullptr;
        const Member *mem = g && !m_profile.webhook ? g->member(m_profile.id) : nullptr;
        if (mem) {
            std::vector<const Role *> roles;
            for (Snowflake rid : mem->roles)
                for (const Role &r : g->roles)
                    if (r.id == rid && r.id != g->id)
                        roles.push_back(&r);
            std::sort(roles.begin(), roles.end(),
                      [](const Role *a, const Role *b) { return a->position > b->position; });
            gap();
            heading(roles.empty() ? "NO ROLES" : "ROLES");
            float x = px;
            for (const Role *r : roles) {
                std::string name = m_r.ellipsize(r->name, 13, pw - 34);
                float w = m_r.measureText(name, 13) + 32;
                if (x + w > px + pw) {
                    x = px;
                    y += 30;
                }
                if (draw) {
                    Rect chip{x, y, w, 24};
                    m_r.fillRoundRect(chip, 6, col::bg_input);
                    m_r.fillShape({chip.x + 8, chip.y + 7, 10, 10}, Shape::Circle,
                                  r->color ? Color::hex(r->color) : col::muted);
                    m_r.drawText(chip.x + 24, chip.y + 4, name, 13, col::text);
                }
                x += w + 6;
            }
            if (!roles.empty())
                y += 30;
        }
        // Connected accounts.
        if (p && !p->connections.empty()) {
            gap();
            heading("CONNECTIONS");
            for (const auto &conn : p->connections) {
                if (draw) {
                    Rect row{px, y, pw, 30};
                    m_r.fillRoundRect(row, 6, col::bg_input);
                    // The platform's logo (its name when we have none), then the account.
                    std::string icon = "conn/" + conn.type;
                    float lx = row.x + 10;
                    if (!assets::get("icon/" + icon).empty()) {
                        drawIcon(icon.c_str(), {lx, row.y + 5, 20, 20}, col::bright);
                        lx += 28;
                    } else {
                        lx += m_r.drawText(lx, row.y + 7, discord::connectionName(conn.type), 13, col::muted) + 10;
                    }
                    std::string name = m_r.ellipsize(conn.name, 14, row.x + row.w - lx - 40);
                    float w;
                    {
                        Renderer::Bold b(m_r);
                        w = m_r.drawText(lx, row.y + 6, name, 14, col::bright);
                    }
                    if (conn.verified) {
                        float cx = lx + w + 14, cy = row.y + 15;
                        m_r.fillShape({cx - 8, cy - 8, 16, 16}, Shape::Circle, col::accent);
                        drawIcon("check", {cx - 7, cy - 7, 14, 14}, col::on_accent);
                    }
                }
                y += 36;
            }
            y -= 6;
        }
        y += 14;
    }
    y += pad;
    m_profileContentH = y - top;
    m_r.popClip();

    // Footer.
    bool scrolls = m_profileContentH > view.h;
    const char *hint = m_mouseMode  ? (scrolls ? "Scroll for more   Click outside to close" : "Click outside to close")
                       : scrolls ? "(Up/Down) Scroll   (B) Close"
                                 : "(B) Close";
    m_r.fillRect({c.x + 16, c.y + c.h - footer, c.w - 32, 1}, col::bg_input);
    m_r.drawText(c.x + c.w / 2 - m_r.measureText(hint, 13) / 2, c.y + c.h - footer + 10, hint, 13, col::faint);
}

void App::composeMenuChoose(ComposeAction a)
{
    m_composeMenuOpen = false;
    const int li = menuLayout();
    m_menuMessage = 0;
    switch (a) {
    case ComposeAction::Reply:
        if (li >= 0)
            replyWithKeyboard((size_t)li);
        break;
    case ComposeAction::React:
        if (li >= 0)
            openEmojiPicker(m_layout[li].id);
        break;
    case ComposeAction::Profile:
        if (li >= 0)
            openProfile((size_t)li);
        break;
    case ComposeAction::Thread:
        if (li >= 0)
            openThread(m_layout[li].thread_id, m_openChannel, m_layout[li].thread_name);
        break;
    case ComposeAction::CancelReply:
        if (Draft *d = currentDraft())
            d->reply_to = 0;
        break;
    case ComposeAction::Write: composeMessage(); break;
    case ComposeAction::Dictate: toggleDictation(); break;
    case ComposeAction::Clear:
        if (Draft *d = currentDraft()) {
            d->text.clear();
            m_caret = 0;
        }
        break;
    case ComposeAction::Emoji: openEmojiPicker(); break;
    case ComposeAction::Attach: openPicker(); break;
    case ComposeAction::Remove:
        if (Draft *d = currentDraft())
            d->has_image = false;
        break;
    }
}

void App::handleComposeMenuInput(u64 down)
{
    auto actions = composeActions();
    if (down & (HidNpadButton_B | HidNpadButton_X)) {
        m_composeMenuOpen = false;
        return;
    }
    if (down & (HidNpadButton_AnyUp))
        m_composeMenuIndex = std::max(0, m_composeMenuIndex - 1);
    if (down & (HidNpadButton_AnyDown))
        m_composeMenuIndex = std::min((int)actions.size() - 1, m_composeMenuIndex + 1);
    if (actions.empty()) {
        m_composeMenuOpen = false;
        return;
    }
    m_composeMenuIndex = std::clamp(m_composeMenuIndex, 0, (int)actions.size() - 1);
    if (down & HidNpadButton_A)
        composeMenuChoose(actions[m_composeMenuIndex]);
}

void App::drawComposeMenu()
{
    auto actions = composeActions();
    Rect r = composeMenuRect(actions.size());
    m_r.fillRoundRect({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, 9, col::bg_guilds);
    m_r.fillRoundRect(r, 8, col::bg_panel);
    Draft *d = currentDraft();
    for (size_t i = 0; i < actions.size(); i++) {
        Rect it{r.x + 6, r.y + 6 + i * 44.0f, r.w - 12, 44};
        ComposeAction a = actions[i];
        bool focus = m_mouseMode ? hovering(it) : (int)i == m_composeMenuIndex;
        bool danger = a == ComposeAction::Remove || a == ComposeAction::CancelReply || a == ComposeAction::Clear;
        bool filled = focus && m_mouseMode;  // the controller's focus is the outline
        if (filled)
            m_r.fillRoundRect(it, 6, danger ? col::danger : col::accent);
        else if (focus)
            drawFocusRing({it.x + 5, it.y + 5, it.w - 10, it.h - 10}, 6);
        std::string label;
        switch (a) {
        case ComposeAction::Write: label = d && !d->text.empty() ? "Edit message" : "Write a message"; break;
        case ComposeAction::Dictate: label = "Dictate (speak a message)"; break;
        case ComposeAction::Emoji: label = "Add emoji"; break;
        case ComposeAction::Attach:
            label = d && d->has_image ? "Change attachment"
                    : m_settings.videos ? "Attach a picture or video"
                                        : "Attach a picture";
            break;
        case ComposeAction::Remove: label = d && d->has_image && d->image.video ? "Remove video" : "Remove picture"; break;
        case ComposeAction::CancelReply: label = "Cancel reply"; break;
        case ComposeAction::Clear: label = "Clear text"; break;
        case ComposeAction::Reply: label = "Reply"; break;
        case ComposeAction::React: label = "Add reaction"; break;
        case ComposeAction::Profile: label = "View profile"; break;
        case ComposeAction::Thread: label = "Open thread"; break;
        }
        Color fg = filled ? col::on_accent : danger ? col::danger : col::text;
        m_r.drawText(it.x + 14, it.y + 12, m_r.ellipsize(label, 16, it.w - 28), 16, fg);
    }
}

const std::vector<Album::Item> &App::pickerItems() const
{
    return m_pickerTab ? m_album.saved() : m_album.items();
}

Rect App::pickerTabRect(int tab) const
{
    return {Renderer::width() - 40 - 260 + tab * 132.0f, 20, 128, 34};
}

void App::setPickerTab(int tab)
{
    m_album.setVideos(m_settings.videos);
    if (tab == m_pickerTab)
        return;
    m_pickerTab = tab;
    m_pickerIndex = 0;
    m_pickerScroll = 0;
    if (tab)
        m_album.refreshSaved();
    else
        m_album.refresh();
}

void App::openPicker()
{
    m_album.setVideos(m_settings.videos);
    if (m_pickerTab)
        m_album.refreshSaved();
    else
        m_album.refresh();
    m_pickerOpen = true;
    m_pickerIndex = 0;
    m_pickerScroll = 0;
    m_pickerRepeatKey = 0;
}

void App::pickerPick(int index)
{
    const auto &items = pickerItems();
    if (index < 0 || (size_t)index >= items.size() || !m_openChannel)
        return;
    Draft &d = m_drafts[m_openChannel];
    d.has_image = true;
    d.image = items[index];
    m_pickerOpen = false;
}

Rect App::pickerGridArea() const
{
    return {40, 72, Renderer::width() - 80, Renderer::height() - 72 - 44};
}

Rect App::pickerCellRect(int index) const
{
    Rect g = pickerGridArea();
    const float gap = 12, pad = kFocusPad;  // room for the focus outline at the edges
    float w = (g.w - 2 * pad - gap * (kPickerCols - 1)) / kPickerCols, h = w * 9 / 16;
    float row_h = h + 30;
    int row = index / kPickerCols, col_i = index % kPickerCols;
    return {g.x + pad + col_i * (w + gap), g.y + pad + row * row_h - m_pickerScroll, w, h};
}

int App::hitPicker(float x, float y) const
{
    Rect g = pickerGridArea();
    if (!g.contains(x, y))
        return -1;
    for (size_t i = 0; i < pickerItems().size(); i++) {
        Rect r = pickerCellRect((int)i);
        if (r.y > g.y + g.h)
            break;
        if (r.contains(x, y))
            return (int)i;
    }
    return -1;
}

void App::handlePickerInput(u64 down, u64 held)
{
    if (down & HidNpadButton_B) {
        m_pickerOpen = false;
        return;
    }
    if (down & (HidNpadButton_L | HidNpadButton_R)) {
        setPickerTab((down & HidNpadButton_R) ? 1 : 0);
        return;
    }
    int count = (int)pickerItems().size();
    if (down & HidNpadButton_A) {
        pickerPick(m_pickerIndex);
        return;
    }
    if (!count)
        return;
    // Four directions with key repeat.
    const u64 kDirs = HidNpadButton_AnyUp | HidNpadButton_AnyDown | HidNpadButton_AnyLeft | HidNpadButton_AnyRight;
    u64 dir = held & kDirs;
    bool step = false;
    if (dir && dir != m_pickerRepeatKey) {
        m_pickerRepeatKey = dir;
        m_pickerRepeatAt = m_frameTime + 350;
        step = true;
    } else if (dir && m_frameTime >= m_pickerRepeatAt) {
        m_pickerRepeatAt = m_frameTime + 90;
        step = true;
    } else if (!dir) {
        m_pickerRepeatKey = 0;
    }
    int i = m_pickerIndex;
    if (step) {
        if (dir & HidNpadButton_AnyLeft)
            i -= 1;
        else if (dir & HidNpadButton_AnyRight)
            i += 1;
        else if (dir & HidNpadButton_AnyUp)
            i -= kPickerCols;
        else if (dir & HidNpadButton_AnyDown)
            i += kPickerCols;
    }
    if (down & HidNpadButton_ZL)
        i -= kPickerCols * 3;
    if (down & HidNpadButton_ZR)
        i += kPickerCols * 3;
    i = std::clamp(i, 0, count - 1);
    if (i != m_pickerIndex) {
        m_pickerIndex = i;
        m_pickerScrollPending = true;
    }
}

void App::drawPicker()
{
    const float W = Renderer::width(), H = Renderer::height();
    m_r.fillRect({0, 0, W, H}, col::scrim);
    m_r.drawText(40, 24, m_pickerTab ? "Attach a saved picture" : "Attach a screenshot", 22, col::bright);
    for (int t = 0; t < 2; t++) {
        Rect tr = pickerTabRect(t);
        bool on = t == m_pickerTab;
        m_r.fillRoundRect(tr, 8, on ? col::accent : hovering(tr) ? col::hover : col::bg_input);
        std::string label = std::string(t == 0 ? "Album" : "Saved");
        if (!m_mouseMode)
            label = (t == 0 ? "(L) " : "(R) ") + label;
        m_r.drawText(tr.x + tr.w / 2 - m_r.measureText(label, 15) / 2, tr.y + 7, label, 15,
                     on ? col::on_accent : col::text);
    }
    const auto &items = pickerItems();
    Rect g = pickerGridArea();
    if (items.empty()) {
        const std::string &msg = m_pickerTab ? m_album.savedError() : m_album.error();
        m_r.drawText(W / 2 - m_r.measureText(msg, 17) / 2, H / 2 - 12, msg, 17, col::muted);
    } else {
        // Clamp the scroll, and keep the focused cell in view.
        Rect first = pickerCellRect(0);
        float row_h = first.h + 30;
        int rows = ((int)items.size() + kPickerCols - 1) / kPickerCols;
        float max_scroll = std::max(0.0f, kFocusPad + rows * row_h - g.h);
        if (m_pickerScrollPending) {
            m_pickerScrollPending = false;
            // The row's top, less the padding above it (its outline fits in that).
            float top = (m_pickerIndex / kPickerCols) * row_h;
            if (top < m_pickerScroll)
                m_pickerScroll = top;
            if (kFocusPad + top + row_h > m_pickerScroll + g.h)
                m_pickerScroll = kFocusPad + top + row_h - g.h;
            m_pickerScroll = std::clamp(m_pickerScroll, 0.0f, max_scroll);
            m_pickerScroller.stop();
        }
        m_pickerScroller.update(m_pickerScroll, 0.0f, max_scroll, g.h, m_frameDt);

        m_r.pushClip(g);
        for (size_t i = 0; i < items.size(); i++) {
            Rect r = pickerCellRect((int)i);
            if (r.y + r.h + 30 < g.y)
                continue;
            if (r.y > g.y + g.h)
                break;
            bool focus = m_mouseMode ? hovering(r) : (int)i == m_pickerIndex;
            if (focus && m_mouseMode)
                m_r.fillRoundRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, 9, col::accent);
            bool failed = false;
            if (GLuint tex = m_images.get(items[i].key, &failed))
                m_r.drawImage(tex, r, Shape::Rounded);
            else {
                m_r.fillRoundRect(r, 6, col::bg_input);
                const char *t = items[i].video ? "" : failed ? "Can't load" : "";
                m_r.drawText(r.x + r.w / 2 - m_r.measureText(t, 13) / 2, r.y + r.h / 2 - 9, t, 13, col::faint);
            }
            if (items[i].video) {
                // A play badge and the size, since uploads have a limit.
                float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
                m_r.fillCircle(cx, cy, 16, Color(0, 0, 0, 160));
                m_r.fillTriangle(cx - 5, cy - 8, cx + 9, cy, cx - 5, cy + 8, Color(255, 255, 255));
                if (items[i].size) {
                    char mb[24];
                    snprintf(mb, sizeof(mb), "%.1f MB", items[i].size / 1048576.0);
                    float mw = m_r.measureText(mb, 12);
                    m_r.fillRoundRect({r.x + r.w - mw - 12, r.y + r.h - 22, mw + 8, 18}, 5, Color(0, 0, 0, 170));
                    m_r.drawText(r.x + r.w - mw - 8, r.y + r.h - 21, mb, 12, Color(255, 255, 255));
                }
            }
            if (focus && !m_mouseMode)
                drawFocusRing(r, 6);
            std::string label = m_r.ellipsize(items[i].label(), 13, r.w - 4);
            m_r.drawText(r.x + 2, r.y + r.h + 7, label, 13, focus ? col::bright : col::muted);
        }
        m_r.popClip();
    }
    const char *hints = m_mouseMode ? "Click a screenshot or video to attach it" : "(A) Attach   (L/R) Album / Saved   (ZL/ZR) Page   (B) Cancel";
    m_r.drawText(W - 40 - m_r.measureText(hints, 13), H - 30, hints, 13, col::faint);
}

bool App::canSendNow()
{
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    return ch && m_client.canSend(*ch) && m_client.sendCooldownMs(*ch) == 0;
}

void App::sendDraft()
{
    if (Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr) {
        if (uint64_t wait = m_client.canSend(*ch) ? m_client.sendCooldownMs(*ch) : 0) {
            // Slowmode: the draft stays, ready to send when it ends.
            m_composeError = "Slowmode: you can send in " + std::to_string(wait / 1000 + 1) + "s";
            m_composeErrorUntil = m_frameTime + 2500;
            return;
        }
    }
    if (!canSendNow())
        return;
    auto it = m_drafts.find(m_openChannel);
    if (it == m_drafts.end() || !draftHasContent(&it->second))
        return;
    std::string text = it->second.text;
    // Trim surrounding whitespace.
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
        text.pop_back();
    size_t start = text.find_first_not_of(" \n");
    text = start == std::string::npos ? std::string() : text.substr(start);
    if (Channel *ch = m_client.findChannel(m_openChannel))
        text = convertShortcodes(text, *ch);
    if (it->second.has_image) {
        discord::Upload up;
        up.filename = it->second.image.uploadName();
        up.content_type = it->second.image.contentType();
        std::string error;
        Channel *ch = m_client.findChannel(m_openChannel);
        uint64_t limit = ch ? m_client.uploadLimit(*ch) : Album::kMaxFileBytes;
        if (!m_album.loadFile(it->second.image, up.data, error, limit)) {
            // Keep the draft so nothing typed is lost.
            m_composeError = error;
            m_composeErrorUntil = m_frameTime + 5000;
            return;
        }
        m_client.sendMessage(m_openChannel, text, &up, it->second.reply_to);
    } else {
        if (text.empty())
            return;
        m_client.sendMessage(m_openChannel, text, nullptr, it->second.reply_to);
    }
    m_drafts.erase(it);
    clearMessageSelection();
}

Rect App::inputBoxRect() const
{
    float x = chatX(), w = Renderer::width() - x;
    return {x + 16, Renderer::height() - kHintsH - kInputH + 4 - m_inputExtraH, w - 32, kInputBoxH + m_inputExtraH};
}

Rect App::sendButtonRect() const
{
    Rect in = inputBoxRect();
    return {in.x + in.w - 38, in.y + in.h - 36, 32, 32};  // on the bottom line as the box grows
}

int App::selectedIndex() const
{
    if (!m_selActive || m_layout.empty())
        return -1;
    if (m_selHint < m_layout.size() && m_layout[m_selHint].id == m_selId)
        return (int)m_selHint;
    for (size_t i = m_layout.size(); i-- > 0;)
        if (m_layout[i].id == m_selId)
            return (int)i;
    return -1;
}

void App::moveMessageSelection(int delta)
{
    m_composeFocus = false;
    m_selPart = {};
    if (m_layout.empty())
        return;
    int i = selectedIndex();
    if (i < 0) {
        if (delta > 0)
            return;  // already following the newest messages
        // Start from the newest message on screen.
        i = (int)m_layout.size() - 1;
        float bottom_from_end = m_msgScroll + 12;  // layout px below the view's bottom
        float end = m_layoutHeight;
        while (i > 0 && end - (m_layout[i].top + m_layout[i].height) < bottom_from_end - 1)
            i--;
        delta += 1;  // the first press only selects
    }
    i += delta;
    if (i >= (int)m_layout.size()) {
        clearMessageSelection();
        return;
    }
    i = std::max(i, 0);
    m_selActive = true;
    m_selId = m_layout[i].id;
    m_selHint = (size_t)i;
    m_selScrollPending = true;
}

void App::clearMessageSelection()
{
    m_msgScroller.stop();
    m_selActive = false;
    m_selPart = {};
    m_selScrollPending = false;
    m_msgScroll = 0;
}

// --- Lists -----------------------------------------------------------------

Snowflake App::currentGuildId() const
{
    if (m_guildIndex <= 0)
        return 0;
    auto &guilds = const_cast<discord::Client &>(m_client).guilds();
    if ((size_t)(m_guildIndex - 1) >= guilds.size())
        return 0;
    return guilds[m_guildIndex - 1].id;
}

void App::rebuildRows()
{
    uint32_t version = m_client.structureVersion(), voice_version = m_client.voiceVersion();
    if (version == m_rowsVersion && voice_version == m_rowsVoiceVersion && m_rowsGuild == m_guildIndex)
        return;
    Snowflake selected_id =
        (m_channelIndex >= 0 && (size_t)m_channelIndex < m_rows.size() && m_rows[m_channelIndex].selectable())
            ? m_rows[m_channelIndex].id
            : 0;
    bool guild_changed = m_rowsGuild != m_guildIndex;
    m_rowsVersion = version;
    m_rowsVoiceVersion = voice_version;
    m_rowsGuild = m_guildIndex;
    m_rows.clear();

    if (m_guildIndex == 0) {
        for (auto &c : m_client.dms())
            m_rows.push_back({c.id, c.label(), false, false, discord::cdn::dmIconPath(c)});
    } else if (Guild *g = m_client.findGuild(currentGuildId())) {
        // Threads we joined show under their channel (not forum posts:
        // those are in the forum's own list), newest first.
        std::map<Snowflake, std::vector<const Channel *>> threads;
        for (auto &c : g->channels)
            if (c.isThread() && c.joined && !c.archived)
                threads[c.parent_id].push_back(&c);
        for (auto &t : threads)
            std::sort(t.second.begin(), t.second.end(), [](const Channel *a, const Channel *b) {
                return std::max(a->last_message_id, a->id) > std::max(b->last_message_id, b->id);
            });
        // Categories show only when they hold a channel we can see.
        std::vector<ChannelRow> pending_header;
        for (auto &c : g->channels) {
            if (c.type == ChannelType_GuildCategory) {
                pending_header.clear();
                pending_header.push_back({c.id, c.name, true, false});
                continue;
            }
            if (c.isThread())
                continue;  // listed under their channel below
            if (!m_client.canView(c))
                continue;
            if (c.parent_id == 0)
                pending_header.clear();
            for (auto &h : pending_header)
                m_rows.push_back(h);
            pending_header.clear();
            bool voice = c.type == ChannelType_GuildVoice || c.type == ChannelType_GuildStageVoice;
            ChannelRow row{c.id, c.name, false, voice};
            row.kind = voice ? "voice" : c.isForum() ? "forum" : "hash";
            m_rows.push_back(row);
            if (voice) {
                // Who is in it, beneath it.
                for (const VoiceState *vs : g->voiceIn(c.id)) {
                    ChannelRow mr{vs->user_id, "", false, false};
                    mr.member = true;
                    mr.indent = 1;
                    m_rows.push_back(mr);
                }
                continue;
            }
            if (c.isForum())
                continue;
            auto it = threads.find(c.id);
            if (it != threads.end())
                for (const Channel *t : it->second) {
                    ChannelRow tr{t->id, t->name, false, false};
                    tr.kind = "thread";
                    tr.indent = 1;
                    m_rows.push_back(tr);
                }
        }
    }

    // Keep the selection on the same channel when the list changes.
    m_channelIndex = -1;
    if (!guild_changed && selected_id) {
        for (size_t i = 0; i < m_rows.size(); i++)
            if (m_rows[i].id == selected_id && m_rows[i].selectable())
                m_channelIndex = (int)i;
    }
    if (m_channelIndex < 0) {
        if (guild_changed) {
            m_channelScroll = 0;
            m_channelScroller.stop();
            m_channelShown = -1;
        }
        m_channelIndex = 0;
        while ((size_t)m_channelIndex < m_rows.size() && !m_rows[m_channelIndex].selectable())
            m_channelIndex++;
        if ((size_t)m_channelIndex >= m_rows.size())
            m_channelIndex = 0;
    }
}

void App::openChannel(Snowflake id)
{
    Channel *c = m_client.findChannel(id);
    if (!c)
        return;
    if (c->isForum()) {
        openForum(id);
        return;
    }
    if (!c->isText())
        return;
    // A forum post keeps its forum open behind it.
    Channel *parent = c->isThread() ? m_client.findChannel(c->parent_id) : nullptr;
    m_openForum = parent && parent->isForum() ? parent->id : 0;
    m_threadReturn = 0;
    m_openChannel = id;
    m_msgScroll = 0;
    m_msgScroller.stop();
    m_selActive = false;
    m_selPart = {};
    m_composeFocus = false;
    m_layoutVersion = ~0u;
    m_client.loadMessages(id);
    m_client.focusChannel(id);
}

// --- Forums and threads -------------------------------------------------------

namespace {
constexpr float kPostH = 108, kPostGap = 8, kPostThumb = 76;
}

void App::openForum(Snowflake id)
{
    Channel *c = m_client.findChannel(id);
    if (!c || !c->isForum())
        return;
    if (m_openForum != id) {
        m_forumIndex = 0;
        m_forumScroll = 0;
        m_forumScroller.stop();
    }
    m_openForum = id;
    m_openChannel = 0;
    m_threadReturn = 0;
    m_selActive = false;
    m_selPart = {};
    m_composeFocus = false;
    m_forumScrollPending = true;
    m_client.loadForum(id);
    m_client.focusChannel(id);
}

void App::openThread(Snowflake thread_id, Snowflake parent_id, const std::string &name)
{
    Snowflake from = m_openChannel;
    Channel *parent = m_client.findChannel(parent_id);
    m_client.ensureThread(thread_id, parent_id, parent ? parent->guild_id : 0, name);
    openChannel(thread_id);
    if (m_openChannel == thread_id && from && from != thread_id && !m_openForum)
        m_threadReturn = from;
    m_pane = Pane::Messages;
}

void App::buildForumPosts()
{
    m_forumPosts.clear();
    Channel *forum = m_client.findChannel(m_openForum);
    Guild *g = forum ? m_client.findGuild(forum->guild_id) : nullptr;
    if (!g)
        return;
    std::vector<const Channel *> posts;
    for (const auto &c : g->channels)
        if (c.isThread() && c.parent_id == m_openForum)
            posts.push_back(&c);
    // Pinned first, then the latest activity, like Discord.
    std::sort(posts.begin(), posts.end(), [](const Channel *a, const Channel *b) {
        if (a->pinned() != b->pinned())
            return a->pinned();
        return std::max(a->last_message_id, a->id) > std::max(b->last_message_id, b->id);
    });
    for (const Channel *c : posts)
        m_forumPosts.push_back(c->id);
    m_forumIndex = std::clamp(m_forumIndex, 0, std::max(0, (int)m_forumPosts.size() - 1));
}

void App::drawForum(Rect area)
{
    m_forumHits.clear();
    m_r.fillRect(area, col::bg_messages);
    m_r.fillRect({area.x, area.y + kHeaderH - 1, area.w, 1}, col::bg_guilds);
    Channel *forum = m_client.findChannel(m_openForum);
    if (!forum) {
        m_openForum = 0;
        return;
    }
    Guild *g = m_client.findGuild(forum->guild_id);
    discord::ForumPosts &fp = m_client.forum(m_openForum);
    buildForumPosts();

    // Header: the forum's name and its guidelines.
    const float hx = area.x + 44;  // after the sidebar button
    drawIcon("forum", {hx + 18, area.y + 13, 22, 22}, col::muted);
    float tw;
    {
        Renderer::Bold b(m_r);
        tw = drawLabel(hx + 46, area.y + 14, forum->name, 17, col::bright, area.w / 2) + 44;
    }
    if (!forum->topic.empty()) {
        std::string topic = discord::emotesAsText(
            discord::resolveMentions(discord::md::plainText(forum->topic), mentionLookup(nullptr), false).text);
        for (auto &c : topic)
            if (c == '\n')
                c = ' ';
        m_r.fillRect({area.x + 58 + tw, area.y + 14, 1, 22}, col::bg_input);
        m_r.drawText(area.x + 70 + tw, area.y + 17, m_r.ellipsize(topic, kSmallSize, area.w - tw - 90), kSmallSize,
                     col::muted);
    }

    Rect view{area.x, area.y + kHeaderH, area.w, area.h - kHeaderH};
    const float stride = kPostH + kPostGap;
    m_forumContentH = 16 + m_forumPosts.size() * stride + (fp.has_more || fp.loading ? 40 : 0);
    float max_scroll = std::max(0.0f, m_forumContentH - view.h);
    if (m_forumScrollPending && !m_forumPosts.empty()) {
        m_forumScrollPending = false;
        float top = 12 + m_forumIndex * stride, bottom = top + kPostH;
        if (top - 12 < m_forumScroll)
            m_forumScroll = top - 12;
        if (bottom + 12 > m_forumScroll + view.h)
            m_forumScroll = bottom + 12 - view.h;
        m_forumScroll = std::clamp(m_forumScroll, 0.0f, max_scroll);
        m_forumScroller.stop();
    }
    m_forumScroller.update(m_forumScroll, 0, max_scroll, view.h, m_frameDt);
    if (fp.loaded && fp.has_more && m_forumScroll >= max_scroll - 400)
        m_client.loadMoreForum(m_openForum);

    if (m_forumPosts.empty()) {
        std::string msg = !fp.error.empty() ? fp.error : fp.loading || !fp.loaded ? "Loading posts..." : "No posts yet.";
        m_r.drawText(view.x + view.w / 2 - m_r.measureText(msg, 16) / 2, view.y + 60, msg, 16,
                     fp.error.empty() ? col::muted : col::danger);
        return;
    }

    auto lookup = mentionLookup(nullptr);
    m_r.pushClip(view);
    for (size_t i = 0; i < m_forumPosts.size(); i++) {
        Rect card{view.x + 16, view.y + 12 + i * stride - m_forumScroll, view.w - 32, kPostH};
        if (card.y + card.h < view.y || card.y > view.y + view.h)
            continue;
        Channel *post = m_client.findChannel(m_forumPosts[i]);
        if (!post)
            continue;
        bool focus = !m_mouseMode && m_pane == Pane::Messages && (int)i == m_forumIndex;
        bool hover = hovering(card);
        m_r.fillRoundRect(card, 8, hover ? col::selected : col::bg_panel);
        if (focus)
            drawFocusRing(card, 8);
        float top = std::max(card.y, view.y), bottom = std::min(card.y + card.h, view.y + view.h);
        m_forumHits.push_back({{card.x, top, card.w, bottom - top}, i});

        auto first = fp.first.find(post->id);
        const Message *fm = first != fp.first.end() ? &first->second : nullptr;
        // A picture from the first message, on the right.
        float text_right = card.x + card.w - 16;
        if (fm)
            for (const auto &a : fm->attachments)
                if (a.isImage() || a.isVideo()) {
                    Rect t{card.x + card.w - 12 - kPostThumb, card.y + (kPostH - kPostThumb) / 2, kPostThumb, kPostThumb};
                    float s = m_r.scale();
                    std::string url = discord::cdn::sizedImageUrl(discord::cdn::attachmentImageUrl(a),
                                                                  (int)(kPostThumb * s), (int)(kPostThumb * s));
                    if (a.spoiler)
                        m_r.fillRoundRect(t, 6, col::bg_input);
                    else if (GLuint tex = m_images.get(url))
                        m_r.drawImage(tex, t, Shape::Rounded);
                    else
                        m_r.fillRoundRect(t, 6, col::bg_input);
                    text_right = t.x - 12;
                    break;
                }
        float x = card.x + 16, tw_max = text_right - x;
        // Title, with pinned/locked marks.
        float title_x = x;
        if (post->locked) {
            drawIcon("lock", {title_x, card.y + 15, 16, 16}, col::muted);
            title_x += 22;
        }
        {
            Renderer::Bold b(m_r);
            float w = drawLabel(title_x, card.y + 12, post->name, 17, col::bright, tw_max - (title_x - x) - 70);
            if (post->pinned()) {
                Rect pin{title_x + w + 10, card.y + 13, m_r.measureText("Pinned", 12) + 14, 20};
                m_r.fillRoundRect(pin, 10, col::accent);
                m_r.drawText(pin.x + 7, pin.y + 3, "Pinned", 12, col::on_accent);
            }
        }
        // Tags.
        float ty = card.y + 38, tx = x;
        for (Snowflake tid : post->applied_tags) {
            const ForumTag *tag = nullptr;
            for (const auto &t : forum->available_tags)
                if (t.id == tid)
                    tag = &t;
            if (!tag)
                continue;
            std::string image;
            if (tag->emoji_id || !tag->emoji.empty()) {
                discord::Emote em;
                em.id = tag->emoji_id;
                em.name = tag->emoji;
                if (!tag->emoji_id)
                    em.unicode = tag->emoji;
                image = discord::emotePath(em, 32);
            }
            float w = m_r.measureText(tag->name, 12) + 16 + (image.empty() ? 0 : 18);
            if (tx + w > text_right)
                break;
            Rect chip{tx, ty, w, 20};
            m_r.fillRoundRect(chip, 10, col::bg_input);
            float lx = chip.x + 8;
            if (!image.empty()) {
                if (GLuint tex = m_images.get(image))
                    m_r.drawImage(tex, {lx, chip.y + 3, 14, 14}, Shape::Rect);
                lx += 18;
            }
            m_r.drawText(lx, chip.y + 3, tag->name, 12, col::text);
            tx += w + 6;
        }
        // The first message: "Author: text".
        float py = post->applied_tags.empty() ? card.y + 40 : card.y + 62;
        if (fm) {
            std::string author = g && !fm->webhook ? g->nameFor(fm->author) : fm->author.displayName();
            std::string text = discord::emotesAsText(
                discord::resolveMentions(discord::md::plainText(fm->content), mentionLookup(fm), false).text);
            for (auto &c : text)
                if (c == '\n')
                    c = ' ';
            if (text.empty() && !fm->attachments.empty())
                text = fm->attachments[0].filename;
            float aw;
            {
                Renderer::Bold b(m_r);
                aw = m_r.drawText(x, py, m_r.ellipsize(author + ": ", 14, tw_max / 2), 14, col::text);
            }
            m_r.drawText(x + aw, py, m_r.ellipsize(text, 14, tw_max - aw), 14, col::muted);
        } else if (post->applied_tags.empty()) {
            m_r.drawText(x, py, "Open the post to read it.", 14, col::faint);
        }
        // Footer: replies and the latest activity.
        float fy = card.y + kPostH - 26;
        drawIcon("thread", {x, fy + 1, 16, 16}, col::muted);
        int replies = std::max(0, post->message_count);
        std::string info = std::to_string(replies) + (replies == 1 ? " message" : " messages");
        Snowflake last = std::max(post->last_message_id, post->id);
        info += "   " + lookup.time((int64_t)(snowflakeUnixMs(last) / 1000), 'R');
        if (post->archived)
            info += "   Archived";
        m_r.drawText(x + 22, fy, m_r.ellipsize(info, 13, tw_max - 22), 13, col::muted);
    }
    if (fp.loading)
        m_r.drawText(view.x + 18, view.y + 12 + m_forumPosts.size() * stride - m_forumScroll + 6, "Loading more posts...",
                     kSmallSize, col::faint);
    m_r.popClip();
}


// --- Input -----------------------------------------------------------------

void App::moveSelection(int delta)
{
    if (m_pane == Pane::Guilds) {
        int count = (int)m_client.guilds().size() + 1;
        m_guildIndex = std::clamp(m_guildIndex + delta, 0, count - 1);
    } else if (m_pane == Pane::Channels) {
        // Below the last channel: Disconnect (in a call), then the user
        // panel's buttons.
        PanelFocus below = m_client.inVoice() ? PanelFocus::Disconnect : PanelFocus::Status;
        if (panelFocused()) {
            if (delta < 0)
                m_panelFocus = m_panelFocus != PanelFocus::Disconnect && m_client.inVoice() ? PanelFocus::Disconnect
                                                                                           : PanelFocus::None;
            else if (m_panelFocus == PanelFocus::Disconnect)
                m_panelFocus = PanelFocus::Status;
            return;
        }
        if (!m_channelsEntered) {
            // On the list as a whole: down goes straight to the buttons.
            if (delta > 0)
                m_panelFocus = below;
            return;
        }
        if (m_rows.empty())
            return;
        int i = m_channelIndex;
        int step = delta > 0 ? 1 : -1;
        for (int n = 0; n < std::abs(delta); n++) {
            int j = i + step;
            while (j >= 0 && (size_t)j < m_rows.size() && !m_rows[j].selectable())
                j += step;
            if (j < 0 || (size_t)j >= m_rows.size())
                break;  // the ends of the list stop the highlight
            i = j;
        }
        m_channelIndex = i;
    } else if (inForum()) {
        m_forumIndex = std::clamp(m_forumIndex + delta, 0, std::max(0, (int)m_forumPosts.size() - 1));
        m_forumScrollPending = true;
    } else {
        moveSpatial(delta > 0 ? 1 : -1);
    }
}

void App::activate()
{
    if (m_pane == Pane::Guilds) {
        // (A) on a server goes straight into its channel list.
        m_pane = Pane::Channels;
        m_channelsEntered = true;
        m_panelFocus = PanelFocus::None;
        rebuildRows();
    } else if (m_pane == Pane::Channels) {
        if (panelFocused()) {
            activatePanel(m_panelFocus);
        } else if (!m_channelsEntered) {
            m_channelsEntered = true;  // into the list: up/down pick a channel
        } else if (m_channelIndex >= 0 && (size_t)m_channelIndex < m_rows.size()) {
            const ChannelRow &row = m_rows[m_channelIndex];
            if (row.voice) {
                Channel *c = m_client.findChannel(row.id);
                if (m_client.voiceCall().channel_id == row.id)
                    ;  // already there
                else if (c && m_client.canJoinVoice(*c))
                    m_client.joinVoice(row.id);
                else
                    toast("You can't join this voice channel.", false);
            } else if (row.selectable()) {
                openChannel(row.id);
                m_pane = Pane::Messages;
            }
        }
    } else if (inForum()) {
        if ((size_t)m_forumIndex < m_forumPosts.size())
            openChannel(m_forumPosts[m_forumIndex]);
    } else if (m_composeFocus) {
        auto items = composeItems();
        if (std::find(items.begin(), items.end(), m_composeSel) != items.end())
            composeActivate(m_composeSel);
        else
            m_composeFocus = false;
    } else if (int sel = selectedIndex(); sel >= 0) {
        auto parts = messageParts((size_t)sel);
        if (m_selPart.kind != PartKind::None && std::find(parts.begin(), parts.end(), m_selPart) != parts.end())
            activatePart();
        else if (revealSpoilers((size_t)sel)) {
            // The first press shows the message's spoilers.
        }
        else if (Channel *here = m_client.findChannel(m_openChannel);
                 m_layout[sel].can_reply && here && m_client.canSend(*here))
            replyWithKeyboard((size_t)sel);
        else if (!m_layout[sel].images.empty())
            openViewer((size_t)sel, 0);
    } else if (!m_imageHits.empty()) {
        // The newest picture on screen.
        const ImageHit &h = m_imageHits.back();
        openViewer(h.layout, h.image);
    } else {
        composeMessage();
    }
}

void App::back()
{
    if (m_videoOpen) {
        closeVideo();
        return;
    }
    if (m_viewerOpen) {
        m_viewerOpen = false;
        return;
    }
    m_composeFocus = false;
    m_selPart = {};
    if (m_pane == Pane::Channels && (panelFocused() || m_channelsEntered)) {
        // Out of the list (or off a button) back to the list as a whole.
        m_panelFocus = PanelFocus::None;
        m_channelsEntered = false;
        return;
    }
    m_panelFocus = PanelFocus::None;
    if (m_pane == Pane::Messages && m_openChannel && (m_openForum || m_threadReturn)) {
        // From a thread back to its forum's posts or the channel it was opened from.
        Snowflake forum = m_openForum, ret = m_threadReturn;
        m_selActive = false;
        if (forum)
            openForum(forum);
        else
            openChannel(ret);
        return;
    }
    if (m_pane == Pane::Messages) {
        m_pane = Pane::Channels;
        m_channelsEntered = false;
    } else if (m_pane == Pane::Channels) {
        m_pane = Pane::Guilds;
    }
}

// --- Pointer input (touch and mouse) ----------------------------------------

constexpr float kGuildItem = 60;

int App::hitGuild(float x, float y) const
{
    if (x >= kGuildBarW || m_screen != Screen::Main || !sidebarShown())
        return -1;
    float local = y - 8 + m_guildScroll;
    if (local < 0)
        return -1;
    int index = (int)(local / kGuildItem);
    int count = (int)const_cast<discord::Client &>(m_client).guilds().size() + 1;
    return index < count ? index : -1;
}

int App::hitChannelRow(float x, float y) const
{
    if (m_screen != Screen::Main || x < kGuildBarW || x >= kGuildBarW + kChannelW || !sidebarShown())
        return -1;
    if (y < kHeaderH || y > Renderer::height() - bottomPanelH())
        return -1;
    float local = y - kHeaderH - 8 + m_channelScroll;
    if (local < 0)
        return -1;
    int index = (int)(local / kRowH);
    if ((size_t)index >= m_rows.size() || !m_rows[index].selectable())
        return -1;
    return index;
}

Rect App::jumpPillRect() const
{
    float x = chatX(), w = Renderer::width() - x;
    float bottom = Renderer::height() - kHintsH - kInputH - m_inputExtraH - (replying() ? kReplyBarH : 0);
    return {x + w / 2 - 80, bottom - 36, 160, 28};
}

bool App::hovering(Rect r) const
{
    return m_mouseMode && r.contains(m_mouseX, m_mouseY);
}

void App::tapAt(float x, float y)
{
    if (m_videoOpen) {
        videoTap(x, y);
        return;
    }
    if (m_viewerOpen) {
        if (viewerSaveRect().contains(x, y))
            saveViewerImage();
        else
            m_viewerOpen = false;
        return;
    }
    if (m_pickerOpen) {
        for (int t = 0; t < 2; t++)
            if (pickerTabRect(t).contains(x, y)) {
                setPickerTab(t);
                return;
            }
        int i = hitPicker(x, y);
        if (i >= 0)
            pickerPick(i);
        else if (y < pickerGridArea().y)
            m_pickerOpen = false;  // tapping the title bar cancels
        return;
    }
    if (m_settingsOpen) {
        if (m_settingsPage != SettingPage::Main && settingsBackRect().contains(x, y)) {
            settingsBack();
            return;
        }
        auto items = settingItems();
        Rect list = settingsListRect();
        for (size_t i = 0; i < items.size(); i++)
            if (items[i].rect.contains(x, y) && list.contains(x, y)) {
                m_settingsIndex = (int)i;
                changeSetting(items[i].row, 0);
                return;
            }
        if (!settingsCardRect().contains(x, y))
            m_settingsOpen = false;
        return;
    }
    if (m_emojiOpen) {
        Rect g = emojiGridRect();
        if (!emojiCardRect().contains(x, y)) {
            m_emojiOpen = false;
        } else if (g.contains(x, y)) {
            for (size_t k = 0; k < m_emojiCells.size(); k++) {
                const Rect &r = m_emojiCells[k].rect;
                if (Rect{g.x + r.x, g.y + r.y - m_emojiScroll, r.w, r.h}.contains(x, y)) {
                    m_emojiIndex = (int)k;
                    emojiInsert((int)k);
                    break;
                }
            }
        } else if (y < g.y) {
            // The search box.
            std::string q = m_emojiQuery;
            if (promptText("Search emoji", "Name or word", q, Kbd::Line, 40)) {
                m_emojiQuery = q;
                m_emojiIndex = 0;
                m_emojiScroll = 0;
                buildEmojiSections();
            }
        }
        return;
    }
    if (m_profileOpen) {
        if (!profileCardRect().contains(x, y))
            m_profileOpen = false;
        return;
    }
    if (m_statusMenuOpen) {
        m_statusMenuOpen = false;
        for (int i = 0; i < 4; i++)
            if (statusMenuItemRect(i).contains(x, y))
                chooseStatus(i);
        return;
    }
    if (m_composeMenuOpen) {
        auto actions = composeActions();
        Rect r = composeMenuRect(actions.size());
        m_composeMenuOpen = false;
        for (size_t i = 0; i < actions.size(); i++) {
            Rect it{r.x + 6, r.y + 6 + i * 44.0f, r.w - 12, 44};
            if (it.contains(x, y))
                composeMenuChoose(actions[i]);
        }
        return;
    }
    if (m_screen == Screen::Main && drawerWanted() && x >= kGuildBarW + kChannelW) {
        m_pane = Pane::Messages;  // a tap beside the sheet puts it away
        return;
    }
    if (m_screen == Screen::Main && !drawerWanted() && sidebarButtonRect().contains(x, y)) {
        if (!m_client.ready())
            return;  // greyed out while connecting
        toggleSidebar();
        return;
    }
    if (m_screen == Screen::Main && m_openChannel) {
        if (hasMessagesBack() && messagesBackRect().contains(x, y)) {
            // Out of a forum post (or thread) to where it was opened from.
            m_pane = Pane::Messages;
            back();
            return;
        }
        if (replying() && cancelReplyRect().contains(x, y)) {
            if (Draft *d = currentDraft())
                d->reply_to = 0;
            return;
        }
        if (m_moreButtonLayout >= 0 && m_moreButton.contains(x, y)) {
            m_pane = Pane::Messages;
            openMessageMenu((size_t)m_moreButtonLayout, m_moreButton);
            return;
        }
        for (const ReactionHit &h : m_reactionHits)
            if (h.rect.contains(x, y)) {
                m_pane = Pane::Messages;
                toggleReaction(h.layout, h.chip);
                return;
            }
        for (const SpoilerHit &h : m_spoilerHits)
            if (h.rect.contains(x, y) && h.layout < m_layout.size()) {
                m_revealed.insert(spoilerKey(m_layout[h.layout], h.spoiler));
                return;
            }
        for (const LinkHit &h : m_linkHits)
            if (h.rect.contains(x, y) && h.layout < m_layout.size() && (size_t)h.link < m_layout[h.layout].links.size()) {
                openLink(m_layout[h.layout].links[h.link]);
                return;
            }
        for (const auto &ah : m_avatarHits)
            if (ah.first.contains(x, y)) {
                openProfile(ah.second);
                return;
            }
        for (const auto &th : m_threadHits)
            if (th.first.contains(x, y) && th.second < m_layout.size()) {
                const MessageLayout &L = m_layout[th.second];
                openThread(L.thread_id, m_openChannel, L.thread_name);
                return;
            }
    }
    if (m_screen == Screen::Main && m_openChannel) {
        for (const ImageHit &h : m_imageHits) {
            if (!h.rect.contains(x, y))
                continue;
            const ImageBlock &img = m_layout[h.layout].images[h.image];
            if (img.spoiler && !m_revealed.count(img.source))
                m_revealed.insert(img.source);
            else
                openViewer(h.layout, h.image);
            return;
        }
    }
    if (m_screen == Screen::Login) {
        if (m_settings.qr_login && qrPanelRect().contains(x, y)) {
            m_remote.refresh();
            return;
        }
        auto items = loginItems();
        for (size_t i = 0; i < items.size(); i++) {
            if (items[i].rect.contains(x, y)) {
                m_loginFocus = (int)i;
                if (items[i].enabled || items[i].field)
                    loginActivate(items[i].action);
                break;
            }
        }
        return;
    }
    for (PanelFocus f : {PanelFocus::Disconnect, PanelFocus::Mute, PanelFocus::Deafen, PanelFocus::Gear,
                         PanelFocus::Status}) {
        if (!sidebarShown())
            break;
        if (f == PanelFocus::Disconnect && !m_client.inVoice())
            continue;
        if (panelButtonRect(f).contains(x, y)) {
            activatePanel(f);
            return;
        }
    }
    if (sidebarShown() && x < kGuildBarW) {
        int index = hitGuild(x, y);
        if (index >= 0) {
            m_guildIndex = index;
            m_pane = Pane::Channels;
            m_channelsEntered = false;
            rebuildRows();
        }
    } else if (sidebarShown() && x < kGuildBarW + kChannelW) {
        int index = hitChannelRow(x, y);
        if (index >= 0) {
            m_channelIndex = index;
            m_pane = Pane::Channels;
            m_panelFocus = PanelFocus::None;
            m_channelsEntered = true;
            activate();
        }
    } else {
        m_pane = Pane::Messages;
        if (m_openChannel && m_msgScroll > 200 && jumpPillRect().contains(x, y)) {
            m_msgScroll = 0;
            m_msgScroller.stop();
        }
        else if (inForum()) {
            for (const auto &h : m_forumHits)
                if (h.first.contains(x, y) && h.second < m_forumPosts.size()) {
                    m_forumIndex = (int)h.second;
                    openChannel(m_forumPosts[h.second]);
                    break;
                }
        }
        else if (m_openChannel && sendButtonRect().contains(x, y))
            sendDraft();
        else if (m_openChannel && micButtonRect().contains(x, y))
            toggleDictation();
        else if (m_openChannel && emojiButtonRect().contains(x, y))
            openEmojiPicker();
        else if (m_openChannel && attachButtonRect().contains(x, y))
            openComposeMenu();
        else if (m_openChannel && currentDraft() && currentDraft()->has_image && removeImageRect().contains(x, y))
            currentDraft()->has_image = false;
        else if (m_openChannel && inputBoxRect().contains(x, y))
            composeMessage();
        else if (m_openChannel)
            // Tapping a message highlights it (showing its Reply button).
            for (const auto &mh : m_messageHits)
                if (mh.first.contains(x, y) && mh.second < m_layout.size()) {
                    m_selActive = true;
                    m_selPart = {};
                    m_composeFocus = false;
                    m_selId = m_layout[mh.second].id;
                    m_selHint = mh.second;
                    break;
                }
    }
}

App::ScrollTarget App::scrollTarget(float start_x)
{
    if (m_settingsOpen)
        return {&m_settingsScroller, &m_settingsScroll, -1};
    if (m_emojiOpen)
        return {&m_emojiScroller, &m_emojiScroll, -1};
    if (m_profileOpen)
        return {&m_profileScroller, &m_profileScroll, -1};
    if (m_pickerOpen)
        return {&m_pickerScroller, &m_pickerScroll, -1};
    const float side = sidebarShown() ? kGuildBarW + kChannelW : 0;
    if (start_x >= side && inForum())
        return {&m_forumScroller, &m_forumScroll, -1};
    if (start_x >= side)
        return {&m_msgScroller, &m_msgScroll, 1};  // distance from the bottom
    if (start_x >= kGuildBarW)
        return {&m_channelScroller, &m_channelScroll, -1};
    return {&m_guildScroller, &m_guildScroll, -1};
}

void App::dragScroll(float start_x, float dy, bool rubber)
{
    ScrollTarget t = scrollTarget(start_x);
    if (rubber && m_dragTarget.scroller && m_dragTarget.scroller != t.scroller)
        return;  // an overlay opened mid-drag: wait for the next press
    t.scroller->drag(*t.pos, dy * t.sign, rubber);
    if (t.pos == &m_msgScroll)
        m_selActive = false;
}

void App::pointerDown(float x, float y)
{
    // Touching a gliding list stops it (and isn't a tap), like iOS.
    ScrollTarget t = scrollTarget(x);
    if (m_dragTarget.scroller && m_dragTarget.scroller != t.scroller)
        m_dragTarget.scroller->release(0);
    m_dragTarget = t;
    m_dragStoppedGlide = t.scroller->moving();
    t.scroller->grab();
    m_dragVelocity.reset();
    m_dragVelocity.add(m_frameTime, y);
}

void App::pointerUp(float start_x, bool dragged)
{
    // The list that was grabbed, even if an overlay opened in between.
    ScrollTarget t = m_dragTarget.scroller ? m_dragTarget : scrollTarget(start_x);
    m_dragTarget = {nullptr, nullptr, 1};
    t.scroller->release(dragged && t.scroller == scrollTarget(start_x).scroller
                            ? m_dragVelocity.velocity(m_frameTime) * t.sign
                            : 0);
}

void App::wheelScroll(float x, float y, float amount)
{
    // amount > 0 scrolls up (towards older messages / the top of a list).
    if (m_screen != Screen::Main)
        return;
    dragScroll(x, amount, false);
}

void App::handleTouch()
{
    if (!m_settings.touch) {
        m_touching = false;
        return;
    }
    HidTouchScreenState state{};
    bool down = hidGetTouchScreenStates(&state, 1) && state.count > 0;
    if (down) {
        float x = (float)state.touches[0].x, y = (float)state.touches[0].y;
        m_mouseMode = false;  // touching the screen hands control back
        if (!m_touching) {
            m_touching = true;
            m_touchDragged = false;
            m_touchStartX = x;
            m_touchStartY = y;
            m_touchLastY = y;
            pointerDown(x, y);
        } else {
            float dy = y - m_touchLastY;
            if (!m_touchDragged && std::fabs(y - m_touchStartY) > 10) {
                // Past the slop: start following from the finger's start,
                // so the content doesn't lag behind it.
                m_touchDragged = true;
                dy = y - m_touchStartY;
            }
            if (m_touchDragged)
                dragScroll(m_touchStartX, dy);
            m_touchLastY = y;
            m_dragVelocity.add(m_frameTime, y);
        }
        return;
    }
    if (!m_touching)
        return;
    m_touching = false;
    pointerUp(m_touchStartX, m_touchDragged);
    if (!m_touchDragged && !m_dragStoppedGlide)
        tapAt(m_touchStartX, m_touchStartY);
}

u64 App::handlePointer()
{
#if defined(__SWITCH2__)
    if (!m_pointerReady)
        return 0;
    if (!m_settings.mouse) {
        m_mouseMode = false;
        return 0;
    }
    padPointerUpdate(&m_pointer, &m_pad);
    if (!m_pointer.active) {
        m_mouseMode = false;
        return 0;
    }
    // libounce follows whichever Joy-Con moved last, so a thumb brushing the
    // other one's sensor would take the cursor. Only the chosen one counts:
    // its frames are dropped, and the pointer comes back when ours moves.
    const MouseHand hand = m_settings.mouse_hand;
    if ((hand == MouseHand::Right && m_pointer.side != PadPointerSide_Right) ||
        (hand == MouseHand::Left && m_pointer.side != PadPointerSide_Left)) {
        if (!m_mouseMode) {
            m_mouseTravel = 0;
            return 0;
        }
        if (m_frameTime - m_mouseActiveAt > kMouseIdleMs) {
            m_mouseMode = false;
            logf("app: mouse mode off (idle)");
            return 0;
        }
        return m_mouseSide == PadPointerSide_Left ? kLeftMouseButtons : kRightMouseButtons;
    }
    float moved = (float)(std::abs(m_pointer.delta_x) + std::abs(m_pointer.delta_y));

    if (!m_mouseMode) {
        // The pointer is "active" whenever a Joy-Con 2 is attached, and its
        // buttons fire during normal play too. Only optical movement means
        // the Joy-Con is on a surface being used as a mouse.
        if (moved > 0) {
            if (m_frameTime - m_mouseMovedAt > 400)
                m_mouseTravel = 0;
            m_mouseTravel += moved;
            m_mouseMovedAt = m_frameTime;
        }
        if (m_mouseTravel < kMouseEngageTravel)
            return 0;
        m_mouseMode = true;
        m_mouseTravel = 0;
        m_mouseActiveAt = m_frameTime;
        m_mouseDown = false;
        logf("app: mouse mode on (%s Joy-Con)", m_pointer.side == PadPointerSide_Left ? "left" : "right");
    }

    m_mouseSide = m_pointer.side;
    m_mouseX = std::clamp((float)m_pointer.x, 0.0f, Renderer::width() - 1);
    m_mouseY = std::clamp((float)m_pointer.y, 0.0f, Renderer::height() - 1);
    u32 held = padPointerGetButtons(&m_pointer);
    u32 pressed = padPointerGetButtonsDown(&m_pointer);
    u32 released = padPointerGetButtonsUp(&m_pointer);
    if (moved > 0 || m_pointer.wheel_delta_y != 0 || pressed || released || held)
        m_mouseActiveAt = m_frameTime;
    if (m_frameTime - m_mouseActiveAt > kMouseIdleMs) {
        m_mouseMode = false;
        logf("app: mouse mode off (idle)");
        return 0;
    }

    // The mouse Joy-Con's stick scrolls, faster the further it's pushed: a
    // dead zone, then a curve so a light push creeps. Nmouse also turns the
    // stick into big wheel steps; those are only used if the stick's own
    // position never comes through, since inside the dead zone (a light
    // tilt, or letting go of a full push) they'd lurch the list.
    HidAnalogStickState stick = padGetStickPos(&m_pad, m_mouseSide == PadPointerSide_Left ? 0 : 1);
    float push = std::min(1.0f, std::abs(stick.y) / 32767.0f);
    if (push > 0.05f && !m_mouseStickSeen) {
        m_mouseStickSeen = true;
        logf("app: scrolling with the mouse Joy-Con's stick position");
    }
    if (push > kStickDeadZone) {
        float t = (push - kStickDeadZone) / (1.0f - kStickDeadZone);
        float speed = kStickScrollMin + (kStickScrollMax - kStickScrollMin) * t * t;  // px/s
        wheelScroll(m_mouseX, m_mouseY, (stick.y > 0 ? 1.0f : -1.0f) * speed * m_frameDt);
        m_mouseActiveAt = m_frameTime;
    } else if (m_pointer.wheel_delta_y != 0 && !m_mouseStickSeen) {
        static uint64_t s_lastWheelLog;
        if (m_frameTime - s_lastWheelLog > 1000) {
            logf("app: mouse wheel_delta_y=%d", m_pointer.wheel_delta_y);
            s_lastWheelLog = m_frameTime;
        }
        wheelScroll(m_mouseX, m_mouseY, m_pointer.wheel_delta_y * kMouseWheelStep);
    }

    // Left button: click, or hold and drag to scroll.
    if (pressed & HidMouseButton_Left) {
        m_mouseDown = true;
        m_mouseDragged = false;
        m_mouseStartX = m_mouseX;
        m_mouseStartY = m_mouseLastY = m_mouseY;
        pointerDown(m_mouseX, m_mouseY);
    }
    if (m_mouseDown && (held & HidMouseButton_Left)) {
        float dy = m_mouseY - m_mouseLastY;
        if (!m_mouseDragged && std::fabs(m_mouseY - m_mouseStartY) > 12) {
            m_mouseDragged = true;
            dy = m_mouseY - m_mouseStartY;
        }
        if (m_mouseDragged)
            dragScroll(m_mouseStartX, dy);
        m_mouseLastY = m_mouseY;
        m_dragVelocity.add(m_frameTime, m_mouseY);
    }
    if (m_mouseDown && (released & HidMouseButton_Left)) {
        m_mouseDown = false;
        pointerUp(m_mouseStartX, m_mouseDragged);
        if (!m_mouseDragged && !m_dragStoppedGlide)
            tapAt(m_mouseX, m_mouseY);
    }
    if (pressed & HidMouseButton_Right)
        back();

    // Ignore the mouse Joy-Con's own shoulders and stick as pad input; the
    // other Joy-Con keeps working normally.
    return m_mouseSide == PadPointerSide_Left ? kLeftMouseButtons : kRightMouseButtons;
#else
    return 0;
#endif
}

void App::drawCursor()
{
    if (!m_mouseMode)
        return;
    float x = m_mouseX, y = m_mouseY;
    const Color outline(0, 0, 0, 200), fill(255, 255, 255);
    // Arrow: a triangle body and a short tail, outlined in black.
    m_r.fillTriangle(x - 1.5f, y - 2.5f, x - 1.5f, y + 19.5f, x + 14.5f, y + 13.5f, outline);
    m_r.fillTriangle(x + 3.0f, y + 12.0f, x + 7.5f, y + 22.0f, x + 11.5f, y + 20.0f, outline);
    m_r.fillTriangle(x + 3.0f, y + 12.0f, x + 11.5f, y + 20.0f, x + 7.5f, y + 10.0f, outline);
    m_r.fillTriangle(x, y, x, y + 16.5f, x + 11.5f, y + 12.0f, fill);
    m_r.fillTriangle(x + 4.5f, y + 12.5f, x + 8.0f, y + 20.0f, x + 9.8f, y + 19.0f, fill);
    m_r.fillTriangle(x + 4.5f, y + 12.5f, x + 9.8f, y + 19.0f, x + 6.8f, y + 11.5f, fill);
}

// --- USB keyboard --------------------------------------------------------------

bool App::keyboardCanType() const
{
    if (m_screen != Screen::Main || !m_openChannel || inForum() || m_videoOpen || m_viewerOpen || m_pickerOpen ||
        m_emojiOpen || m_profileOpen || m_composeMenuOpen || m_settingsOpen || m_statusMenuOpen)
        return false;
    Channel *ch = const_cast<discord::Client &>(m_client).findChannel(m_openChannel);
    return ch && const_cast<discord::Client &>(m_client).canSend(*ch);
}

void App::stopKeyboardTyping()
{
    m_kbdTyping = false;
    m_inputExtraH = 0;
}

void App::handleKeyboard()
{
    // Typing stops when something else takes over: another channel, an
    // overlay, or the controller moving off the text box.
    if (m_kbdTyping && (!keyboardCanType() || m_openChannel != m_kbdChannel || m_pane != Pane::Messages ||
                        !m_composeFocus || m_composeSel != ComposeItem::Text))
        stopKeyboardTyping();

    HidKeyboardState st{};
    if (!hidGetKeyboardStates(&st, 1))
        return;
    uint64_t now = m_frameTime;
    int pressed[16];
    int count = 0;
    for (int k = 4; k < 232; k++) {
        bool down = hidKeyboardStateGetKey(&st, (HidKeyboardKey)k);
        bool was = (m_kbdKeys[k / 64] >> (k % 64)) & 1;
        if (down && !was && count < 16 && !(k >= 224 && k <= 231))
            pressed[count++] = k;
    }
    bool repeat_held = m_kbdRepeatKey && hidKeyboardStateGetKey(&st, (HidKeyboardKey)m_kbdRepeatKey);
    for (int i = 0; i < 4; i++)
        m_kbdKeys[i] = st.keys[i];
    if (count && !m_kbdLogged) {
        m_kbdLogged = true;
        logf("app: USB keyboard input (key %d)", pressed[0]);
    }
    // A held key repeats, like on a computer: the newest key pressed, after
    // a pause, then quickly. (Its "held" state is checked before this frame's
    // presses, which start a new repeat of their own.)
    if (count) {
        for (int i = 0; i < count; i++)
            keyboardKey(pressed[i], st.modifiers);
        m_kbdRepeatKey = pressed[count - 1];
        m_kbdRepeatAt = now + kKeyRepeatDelayMs;
    } else if (repeat_held) {
        // Catch up if a frame ran long, but never more than a few at once.
        for (int n = 0; now >= m_kbdRepeatAt && n < 4; n++) {
            keyboardKey(m_kbdRepeatKey, st.modifiers);
            m_kbdRepeatAt += kKeyRepeatMs;
        }
        if (now >= m_kbdRepeatAt)
            m_kbdRepeatAt = now + kKeyRepeatMs;
    } else {
        m_kbdRepeatKey = 0;
    }
}

void App::keyboardKey(int key, uint64_t mods)
{
    const bool shift = mods & HidKeyboardModifier_Shift, ctrl = mods & HidKeyboardModifier_Control;
    const bool caps = mods & HidKeyboardModifier_CapsLock;
    char c = ctrl ? 0 : keymap::usChar(key, shift, caps);
    if (!m_kbdTyping) {
        // The first key that types something starts typing in the box.
        if (!c || !keyboardCanType())
            return;
        m_kbdTyping = true;
        m_kbdChannel = m_openChannel;
        m_pane = Pane::Messages;
        m_composeFocus = true;
        m_composeSel = ComposeItem::Text;
        m_caret = m_drafts[m_openChannel].text.size();
    }
    std::string &text = m_drafts[m_openChannel].text;
    m_caret = std::min(m_caret, text.size());
    m_caretMovedAt = m_frameTime;
    auto prev = [&](size_t i) {
        if (i == 0)
            return i;
        i--;
        while (i > 0 && ((unsigned char)text[i] & 0xC0) == 0x80)
            i--;
        return i;
    };
    auto next = [&](size_t i) {
        if (i >= text.size())
            return text.size();
        i++;
        while (i < text.size() && ((unsigned char)text[i] & 0xC0) == 0x80)
            i++;
        return i;
    };
    // Word jumps (Ctrl): over spaces, then over the word.
    auto wordLeft = [&](size_t i) {
        while (i > 0 && (text[i - 1] == ' ' || text[i - 1] == '\n'))
            i--;
        while (i > 0 && text[i - 1] != ' ' && text[i - 1] != '\n')
            i = prev(i);
        return i;
    };
    auto wordRight = [&](size_t i) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\n'))
            i++;
        while (i < text.size() && text[i] != ' ' && text[i] != '\n')
            i = next(i);
        return i;
    };
    auto measure = [&](size_t a, size_t b) {
        return m_r.measureText(discord::emotesAsText(text.substr(a, b - a)), 16);
    };
    bool typed = false;
    const float keep_x = m_caretX;
    m_caretX = -1;  // only Up/Down keep it
    switch (key) {
    case HidKeyboardKey_UpArrow:
    case HidKeyboardKey_DownArrow: {
        // To the line above or below, as near the same x as it has; past
        // the first or last line, to the start or end.
        if (m_kbdLines.empty())
            break;
        size_t li = 0;
        for (size_t i = 0; i < m_kbdLines.size(); i++)
            if (m_caret >= m_kbdLines[i].first && m_caret <= m_kbdLines[i].second)
                li = i;
        size_t ls = std::min(m_kbdLines[li].first, m_caret);
        float x = keep_x >= 0 ? keep_x : measure(ls, m_caret);
        bool up = key == HidKeyboardKey_UpArrow;
        if (up && li == 0) {
            m_caret = 0;
        } else if (!up && li + 1 >= m_kbdLines.size()) {
            m_caret = text.size();
        } else {
            auto [s, e] = m_kbdLines[up ? li - 1 : li + 1];
            s = std::min(s, text.size());
            e = std::min(e, text.size());
            // A wrapped line's trailing space belongs to it, but the caret
            // shouldn't land after it (that's the next line's start).
            size_t last = e;
            if (last > s && last < text.size() && text[last - 1] == ' ' && text[last] != '\n')
                last--;
            size_t best = s;
            float best_d = x;
            for (size_t i = s; i <= last;) {
                float d = std::fabs(measure(s, i) - x);
                if (d < best_d) {
                    best_d = d;
                    best = i;
                }
                if (i == last)
                    break;
                i = next(i);
            }
            m_caret = best;
        }
        m_caretX = x;
        break;
    }
    case HidKeyboardKey_Return:
    case HidKeyboardKey_NumPadEnter:
        if (shift) {
            text.insert(m_caret, 1, '\n');
            m_caret++;
            typed = true;
        } else {
            sendDraft();
            if (m_drafts.find(m_openChannel) == m_drafts.end())
                m_caret = 0;  // sent
            return;
        }
        break;
    case HidKeyboardKey_Escape:
        stopKeyboardTyping();
        m_composeFocus = false;
        return;
    case HidKeyboardKey_Backspace: {
        size_t from = ctrl ? wordLeft(m_caret) : prev(m_caret);
        text.erase(from, m_caret - from);
        m_caret = from;
        break;
    }
    case HidKeyboardKey_Delete: {
        size_t to = ctrl ? wordRight(m_caret) : next(m_caret);
        text.erase(m_caret, to - m_caret);
        break;
    }
    case HidKeyboardKey_LeftArrow: m_caret = ctrl ? wordLeft(m_caret) : prev(m_caret); break;
    case HidKeyboardKey_RightArrow: m_caret = ctrl ? wordRight(m_caret) : next(m_caret); break;
    case HidKeyboardKey_Home: {
        size_t nl = m_caret ? text.rfind('\n', m_caret - 1) : std::string::npos;
        m_caret = ctrl || nl == std::string::npos ? 0 : nl + 1;
        break;
    }
    case HidKeyboardKey_End: {
        size_t nl = text.find('\n', m_caret);
        m_caret = ctrl || nl == std::string::npos ? text.size() : nl;
        break;
    }
    default:
        if (c && text.size() < 4000) {
            text.insert(m_caret, 1, c);
            m_caret++;
            typed = true;
        }
        break;
    }
    if (typed)
        m_client.sendTyping(m_openChannel);
}

// --- Sidebar -------------------------------------------------------------------

bool App::sidebarCollapsed() const { return m_settings.sidebar_collapsed; }

bool App::drawerWanted() const
{
    // Not while connecting or reopening the last channel: the focus starts
    // on the server list then, and would bring the sheet in for a moment.
    return sidebarCollapsed() && m_screen == Screen::Main && m_pane != Pane::Messages && m_client.ready() &&
           !m_restorePending;
}

bool App::sidebarShown() const { return !sidebarCollapsed() || drawerWanted(); }

float App::chatX() const { return sidebarCollapsed() ? 0 : kGuildBarW + kChannelW; }

Rect App::sidebarButtonRect() const { return {chatX() + 8, 4, 40, 40}; }

void App::toggleSidebar()
{
    m_settings.sidebar_collapsed = !m_settings.sidebar_collapsed;
    if (!m_settings.save())
        logf("app: couldn't save settings");
    if (m_settings.sidebar_collapsed)
        m_pane = Pane::Messages;
    m_layoutVersion = ~0u;  // the chat changed width
    logf("app: sidebar %s", m_settings.sidebar_collapsed ? "collapsed" : "pinned");
}

void App::drawSidebarButton()
{
    // Three bars, like Discord's.
    Rect b = sidebarButtonRect();
    const bool ready = m_client.ready();  // greyed out while connecting
    const bool hot = ready && hovering(b);
    if (hot)
        m_r.fillRoundRect(b, 8, col::hover);
    Color c = !ready ? col::faint : hot ? col::bright : col::text;
    for (int i = 0; i < 3; i++)
        m_r.fillRoundRect({b.x + 10, b.y + 12 + i * 7.0f, 20, 2.5f}, 1.25f, c);
}

void App::drawLoading()
{
    const float W = Renderer::width(), H = Renderer::height();
    // A soft band of light sweeps across every placeholder, top-left to
    // bottom-right, every 1.6 s.
    const float sweep = (float)(m_frameTime % 1600) / 1600.0f;
    const float band = -400 + sweep * (W + H * 0.5f + 800);
    auto shade = [&](float x, float y) {
        float d = x + y * 0.5f - band;
        float k = std::exp(-(d * d) / (2 * 150.0f * 150.0f));
        auto mix = [&](uint8_t a, uint8_t b) { return (uint8_t)(a + (b - a) * 0.3f * k); };
        Color a = col::bg_input, b = col::faint;
        return Color(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b));
    };
    auto bar = [&](float x, float y, float w, float h) {
        m_r.fillRoundRect({x, y, w, h}, h / 2, shade(x + w / 2, y));
    };
    auto dot = [&](float cx, float cy, float r) { m_r.fillCircle(cx, cy, r, shade(cx, cy)); };
    // The same "random" widths every frame.
    auto rnd = [](int i) {
        float v = std::sin(i * 12.9898f) * 43758.5453f;
        return v - std::floor(v);
    };

    if (!sidebarCollapsed()) {
        m_r.fillRect({0, 0, kGuildBarW, H}, col::bg_guilds);
        for (int i = 0; 14 + i * 60.0f + 48 < H; i++) {
            const float gy = 14 + i * 60.0f;
            m_r.fillShape({kGuildBarW / 2 - 24, gy, 48, 48}, Shape::Squircle, shade(kGuildBarW / 2, gy + 24));
            if (i == 0)
                m_r.fillRect({18, 14 + 60.0f - 6, kGuildBarW - 36, 2}, col::bg_input);  // under Home
        }
        const float lx = kGuildBarW, lh = H - bottomPanelH();
        m_r.fillRect({lx, 0, kChannelW, lh}, col::bg_channels);
        bar(lx + 16, 17, 130, 14);  // the server's name
        m_r.fillRect({lx, kHeaderH - 1, kChannelW, 1}, col::bg_guilds);
        float y = kHeaderH + 18;
        for (int i = 0; y + 20 < lh; i++) {
            if (i % 6 == 0) {
                bar(lx + 14, y + 4, 60 + 50 * rnd(i), 9);  // a category
                y += 30;
                continue;
            }
            bar(lx + 16, y + 6, 16, 16);
            bar(lx + 42, y + 8, (kChannelW - 70) * (0.35f + 0.5f * rnd(i)), 12);
            y += kRowH;
        }
        const float py = H - kUserPanelH;
        m_r.fillRect({lx, py, kChannelW, kUserPanelH}, col::bg_panel);
        dot(lx + 28, py + kUserPanelH / 2, 16);
        bar(lx + 52, py + kUserPanelH / 2 - 12, 90, 11);
        bar(lx + 52, py + kUserPanelH / 2 + 4, 56, 9);
    }

    const float cx = chatX(), cw = W - cx;
    const float bottom = H - kHintsH - kInputH;
    m_r.fillRect({cx, kHeaderH, cw, bottom - kHeaderH}, col::bg_messages);
    Rect b = sidebarButtonRect();
    bar(b.x + b.w + 12, 17, 150, 14);  // the channel's name
    float y = kHeaderH + 20;
    for (int i = 0;; i++) {
        int lines = 1 + (int)(rnd(i + 40) * 3);
        float h = 26 + lines * 22;
        if (y + h > bottom - 12)
            break;
        dot(cx + 36, y + 20, 20);
        bar(cx + 72, y + 4, 80 + 70 * rnd(i + 80), 13);
        bar(cx + 72 + 80 + 70 * rnd(i + 80) + 10, y + 6, 46, 9);  // the time
        for (int j = 0; j < lines; j++)
            bar(cx + 72, y + 30 + j * 22, (cw - 120) * (0.3f + 0.65f * rnd(i * 7 + j)), 12);
        y += h + 22;
    }
    m_r.fillRect({cx, bottom, cw, kInputH}, col::bg_messages);
    m_r.fillRoundRect({cx + 16, bottom + 4, cw - 32, kInputBoxH}, 8, shade(cx + cw / 2, bottom));
}

void App::handleInput()
{
    padUpdate(&m_pad);
    u64 down = padGetButtonsDown(&m_pad);
    u64 held = padGetButtons(&m_pad);

    u64 ignore = handlePointer();
    down &= ~ignore;
    held &= ~ignore;
    // D-pad navigation hands control back to the focus-based UI.
    if (m_mouseMode && (down & (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right))) {
        m_mouseMode = false;
        logf("app: mouse mode off (d-pad)");
    }

    if (down & HidNpadButton_Plus) {
        m_quit = true;
        return;
    }

    handleTouch();

    if (m_screen == Screen::Login) {
        handleLoginInput(down);
        return;
    }
    handleKeyboard();
    if (m_videoOpen) {
        handleVideoInput(down);
        return;
    }
    if (m_viewerOpen) {
        handleViewerInput(down);
        return;
    }
    if (m_pickerOpen) {
        handlePickerInput(down, held);
        return;
    }
    if (m_emojiOpen) {
        handleEmojiInput(down);
        return;
    }
    if (m_profileOpen) {
        if (down & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_X))
            m_profileOpen = false;
        // Scrolling: d-pad/left stick in steps, ZL/ZR by pages, the right
        // stick smoothly.
        const float before = m_profileScroll;
        if (held & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) {
            if (!(held & m_repeatKey) || m_frameTime >= m_repeatAt) {
                m_profileScroll += (held & HidNpadButton_AnyUp) ? -48.0f : 48.0f;
                m_repeatAt = m_frameTime + ((held & m_repeatKey) ? 60 : 300);
                m_repeatKey = held & (HidNpadButton_AnyUp | HidNpadButton_AnyDown);
            }
        } else {
            m_repeatKey = 0;
        }
        if (down & HidNpadButton_ZL)
            m_profileScroll -= 400;
        if (down & HidNpadButton_ZR)
            m_profileScroll += 400;
        HidAnalogStickState rs = padGetStickPos(&m_pad, 1);
        if (!(ignore & HidNpadButton_StickR) && std::abs(rs.y) > 6000)
            m_profileScroll -= rs.y / 32767.0f * 14;
        if (m_profileScroll != before) {
            // Controller scrolling stops at the ends (no rubber band).
            float max = std::max(0.0f, m_profileContentH - (profileCardRect().h - 36));
            m_profileScroll = std::clamp(m_profileScroll, std::min(before, 0.0f), std::max(before, max));
            m_profileScroller.stop();
        }
        return;
    }
    if (m_statusMenuOpen) {
        handleStatusMenuInput(down);
        return;
    }
    if (dictating() && handleDictationInput(down))
        return;
    if (m_composeMenuOpen) {
        handleComposeMenuInput(down);
        return;
    }
    if (m_settingsOpen) {
        handleSettingsInput(down);
        return;
    }

    // A rejected session sends us back to the login screen.
    if (m_client.status() == discord::GatewayStatus::AuthFailed) {
        logOut("Your session has ended. Log in again.");
        return;
    }

    if (down & HidNpadButton_Minus) {
        openSettings();
        return;
    }
    if (m_pane != Pane::Channels) {
        m_panelFocus = PanelFocus::None;
        m_channelsEntered = false;
    }
    if (m_pane == Pane::Channels && m_panelFocus == PanelFocus::Disconnect && !m_client.inVoice())
        m_panelFocus = PanelFocus::Status;
    // Left stick click: mute or unmute, from anywhere.
    if (down & HidNpadButton_StickL)
        activatePanel(PanelFocus::Mute);
    if (m_pane != Pane::Messages)
        m_composeFocus = false;

    // Up/down with key repeat.
    u64 dir = held & kRepeatKeys;
    int delta = 0;
    if (dir) {
        if (dir != m_repeatKey) {
            m_repeatKey = dir;
            m_repeatAt = m_frameTime + 350;
            delta = (dir & HidNpadButton_AnyUp) ? -1 : 1;
        } else if (m_frameTime >= m_repeatAt) {
            m_repeatAt = m_frameTime + (m_pane == Pane::Messages ? 90 : 70);
            delta = (dir & HidNpadButton_AnyUp) ? -1 : 1;
        }
    } else {
        m_repeatKey = 0;
    }
    if (delta)
        moveSelection(delta);

    // Left/right: in chat, move between the parts of the highlighted message
    // (avatar, Reply, images, reactions) or along the text box row; past
    // the left end they go back to the channel list.
    const u64 right = HidNpadButton_Right | HidNpadButton_StickLRight;
    const u64 left = HidNpadButton_Left | HidNpadButton_StickLLeft;
    if (down & right) {
        if (m_pane == Pane::Guilds) {
            activate();
            m_channelsEntered = false;  // Right stops at the channel list as a whole
        } else if (m_pane == Pane::Channels && panelFocused()) {
            if (m_panelFocus == PanelFocus::Status)
                m_panelFocus = PanelFocus::Mute;
            else if (m_panelFocus == PanelFocus::Mute)
                m_panelFocus = PanelFocus::Deafen;
            else if (m_panelFocus == PanelFocus::Deafen)
                m_panelFocus = PanelFocus::Gear;
        } else if (m_pane == Pane::Channels && (m_openChannel || inForum()))
            m_pane = Pane::Messages;
        else if (m_pane == Pane::Messages && m_composeFocus)
            stepCompose(1);
        else if (m_pane == Pane::Messages && selectedIndex() >= 0)
            stepPart(1);
    }
    if (down & left) {
        bool moved = false;
        if (m_pane == Pane::Channels && (m_panelFocus == PanelFocus::Mute || m_panelFocus == PanelFocus::Deafen ||
                                         m_panelFocus == PanelFocus::Gear)) {
            m_panelFocus = m_panelFocus == PanelFocus::Gear     ? PanelFocus::Deafen
                           : m_panelFocus == PanelFocus::Deafen ? PanelFocus::Mute
                                                                : PanelFocus::Status;
            moved = true;
        } else if (m_pane == Pane::Channels && (m_channelsEntered || panelFocused())) {
            // Left of the channel column: the server list.
            m_panelFocus = PanelFocus::None;
            m_channelsEntered = false;
            m_pane = Pane::Guilds;
            moved = true;
        } else if (m_pane == Pane::Messages && m_composeFocus)
            moved = stepCompose(-1);
        else if (m_pane == Pane::Messages && selectedIndex() >= 0)
            moved = stepPart(-1);
        if (!moved)
            back();
    }
    if (down & HidNpadButton_A)
        activate();
    if (down & HidNpadButton_B)
        back();
    if (down & HidNpadButton_X && m_pane != Pane::Guilds) {
        int sel = selectedIndex();
        if (m_pane == Pane::Messages && !m_composeFocus && sel >= 0) {
            // Out of its "..." button (drawn on the highlighted message), or
            // where that button would be.
            Rect anchor{Renderer::width() - 36 - 16, kHeaderH + 8, 36, 26};
            if (m_moreButtonLayout == sel)
                anchor = m_moreButton;
            else
                for (const auto &mh : m_messageHits)
                    if (mh.second == (size_t)sel)
                        anchor = {mh.first.x + mh.first.w - 36 - 16, mh.first.y + 4, 36, 26};
            openMessageMenu((size_t)sel, anchor);
        } else {
            openComposeMenu();
        }
    }
    if (down & HidNpadButton_Y && m_openChannel)
        sendDraft();
    // L/R jump between servers from anywhere.
    if (down & (HidNpadButton_L | HidNpadButton_R)) {
        int count = (int)m_client.guilds().size() + 1;
        m_guildIndex = std::clamp(m_guildIndex + ((down & HidNpadButton_R) ? 1 : -1), 0, count - 1);
        if (m_pane == Pane::Messages)
            m_pane = Pane::Channels;
    }
    // ZL/ZR page through messages; the right stick moves the highlight,
    // faster the further it's pushed.
    if (m_openChannel) {
        if (down & (HidNpadButton_ZL | HidNpadButton_ZR)) {
            // About a screenful of messages.
            int sel = selectedIndex();
            int from = sel >= 0 ? sel : (int)m_layout.size();
            int dir = (down & HidNpadButton_ZL) ? -1 : 1;
            float covered = 0;
            int n = 0;
            for (int i = from + dir; i >= 0 && i < (int)m_layout.size() && covered < 400; i += dir, n++)
                covered += m_layout[i].height;
            if (dir > 0 && from + n >= (int)m_layout.size() - 1)
                clearMessageSelection();
            else if (n)
                moveMessageSelection(dir * n + (sel < 0 ? dir : 0));
        }
        HidAnalogStickState rs = padGetStickPos(&m_pad, 1);
        bool rs_is_wheel = (ignore & HidNpadButton_StickR) != 0;
        float push = std::abs(rs.y) / 32767.0f;
        if (!rs_is_wheel && m_pane == Pane::Messages && push > 0.25f) {
            if (m_frameTime >= m_stickRepeatAt) {
                moveMessageSelection(rs.y > 0 ? -1 : 1);
                m_stickRepeatAt = m_frameTime + (uint64_t)(260 - 220 * std::min(1.0f, (push - 0.25f) / 0.7f));
            }
        } else {
            m_stickRepeatAt = 0;
        }
        // Right stick click: clears the highlight, or with none, dictates.
        if (down & HidNpadButton_StickR) {
            if (m_selActive)
                clearMessageSelection();
            else
                toggleDictation();
        }
    }
}

// --- Frame -----------------------------------------------------------------

bool App::frame()
{
    {
        uint64_t now = nowMs();
        // Back from sleep (the hook, or a long gap between frames): the
        // gateway socket is stale, so reconnect now instead of waiting for
        // the heartbeat to notice.
        if (m_woke || (m_frameTime && now - m_frameTime > 15000)) {
            logf("app: resumed after %llu ms", (unsigned long long)(m_frameTime ? now - m_frameTime : 0));
            m_client.reconnectNow();
        }
        m_woke = false;
        m_frameDt = m_frameTime ? std::clamp((now - m_frameTime) / 1000.0f, 0.0f, 0.1f) : 1 / 60.0f;
        m_frameTime = now;
    }
    m_client.update();
    if (uint32_t n = m_client.connectionCount(); n != m_seenConnections) {
        bool first = m_seenConnections == 0;
        m_seenConnections = n;
        if (!first && !m_restorePending)
            refreshAfterReconnect();
    }
    if (m_restorePending && m_client.ready())
        restorePlace();
    trackPlace();
    m_auth.update();
    {
        std::string msg;
        bool ok = true;
        while (m_saver.takeResult(msg, ok))
            toast(msg, ok);
    }
    if (m_settings.qr_login && m_screen == Screen::Login) {
        if (!m_remoteStarted) {
            m_remote.start();
            m_remoteStarted = true;
        }
        std::string token;
        if (m_remote.takeToken(token)) {
            logf("app: logged in with a QR code");
            finishLogin(token);
        }
    }
    m_images.update();
    updateVideo();
    updateDictation();
    updateBoost();
    handleInput();
    if (m_quit)
        return false;

    m_r.beginFrame(col::bg_messages);
    if (m_screen == Screen::Login)
        drawLogin();
    else
        drawMain();
    drawCursor();
    m_r.endFrame();
    return true;
}

void App::drawLogin()
{
    const float W = Renderer::width(), H = Renderer::height();
    m_r.fillRect({0, 0, W, H}, col::bg_guilds);
    Rect card = loginCard(m_settings.qr_login);
    m_r.fillRoundRect(card, 10, col::bg_card);

    const float formCx = card.x + 48 + kLoginFormW / 2;
    float y = card.y + 30;
    const char *title = m_loginStep == LoginStep::Mfa ? "Two-factor authentication" : "Welcome back!";
    m_r.drawText(formCx - m_r.measureText(title, 28) / 2, y, title, 28, col::bright);
    y += 46;
    const char *sub = m_loginStep == LoginStep::Mfa ? "Confirm it's you to finish logging in."
                                                    : "Log in to Discord with OunceCord.";
    m_r.drawText(formCx - m_r.measureText(sub, kTextSize) / 2, y, sub, kTextSize, col::muted);
    if (m_settings.qr_login)
        drawQrPanel(qrPanelRect());

    auto items = loginItems();
    m_loginFocus = std::clamp(m_loginFocus, 0, (int)items.size() - 1);
    float bottom = y;
    for (size_t i = 0; i < items.size(); i++) {
        const LoginItem &it = items[i];
        bool focused = (int)i == m_loginFocus && !m_mouseMode;
        bool hover = hovering(it.rect);
        Rect r = it.rect;
        if (it.field) {
            m_r.drawText(r.x, r.y - 20, it.label, 12, col::muted);
            m_r.fillRoundRect(r, 4, hover ? col::hover : col::bg_guilds);
            if (focused)
                drawFocusRing(r, 4);
            std::string value = it.value.empty() ? "Press (A) to type" : it.value;
            value = m_r.ellipsize(value, kTextSize, r.w - 28);
            m_r.drawText(r.x + 14, r.y + r.h / 2 - 11, value, kTextSize, it.value.empty() ? col::faint : col::text);
        } else {
            Color bg = it.primary ? (hover ? col::accent_hover : col::accent) : (hover ? col::selected : col::bg_input);
            if (!it.enabled)
                bg = Color(bg.r, bg.g, bg.b, 110);
            m_r.fillRoundRect(r, 4, bg);
            if (focused)
                drawFocusRing(r, 4);
            m_r.drawText(r.x + r.w / 2 - m_r.measureText(it.label, 17) / 2, r.y + r.h / 2 - 11, it.label, 17,
                         !it.enabled ? col::muted : it.primary ? col::on_accent : col::text);
        }
        bottom = r.y + r.h;
    }

    // Status line(s) under the form.
    y = bottom + 16;
    const std::string &msg = !m_loginError.empty() ? m_loginError : m_loginInfo;
    if (!msg.empty()) {
        Color c = !m_loginError.empty() ? col::danger : col::muted;
        for (const auto &line : m_r.wrapText(msg, kSmallSize, kLoginFormW)) {
            m_r.drawText(formCx - m_r.measureText(line, kSmallSize) / 2, y, line, kSmallSize, c);
            y += 19;
        }
    }

    y = card.y + card.h - 44;
    const char *warn1 = "Third-party clients break Discord's Terms of Service.";
    const char *warn2 = "Your account could be banned. Your session is saved on the SD card.";
    m_r.drawText(W / 2 - m_r.measureText(warn1, 13) / 2, y, warn1, 13, col::faint);
    m_r.drawText(W / 2 - m_r.measureText(warn2, 13) / 2, y + 18, warn2, 13, col::faint);

    discord::RemoteAuth::Phase qp = m_remote.snapshot().phase;
    bool stale = qp == discord::RemoteAuth::Phase::Expired || qp == discord::RemoteAuth::Phase::Failed;
    std::string hint = m_mouseMode ? "Click to select    (+) Exit"
                       : m_loginStep == LoginStep::Mfa ? "(A) Select    (B) Back    (+) Exit"
                                                       : "(A) Select    (+) Exit";
    if (m_settings.qr_login && stale && !m_mouseMode)
        hint = "(Y) New QR code    " + hint;
    m_r.drawText(W - 24 - m_r.measureText(hint, kSmallSize), H - 32, hint, kSmallSize, col::muted);
}

Rect App::qrPanelRect() const
{
    Rect card = loginCard(m_settings.qr_login);
    float x = card.x + 48 + kLoginFormW + 40;
    return {x, card.y + 30, card.x + card.w - 40 - x, 340};
}

void App::drawQrPanel(Rect area)
{
    using Phase = discord::RemoteAuth::Phase;
    discord::RemoteAuth::Snapshot snap = m_remote.snapshot();
    const float cx = area.x + area.w / 2;
    const float box = 220;
    Rect qr_box{cx - box / 2, area.y + 6, box, box};
    float text_y = qr_box.y + box + 22;

    auto centered = [&](const std::string &text, float size, Color c) {
        for (const auto &line : m_r.wrapText(text, size, area.w)) {
            m_r.drawText(cx - m_r.measureText(line, size) / 2, text_y, line, size, c);
            text_y += size + 6;
        }
    };

    if (snap.phase == Phase::Scanned || snap.phase == Phase::LoggingIn) {
        m_r.fillRoundRect(qr_box, 8, col::bg_guilds);
        const User &u = snap.user;
        std::string name = u.displayName().empty() ? std::string("your account") : u.displayName();
        drawAvatar(cx, qr_box.y + box / 2 - 20, 44, name, u.id, u.id ? discord::cdn::avatarPath(u, 128) : std::string());
        std::string who = m_r.ellipsize(name, kTextSize, box - 20);
        m_r.drawText(cx - m_r.measureText(who, kTextSize) / 2, qr_box.y + box / 2 + 38, who, kTextSize, col::bright);
        centered("Check your phone!", 22, col::bright);
        centered(snap.phase == Phase::LoggingIn ? "Logging in..." : "Confirm the login in the Discord app.",
                 kSmallSize, col::muted);
        return;
    }

    bool ready = snap.phase == Phase::WaitingScan && !snap.url.empty();
    if (ready && snap.url_version != m_qrVersion) {
        m_qr = qr::encode(snap.url);
        m_qrVersion = snap.url_version;
    }
    if (ready && m_qr.size > 0) {
        // White background with a quiet zone of four modules.
        m_r.fillRoundRect(qr_box, 8, Color(255, 255, 255));
        float module = std::floor((box - 16) / (m_qr.size + 8));
        float side = module * m_qr.size;
        float ox = std::floor(cx - side / 2), oy = std::floor(qr_box.y + box / 2 - side / 2);
        for (int y = 0; y < m_qr.size; y++) {
            // Merge horizontal runs into one rectangle each.
            int x = 0;
            while (x < m_qr.size) {
                if (!m_qr.at(x, y)) {
                    x++;
                    continue;
                }
                int start = x;
                while (x < m_qr.size && m_qr.at(x, y))
                    x++;
                m_r.fillRect({ox + start * module, oy + y * module, (x - start) * module, module}, Color(0, 0, 0));
            }
        }
        centered("Log in with QR code", 22, col::bright);
        centered("Scan this with the Discord mobile app to log in instantly.", kSmallSize, col::muted);
        return;
    }

    m_r.fillRoundRect(qr_box, 8, hovering(qr_box) ? col::hover : col::bg_guilds);
    std::string inside;
    if (snap.phase == Phase::Expired)
        inside = "QR code expired";
    else if (snap.phase == Phase::Failed)
        inside = "QR login unavailable";
    else
        inside = "Making a QR code...";
    m_r.drawText(cx - m_r.measureText(inside, kTextSize) / 2, qr_box.y + box / 2 - 10, inside, kTextSize, col::muted);
    centered("Log in with QR code", 22, col::bright);
    if (snap.phase == Phase::Expired)
        centered(m_mouseMode ? "Click the box for a new code." : "Press (Y) for a new code.", kSmallSize, col::muted);
    else if (snap.phase == Phase::Failed)
        centered(snap.message + (m_mouseMode ? ". Click to retry." : ". Press (Y) to retry."), kSmallSize, col::muted);
    else
        centered("Scan it with the Discord mobile app to log in instantly.", kSmallSize, col::muted);
}

void App::drawMain()
{
    const float H = Renderer::height(), W = Renderer::width();
    m_guildIndex = std::clamp(m_guildIndex, 0, (int)m_client.guilds().size());
    rebuildRows();
    auto drawSidebar = [&] {
        drawGuildBar({0, 0, kGuildBarW, H});
        drawChannelList({kGuildBarW, 0, kChannelW, H - bottomPanelH()});
        if (m_client.inVoice())
            drawVoicePanel({kGuildBarW, H - kUserPanelH - kVoicePanelH, kChannelW, kVoicePanelH});
        drawUserPanel({kGuildBarW, H - kUserPanelH, kChannelW, kUserPanelH});
    };
    const float cx = chatX();
    if (!sidebarCollapsed())
        drawSidebar();
    drawMessages({cx, 0, W - cx, H - kHintsH});
    drawSidebarButton();
    drawHints({cx, H - kHintsH, W - cx, kHintsH});
    // The sheet eases in and out over about a fifth of a second.
    const float target = drawerWanted() ? 1.0f : 0.0f;
    m_drawerT += (target - m_drawerT) * (1 - std::exp(-m_frameDt * 20));
    if (std::fabs(target - m_drawerT) < 0.005f)
        m_drawerT = target;
    if (sidebarCollapsed() && m_drawerT > 0) {
        const float sw = kGuildBarW + kChannelW;
        m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, (uint8_t)(150 * m_drawerT)));
        m_r.setOffsetX(-sw * (1 - m_drawerT));
        drawSidebar();
        m_r.fillRect({sw, 0, 3, H}, Color(0, 0, 0, 70));  // its edge
        m_r.setOffsetX(0);
    }

    if (!m_client.ready())
        drawLoading();
    // A box only when something's wrong: offline, or the gateway reported
    // an error (a plain connect has no detail).
    if (!m_client.ready() && (!netIsConnected() || m_client.status() == discord::GatewayStatus::Fatal ||
                              !m_client.statusDetail().empty())) {
        Rect box{W / 2 - 220, H / 2 - 60, 440, 120};
        m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, 140));
        m_r.fillRoundRect(box, 10, col::bg_card);
        const char *msg = m_client.status() == discord::GatewayStatus::Fatal ? "Connection failed"
                                                                               : "Connecting to Discord...";
        m_r.drawText(W / 2 - m_r.measureText(msg, 20) / 2, box.y + 30, msg, 20, col::bright);
        std::string detail = m_client.statusDetail();
        if (!netIsConnected())
            detail = "The console is not connected to the internet.";
        if (!detail.empty()) {
            detail = m_r.ellipsize(detail, kSmallSize, box.w - 40);
            m_r.drawText(W / 2 - m_r.measureText(detail, kSmallSize) / 2, box.y + 70, detail,
                         kSmallSize, col::muted);
        }
    }
    if (m_composeMenuOpen)
        drawComposeMenu();
    if (m_statusMenuOpen)
        drawStatusMenu();
    if (m_emojiOpen)
        drawEmojiPicker();
    if (m_pickerOpen)
        drawPicker();
    if (m_viewerOpen)
        drawViewer();
    if (m_videoOpen)
        drawVideo();
    if (m_profileOpen)
        drawProfile();
    if (m_settingsOpen)
        drawSettings();
    drawToast();
}

void App::drawIcon(const char *name, Rect r, Color tint)
{
    if (GLuint tex = m_images.get(std::string("local:asset/icon/") + name))
        m_r.drawImage(tex, r, Shape::Rect, tint);
}

float App::drawLabel(float x, float y, std::string_view text, float size, Color c, float max_w)
{
    bool plain = true;
    for (char ch : text)
        if ((unsigned char)ch >= 0x80 || ch == '<') {
            plain = false;
            break;
        }
    if (plain)
        return m_r.drawText(x, y, max_w > 0 ? m_r.ellipsize(text, size, max_w) : std::string(text), size, c);
    discord::EmoteText et = discord::extractEmotes(text, Renderer::kInlineFirst, Renderer::kInlineLast);
    std::string s = max_w > 0 ? m_r.ellipsize(et.text, size, max_w) : et.text;
    return drawEmoteText(x, y, et, s, size, c);
}

discord::EmoteText App::draftEmotes(std::string_view raw, const Channel *ch)
{
    // Only text with a ':' can hold a shortcode to look up.
    std::string conv = ch && raw.find(':') != std::string_view::npos ? convertShortcodes(std::string(raw), *ch)
                                                                      : std::string(raw);
    return discord::extractEmotes(conv, Renderer::kInlineFirst, Renderer::kInlineLast);
}

float App::drawEmoteText(float x, float y, const discord::EmoteText &et, std::string_view s, float size, Color c)
{
    float w = m_r.drawText(x, y, s, size, c);
    if (et.emotes.empty())
        return w;
    int px = 16;
    while (px < size * Renderer::kInlineSize * m_r.scale() && px < 256)
        px *= 2;
    const float slot = size * Renderer::kInlineAdvance, es = size * Renderer::kInlineSize;
    for (size_t i = 0; i < s.size();) {
        size_t start = i;
        uint32_t cp = utf8Next(s, i);
        if (cp < Renderer::kInlineFirst || cp >= Renderer::kInlineFirst + et.emotes.size())
            continue;
        Rect r{x + m_r.measureText(std::string_view(s).substr(0, start), size) + (slot - es) / 2,
               y + (m_r.lineHeight(size) - es) / 2, es, es};
        if (GLuint tex = m_images.get(discord::emotePath(et.emotes[cp - Renderer::kInlineFirst], px)))
            m_r.drawImage(tex, r, Shape::Rect);
    }
    return w;
}

void App::drawAvatar(float cx, float cy, float radius, const std::string &name, Snowflake id,
                     const std::string &icon)
{
    if (GLuint tex = m_images.get(icon)) {
        m_r.drawImage(tex, {cx - radius, cy - radius, radius * 2, radius * 2}, Shape::Circle);
        return;
    }
    m_r.fillShape({cx - radius, cy - radius, radius * 2, radius * 2}, Shape::Circle, avatarColor(id));
    std::string ini;
    size_t i = 0;
    if (!name.empty()) {
        utf8Next(name, i);
        ini = name.substr(0, i);
    }
    float size = radius * 0.95f;
    float w = m_r.measureText(ini, size);
    m_r.drawText(cx - w / 2, cy - m_r.lineHeight(size) / 2 + 1, ini, size, col::on_accent);
}

void App::drawGuildBar(Rect area)
{
    m_r.fillRect(area, col::bg_guilds);
    auto &guilds = m_client.guilds();
    int count = (int)guilds.size() + 1;
    const float item = 60;

    // Bring a newly selected server into view (dragging can scroll it away).
    float sel_y = 8 + m_guildIndex * item;
    if (m_guildShown != m_guildIndex) {
        m_guildShown = m_guildIndex;
        m_guildScroller.stop();
        if (sel_y - m_guildScroll < 8)
            m_guildScroll = sel_y - 8;
        if (sel_y + item - m_guildScroll > area.h - 8)
            m_guildScroll = sel_y + item - area.h + 8;
    }
    m_guildScroller.update(m_guildScroll, 0, std::max(0.0f, 8 + count * item - area.h + 16), area.h, m_frameDt);

    Rect focus_icon{};
    bool has_focus = false;
    m_r.pushClip(area);
    for (int i = 0; i < count; i++) {
        float y = 8 + i * item - m_guildScroll;
        if (y + item < 0 || y > area.h)
            continue;
        float cx = area.x + area.w / 2, cy = y + item / 2;
        bool is_sel = i == m_guildIndex;
        bool is_hover = m_mouseMode && hitGuild(m_mouseX, m_mouseY) == i;
        if (is_sel) {
            Color pill = m_pane == Pane::Guilds ? col::bright : col::muted;
            m_r.fillRoundRect({area.x, cy - 20, 4, 40}, 2, pill);
        } else if (is_hover) {
            m_r.fillRoundRect({area.x, cy - 10, 4, 20}, 2, col::muted);
        }
        Color bg = is_sel ? col::accent : is_hover ? col::accent_hover : col::bg_input;
        Rect icon{cx - 24, cy - 24, 48, 48};
        if (is_sel && m_pane == Pane::Guilds && !m_mouseMode)
            focus_icon = icon, has_focus = true;  // outlined after the bar is drawn
        GLuint tex = i == 0 ? 0 : m_images.get(discord::cdn::guildIconPath(guilds[i - 1]));
        if (tex) {
            m_r.drawImage(tex, icon, Shape::Squircle);
            if (i == 0)
                m_r.fillRect({area.x + 18, y + item + 1, area.w - 36, 2}, col::bg_input);
            continue;
        }
        m_r.fillShape(icon, Shape::Squircle, bg);
        if (i == 0) {
            // Direct messages.
            drawIcon("home", {cx - 15, cy - 15, 30, 30}, is_sel || is_hover ? col::on_accent : col::text);
            m_r.fillRect({area.x + 18, y + item + 1, area.w - 36, 2}, col::bg_input);
            continue;
        }
        std::string label = initials(guilds[i - 1].name);
        float size = label.size() > 3 ? 13 : 16;
        label = m_r.ellipsize(label, size, 44);
        float w = m_r.measureText(label, size);
        m_r.drawText(cx - w / 2, cy - m_r.lineHeight(size) / 2 + 1, label, size,
                     is_sel || is_hover ? col::on_accent : col::text);
        if (i == 0)
            m_r.fillRect({area.x + 18, y + item + 1, area.w - 36, 2}, col::bg_input);
    }
    if (has_focus)
        drawFocusShape(focus_icon, Shape::Squircle);
    m_r.popClip();
}

void App::drawChannelList(Rect area)
{
    m_r.fillRect(area, col::bg_channels);
    // Header: server name.
    std::string title = "Direct Messages";
    if (Guild *g = m_client.findGuild(currentGuildId()))
        title = g->name;
    m_r.fillRect({area.x, area.y, area.w, kHeaderH}, col::bg_channels);
    {
        Renderer::Bold b(m_r);
        m_r.drawText(area.x + 16, area.y + 14, m_r.ellipsize(title, 17, area.w - 32), 17, col::bright);
    }
    m_r.fillRect({area.x, area.y + kHeaderH - 1, area.w, 1}, col::bg_guilds);

    Rect list{area.x, area.y + kHeaderH, area.w, area.h - kHeaderH};
    float sel_y = 8 + m_channelIndex * kRowH;
    if (m_channelShown != m_channelIndex) {
        // A newly selected channel comes into view (dragging can scroll it away).
        m_channelShown = m_channelIndex;
        m_channelScroller.stop();
        if (sel_y - m_channelScroll < 8)
            m_channelScroll = sel_y - 8 - (m_channelIndex > 0 && m_rows[m_channelIndex - 1].header ? kRowH : 0);
        if (sel_y + kRowH - m_channelScroll > list.h - 8)
            m_channelScroll = sel_y + kRowH - list.h + 8;
    }
    float max_scroll = std::max(0.0f, 16 + m_rows.size() * kRowH - list.h);
    m_channelScroller.update(m_channelScroll, 0, max_scroll, list.h, m_frameDt);

    std::set<Snowflake> speaking;
    if (m_client.inVoice())
        speaking = m_client.voiceSpeaking();
    Guild *guild = m_guildIndex ? m_client.findGuild(currentGuildId()) : nullptr;
    m_r.pushClip(list);
    if (m_rows.empty()) {
        const char *empty = m_client.ready() ? "Nothing here yet." : "";
        m_r.drawText(list.x + 16, list.y + 16, empty, kSmallSize, col::muted);
    }
    for (size_t i = 0; i < m_rows.size(); i++) {
        float y = list.y + 8 + i * kRowH - m_channelScroll;
        if (y + kRowH < list.y || y > list.y + list.h)
            continue;
        const ChannelRow &row = m_rows[i];
        if (row.header) {
            std::string upper = row.label;
            for (auto &c : upper)
                if (c >= 'a' && c <= 'z')
                    c = c - 'a' + 'A';
            drawIcon("chevron", {list.x + 6, y + 14, 12, 12}, col::faint);
            Renderer::Bold b(m_r);
            m_r.drawText(list.x + 20, y + 13, m_r.ellipsize(upper, 12, list.w - 34), 12, col::faint);
            continue;
        }
        if (row.member) {
            if (guild)
                drawVoiceMember(*guild, row.id, {list.x + 8, y + 1, list.w - 16, kRowH - 2}, speaking);
            continue;
        }
        bool is_sel = (int)i == m_channelIndex;
        bool is_open = row.id == m_openChannel || (m_openForum && row.id == m_openForum);
        Rect r{list.x + 8, y + 1, list.w - 16, kRowH - 2};
        bool is_hover = m_mouseMode && hitChannelRow(m_mouseX, m_mouseY) == (int)i;
        // In mouse mode the hover replaces the controller focus highlight.
        if (is_open)
            m_r.fillRoundRect(r, 4, col::selected);
        else if (is_hover)
            m_r.fillRoundRect(r, 4, col::hover);
        bool in_call = row.voice && m_client.voiceCall().channel_id == row.id;
        bool sel_shown = is_sel && m_pane == Pane::Channels && !m_mouseMode && m_channelsEntered;
        Color tc = (in_call || is_open || is_hover || sel_shown) ? col::bright : col::muted;
        float x = r.x + 10;
        if (m_guildIndex == 0) {
            drawAvatar(r.x + 16, r.y + r.h / 2, 12, row.label, row.id, row.icon);
            x = r.x + 36;
        } else if (row.kind) {
            float ix = r.x + 8 + row.indent * 18;
            drawIcon(row.kind, {ix, r.y + r.h / 2 - 10, 20, 20}, in_call ? col::online : col::muted);
            x = ix + 26;
        }
        Renderer::Bold b(m_r, is_open || sel_shown);
        drawLabel(x, r.y + 7, row.label, 16, tc, r.x + r.w - x - 8);
        if (sel_shown && !panelFocused())
            drawFocusRing({r.x + 3, r.y + 3, r.w - 6, r.h - 6}, 4);
    }
    m_r.popClip();
    // The list as a whole has the controller's focus: (A) goes into it.
    if (m_pane == Pane::Channels && !m_mouseMode && !m_channelsEntered && !panelFocused())
        drawFocusRing({area.x + 7, area.y + 7, area.w - 14, area.h - 14}, 8);
}

void App::drawUserPanel(Rect area)
{
    m_r.fillRect(area, col::bg_panel);
    // The avatar and name are a button: they open the status menu.
    {
        Rect b = panelButtonRect(PanelFocus::Status);
        if (hovering(b) || m_statusMenuOpen)
            m_r.fillRoundRect(b, 6, col::hover);
        if (!m_mouseMode && m_pane == Pane::Channels && m_panelFocus == PanelFocus::Status && !m_statusMenuOpen)
            drawFocusRing(b, 6);
    }
    const User &me = m_client.me();
    std::string name = m_client.ready() ? me.displayName() : "...";
    drawAvatar(area.x + 28, area.y + area.h / 2, 16, name, me.id,
               m_client.ready() ? discord::cdn::avatarPath(me) : std::string());
    Color status_color = col::warn;
    std::string status = "Connecting";
    switch (m_client.status()) {
    case discord::GatewayStatus::Connected: status = ""; break;  // our chosen status
    case discord::GatewayStatus::Reconnecting: status = "Reconnecting"; break;
    case discord::GatewayStatus::Fatal:
    case discord::GatewayStatus::AuthFailed: status_color = col::faint; status = "Disconnected"; break;
    default: break;
    }
    // Status on the avatar's corner, like Discord.
    float sx = area.x + 40, sy = area.y + area.h / 2 + 11;
    Color ring = hovering(panelButtonRect(PanelFocus::Status)) || m_statusMenuOpen ? col::hover : col::bg_panel;
    m_r.fillShape({sx - 7, sy - 7, 14, 14}, Shape::Circle, ring);
    if (status.empty()) {
        static const char *const kLabels[] = {"Online", "Idle", "DND", "Invisible"};
        const std::string &p = m_client.presence();
        int i = p == "idle" ? 1 : p == "dnd" ? 2 : p == "invisible" ? 3 : 0;
        status = kLabels[i];
        drawStatusDot(sx, sy, 5, p, ring);
    } else {
        m_r.fillShape({sx - 5, sy - 5, 10, 10}, Shape::Circle, status_color);
    }
    {
        Renderer::Bold b(m_r);
        drawLabel(area.x + 54, area.y + 10, name, 15, col::bright, panelButtonRect(PanelFocus::Mute).x - area.x - 58);
    }
    m_r.drawText(area.x + 54, area.y + 30, status, 12, col::muted);
    // Mute, deafen and settings. Red when off, like Discord.
    const discord::VoiceCall &call = m_client.voiceCall();
    bool muted = call.muted || call.deafened || call.server_muted;
    bool deafened = call.deafened || call.server_deafened;
    drawPanelButton(PanelFocus::Mute, muted ? "mic-off" : "mic", muted);
    drawPanelButton(PanelFocus::Deafen, deafened ? "headphone-off" : "headphones", deafened);
    drawPanelButton(PanelFocus::Gear, "gear", false);
}

void App::drawPanelButton(PanelFocus f, const char *icon, bool off)
{
    Rect b = panelButtonRect(f);
    bool focus = !m_mouseMode && m_pane == Pane::Channels && m_panelFocus == f;
    if (hovering(b))
        m_r.fillRoundRect(b, 6, col::hover);
    if (focus)
        drawFocusRing(b, 6);
    Color c = off ? col::danger : hovering(b) || focus ? col::bright : col::muted;
    drawIcon(icon, {b.x + b.w / 2 - 11, b.y + b.h / 2 - 11, 22, 22}, c);
}

void App::drawVoiceMember(const Guild &g, Snowflake user_id, Rect r, const std::set<Snowflake> &speaking)
{
    auto it = g.voice_states.find(user_id);
    if (it == g.voice_states.end())
        return;
    const VoiceState &vs = it->second;
    const Member *m = g.member(user_id);
    User u;
    if (m && m->user.id)
        u = m->user;
    else if (user_id == m_client.me().id)
        u = m_client.me();
    u.id = user_id;
    std::string name = u.username.empty() && u.global_name.empty() ? std::string("...") : g.nameFor(u);
    float cx = r.x + 8 + 18 + 11, cy = r.y + r.h / 2;
    // A green ring around whoever is talking in our call.
    bool talking = vs.channel_id == m_client.voiceCall().channel_id && speaking.count(user_id);
    if (talking) {
        m_r.fillCircle(cx, cy, 13, col::online);
        m_r.fillCircle(cx, cy, 11.5f, col::bg_channels);
    }
    drawAvatar(cx, cy, 10, name, user_id, u.avatar.empty() ? std::string() : discord::cdn::avatarPath(u));
    // State icons on the right: muted, deafened (red when a moderator did it), live.
    float right = r.x + r.w - 6;
    if (vs.deaf || vs.self_deaf) {
        right -= 18;
        drawIcon("headphone-off", {right, cy - 8, 16, 16}, vs.deaf ? col::danger : col::faint);
    }
    if (vs.mute || vs.self_mute || vs.suppress) {
        right -= 18;
        drawIcon("mic-off", {right, cy - 8, 16, 16}, vs.mute ? col::danger : col::faint);
    }
    if (vs.self_stream) {
        Renderer::Bold b(m_r);
        float w = m_r.measureText("LIVE", 10) + 8;
        right -= w + 4;
        m_r.fillRoundRect({right, cy - 8, w, 16}, 4, col::danger);
        m_r.drawText(right + 4, cy - 6, "LIVE", 10, Color(255, 255, 255));
    }
    float x = cx + 18;
    drawLabel(x, r.y + 8, name, 14, talking ? col::bright : col::muted, right - x - 6);
}

void App::drawVoicePanel(Rect area)
{
    m_r.fillRect(area, col::bg_panel);
    m_r.fillRect({area.x + 10, area.y + area.h - 1, area.w - 20, 1}, col::bg_guilds);
    voice::CallStatus st = m_client.voiceStatus();
    const discord::VoiceCall &call = m_client.voiceCall();
    std::string title = "Connecting...";
    Color tc = col::warn;
    if (st.state == voice::CallState::Connected) {
        title = st.microphone ? "Voice Connected" : "Voice Connected (no mic)";
        tc = col::online;
    } else if (st.state == voice::CallState::Failed || st.state == voice::CallState::Ended) {
        title = st.state == voice::CallState::Failed ? "Voice Failed" : "Disconnected";
        tc = col::danger;
    }
    Rect d = panelButtonRect(PanelFocus::Disconnect);
    float text_w = d.x - area.x - 22;
    {
        Renderer::Bold b(m_r);
        m_r.drawText(area.x + 14, area.y + 11, m_r.ellipsize(title, 14, text_w), 14, tc);
    }
    std::string where;
    if (st.state == voice::CallState::Failed && !st.detail.empty()) {
        where = st.detail;
    } else {
        Guild *g = m_client.findGuild(call.guild_id);
        Channel *c = m_client.findChannel(call.channel_id);
        where = (c ? c->name : std::string("Voice")) + (g ? " / " + g->name : std::string());
        if (st.encrypted)
            where = "E2EE  " + where;
    }
    drawLabel(area.x + 14, area.y + 32, where, 12, col::muted, text_w);
    drawPanelButton(PanelFocus::Disconnect, "phone-off", false);
}

float App::bottomPanelH() const
{
    return kUserPanelH + (m_client.inVoice() ? kVoicePanelH : 0);
}

Rect App::panelButtonRect(PanelFocus f) const
{
    float gx = kGuildBarW + kChannelW - 44, gy = Renderer::height() - kUserPanelH + 12;
    switch (f) {
    case PanelFocus::Mute: return {gx - 72, gy, 32, 32};
    case PanelFocus::Deafen: return {gx - 36, gy, 32, 32};
    case PanelFocus::Disconnect: return {gx, Renderer::height() - kUserPanelH - kVoicePanelH + 14, 32, 32};
    case PanelFocus::Status: {
        float x = kGuildBarW + 6;
        return {x, Renderer::height() - kUserPanelH + 6, gx - 72 - 6 - x, kUserPanelH - 12};
    }
    default: return {gx, gy, 32, 32};
    }
}

void App::activatePanel(PanelFocus f)
{
    const discord::VoiceCall &call = m_client.voiceCall();
    switch (f) {
    case PanelFocus::Disconnect: m_client.leaveVoice(); break;
    case PanelFocus::Mute:
        // Unmuting while deafened undeafens too, as on Discord.
        if (call.muted || call.deafened) {
            if (call.deafened)
                m_client.setVoiceDeafened(false);
            m_client.setVoiceMuted(false);
        } else {
            m_client.setVoiceMuted(true);
        }
        saveVoiceButtons();
        break;
    case PanelFocus::Deafen:
        m_client.setVoiceDeafened(!call.deafened);
        saveVoiceButtons();
        break;
    case PanelFocus::Gear: openSettings(); break;
    case PanelFocus::Status: {
        const std::string &p = m_client.presence();
        m_statusMenuIndex = p == "idle" ? 1 : p == "dnd" ? 2 : p == "invisible" ? 3 : 0;
        m_statusMenuOpen = true;
        break;
    }
    default: break;
    }
}

void App::saveVoiceButtons()
{
    // Kept for the next launch: muted stays muted.
    const discord::VoiceCall &call = m_client.voiceCall();
    if (m_settings.self_mute == call.muted && m_settings.self_deaf == call.deafened)
        return;
    m_settings.self_mute = call.muted;
    m_settings.self_deaf = call.deafened;
    if (!m_settings.save())
        logf("app: couldn't save the mute and deafen buttons");
}

// --- Status menu -------------------------------------------------------------

namespace {
struct StatusChoice {
    const char *id, *label, *detail;
};
constexpr StatusChoice kStatusChoices[] = {
    {"online", "Online", nullptr},
    {"idle", "Idle", nullptr},
    {"dnd", "Do Not Disturb", "Silences your notifications"},
    {"invisible", "Invisible", "You'll appear offline"},
};
constexpr float kStatusItemH = 48;
}  // namespace

Rect App::statusMenuRect() const
{
    float h = 4 * kStatusItemH + 12;
    float x = kGuildBarW + 8, w = kChannelW - 16;
    return {x, Renderer::height() - kUserPanelH - 6 - h, w, h};
}

Rect App::statusMenuItemRect(int i) const
{
    Rect r = statusMenuRect();
    return {r.x + 6, r.y + 6 + i * kStatusItemH, r.w - 12, kStatusItemH};
}

void App::handleStatusMenuInput(u64 down)
{
    if (down & (HidNpadButton_B | HidNpadButton_X)) {
        m_statusMenuOpen = false;
        return;
    }
    if (down & HidNpadButton_AnyUp)
        m_statusMenuIndex = std::max(0, m_statusMenuIndex - 1);
    if (down & HidNpadButton_AnyDown)
        m_statusMenuIndex = std::min(3, m_statusMenuIndex + 1);
    if (down & HidNpadButton_A) {
        m_statusMenuOpen = false;
        chooseStatus(m_statusMenuIndex);
    }
}

void App::chooseStatus(int i)
{
    if (i < 0 || i >= 4)
        return;
    std::string status = kStatusChoices[i].id;
    if (status != m_client.presence())
        m_client.setPresence(status, true);
    if (m_settings.status != status) {
        m_settings.status = status;
        if (!m_settings.save())
            logf("app: couldn't save the status");
    }
}

void App::drawStatusDot(float cx, float cy, float r, const std::string &status, Color bg)
{
    Color c = status == "idle" ? col::warn : status == "dnd" ? col::danger : status == "invisible" ? col::faint : col::online;
    m_r.fillShape({cx - r, cy - r, r * 2, r * 2}, Shape::Circle, c);
    if (status == "offline")
        c = col::faint;
    if (status == "idle") {
        // A crescent moon: a bite out of the top left.
        float br = r * 0.62f, bx = cx - r * 0.42f, by = cy - r * 0.42f;
        m_r.fillShape({bx - br, by - br, br * 2, br * 2}, Shape::Circle, bg);
    } else if (status == "dnd") {
        float w = r * 1.3f, h = std::max(2.0f, r * 0.45f);
        m_r.fillRoundRect({cx - w / 2, cy - h / 2, w, h}, h / 2, bg);
    } else if (status == "invisible" || status == "offline") {
        float ir = r * 0.48f;
        m_r.fillShape({cx - ir, cy - ir, ir * 2, ir * 2}, Shape::Circle, bg);
    }
}

void App::drawStatusMenu()
{
    Rect r = statusMenuRect();
    m_r.fillRoundRect({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, 9, col::bg_guilds);
    m_r.fillRoundRect(r, 8, col::bg_panel);
    const std::string &current = m_client.presence();
    for (int i = 0; i < 4; i++) {
        const StatusChoice &s = kStatusChoices[i];
        Rect it = statusMenuItemRect(i);
        bool focus = m_mouseMode ? hovering(it) : i == m_statusMenuIndex;
        Color bg = col::bg_panel;
        if (focus && m_mouseMode) {
            m_r.fillRoundRect(it, 6, col::hover);
            bg = col::hover;
        } else if (focus) {
            drawFocusRing({it.x + 3, it.y + 3, it.w - 6, it.h - 6}, 6);
        }
        drawStatusDot(it.x + 22, it.y + it.h / 2, 7, s.id, bg);
        float tx = it.x + 42, tw = it.w - 42 - 30;
        bool picked = current == s.id;
        if (s.detail) {
            m_r.drawText(tx, it.y + 6, m_r.ellipsize(s.label, 15, tw), 15, col::bright);
            m_r.drawText(tx, it.y + 26, m_r.ellipsize(s.detail, 12, tw), 12, col::muted);
        } else {
            m_r.drawText(tx, it.y + 14, m_r.ellipsize(s.label, 15, tw), 15, col::bright);
        }
        if (picked)
            m_r.fillShape({it.x + it.w - 22, it.y + it.h / 2 - 4, 8, 8}, Shape::Circle, col::accent);
    }
}

// --- Settings ----------------------------------------------------------------

constexpr float kSettingsW = 640, kSettingsRowH = 52, kSettingsHeadH = 34;
// Choices for the video cache, in MB (0: off).
constexpr int kVideoCacheSizes[] = {0, 256, 512, 1024, 2048, 4096};
constexpr int kVideoCacheSizeCount = (int)(sizeof(kVideoCacheSizes) / sizeof(kVideoCacheSizes[0]));

static std::string sizeText(uint64_t bytes)
{
    if (bytes >= (1ull << 30)) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.1f GB", bytes / (double)(1ull << 30));
        return buf;
    }
    return std::to_string((bytes + (1 << 19)) >> 20) + " MB";
}

Rect App::settingsCardRect() const
{
    return {Renderer::width() / 2 - kSettingsW / 2, 36, kSettingsW, Renderer::height() - 72};
}

Rect App::settingsListRect() const
{
    Rect c = settingsCardRect();
    float top = c.y + 72, bottom = c.y + c.h - 12;
    return {c.x, top, c.w, bottom - top};
}

Rect App::settingsGearRect() const
{
    return panelButtonRect(PanelFocus::Gear);
}

std::vector<App::SettingItem> App::settingItems() const
{
    Rect c = settingsCardRect(), list = settingsListRect();
    float x = c.x + 28, w = c.w - 56, y = list.y + kFocusPad - m_settingsScroll;
    std::vector<SettingItem> out;
    auto row = [&](SettingRow r, float h = kSettingsRowH, int info = 0) {
        out.push_back({r, {x, y, w, h}, info});
        y += h + 6;
    };
    switch (m_settingsPage) {
    case SettingPage::Main:
        row(SettingRow::PageAppearance, 60);
        row(SettingRow::PageTime, 60);
        row(SettingRow::PageInput, 60);
        row(SettingRow::PageDictation, 60);
        row(SettingRow::PageExperimental, 60);
        row(SettingRow::PageAbout, 60);
        y += 12;
        row(SettingRow::LogOut, 52);
        break;
    case SettingPage::Appearance: row(SettingRow::Theme); break;
    case SettingPage::Time:
        row(SettingRow::Clock, 60);
        row(SettingRow::Date, 60);
        break;
    case SettingPage::Input:
        row(SettingRow::Mouse, 60);
        row(SettingRow::MouseHand, 60);
        row(SettingRow::Touch);
        break;
    case SettingPage::Experimental:
        row(SettingRow::Boost, 84);
        row(SettingRow::QrLogin, 72);
        row(SettingRow::Videos, 72);
        if (m_settings.videos) {
            row(SettingRow::VideoCache, 60);
            row(SettingRow::VideoCacheClear, 60);
        }
        break;
    case SettingPage::Dictation:
        row(SettingRow::SpeechModel, 60);
        row(SettingRow::DictLanguage, 60);
        row(SettingRow::DictGpu, 60);
        row(SettingRow::DictSilence, 60);
        row(SettingRow::DictCasual, 60);
        row(SettingRow::DictFillers, 60);
        row(SettingRow::DictContext, 72);
        if (!SystemInfo::get().release)
            row(SettingRow::SpeechTest, 72);
        break;
    case SettingPage::About:
        for (int i = 0; i < aboutRows(); i++)
            row(SettingRow::Info, 48, i);
        break;
    }
    return out;
}

void App::openSettings()
{
    m_settingsOpen = true;
    m_settingsPage = SettingPage::Main;
    m_settingsIndex = 0;
    m_settingsScroll = 0;
    m_settingsScroller.stop();
    m_logoutArmedUntil = 0;
    m_composeMenuOpen = false;
}

void App::openSettingsPage(SettingPage page)
{
    m_settingsPage = page;
    m_settingsIndex = 0;
    m_settingsScroll = 0;
    m_settingsScroller.stop();
    m_logoutArmedUntil = 0;
}

void App::settingsBack()
{
    if (m_settingsPage == SettingPage::Main) {
        m_settingsOpen = false;
        return;
    }
    // Back to the main list, on the page we came from.
    SettingRow from = m_settingsPage == SettingPage::Appearance   ? SettingRow::PageAppearance
                      : m_settingsPage == SettingPage::Time         ? SettingRow::PageTime
                      : m_settingsPage == SettingPage::Input        ? SettingRow::PageInput
                      : m_settingsPage == SettingPage::Dictation    ? SettingRow::PageDictation
                      : m_settingsPage == SettingPage::Experimental ? SettingRow::PageExperimental
                                                                    : SettingRow::PageAbout;
    openSettingsPage(SettingPage::Main);
    auto items = settingItems();
    for (size_t i = 0; i < items.size(); i++)
        if (items[i].row == from)
            m_settingsIndex = (int)i;
    m_settingsScrollPending = true;
}

void App::applySettings()
{
    col::applyTheme(m_settings.theme);
    m_layoutVersion = ~0u;  // message colours are baked into the layout
    if (!m_settings.qr_login && m_remoteStarted) {
        m_remote.stop();
        m_remoteStarted = false;
    }
    if (!m_settings.videos) {
        // Turned off: stop playback and drop attached clips.
        closeVideo();
        for (auto &[id, d] : m_drafts)
            if (d.has_image && d.image.video)
                d.has_image = false;
    }
    m_videoCache.setLimit((uint64_t)m_settings.video_cache_mb << 20);
    if (!m_settings.save())
        toast("Couldn't save settings to the SD card.", false);
}

void App::changeSetting(SettingRow row, int dir)
{
    // Left/right (dir) only steps through choices (theme, date format);
    // switches and pages take A or a tap.
    bool picker = row == SettingRow::Theme || row == SettingRow::Date || row == SettingRow::VideoCache ||
                  row == SettingRow::SpeechModel || row == SettingRow::DictSilence ||
                  row == SettingRow::DictLanguage || row == SettingRow::Boost;
    if (dir && !picker)
        return;
    switch (row) {
    case SettingRow::PageAppearance: openSettingsPage(SettingPage::Appearance); return;
    case SettingRow::PageTime: openSettingsPage(SettingPage::Time); return;
    case SettingRow::PageInput: openSettingsPage(SettingPage::Input); return;
    case SettingRow::PageDictation: openSettingsPage(SettingPage::Dictation); return;
    case SettingRow::DictSilence: {
        static const int choices[] = {1000, 1500, 2000, 3000};
        int i = 0;
        while (i < 3 && choices[i] < m_settings.dict_silence_ms)
            i++;
        i = ((i + (dir ? dir : 1)) % 4 + 4) % 4;
        m_settings.dict_silence_ms = choices[i];
        break;
    }
    case SettingRow::DictCasual: m_settings.dict_casual = !m_settings.dict_casual; break;
    case SettingRow::DictFillers: m_settings.dict_fillers = !m_settings.dict_fillers; break;
    case SettingRow::DictContext: m_settings.dict_context = !m_settings.dict_context; break;
    case SettingRow::DictGpu:
        if (dictating() || m_speechTest.busy())
            return;
        m_settings.dict_gpu = !m_settings.dict_gpu;
        break;
    case SettingRow::DictLanguage: {
        int count = 0, i = 0;
        const speech::Language *all = speech::languages(count);
        while (i < count - 1 && m_settings.dict_language != all[i].code)
            i++;
        i = ((i + (dir ? dir : 1)) % count + count) % count;
        m_settings.dict_language = all[i].code;
        break;
    }
    case SettingRow::PageExperimental: openSettingsPage(SettingPage::Experimental); return;
    case SettingRow::PageAbout: openSettingsPage(SettingPage::About); return;
    case SettingRow::Info: return;
    case SettingRow::Theme: {
        int t = (int)m_settings.theme + (dir ? dir : 1);
        m_settings.theme = (Theme)((t % 3 + 3) % 3);
        break;
    }
    case SettingRow::Clock: m_settings.clock24 = !m_settings.clock24; break;
    case SettingRow::Date: {
        int f = (int)m_settings.date_format + (dir ? dir : 1);
        m_settings.date_format = (DateFormat)((f % 3 + 3) % 3);
        break;
    }
    case SettingRow::Mouse: m_settings.mouse = !m_settings.mouse; break;
    case SettingRow::MouseHand: {
        int h = (int)m_settings.mouse_hand + (dir ? dir : 1);
        m_settings.mouse_hand = (MouseHand)((h % 3 + 3) % 3);
        break;
    }
    case SettingRow::Touch: m_settings.touch = !m_settings.touch; break;
    case SettingRow::QrLogin: m_settings.qr_login = !m_settings.qr_login; break;
    case SettingRow::Videos: m_settings.videos = !m_settings.videos; break;
    case SettingRow::VideoCache: {
        int i = 0;
        while (i < kVideoCacheSizeCount - 1 && kVideoCacheSizes[i] < m_settings.video_cache_mb)
            i++;
        i = ((i + (dir ? dir : 1)) % kVideoCacheSizeCount + kVideoCacheSizeCount) % kVideoCacheSizeCount;
        m_settings.video_cache_mb = kVideoCacheSizes[i];
        break;
    }
    case SettingRow::SpeechModel: {
        if (m_speechTest.busy())
            return;
        int count = 0, i = 0;
        const speech::ModelInfo *all = speech::models(count);
        while (i < count - 1 && m_settings.speech_model != all[i].id)
            i++;
        i = ((i + (dir ? dir : 1)) % count + count) % count;
        m_settings.speech_model = all[i].id;
        break;
    }
    case SettingRow::SpeechTest:
        if (m_speechTest.busy()) {
            m_speechTest.cancel();
        } else if (m_client.inVoice()) {
            toast("Leave the voice call to run the dictation test.", false);
        } else {
            const speech::ModelInfo *m = speech::findModel(m_settings.speech_model);
            m_speechTest.start(m ? m->id : speech::kDefaultModel, m_settings.dict_gpu);
        }
        return;
    case SettingRow::Boost:
        m_settings.boost = ((m_settings.boost + (dir ? dir : 1)) % 3 + 3) % 3;
        m_booster.setLevel((perf::Level)m_settings.boost);
        break;
    case SettingRow::VideoCacheClear: {
        uint64_t freed = m_videoCache.clear();
        toast(freed ? "Cleared " + sizeText(freed) + " of saved videos." : std::string("No saved videos to clear."),
              true);
        return;
    }
    case SettingRow::LogOut:
        if (m_frameTime < m_logoutArmedUntil) {
            // Ends the session on Discord's side too, so the token is useless.
            m_settingsOpen = false;
            m_logoutArmedUntil = 0;
            m_auth.logout(m_token);
            logOut("Logged out.");
        } else {
            m_logoutArmedUntil = m_frameTime + 3000;
        }
        return;
    }
    applySettings();
}

void App::handleSettingsInput(u64 down)
{
    if (down & HidNpadButton_Minus) {
        m_settingsOpen = false;
        return;
    }
    if (down & HidNpadButton_B) {
        settingsBack();
        return;
    }
    auto items = settingItems();
    int n = (int)items.size();
    if (n == 0)
        return;
    if (down & HidNpadButton_AnyUp) {
        m_settingsIndex = (m_settingsIndex + n - 1) % n;
        m_settingsScrollPending = true;
    }
    if (down & HidNpadButton_AnyDown) {
        m_settingsIndex = (m_settingsIndex + 1) % n;
        m_settingsScrollPending = true;
    }
    m_settingsIndex = std::clamp(m_settingsIndex, 0, n - 1);
    SettingRow r = items[m_settingsIndex].row;
    if (r != SettingRow::LogOut)
        m_logoutArmedUntil = 0;
    if (down & HidNpadButton_A)
        changeSetting(r, 0);
    else if (down & HidNpadButton_AnyLeft)
        changeSetting(r, -1);
    else if (down & HidNpadButton_AnyRight)
        changeSetting(r, 1);
}

bool App::hasMessagesBack() const { return m_openChannel && (m_openForum || m_threadReturn); }

Rect App::messagesBackRect() const
{
    Rect b = sidebarButtonRect();
    return {b.x + b.w + 4, 4, 40, 40};
}

Rect App::settingsBackRect() const
{
    Rect c = settingsCardRect();
    return {c.x + 16, c.y + 18, 40, 40};
}

void App::drawSettings()
{
    const float W = Renderer::width(), H = Renderer::height();
    m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, 150));
    Rect c = settingsCardRect();
    m_r.fillRoundRect(c, 12, col::bg_card);

    // Header: the page title, with a back arrow on sub-pages.
    const char *title = "Settings";
    switch (m_settingsPage) {
    case SettingPage::Main: break;
    case SettingPage::Appearance: title = "Appearance"; break;
    case SettingPage::Time: title = "Date & time"; break;
    case SettingPage::Input: title = "Input"; break;
    case SettingPage::Dictation: title = "Dictation"; break;
    case SettingPage::Experimental: title = "Experimental"; break;
    case SettingPage::About: title = "About"; break;
    }
    float title_x = c.x + 28;
    if (m_settingsPage != SettingPage::Main) {
        Rect b = settingsBackRect();
        if (hovering(b))
            m_r.fillRoundRect(b, 8, col::hover);
        drawIcon("arrow/back", {b.x + 8, b.y + 8, 24, 24}, col::text);
        title_x = b.x + b.w + 8;
    }
    {
        Renderer::Bold b(m_r);
        m_r.drawText(title_x, c.y + 24, title, 24, col::bright);
    }
    const char *close = m_mouseMode ? "Click outside to close"
                        : m_settingsPage == SettingPage::Main ? "(B) Close" : "(B) Back   (-) Close";
    m_r.drawText(c.x + c.w - 28 - m_r.measureText(close, 13), c.y + 32, close, 13, col::faint);

    Rect list = settingsListRect();
    auto items = settingItems();
    if (items.empty())
        return;
    m_settingsIndex = std::clamp(m_settingsIndex, 0, (int)items.size() - 1);
    {
        const Rect &last = items.back().rect;
        m_settingsContentH = last.y + last.h + m_settingsScroll - list.y + 12;
    }
    float max_scroll = std::max(0.0f, m_settingsContentH - list.h);
    if (m_settingsScrollPending) {
        m_settingsScrollPending = false;
        const Rect &f = items[m_settingsIndex].rect;
        float top = f.y + m_settingsScroll - list.y - kFocusPad, bottom = top + f.h + kFocusPad + 4;
        if (top < m_settingsScroll)
            m_settingsScroll = top;
        if (bottom > m_settingsScroll + list.h)
            m_settingsScroll = bottom - list.h;
        m_settingsScroll = std::clamp(m_settingsScroll, 0.0f, max_scroll);
        m_settingsScroller.stop();
    }
    m_settingsScroller.update(m_settingsScroll, 0, max_scroll, list.h, m_frameDt);
    items = settingItems();  // at the new scroll

    const SystemInfo &si = SystemInfo::get();
    m_r.pushClip(list);
    for (size_t i = 0; i < items.size(); i++) {
        const SettingItem &it = items[i];
        Rect r = it.rect;
        if (r.y + r.h < list.y || r.y > list.y + list.h)
            continue;
        bool focus = m_mouseMode ? hovering(r) : (int)i == m_settingsIndex;
        if (it.row == SettingRow::LogOut) {
            bool armed = m_frameTime < m_logoutArmedUntil;
            bool on = armed || (focus && m_mouseMode);
            m_r.fillRoundRect(r, 8, on ? col::danger : col::bg_input);
            if (focus && !m_mouseMode)
                drawFocusRing(r, 8);
            const char *t = armed ? (m_mouseMode ? "Click again to log out" : "Press (A) again to log out") : "Log out";
            float tw = m_r.measureText(t, 17) + 30;
            drawIcon("settings/logout", {r.x + r.w / 2 - tw / 2, r.y + r.h / 2 - 11, 22, 22},
                     on ? col::on_accent : col::danger);
            m_r.drawText(r.x + r.w / 2 - tw / 2 + 30, r.y + r.h / 2 - 11, t, 17, on ? col::on_accent : col::danger);
            continue;
        }
        if (it.row == SettingRow::Info) {
            // About: label and value, read only.
            const std::pair<const char *, const std::string *> all[kAboutAll] = {
                {"App version", &si.app}, {"Build date", &si.build_date}, {"Branch", &si.branch}, {"Commit", &si.commit},
                {"HOS version", &si.hos}, {"Platform", &si.platform},     {"Environment", &si.environment}};
            int idx = std::clamp(it.info, 0, aboutRows() - 1);
            if (si.release && idx > 0)
                idx += 3;  // past the build date, branch and commit
            const auto &p = all[idx];
            m_r.fillRoundRect(r, 8, col::bg_input);
            if (focus && !m_mouseMode)
                drawFocusRing(r, 8);
            m_r.drawText(r.x + 18, r.y + r.h / 2 - 10, p.first, 16, col::muted);
            float vw = m_r.measureText(*p.second, 16);
            m_r.drawText(r.x + r.w - 18 - vw, r.y + r.h / 2 - 10, *p.second, 16, col::text);
            continue;
        }
        m_r.fillRoundRect(r, 8, focus && m_mouseMode ? col::selected : col::bg_input);
        if (focus && !m_mouseMode)
            drawFocusRing(r, 8);

        const char *label = "", *icon = nullptr;
        std::string desc, value;
        enum { Toggle, Picker, Page, Action } kind = Toggle;
        const char *action = "Clear";  // Action: the button's text
        bool on = false;
        switch (it.row) {
        case SettingRow::PageAppearance:
            label = "Appearance", icon = "settings/appearance", kind = Page;
            desc = "Theme and colours";
            break;
        case SettingRow::PageTime:
            label = "Date & time", icon = "settings/time", kind = Page;
            desc = "How times and dates are shown";
            break;
        case SettingRow::PageInput:
            label = "Input", icon = "settings/input", kind = Page;
            desc = "Joy-Con mouse and the touch screen";
            break;
        case SettingRow::PageDictation:
            label = "Dictation", icon = "mic", kind = Page;
            desc = "Speech model, when it stops, and how text is written";
            break;
        case SettingRow::DictSilence: {
            label = "Stop after quiet", kind = Picker;
            char buf[16];
            snprintf(buf, sizeof(buf), "%g s", m_settings.dict_silence_ms / 1000.0);
            value = buf;
            desc = "How long a pause ends dictation.";
            break;
        }
        case SettingRow::DictLanguage: {
            label = "Language", kind = Picker;
            value = speech::languageName(m_settings.dict_language);
            const speech::ModelInfo *m = speech::findModel(m_settings.speech_model);
            desc = m && speech::englishOnly(*m) ? "The English models always use English: pick an \"any language\" model."
                                                 : "Spoken commands (\"new line\"...) work in English.";
            break;
        }
        case SettingRow::DictGpu:
            label = "Use the GPU";
            desc = m_settings.dict_gpu ? "Faster, and frees the CPU. Turns itself off if it crashes."
                                       : "On the CPU: slower, but tried and tested.";
            on = m_settings.dict_gpu;
            break;
        case SettingRow::DictCasual:
            label = "Casual style";
            desc = m_settings.dict_casual ? "\"see you soon\": no capitals at the start, no full stop."
                                          : "\"See you soon.\": capitals and full stops.";
            on = m_settings.dict_casual;
            break;
        case SettingRow::DictFillers:
            label = "Leave out filler words";
            desc = "Drops um, uh and erm.";
            on = m_settings.dict_fillers;
            break;
        case SettingRow::DictContext:
            label = "Learn from the chat";
            desc = "Gives the speech model this channel's names, emotes and latest messages, so it spells them "
                   "right. It all stays on the console.";
            on = m_settings.dict_context;
            break;
        case SettingRow::PageExperimental:
            label = "Experimental", icon = "settings/experimental", kind = Page;
            desc = "Features that are still being tested";
            break;
        case SettingRow::PageAbout:
            label = "About", icon = "settings/about", kind = Page;
            desc = "Versions of the app and the system";
            break;
        case SettingRow::Theme:
            label = "Theme", kind = Picker;
            value = Settings::themeName(m_settings.theme);
            break;
        case SettingRow::Clock:
            label = "24-hour time";
            desc = m_settings.clock24 ? "Times show as 14:05." : "Times show as 2:05 PM.";
            on = m_settings.clock24;
            break;
        case SettingRow::Date: {
            label = "Date format", kind = Picker;
            value = Settings::dateFormatName(m_settings.date_format);
            LocalTime t{};
            if (localTime(unixNow(), t))
                desc = "Today is " + numericDate(t.year, t.month, t.day, m_settings.date_format) + ".";
            break;
        }
        case SettingRow::Mouse:
            label = "Mouse mode";
            desc = "Slide a Joy-Con 2 on a surface to use it as a mouse.";
            on = m_settings.mouse;
            break;
        case SettingRow::MouseHand:
            label = "Mouse Joy-Con", kind = Picker;
            value = Settings::mouseHandName(m_settings.mouse_hand);
            desc = m_settings.mouse_hand == MouseHand::Either ? "Either Joy-Con 2 moves the cursor."
                                                              : "Only this Joy-Con 2 moves the cursor.";
            break;
        case SettingRow::Touch: label = "Touch screen"; on = m_settings.touch; break;
        case SettingRow::QrLogin:
            label = "QR code login";
            desc = "Log in by scanning a code with the Discord app. Discord often asks for a captcha here, which "
                   "OunceCord can't show.";
            on = m_settings.qr_login;
            break;
        case SettingRow::Videos:
            label = "Videos";
            desc = "Play videos in chat and send clips from the album. Not well tested yet; it may crash.";
            on = m_settings.videos;
            break;
        case SettingRow::VideoCache:
            label = "Saved videos", kind = Picker;
            value = m_settings.video_cache_mb ? sizeText((uint64_t)m_settings.video_cache_mb << 20) : "Off";
            desc = m_settings.video_cache_mb ? "Videos you play are kept on the SD card; the oldest go first."
                                             : "Videos are downloaded every time they're played.";
            break;
        case SettingRow::SpeechModel: {
            label = "Dictation model", kind = Picker;
            const speech::ModelInfo *m = speech::findModel(m_settings.speech_model);
            if (!m)
                m = speech::findModel(speech::kDefaultModel);
            value = m->id;
            desc = std::string(m->label) + ", " + std::to_string((m->size + (1 << 19)) >> 20) + " MB" +
                   (speech::modelPresent(*m) ? ", downloaded." : ", downloaded on first use.");
            break;
        }
        case SettingRow::SpeechTest:
            label = "Dictation test", kind = Action;
            action = m_speechTest.busy() ? "Stop" : "Test";
            desc = m_speechTest.status();
            break;
        case SettingRow::Boost: {
            label = "Speed boost", kind = Picker;
            value = perf::levelName((perf::Level)m_settings.boost);
            perf::BoostStatus st = m_booster.status();
            char clocks[96];
            snprintf(clocks, sizeof(clocks), "CPU %u, GPU %u, memory %u MHz", st.current_mhz[0], st.current_mhz[1],
                     st.current_mhz[2]);
            if (!st.available)
                desc = st.error.empty() ? "Faster clocks while dictating, sending files and playing videos."
                                        : st.error + ": clocks stay as they are.";
            else if (m_settings.boost == 0)
                desc = std::string("Clocks stay as the system sets them. Now: ") + clocks + ".";
            else
                desc = std::string(st.boosted ? "Boosted now: " : "Faster clocks while dictating, sending files and "
                                                                  "playing videos. Now: ") +
                       clocks + (st.ovrclock_held ? " (some held by ovrclock)." : ".");
            break;
        }
        case SettingRow::VideoCacheClear: {
            label = "Clear saved videos", kind = Action;
            size_t n = m_videoCache.count();
            desc = n ? std::to_string(n) + (n == 1 ? " video, " : " videos, ") + sizeText(m_videoCache.totalBytes()) +
                           " on the SD card."
                     : "No videos saved.";
            break;
        }
        default: break;
        }
        float lx = r.x + 18;
        if (icon) {
            float cy = r.y + r.h / 2;
            drawIcon(icon, {lx, cy - 12, 24, 24}, focus ? col::bright : col::text);
            lx += 40;
        }
        float right_w = kind == Page ? 40 : kind == Toggle ? 80 : kind == Action ? 100 : 30 + m_r.measureText(value, 16) + 30;
        float ty = desc.empty() ? r.y + r.h / 2 - 11 : r.y + (kind == Page ? 10 : 8);
        m_r.drawText(lx, ty, label, 17, col::text);
        if (!desc.empty()) {
            float dy = ty + 24;
            auto lines = kind == Page ? std::vector<std::string>{m_r.ellipsize(desc, 13, r.x + r.w - right_w - lx)}
                                      : m_r.wrapText(desc, 12, r.x + r.w - right_w - lx);
            for (const auto &line : lines) {
                m_r.drawText(lx, dy, line, kind == Page ? 13 : 12, col::muted);
                dy += 16;
            }
        }
        float rx = r.x + r.w - 18, mid = r.y + r.h / 2;
        if (kind == Page) {
            drawIcon("arrow/forward", {rx - 20, mid - 10, 20, 20}, focus ? col::text : col::faint);
        } else if (kind == Action) {
            const char *t = action;
            float tw = m_r.measureText(t, 15);
            Rect b{rx - tw - 28, mid - 16, tw + 28, 32};
            m_r.fillRoundRect(b, 8, focus ? col::danger : col::bg_card);
            m_r.drawText(b.x + 14, b.y + 7, t, 15, focus ? col::on_accent : col::danger);
        } else if (kind == Toggle) {
            Rect sw{rx - 44, mid - 12, 44, 24};
            m_r.fillRoundRect(sw, 12, on ? col::online : col::faint);
            m_r.fillCircle(on ? sw.x + sw.w - 12 : sw.x + 12, sw.y + 12, 9, Color::hex(0xffffff));
        } else {
            // < Dark >
            float vw = m_r.measureText(value, 16);
            Color ac = focus ? col::text : col::faint;
            m_r.fillTriangle(rx - 8, mid - 6, rx, mid, rx - 8, mid + 6, ac);
            m_r.drawText(rx - 18 - vw, mid - 10, value, 16, col::bright);
            float ax = rx - 18 - vw - 14;
            m_r.fillTriangle(ax, mid - 6, ax - 8, mid, ax, mid + 6, ac);
        }
    }
    m_r.popClip();

    std::string hints;
    if (m_mouseMode) {
        hints = "Click a setting to change it";
    } else {
        SettingRow fr = items[m_settingsIndex].row;
        bool picker = fr == SettingRow::Theme || fr == SettingRow::Date || fr == SettingRow::VideoCache ||
                      fr == SettingRow::SpeechModel || fr == SettingRow::DictSilence ||
                      fr == SettingRow::DictLanguage || fr == SettingRow::Boost;
        hints = std::string("(Up/Down) Choose   ") +
                (fr == SettingRow::Info ? "" : picker ? "(A / Left/Right) Change   " : "(A) Select   ") +
                (m_settingsPage == SettingPage::Main ? "(B or -) Close" : "(B) Back   (-) Close");
    }
    m_r.drawText(c.x + c.w / 2 - m_r.measureText(hints, 13) / 2, c.y + c.h + 10, hints, 13, Color::hex(0xdcdee3));
}

discord::MentionLookup App::mentionLookup(const Message *m)
{
    discord::MentionLookup lk;
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
    Guild *g = ch && ch->guild_id ? m_client.findGuild(ch->guild_id) : nullptr;
    lk.user = [this, m, ch, g](uint64_t id, std::string &name) {
        if (g)
            if (const Member *mem = g->member(id))
                if (!mem->nick.empty()) {
                    name = mem->nick;
                    return true;
                }
        if (m)
            if (const std::string *n = m->mentionName(id)) {
                name = *n;
                return true;
            }
        if (id == m_client.me().id) {
            name = m_client.me().displayName();
            return true;
        }
        if (ch)
            for (const auto &r : ch->recipients)
                if (r.id == id) {
                    name = r.displayName();
                    return true;
                }
        return false;
    };
    lk.role = [g](uint64_t id, std::string &name, uint32_t &color) {
        if (g)
            for (const auto &r : g->roles)
                if (r.id == id) {
                    name = r.name;
                    color = r.color;
                    return true;
                }
        return false;
    };
    lk.channel = [this](uint64_t id, std::string &name) {
        Channel *c = m_client.findChannel(id);
        if (!c)
            return false;
        name = c->isDm() ? c->label() : c->name;
        return true;
    };
    lk.time = [this](int64_t when, char style) {
        LocalTime t{};
        if (!localTime(when, t))
            return std::to_string(when);
        return discord::formatTimestamp(when, unixNow(), style,
                                        {t.year, t.month, t.day, t.hour, t.minute, t.second, t.weekday},
                                        m_settings.clock24, m_settings.date_format);
    };
    return lk;
}

// --- Message text (markdown) -------------------------------------------------

namespace {
constexpr uint16_t kCodeBlockRun = 0x8000;  // a line of a code block (no inline-code background)
constexpr float kCodeSize = 14, kQuoteIndent = 16, kListIndent = 20;
}  // namespace

std::string App::spoilerKey(const MessageLayout &L, int spoiler) const
{
    return "spoiler:" + std::to_string(L.id) + ":" + std::to_string(spoiler);
}

bool App::revealSpoilers(size_t li)
{
    if (li >= m_layout.size())
        return false;
    bool any = false;
    for (int i = 0; i < m_layout[li].spoilers; i++)
        any |= m_revealed.insert(spoilerKey(m_layout[li], i)).second;
    return any;
}

void App::layoutText(MessageLayout &L, const Message &m, const std::string &content, bool system, float width)
{
    namespace md = discord::md;
    md::Document doc;
    if (system) {
        // System messages are plain text.
        md::Line line;
        md::Span span;
        span.text = content;
        line.spans.push_back(span);
        doc.lines.push_back(line);
    } else if (!content.empty()) {
        doc = md::parse(content);
    }
    L.spoilers = doc.spoilers;
    const discord::MentionLookup lookup = mentionLookup(&m);

    // A piece of text with one style, ready to wrap.
    struct Item {
        std::string text;
        uint16_t style;
        int span, spoiler;
        int link;
    };
    float y = 0;
    bool first = true;
    for (const md::Line &line : doc.lines) {
        float x0 = line.quote ? kQuoteIndent : 0;
        float size = L.text_size;
        bool bold = false;
        Color fg = L.text_color;
        float top_gap = 0;
        switch (line.kind) {
        case md::LineKind::Heading1: size = 26, bold = true, top_gap = 8; break;
        case md::LineKind::Heading2: size = 22, bold = true, top_gap = 6; break;
        case md::LineKind::Heading3: size = 19, bold = true, top_gap = 4; break;
        case md::LineKind::Subtext: size = 13, fg = col::muted; break;
        default: break;
        }
        if (!first)
            y += top_gap;
        first = false;
        const float line_top = y;
        const size_t runs_start = L.runs.size();

        if (line.kind == md::LineKind::CodeBlock) {
            // A box with the code, wrapped to fit; tabs as four spaces.
            std::string code = line.spans.empty() ? std::string() : line.spans[0].text;
            for (size_t p; (p = code.find('\t')) != std::string::npos;)
                code.replace(p, 1, "    ");
            const float pad = 8, lh = m_r.lineHeight(kCodeSize);
            Rect box{x0, y + 4, width - x0, 0};
            float cy = box.y + pad;
            // Colours per byte (empty for plain blocks); each wrapped line
            // is found in the code to look its bytes up, then split where
            // the colour changes.
            std::vector<uint8_t> kinds = discord::syntax::highlight(code, line.lang);
            size_t cursor = 0;
            for (const auto &text : m_r.wrapText(code, kCodeSize, box.w - 2 * pad)) {
                size_t off = code.find(text, cursor);
                if (off == std::string::npos)
                    off = cursor;
                cursor = off + text.size();
                size_t seg = 0;
                float sx = box.x + pad;
                while (seg < text.size() || (seg == 0 && text.empty())) {
                    uint8_t kind = kinds.empty() || off + seg >= kinds.size() ? 0 : kinds[off + seg];
                    size_t end = seg;
                    while (end < text.size() &&
                           (kinds.empty() || off + end >= kinds.size() ? 0 : kinds[off + end]) == kind)
                        end++;
                    MessageLayout::Run run;
                    run.x = sx;
                    run.y = cy;
                    run.h = lh;
                    run.size = kCodeSize;
                    run.text = text.substr(seg, end - seg);
                    run.w = m_r.measureText(run.text, kCodeSize);
                    run.style = kCodeBlockRun;
                    run.fg = kind ? col::syntax[kind] : col::text;
                    sx += run.w;
                    L.runs.push_back(std::move(run));
                    if (end == seg)
                        break;
                    seg = end;
                }
                cy += lh;
            }
            box.h = cy + pad - box.y;
            L.code_boxes.push_back(box);
            y = box.y + box.h + 4;
        } else {
            // Bullet or number for list items.
            if (line.kind == md::LineKind::ListItem) {
                x0 += line.indent * kListIndent;
                MessageLayout::Run b;
                b.text = line.bullet;
                b.size = size;
                b.w = m_r.measureText(b.text, size);
                b.x = x0 + (line.bullet.size() > 3 ? 0 : 4);
                b.y = y;
                b.h = m_r.lineHeight(size);
                b.fg = col::muted;
                L.runs.push_back(b);
                x0 += std::max(kListIndent, b.w + 8);
            }
            // Spans -> items: mentions resolved (code stays literal), emotes
            // swapped for inline placeholders.
            std::vector<Item> items;
            for (const md::Span &sp : line.spans) {
                int link = -1;
                if ((sp.style & md::Link) && !sp.url.empty()) {
                    auto at = std::find(L.links.begin(), L.links.end(), sp.url);
                    link = (int)(at - L.links.begin());
                    if (at == L.links.end())
                        L.links.push_back(sp.url);
                }
                if (sp.style & md::Code) {
                    items.push_back({sp.text, sp.style, -1, sp.spoiler, link});
                    continue;
                }
                discord::MentionText mt = discord::resolveMentions(sp.text, lookup, !system);
                const int base = (int)L.span_styles.size();
                for (const auto &ms : mt.spans) {
                    MessageLayout::SpanStyle st{col::mention_fg, col::mention_bg};
                    if (ms.kind == discord::MentionKind::Role && ms.color)
                        st = {Color::hex(ms.color), Color::hex(ms.color, 26)};
                    else if (ms.kind == discord::MentionKind::Time)
                        st = {fg, col::overlay};
                    L.span_styles.push_back(st);
                }
                // Split at the mention markers.
                int active = -1;
                size_t seg = 0, i = 0;
                auto piece = [&](size_t end) {
                    if (end <= seg)
                        return;
                    uint32_t first_cp = Renderer::kInlineFirst + (uint32_t)L.emotes.size();
                    discord::EmoteText et = discord::extractEmotes(
                        std::string_view(mt.text).substr(seg, end - seg), first_cp, Renderer::kInlineLast);
                    for (const auto &e : et.emotes) {
                        float drawn = size * Renderer::kInlineSize * m_r.scale();
                        int px = 16;
                        while (px < drawn && px < 256)
                            px *= 2;
                        L.emotes.push_back(discord::emotePath(e, px));
                    }
                    items.push_back({et.text, sp.style, active < 0 ? -1 : base + active, sp.spoiler, link});
                };
                while (i < mt.text.size()) {
                    size_t start = i;
                    uint32_t cp = utf8Next(mt.text, i);
                    if (cp == discord::kMentionMarkEnd) {
                        piece(start);
                        active = -1;
                        seg = i;
                    } else if (cp >= discord::kMentionMarkFirst && cp < discord::kMentionMarkFirst + mt.spans.size()) {
                        piece(start);
                        active = (int)(cp - discord::kMentionMarkFirst);
                        seg = i;
                    }
                }
                piece(mt.text.size());
            }

            // Wrap: words and spaces from every item, greedy.
            const float lh = m_r.lineHeight(size), right = width;
            float x = x0;
            size_t line_first_run = L.runs.size();
            auto newLine = [&]() {
                y += lh;
                x = x0;
                line_first_run = L.runs.size();
            };
            for (const Item &it : items) {
                const int bits = ((bold || (it.style & md::Bold)) ? Renderer::kBold : 0) |
                                 ((it.style & md::Italic) ? Renderer::kItalic : 0);
                Renderer::Style style(m_r, bits);
                auto add = [&](std::string_view text, float w) {
                    // Extend the previous run when it's the same item and adjacent.
                    if (L.runs.size() > line_first_run) {
                        MessageLayout::Run &prev = L.runs.back();
                        if (prev.style == it.style && prev.span == it.span && prev.spoiler == it.spoiler &&
                            prev.link == it.link &&
                            prev.bold == bold && prev.y == y && std::abs(prev.x + prev.w - x) < 0.01f &&
                            prev.size == size) {
                            prev.text.append(text);
                            prev.w += w;
                            x += w;
                            return;
                        }
                    }
                    MessageLayout::Run run;
                    run.x = x;
                    run.y = y;
                    run.w = w;
                    run.h = lh;
                    run.size = size;
                    run.text = std::string(text);
                    run.style = it.style;
                    run.span = it.span;
                    run.spoiler = it.spoiler;
                    run.link = it.link;
                    run.bold = bold;
                    run.fg = fg;
                    L.runs.push_back(std::move(run));
                    x += w;
                };
                size_t i = 0;
                while (i < it.text.size()) {
                    bool space = it.text[i] == ' ';
                    size_t j = i;
                    while (j < it.text.size() && (it.text[j] == ' ') == space)
                        j++;
                    std::string_view tok = std::string_view(it.text).substr(i, j - i);
                    i = j;
                    float w = m_r.measureText(tok, size);
                    if (space) {
                        if (x > x0)
                            add(tok, w);  // no spaces at the start of a wrapped line
                        continue;
                    }
                    if (x + w > right && x > x0) {
                        // Drop the trailing space of the line we're leaving.
                        newLine();
                    }
                    if (w <= right - x) {
                        add(tok, w);
                        continue;
                    }
                    // A word wider than the line: break it by characters.
                    size_t k = 0, from = 0;
                    float acc = 0;
                    while (k < tok.size()) {
                        size_t s0 = k;
                        utf8Next(tok, k);
                        float cw = m_r.measureText(tok.substr(s0, k - s0), size);
                        if (x + acc + cw > right && s0 > from) {
                            add(tok.substr(from, s0 - from), acc);
                            newLine();
                            from = s0;
                            acc = 0;
                        }
                        acc += cw;
                    }
                    add(tok.substr(from), acc);
                }
            }
            y += lh;
            // Emote positions, from the runs on this line.
            for (size_t r = runs_start; r < L.runs.size(); r++) {
                MessageLayout::Run &run = L.runs[r];
                if (run.style & kCodeBlockRun)
                    continue;
                if (run.text.find("\xF3") == std::string::npos)  // U+F0000.. start with F3
                    continue;
                const int bits = ((run.bold || (run.style & md::Bold)) ? Renderer::kBold : 0) |
                                 ((run.style & md::Italic) ? Renderer::kItalic : 0);
                Renderer::Style style(m_r, bits);
                size_t i = 0;
                while (i < run.text.size()) {
                    size_t start = i;
                    uint32_t cp = utf8Next(run.text, i);
                    if (cp >= Renderer::kInlineFirst && cp < Renderer::kInlineFirst + L.emotes.size()) {
                        MessageLayout::EmoteAt e;
                        float slot = run.size * Renderer::kInlineAdvance;
                        e.size = run.size * Renderer::kInlineSize;
                        e.x = run.x + m_r.measureText(std::string_view(run.text).substr(0, start), run.size) +
                              (slot - e.size) / 2;
                        e.y = run.y + (run.h - e.size) / 2;
                        e.index = cp - Renderer::kInlineFirst;
                        e.spoiler = run.spoiler;
                        L.emote_at.push_back(e);
                    }
                }
            }
        }
        // Quote bar beside the line (joined with the one above).
        if (line.quote) {
            float bar_top = line_top, bar_h = y - line_top;
            if (!L.quote_bars.empty() && std::abs(L.quote_bars.back().y + L.quote_bars.back().h - bar_top) < 0.5f)
                L.quote_bars.back().h += bar_h;
            else
                L.quote_bars.push_back({0, bar_top, 4, bar_h});
        }
    }
    L.text_h = y;
}

void App::rebuildLayout(float width)
{
    auto &cm = m_client.messages(m_openChannel);
    uint32_t version = m_client.messagesVersion();
    if (version == m_layoutVersion && m_layoutChannel == m_openChannel)
        return;
    // Scrolled up: keep the message at the view's bottom edge where it is,
    // so new messages (or anything else that changes height below it)
    // don't push what you're reading up. The scroll is measured from the
    // bottom, so it grows by however much the layout grew below the anchor.
    Snowflake anchor_id = 0;
    float anchor_off = 0;
    if (m_layoutChannel == m_openChannel && m_msgScroll > 0 && !m_layout.empty()) {
        float edge = m_layoutHeight - m_msgScroll;  // layout y at the view's bottom
        for (size_t i = m_layout.size(); i-- > 0;) {
            const MessageLayout &L = m_layout[i];
            if (L.id && L.top <= edge) {
                anchor_id = L.id;
                anchor_off = edge - L.top;
                break;
            }
        }
    }
    m_layoutVersion = version;
    m_layoutChannel = m_openChannel;
    m_layout.clear();
    m_layoutHeight = 0;

    const float text_w = width - kMsgTextX - 24;
    const float lh = m_r.lineHeight(kTextSize);
    Snowflake prev_author = 0;
    uint64_t prev_ms = 0;
    Channel *open_ch = m_client.findChannel(m_openChannel);
    const Guild *guild = open_ch && open_ch->guild_id ? m_client.findGuild(open_ch->guild_id) : nullptr;
    for (const Message &m : cm.messages) {
        MessageLayout L;
        L.id = m.id;
        uint64_t ms = m.id ? snowflakeUnixMs(m.id) : prev_ms;
        bool system = m.type != 0 && m.type != 19 && m.type != 20 && m.type != 23;
        L.show_header = m.author.id != prev_author || ms - prev_ms > kGroupWindowMs || m.has_reply || system;
        prev_author = m.author.id;
        prev_ms = ms;
        L.author = guild && !m.webhook ? guild->nameFor(m.author) : m.author.displayName();
        L.author_id = m.author.id;
        L.username = m.author.username;
        L.bot = m.author.bot;
        L.webhook = m.webhook;
        uint32_t role_color = guild && !m.webhook ? guild->colorFor(m.author.id) : 0;
        L.author_color = role_color ? Color::hex(role_color) : col::bright;
        L.avatar = discord::cdn::avatarPath(m.author);
        L.time = m.id ? formatTime(ms / 1000, m_settings.clock24, m_settings.date_format) : "";
        L.text_color = m.failed ? col::danger : m.pending ? col::faint : col::text;

        std::string content = m.content;
        if (system) {
            switch (m.type) {
            case 7: content = L.author + " joined the server."; break;
            case 6: content = L.author + " pinned a message."; break;
            case 8: content = L.author + " boosted the server."; break;
            case 1: content = L.author + " added someone to the group."; break;
            case 2: content = L.author + " removed someone from the group."; break;
            case 3: content = L.author + " started a call."; break;
            case 4: content = L.author + " changed the channel name."; break;
            case 18: content = L.author + " started a thread: " + m.content; break;
            case 21: content = "This thread was started from a message."; break;
            default: if (content.empty()) content = "(system message)"; break;
            }
            L.text_color = col::muted;
        }
        if (!system && m.contentIsEmbedLink())
            content.clear();  // the GIF/image below is the message
        if (!m.pending && !m.failed) {
            Snowflake me = m_client.me().id;
            L.mentions_me = m.mention_everyone ||
                            std::find(m.mention_users.begin(), m.mention_users.end(), me) != m.mention_users.end();
            if (!L.mentions_me && !m.mention_roles.empty() && m.guild_id)
                if (Guild *g = m_client.findGuild(m.guild_id))
                    for (Snowflake r : m.mention_roles)
                        if (std::find(g->my_roles.begin(), g->my_roles.end(), r) != g->my_roles.end())
                            L.mentions_me = true;
        }
        L.text_size = discord::extractEmotes(content, Renderer::kInlineFirst, Renderer::kInlineLast).jumbo
                          ? kJumboTextSize
                          : kTextSize;
        layoutText(L, m, content, system, text_w);
        if (m.has_reply) {
            std::string reply_name = m.reply_author;
            if (guild)
                if (const Member *rm = guild->member(m.reply_author_id))
                    if (!rm->nick.empty())
                        reply_name = rm->nick;
            std::string r = (reply_name.empty() ? "" : "@" + reply_name + " ") +
                            discord::emotesAsText(discord::resolveMentions(discord::md::plainText(m.reply_content), mentionLookup(&m), false).text);
            for (auto &c : r)
                if (c == '\n')
                    c = ' ';
            L.reply = r;
            L.reply_w = text_w;
        }
        const float img_max_w = std::min(400.0f, text_w), img_max_h = 300;
        auto addImage = [&](const std::string &source, const std::string &name, int sw, int sh, bool spoiler,
                            const std::string &animated) {
            ImageBlock b;
            b.source = source;
            b.animated = animated;
            b.name = name;
            b.src_w = sw;
            b.src_h = sh;
            b.spoiler = spoiler;
            fitImage(sw, sh, img_max_w, img_max_h, false, b.w, b.h);
            float s = m_r.scale();
            b.url = discord::cdn::sizedImageUrl(source, (int)std::ceil(b.w * s), (int)std::ceil(b.h * s));
            L.images.push_back(std::move(b));
        };
        for (const auto &a : m.attachments) {
            if (L.images.size() >= 10)
                break;
            if (a.isImage()) {
                addImage(discord::cdn::attachmentImageUrl(a), a.filename, a.width, a.height, a.spoiler, {});
            } else if (a.isVideo() && m_settings.videos) {
                // The media proxy gives a still of the video's first frame.
                addImage(discord::cdn::attachmentImageUrl(a), a.filename, a.width, a.height, a.spoiler, {});
                L.images.back().video = a.url;
                L.images.back().video_size = a.size;
            }
        }
        for (const auto &e : m.embed_images) {
            addImage(e.url, {}, e.width, e.height, false, e.animated_url);
            // GIF embeds we can't animate: say where they come from, once, so
            // support for the provider can be added.
            if (e.gifv && e.animated_url.empty()) {
                static std::set<std::string> logged;
                if (logged.size() < 50 && logged.insert(e.video_url).second)
                    logf("app: can't animate a %s GIF: video %s, still %s",
                         e.provider.empty() ? "(unknown provider)" : e.provider.c_str(), e.video_url.c_str(),
                         discord::cdn::imageCacheKey(e.url).c_str());
            }
        }

        for (const auto &a : m.attachments) {
            if (a.isImage() || (a.isVideo() && m_settings.videos))
                continue;
            char size_buf[32];
            snprintf(size_buf, sizeof(size_buf), " (%.1f KB)", a.size / 1024.0);
            L.extras.push_back({"[file] " + a.filename + size_buf, col::link});
        }
        if (m.embed_count && !(m.embed_summary.empty() && !m.embed_images.empty())) {
            std::string e = m.embed_summary.empty() ? "[embed]" : "[embed] " + m.embed_summary;
            for (auto &c : e)
                if (c == '\n')
                    c = ' ';
            L.extras.push_back({m_r.ellipsize(e, kSmallSize, text_w), col::muted});
        }
        if (!m.uploading.empty())
            L.extras.push_back({(m.pending ? "Uploading " : "Not sent: ") + m.uploading + (m.pending ? "..." : ""),
                                m.pending ? col::muted : col::danger});
        if (m.failed)
            L.extras.push_back({m.error.empty() ? "Failed to send." : "Failed to send: " + m.error, col::danger});
        // A thread started from this message (not inside forum posts: there
        // the opening message is the post itself).
        if (m.thread_id && m.thread_id != m_openChannel) {
            L.thread_id = m.thread_id;
            L.thread_name = m.thread_name.empty() ? "Thread" : m.thread_name;
            int n = m.thread_count;
            if (Channel *t = m_client.findChannel(m.thread_id))
                n = std::max(n, t->message_count);
            L.thread_info = n > 0 ? std::to_string(n) + (n == 1 ? " message" : " messages") + "  ›  See thread"
                                  : "See thread";
        }

        L.can_reply = m.id && !m.pending && !m.failed && !system;
        {
            float cx = 0;
            int row = 0;
            for (const auto &r : m.reactions) {
                MessageLayout::Chip c;
                c.reaction = r;
                c.image = discord::reactionImage(r, 48);
                c.count = std::to_string(r.count);
                c.w = 8 + kChipEmoji + 6 + m_r.measureText(c.count, 13) + 9;
                if (cx > 0 && cx + c.w > text_w) {
                    cx = 0;
                    row++;
                }
                c.x = cx;
                c.row = row;
                cx += c.w + kChipGap;
                L.chips.push_back(std::move(c));
            }
        }

        float h = 0;
        if (L.show_header)
            h += 14 + lh;  // gap + name row
        if (!L.reply.empty())
            h += 20;
        h += L.text_h;
        for (const auto &img : L.images)
            h += img.h + 6;
        if (!L.images.empty() && L.text_h > 0)
            h += 4;
        h += L.extras.size() * (kSmallSize * 1.5f);
        if (L.thread_id)
            h += kThreadBoxH + 6;
        if (!L.chips.empty())
            h += 4 + (L.chips.back().row + 1) * (kChipH + kChipGap);
        h += L.show_header ? 4 : 2;
        if (L.show_header)  // room for the avatar
            h = std::max(h, 14 + (L.reply.empty() ? 0.0f : 20.0f) + 19 + kMsgAvatarR + 6);
        L.height = h;
        L.top = m_layoutHeight;
        m_layoutHeight += h;
        m_layout.push_back(std::move(L));
    }
    m_layoutHeight += 12;
    if (anchor_id) {
        for (const MessageLayout &L : m_layout)
            if (L.id == anchor_id) {
                m_msgScroll = std::max(0.0f, m_layoutHeight - (L.top + anchor_off));
                break;
            }
    }
}

void App::drawMessages(Rect area)
{
    // What can be tapped is collected while drawing: start empty, so the
    // forum list (or no channel) never leaves the last chat's targets live.
    m_imageHits.clear();
    m_reactionHits.clear();
    m_messageHits.clear();
    m_avatarHits.clear();
    m_spoilerHits.clear();
    m_linkHits.clear();
    m_moreButtonLayout = -1;
    m_threadHits.clear();
    if (inForum()) {
        m_forumHits.clear();
        drawForum(area);
        return;
    }
    m_forumHits.clear();
    m_r.fillRect(area, col::bg_messages);
    Channel *ch = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;

    // Header.
    m_r.fillRect({area.x, area.y + kHeaderH - 1, area.w, 1}, col::bg_guilds);
    if (!ch) {
        const char *msg = m_client.ready() ? "Pick a channel to start chatting." : "";
        m_r.drawText(area.x + area.w / 2 - m_r.measureText(msg, 18) / 2, area.y + area.h / 2 - 12,
                     msg, 18, col::muted);
        return;
    }
    std::string title = ch->label();
    float tx0 = sidebarButtonRect().x + sidebarButtonRect().w + 10;
    if (hasMessagesBack()) {
        // A forum post or thread: a back arrow to where it was opened from
        // (B does the same on a controller).
        Rect b = messagesBackRect();
        if (hovering(b))
            m_r.fillRoundRect(b, 8, col::hover);
        drawIcon("arrow/back", {b.x + 8, b.y + 8, 24, 24}, hovering(b) ? col::bright : col::text);
        tx0 = b.x + b.w + 6;
    }
    Channel *thread_parent = ch->isThread() ? m_client.findChannel(ch->parent_id) : nullptr;
    if (thread_parent) {
        // "parent > thread", like Discord's header.
        drawIcon(thread_parent->isForum() ? "forum" : "hash", {tx0, area.y + 13, 22, 22}, col::muted);
        tx0 += 28;
        float pw = drawLabel(tx0, area.y + 15, thread_parent->name, 16, col::muted, area.w / 5);
        tx0 += pw + 10;
        drawIcon("chevron", {tx0, area.y + 18, 12, 12}, col::faint);
        tx0 += 20;
    }
    if (!ch->isDm()) {
        drawIcon(ch->isThread() ? "thread" : "hash", {tx0, area.y + 13, 22, 22}, col::muted);
        tx0 += 28;
        title = ch->name;
    }
    float tw;
    {
        Renderer::Bold b(m_r);
        tw = drawLabel(tx0, area.y + 14, title, 17, col::bright, area.w / 2) + (tx0 - area.x - 18);
    }
    if (!ch->isDm() && !ch->isThread())
        title = "#" + ch->name;  // for the placeholder and the welcome line
    if (!ch->topic.empty()) {
        std::string topic = discord::emotesAsText(discord::resolveMentions(discord::md::plainText(ch->topic), mentionLookup(nullptr), false).text);
        for (auto &c : topic)
            if (c == '\n')
                c = ' ';
        m_r.fillRect({area.x + 30 + tw, area.y + 14, 1, 22}, col::bg_input);
        m_r.drawText(area.x + 42 + tw, area.y + 17, m_r.ellipsize(topic, kSmallSize, area.w - tw - 64),
                     kSmallSize, col::muted);
    }

    Rect view{area.x, area.y + kHeaderH, area.w, area.h - kHeaderH - kInputH - m_inputExtraH};
    const bool reply_bar = replying();
    if (reply_bar)
        view.h -= kReplyBarH;
    auto &cm = m_client.messages(m_openChannel);
    rebuildLayout(area.w);

    float max_scroll = std::max(0.0f, m_layoutHeight - view.h);
    const int sel = selectedIndex();
    if (m_selActive && sel < 0 && !m_layout.empty())
        m_selActive = false;  // the message went away
    if (sel >= 0 && m_selScrollPending) {
        // Keep the highlighted message in view, with a margin.
        m_selScrollPending = false;
        const MessageLayout &S = m_layout[sel];
        const float margin = 24;
        // m_msgScroll is the distance from the bottom: at least min_scroll
        // shows its top, at most max_sel_scroll shows its bottom.
        float min_scroll = m_layoutHeight - S.top - view.h + margin;
        float max_sel_scroll = m_layoutHeight - (S.top + S.height) - margin;
        if (S.height + 2 * margin > view.h)
            m_msgScroll = min_scroll;  // taller than the view: show its top
        else
            m_msgScroll = std::clamp(m_msgScroll, min_scroll, max_sel_scroll);
        m_msgScroll = std::max(0.0f, m_msgScroll);
        m_msgScroller.stop();
    }
    m_msgScroller.update(m_msgScroll, 0.0f, max_scroll + (cm.reached_start ? 0 : 40), view.h, m_frameDt);
    if (cm.loaded && !cm.loading && !cm.reached_start && m_msgScroll >= max_scroll - 300)
        m_client.loadOlder(m_openChannel);

    m_r.pushClip(view);
    float y = view.y + view.h - m_layoutHeight + m_msgScroll;
    if (cm.reached_start && cm.loaded) {
        std::string welcome = "This is the start of " + title + ".";
        m_r.drawText(view.x + 18, y - 34, welcome, kSmallSize, col::faint);
    } else if (cm.loading) {
        m_r.drawText(view.x + 18, y - 30, "Loading...", kSmallSize, col::faint);
    }
    const float lh = m_r.lineHeight(kTextSize);
    const float tx = view.x + kMsgTextX;
    for (size_t li = 0; li < m_layout.size(); li++) {
        const MessageLayout &L = m_layout[li];
        if (y + L.height < view.y || y > view.y + view.h) {
            y += L.height;
            continue;
        }
        const float msg_top = y;
        {
            float top = std::max(y, view.y), bottom = std::min(y + L.height, view.y + view.h);
            m_messageHits.push_back({{view.x, top, view.w, bottom - top}, li});
        }
        const bool hovered = m_mouseMode && !m_composeMenuOpen && hovering(m_messageHits.back().first);
        if (hovered && (int)li != sel)
            m_r.fillRect({view.x, y, view.w, L.height}, Color(0, 0, 0, 18));
        float cy = y;
        if (L.mentions_me) {
            m_r.fillRect({view.x, y, view.w, L.height}, Color(240, 177, 50, 20));
            m_r.fillRect({view.x, y, 2, L.height}, col::warn);
        }
        if (L.show_header) {
            cy += 14;
            if (!L.reply.empty()) {
                m_r.fillRect({view.x + 34, cy + 8, 2, 12}, col::faint);
                m_r.fillRect({view.x + 34, cy + 8, 28, 2}, col::faint);
                drawLabel(tx, cy + 1, L.reply, 13, col::muted, L.reply_w);
                cy += 20;
            }
            Rect av{view.x + kMsgAvatarX - kMsgAvatarR, cy + 19 - kMsgAvatarR, kMsgAvatarR * 2, kMsgAvatarR * 2};
            if (hovering(av) && !partFocused(li, PartKind::Avatar)) {
                // An antialiased ring (fillCircle is a polygon with hard edges).
                const float ring = kMsgAvatarR + 3;
                float ax = view.x + kMsgAvatarX, ay = cy + 19;
                m_r.fillShape({ax - ring, ay - ring, ring * 2, ring * 2}, Shape::Circle, col::bright);
            }
            drawAvatar(view.x + kMsgAvatarX, cy + 19, kMsgAvatarR, L.author, L.author_id, L.avatar);
            if (partFocused(li, PartKind::Avatar))
                drawFocusCircle(view.x + kMsgAvatarX, cy + 19, kMsgAvatarR);
            if (av.y + av.h > view.y && av.y < view.y + view.h)
                m_avatarHits.push_back({av, li});
            float nw;
            {
                Renderer::Bold b(m_r);
                nw = drawLabel(tx, cy, L.author, kTextSize, L.author_color, view.w / 2);
            }
            m_r.drawText(tx + nw + 10, cy + 3, L.time, 12, col::faint);
            cy += lh;
        }
        // Text: code boxes and quote bars, then the runs, then emotes.
        for (const Rect &b : L.code_boxes) {
            Rect r{tx + b.x, cy + b.y, b.w, b.h};
            m_r.fillRoundRect(r, 6, col::bg_guilds);
            m_r.fillRoundRect({r.x + 1, r.y + 1, r.w - 2, r.h - 2}, 5, col::bg_panel);
        }
        for (const Rect &b : L.quote_bars)
            m_r.fillRoundRect({tx + b.x, cy + b.y, b.w, b.h}, 2, col::faint);
        for (const auto &run : L.runs) {
            float rx = tx + run.x, ry = cy + run.y;
            if (ry + run.h < view.y || ry > view.y + view.h)
                continue;
            namespace md = discord::md;
            bool hidden = run.spoiler >= 0 && !m_revealed.count(spoilerKey(L, run.spoiler));
            if (hidden) {
                Rect r{rx - 1, ry + 1, run.w + 2, run.h - 2};
                m_r.fillRect(r, hovering(r) ? col::selected : col::bg_guilds);
                float top = std::max(r.y, view.y), bottom = std::min(r.y + r.h, view.y + view.h);
                m_spoilerHits.push_back({{r.x, top, r.w, bottom - top}, li, run.spoiler});
                continue;
            }
            if (run.spoiler >= 0)
                m_r.fillRect({rx - 1, ry + 1, run.w + 2, run.h - 2}, col::overlay);
            Color fg = run.fg;
            if (run.span >= 0 && (size_t)run.span < L.span_styles.size()) {
                const auto &st = L.span_styles[run.span];
                m_r.fillRoundRect({rx - 2, ry + 1, run.w + 4, run.h - 2}, 4, st.bg);
                fg = st.fg;
            }
            if ((run.style & md::Code) && !(run.style & kCodeBlockRun)) {
                m_r.fillRoundRect({rx - 3, ry + 1, run.w + 6, run.h - 2}, 4, col::bg_panel);
                fg = col::text;
            }
            bool link_under = false;
            if (run.style & md::Link)
                fg = col::link;
            if (run.link >= 0) {
                Rect r{rx - 2, ry, run.w + 4, run.h};
                float top = std::max(r.y, view.y), bottom = std::min(r.y + r.h, view.y + view.h);
                m_linkHits.push_back({{r.x, top, r.w, bottom - top}, li, run.link});
                bool focus = partFocused(li, PartKind::Link, (size_t)run.link);
                link_under = focus || hovering(r);
                if (focus)
                    drawFocusRing({rx - 3, ry + 2, run.w + 6, run.h - 4}, 4);
            }
            {
                const int bits = ((run.bold || (run.style & md::Bold)) ? Renderer::kBold : 0) |
                                 ((run.style & md::Italic) ? Renderer::kItalic : 0);
                Renderer::Style style(m_r, bits);
                m_r.drawText(rx, ry + (run.h - m_r.lineHeight(run.size)) / 2, run.text, run.size, fg);
            }
            if ((run.style & md::Underline) || link_under)
                m_r.fillRect({rx, ry + m_r.ascent(run.size) + 2, run.w, 1.5f}, fg);
            if (run.style & md::Strike)
                m_r.fillRect({rx, ry + run.h * 0.5f, run.w, 1.5f}, fg);
        }
        for (const auto &e : L.emote_at) {
            if (e.spoiler >= 0 && !m_revealed.count(spoilerKey(L, e.spoiler)))
                continue;
            Rect r{tx + e.x, cy + e.y, e.size, e.size};
            if (r.y + r.h < view.y || r.y > view.y + view.h || e.index >= L.emotes.size())
                continue;
            if (GLuint tex = m_images.get(L.emotes[e.index]))
                m_r.drawImage(tex, r, Shape::Rect);
            else
                m_r.fillRoundRect(r, 4, col::bg_input);
        }
        cy += L.text_h;
        if (!L.images.empty() && L.text_h > 0)
            cy += 4;
        for (size_t ii = 0; ii < L.images.size(); ii++) {
            const ImageBlock &img = L.images[ii];
            Rect r{tx, cy + 2, img.w, img.h};
            cy += img.h + 6;
            if (r.y + r.h < view.y || r.y > view.y + view.h)
                continue;
            bool hidden = img.spoiler && !m_revealed.count(img.source);
            bool failed = false;
            // GIF embeds: the still shows until the animation has loaded.
            bool anim_failed = false;
            GLuint tex = hidden || img.animated.empty() ? 0 : m_images.get(img.animated, &anim_failed);
            if (anim_failed) {
                static std::set<std::string> logged;
                if (logged.size() < 50 && logged.insert(img.animated).second)
                    logf("app: no GIF at %s, showing the still", img.animated.c_str());
            }
            if (!tex && !hidden)
                tex = m_images.get(img.url, &failed);
            if (tex) {
                m_r.drawImage(tex, r, Shape::Rounded);
                if (hovering(r))
                    m_r.fillRoundRect(r, 6, col::overlay);
            } else {
                m_r.fillRoundRect(r, 6, hovering(r) ? col::hover : col::bg_input);
                const char *label = hidden ? "SPOILER" : !img.video.empty() ? "" : failed ? "Image unavailable" : "Loading image...";
                float size = hidden ? 15 : 13;
                m_r.drawText(r.x + r.w / 2 - m_r.measureText(label, size) / 2, r.y + r.h / 2 - size * 0.7f, label,
                             size, hidden ? col::bright : col::faint);
            }
            if (partFocused(li, PartKind::Image, ii))
                drawFocusRing(r, 6);
            if (!img.video.empty() && !hidden) {
                // A play button.
                float cx = r.x + r.w / 2, cy2 = r.y + r.h / 2;
                m_r.fillShape({cx - 26, cy2 - 26, 52, 52}, Shape::Circle, Color(0, 0, 0, hovering(r) ? 200 : 150));
                drawIcon("play", {cx - 11, cy2 - 13, 26, 26});
            }
            // Only the visible part counts for taps.
            float top = std::max(r.y, view.y), bottom = std::min(r.y + r.h, view.y + view.h);
            m_imageHits.push_back({{r.x, top, r.w, bottom - top}, li, ii});
        }
        for (const auto &e : L.extras) {
            m_r.drawText(tx, cy + 2, e.first, kSmallSize, e.second);
            cy += kSmallSize * 1.5f;
        }
        if (L.thread_id) {
            Rect r{tx, cy + 3, std::min(420.0f, view.x + view.w - 24 - tx), kThreadBoxH};
            m_r.fillRoundRect(r, 6, hovering(r) ? col::selected : col::bg_panel);
            if (partFocused(li, PartKind::Thread))
                drawFocusRing(r, 6);
            drawIcon("thread", {r.x + 12, r.y + r.h / 2 - 10, 20, 20}, col::muted);
            {
                Renderer::Bold b(m_r);
                drawLabel(r.x + 42, r.y + 6, L.thread_name, 15, col::bright, r.w - 54);
            }
            m_r.drawText(r.x + 42, r.y + 26, m_r.ellipsize(L.thread_info, 13, r.w - 54), 13, col::link);
            float top = std::max(r.y, view.y), bottom = std::min(r.y + r.h, view.y + view.h);
            if (bottom > top)
                m_threadHits.push_back({{r.x, top, r.w, bottom - top}, li});
            cy += kThreadBoxH + 6;
        }
        if (!L.chips.empty()) {
            cy += 4;
            for (size_t ci = 0; ci < L.chips.size(); ci++) {
                const auto &c = L.chips[ci];
                Rect r{tx + c.x, cy + c.row * (kChipH + kChipGap), c.w, kChipH};
                if (r.y + r.h < view.y || r.y > view.y + view.h)
                    continue;
                bool chip_focus = partFocused(li, PartKind::Reaction, ci);
                drawChip(r, c, chip_focus);
                if (chip_focus)
                    drawFocusRing(r, 8);
                float top = std::max(r.y, view.y), bottom = std::min(r.y + r.h, view.y + view.h);
                m_reactionHits.push_back({{r.x, top, r.w, bottom - top}, li, ci});
            }
        }
        // A "..." button for the message's menu, on the hovered message or
        // the one picked by tapping (the controller uses (X) instead).
        if (L.id && L.can_reply && ((int)li == sel || hovered) && (m_mouseMode || m_touching || m_selActive)) {
            Rect b{view.x + view.w - 36 - 16, std::max(msg_top + 4, view.y + 4), 36, 26};
            // Hidden while its menu is open: the menu grows out of it.
            const bool menu_open = m_composeMenuOpen && m_menuMessage == L.id;
            if (b.y + b.h <= view.y + view.h && !menu_open) {
                bool on = hovering(b) && !partFocused(li, PartKind::More);  // the controller's focus is the ring
                if (partFocused(li, PartKind::More))
                    drawFocusRing({b.x - 1, b.y - 1, b.w + 2, b.h + 2}, 7);
                m_r.fillRoundRect({b.x - 1, b.y - 1, b.w + 2, b.h + 2}, 7, on ? col::bright : col::bg_guilds);
                m_r.fillRoundRect(b, 6, on ? col::accent : col::bg_panel);
                for (int d = -1; d <= 1; d++)
                    m_r.fillCircle(b.x + b.w / 2 + d * 8, b.y + b.h / 2, 2.2f, on ? col::on_accent : col::text);
            }
            if (b.y + b.h <= view.y + view.h) {
                m_moreButton = b;
                m_moreButtonLayout = (int)li;
            }
        }
        // The highlighted message itself has the controller's focus: the
        // same white outline as everything else (a part inside it, like
        // the avatar or a picture, gets its own outline instead).
        if ((int)li == sel && m_pane == Pane::Messages && !m_mouseMode && !m_composeFocus &&
            m_selPart.kind == PartKind::None)
            drawFocusRing({view.x + 10, msg_top + 5, view.w - 20, L.height - 10}, 8);
        y += L.height;
    }
    if (!cm.error.empty())
        m_r.drawText(view.x + 18, view.y + view.h - 30, cm.error, kSmallSize, col::danger);
    m_r.popClip();

    // "Jump to present" when scrolled up.
    if (m_msgScroll > 200) {
        Rect pill = jumpPillRect();
        m_r.fillRoundRect(pill, 14, hovering(pill) ? col::accent_hover : col::accent);
        const char *t = m_mouseMode ? "Jump to latest" : "(RS) Jump to latest";
        m_r.drawText(pill.x + pill.w / 2 - m_r.measureText(t, 13) / 2, pill.y + 6, t, 13, col::on_accent);
    }

    // "Replying to @name", with an x to cancel.
    if (reply_bar) {
        const Draft *d = currentDraft();
        Rect b = replyBarRect();
        m_r.fillRect({view.x, b.y, view.w, b.h + 4}, col::bg_messages);
        m_r.fillRoundRect(b, 6, col::bg_panel);
        float w = m_r.drawText(b.x + 12, b.y + 6, "Replying to ", 13, col::muted);
        Renderer::Bold bold(m_r);
        drawLabel(b.x + 12 + w, b.y + 6, "@" + d->reply_name, 13, col::bright, b.w - w - 60);
        Rect x = cancelReplyRect();
        if (hovering(x))
            m_r.fillRoundRect(x, 5, col::hover);
        if (composeFocused(ComposeItem::CancelReply))
            drawFocusRing(x, 5);
        drawIcon("close", {x.x + x.w / 2 - 8, x.y + x.h / 2 - 8, 16, 16},
                 hovering(x) || composeFocused(ComposeItem::CancelReply) ? col::bright : col::muted);
    }

    // Input bar: the draft (or a placeholder) and a send button.
    Rect input = inputBoxRect();
    bool can_send = m_client.canSend(*ch);
    m_r.fillRoundRect(input, 8, col::bg_input);
    if (composeFocused(ComposeItem::Text))
        drawFocusRing(input, 8);
    uint64_t cooldown = can_send ? m_client.sendCooldownMs(*ch) : 0;
    Draft *dr = currentDraft();
    // Emotes and emoji show as pictures, as they'll be sent.
    discord::EmoteText draft_et = draftEmotes(dr ? std::string_view(dr->text) : std::string_view(), ch);
    std::string draft = draft_et.text;
    for (auto &c : draft)
        if (c == '\n')
            c = ' ';
    bool has_text = draft.find_first_not_of(' ') != std::string::npos;
    bool has_draft = draftHasContent(dr);
    // Left: a "+" for attaching, then the attached screenshot with an x.
    float text_x = input.x + 16;
    if (can_send) {
        Rect a = attachButtonRect();
        float cx = a.x + a.w / 2, cy = a.y + a.h / 2;
        bool a_on = hovering(a) || composeFocused(ComposeItem::Attach);
        drawIcon("add", {cx - 12, cy - 12, 24, 24}, a_on ? col::bright : col::muted);
        if (composeFocused(ComposeItem::Attach))
            drawFocusCircle(cx, cy, 14);
        text_x = a.x + a.w + 8;
        if (dr && dr->has_image) {
            Rect t{input.x + 42, input.y + input.h - 35, 53, 30};
            if (GLuint tex = m_images.get(dr->image.key))
                m_r.drawImage(tex, t, Shape::Rounded);
            else
                m_r.fillRoundRect(t, 4, col::selected);
            if (dr->image.video)
                drawIcon("play", {t.x + t.w / 2 - 8, t.y + t.h / 2 - 8, 16, 16}, Color(255, 255, 255, 230));
            Rect x = removeImageRect();
            float xc = x.x + x.w / 2, yc = x.y + x.h / 2;
            bool x_on = hovering(x);
            m_r.fillShape({xc - 10, yc - 10, 20, 20}, Shape::Circle, x_on ? col::danger : col::selected);
            drawIcon("close", {xc - 6, yc - 6, 12, 12}, x_on ? col::on_accent : col::text);
            if (composeFocused(ComposeItem::RemoveImage))
                drawFocusCircle(xc, yc, 10);
            text_x = x.x + x.w + 10;
        }
    }
    const float text_w = input.x + input.w - 16 - (can_send ? 112 : 0) - text_x;
    const bool kbd = m_kbdTyping && m_kbdChannel == m_openChannel && dr;
    float extra_h = 0;
    if (kbd) {
        // Typing on a keyboard: the draft as it is, wrapped, with a caret.
        // The box grows to five lines, then follows the caret.
        const std::string &text = dr->text;
        m_caret = std::min(m_caret, text.size());
        struct Line { size_t start, end; };
        std::vector<Line> lines;
        auto width = [&](size_t a, size_t b) {
            return m_r.measureText(draftEmotes(std::string_view(text).substr(a, b - a), ch).text, 16);
        };
        for (size_t p = 0; p <= text.size();) {
            size_t nl = text.find('\n', p);
            size_t pend = nl == std::string::npos ? text.size() : nl;
            size_t start = p;
            while (true) {
                if (width(start, pend) <= text_w) {
                    lines.push_back({start, pend});
                    break;
                }
                // The longest piece that fits, broken after a space if there is one.
                size_t fit = start, space = std::string::npos;
                for (size_t i = start; i < pend;) {
                    size_t n = i + 1;
                    while (n < pend && ((unsigned char)text[n] & 0xC0) == 0x80)
                        n++;
                    if (width(start, n) > text_w)
                        break;
                    if (text[i] == ' ')
                        space = n;
                    fit = i = n;
                }
                if (fit == start)  // not even one character: take it anyway
                    for (fit = start + 1; fit < pend && ((unsigned char)text[fit] & 0xC0) == 0x80;)
                        fit++;
                size_t brk = space != std::string::npos && space > start ? space : fit;
                lines.push_back({start, brk});
                start = brk;
            }
            if (nl == std::string::npos)
                break;
            p = nl + 1;
        }
        m_kbdLines.clear();
        for (const Line &L : lines)
            m_kbdLines.push_back({L.start, L.end});
        size_t caret_line = 0;
        for (size_t i = 0; i < lines.size(); i++)
            if (m_caret >= lines[i].start && m_caret <= lines[i].end)
                caret_line = i;  // the later line wins at a wrap
        const float lh = m_r.lineHeight(16);
        const int visible = std::min<int>((int)lines.size(), 5);
        extra_h = (visible - 1) * lh;
        size_t first = caret_line + 1 > (size_t)visible ? caret_line + 1 - visible : 0;
        float ty = input.y + 10;
        for (size_t i = first; i < lines.size() && i < first + visible; i++, ty += lh) {
            const Line &L = lines[i];
            discord::EmoteText et = draftEmotes(std::string_view(text).substr(L.start, L.end - L.start), ch);
            drawEmoteText(text_x, ty, et, et.text, 16, col::text);
            if (i == caret_line && ((m_frameTime - m_caretMovedAt) % 1060) < 530) {
                float cx = text_x + width(L.start, m_caret);
                m_r.fillRect({cx, ty + 1, 2, 19}, col::bright);
            }
        }
    } else if (has_text) {
        // Show the end of a long draft, where the user was typing.
        std::string shown = draft;
        if (m_r.measureText(shown, 16) > text_w) {
            size_t cut = 0;
            while (cut < shown.size() && m_r.measureText(std::string_view(shown).substr(cut), 16) >
                                             text_w - m_r.measureText("...", 16)) {
                cut++;
                while (cut < shown.size() && ((unsigned char)shown[cut] & 0xC0) == 0x80)
                    cut++;
            }
            shown = "..." + shown.substr(cut);
        }
        drawEmoteText(text_x, input.y + input.h - 30, draft_et, shown, 16, can_send ? col::text : col::faint);
    } else {
        std::string placeholder = !can_send          ? "You can't send messages here."
                                  : has_draft      ? (m_mouseMode ? "Add a message" : "(X) Add a message")
                                  : m_mouseMode    ? "Message " + title
                                                   : "(X) Message " + title;
        if (can_send && ch->rate_limit_per_user > 0)
            placeholder += "  (slowmode " + std::to_string(ch->rate_limit_per_user) + "s)";
        m_r.drawText(text_x, input.y + input.h - 30, m_r.ellipsize(placeholder, 16, text_w), 16, col::faint);
    }
    m_inputExtraH = extra_h;  // the box's size next frame
    const bool dict_here = dictating() && m_dictChannel == m_openChannel;
    if (can_send && dict_here)
        drawDictation({text_x - 6, input.y + 3, text_w + 10, input.h - 6});
    if (can_send) {
        // Dictation's mic: red and pulsing while it listens.
        Rect mb = micButtonRect();
        float cx = mb.x + mb.w / 2, cy = mb.y + mb.h / 2;
        bool listening = dict_here && m_dictation.state() == speech::Dictation::State::Listening;
        if (dict_here) {
            float pulse = listening ? 0.5f + 0.5f * std::sin(m_frameTime / 160.0f) : 0.0f;
            float rad = 14 + (listening ? 3 * m_dictation.level() + pulse : 0);
            m_r.fillCircle(cx, cy, rad, col::danger);
        }
        bool m_on = hovering(mb) || composeFocused(ComposeItem::Mic);
        drawIcon("mic", {cx - 10, cy - 10, 20, 20}, dict_here ? col::on_accent : m_on ? col::bright : col::muted);
        if (composeFocused(ComposeItem::Mic))
            drawFocusRing(mb, 6);
    }
    if (can_send) {
        Rect e = emojiButtonRect();
        bool e_on = hovering(e) || composeFocused(ComposeItem::Emoji) || m_emojiOpen;
        if (composeFocused(ComposeItem::Emoji))
            drawFocusRing(e, 6);
        if (GLuint tex = m_images.get(kSmileUrl)) {
            float cx = e.x + e.w / 2, cy = e.y + e.h / 2;
            m_r.drawImage(tex, {cx - 11, cy - 11, 22, 22}, Shape::Rect,
                          e_on ? Color(255, 255, 255) : Color(255, 255, 255, 140));
        }
    }
    if (can_send) {
        Rect b = sendButtonRect();
        bool ready = has_draft && !cooldown;
        Color bg = !ready ? Color(0, 0, 0, 0) : hovering(b) ? col::accent_hover : col::accent;
        if (ready)
            m_r.fillRoundRect(b, 6, bg);
        if (composeFocused(ComposeItem::Send))
            drawFocusRing(b, 6);
        float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        Color fg = ready ? col::on_accent : col::faint;
        drawIcon("send", {cx - 10, cy - 10, 20, 20}, fg);
    }

    // Under the box: who's typing, or slowmode.
    float uy = input.y + input.h + 3;
    std::string typing = m_client.typingText(m_openChannel);
    if (!typing.empty()) {
        // Three bouncing dots, then the names.
        for (int d = 0; d < 3; d++) {
            float phase = (float)((m_frameTime + d * 150) % 900) / 900.0f;
            float a = 0.4f + 0.6f * std::max(0.0f, std::sin(phase * 6.2832f));
            m_r.fillCircle(input.x + 10 + d * 8, uy + 9, 2.6f, Color(col::text.r, col::text.g, col::text.b, (uint8_t)(a * 255)));
        }
        typing = m_r.ellipsize(typing, 13, input.w - 120);
        m_r.drawText(input.x + 36, uy, typing, 13, col::muted);
    }
    if (!m_composeError.empty() && m_frameTime < m_composeErrorUntil) {
        std::string e = m_r.ellipsize(m_composeError, 13, input.w / 2);
        m_r.drawText(input.x + input.w / 2 - m_r.measureText(e, 13) / 2, uy, e, 13, col::danger);
    }
    if (cooldown) {
        std::string slow = "Slowmode: " + std::to_string(cooldown / 1000 + 1) + "s";
        m_r.drawText(input.x + input.w - m_r.measureText(slow, 13), uy, slow, 13, col::warn);
    }
}

// --- Video player ------------------------------------------------------------

static std::string clockText(int64_t us)
{
    int64_t s = std::max<int64_t>(0, us / 1000000);
    char buf[32];
    if (s >= 3600)
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    else
        snprintf(buf, sizeof(buf), "%d:%02d", (int)(s / 60), (int)(s % 60));
    return buf;
}

void App::openVideo(const ImageBlock &block)
{
    closeVideo();
    m_videoBlock = block;
    m_videoError.clear();
    m_videoOpen = true;
    m_revealed.insert(block.source);
    if (block.video_size > StreamSource::kMaxBytes) {
        m_videoError = "That video is too big to play here (" + std::to_string(block.video_size >> 20) + " MB).";
        return;
    }
    // In a voice call the call has the speaker: play without sound.
    const bool sound = !m_client.inVoice();
    std::string error;
    // Played before: straight from the SD card.
    std::string cached = m_videoCache.acquire(block.video);
    if (!cached.empty()) {
        auto file = std::make_shared<FileSource>();
        if (file->open(cached)) {
            logf("app: playing %s from the cache", block.name.c_str());
            if (!m_player.open(file, error, sound))
                m_videoError = error.empty() ? "Couldn't play the video." : error;
            return;
        }
        m_videoCache.release();
    }
    logf("app: playing %s (%llu bytes)", block.name.c_str(), (unsigned long long)block.video_size);
    m_videoStream = std::make_shared<StreamSource>();
    VideoCache *cache = &m_videoCache;
    std::string url = block.video;
    m_videoStream->onComplete([cache, url](const std::string &data) { cache->store(url, data); });
    m_videoStream->start(block.video);
    if (!m_player.open(m_videoStream, error, sound))
        m_videoError = error.empty() ? "Couldn't play the video." : error;
}

void App::closeVideo()
{
    m_player.close();
    m_videoCache.release();
    if (m_videoStream) {
        m_videoStream->abort();
        m_oldStreams.push_back(std::move(m_videoStream));
    }
    m_videoOpen = false;
}

void App::updateBoost()
{
    using namespace perf;
    // Dictation transcribes while listening too (the live text).
    bool dict = m_dictation.active() && m_dictation.state() != speech::Dictation::State::Downloading;
    unsigned speech = Cpu | Mem | (m_settings.dict_gpu ? Gpu : 0);
    m_booster.want(Reason::Dictation, dict || m_speechTest.busy() ? speech : 0);
    m_booster.want(Reason::Upload, m_client.uploadsInFlight() > 0 ? Cpu : 0);
    m_booster.want(Reason::Video, m_videoOpen && !m_player.paused() ? Cpu | Mem : 0);
}

void App::updateVideo()
{
    for (size_t i = 0; i < m_oldStreams.size();) {
        if (m_oldStreams[i]->finished() && m_oldStreams[i].use_count() == 1)
            m_oldStreams.erase(m_oldStreams.begin() + (ptrdiff_t)i);
        else
            i++;
    }
    if (!m_videoOpen)
        return;
    if (m_client.inVoice() && m_player.hasSound()) {
        // Joined a call while a video plays with sound: both can't use audout.
        closeVideo();
        toast("Video closed: the voice call is using the speaker.", false);
        return;
    }
    m_player.update();
    if (m_videoError.empty() && m_player.isOpen()) {
        std::string e = m_player.error();
        if (!e.empty())
            m_videoError = e;
    }
}

Rect App::videoBarRect() const
{
    return {150, Renderer::height() - 46, Renderer::width() - 300, 14};
}

Rect App::videoCloseRect() const
{
    return {Renderer::width() - 24 - 100, 20, 100, 36};
}

void App::handleVideoInput(u64 down)
{
    if (down & HidNpadButton_B) {
        closeVideo();
        return;
    }
    if (!m_player.isOpen())
        return;
    if (down & (HidNpadButton_A | HidNpadButton_X)) {
        if (m_player.ended()) {
            m_player.seek(0);
            m_player.setPaused(false);
        } else {
            m_player.setPaused(!m_player.paused());
        }
    }
    int64_t step = 0;
    if (down & (HidNpadButton_Left | HidNpadButton_StickLLeft))
        step = -5'000'000;
    if (down & (HidNpadButton_Right | HidNpadButton_StickLRight))
        step = 5'000'000;
    if (down & (HidNpadButton_L | HidNpadButton_ZL))
        step = -15'000'000;
    if (down & (HidNpadButton_R | HidNpadButton_ZR))
        step = 15'000'000;
    if (step)
        m_player.seek(m_player.position() + step);
}

void App::videoTap(float x, float y)
{
    if (videoCloseRect().contains(x, y)) {
        closeVideo();
        return;
    }
    if (!m_player.isOpen()) {
        if (!m_videoError.empty())
            closeVideo();
        return;
    }
    Rect bar = videoBarRect();
    Rect hit{bar.x - 8, bar.y - 16, bar.w + 16, bar.h + 32};
    if (hit.contains(x, y)) {
        float t = std::clamp((x - bar.x) / bar.w, 0.0f, 1.0f);
        m_player.seek((int64_t)(t * m_player.duration()));
        return;
    }
    if (m_player.ended()) {
        m_player.seek(0);
        m_player.setPaused(false);
    } else {
        m_player.setPaused(!m_player.paused());
    }
}

void App::drawVideo()
{
    const float W = Renderer::width(), H = Renderer::height();
    const Color light = Color::hex(0xdcdee3), dim = Color::hex(0x959ba5);
    m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, 255));
    const ImageBlock &b = m_videoBlock;
    int sw = m_player.hasFrame() ? m_player.width() : b.src_w;
    int sh = m_player.hasFrame() ? m_player.height() : b.src_h;
    float w, h;
    fitImage(sw, sh, W - 40, H - 110, true, w, h);
    Rect r{std::floor(W / 2 - w / 2), std::floor((H - 70) / 2 - h / 2 + 10), w, h};
    if (m_player.hasFrame()) {
        m_r.drawNv12(m_player.yTexture(), m_player.uvTexture(), r, m_player.bt709());
    } else if (GLuint tex = m_images.get(b.url)) {
        m_r.drawImage(tex, r, Shape::Rect, Color(160, 160, 160));
    } else if (!m_player.isOpen() || m_player.hasVideo()) {
        m_r.fillRect(r, Color(24, 25, 28));
    }
    if (m_player.isOpen() && !m_player.hasVideo()) {
        const char *t = "Sound only";
        m_r.drawText(W / 2 - m_r.measureText(t, 18) / 2, H / 2 - 30, t, 18, dim);
    }

    // Status in the middle: downloading, an error, or paused.
    std::string status;
    if (!m_videoError.empty())
        status = m_videoError;
    else if (!m_player.isOpen() || m_player.loading() || !m_player.hasFrame() || m_player.buffering()) {
        status = m_player.isOpen() && m_player.hasFrame() ? "Buffering" : "Loading video";
        // How much has arrived, while it's still downloading.
        uint64_t total = m_videoStream ? m_videoStream->size() : 0;
        uint64_t have = m_videoStream ? m_videoStream->downloaded() : 0;
        if (total > 0 && have < total)
            status += " (" + std::to_string(have * 100 / total) + "% of " +
                      std::to_string((total + 524288) / 1048576) + " MB)";
        status += "...";
        if (m_player.isOpen() && !m_player.loading() && !m_player.hasVideo())
            status.clear();  // sound only: plays without a picture
    }
    if (!status.empty()) {
        status = m_r.ellipsize(status, 15, W - 160);
        float tw = m_r.measureText(status, 15);
        Rect pill{W / 2 - tw / 2 - 16, r.y + r.h / 2 - 18, tw + 32, 36};
        m_r.fillRoundRect(pill, 18, Color(0, 0, 0, 190));
        m_r.drawText(pill.x + 16, pill.y + 9, status, 15, m_videoError.empty() ? light : col::danger);
    } else if (m_player.paused() || m_player.ended()) {
        float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        m_r.fillCircle(cx, cy, 34, Color(0, 0, 0, 170));
        m_r.fillTriangle(cx - 10, cy - 16, cx + 17, cy, cx - 10, cy + 16, Color(255, 255, 255));
    }

    // Close button and title.
    Rect cb = videoCloseRect();
    m_r.fillRoundRect(cb, 8, hovering(cb) ? Color(70, 72, 78) : Color(48, 50, 56));
    m_r.drawText(cb.x + cb.w / 2 - m_r.measureText("Close", 15) / 2, cb.y + 8, "Close", 15, light);
    m_r.drawText(24, 28, m_r.ellipsize(b.name.empty() ? "Video" : b.name, kSmallSize, W / 2), kSmallSize, light);

    // Controls: play/pause, the seek bar and the time.
    Rect bar = videoBarRect();
    int64_t pos = m_player.isOpen() ? m_player.position() : 0, dur = m_player.duration();
    float bx = 40, by = bar.y + bar.h / 2;
    if (m_player.isOpen() && !m_player.paused() && !m_player.ended()) {
        m_r.fillRect({bx, by - 9, 6, 18}, light);
        m_r.fillRect({bx + 11, by - 9, 6, 18}, light);
    } else {
        m_r.fillTriangle(bx, by - 10, bx + 18, by, bx, by + 10, light);
    }
    m_r.drawText(bx + 36, by - 9, clockText(pos), 13, light);
    m_r.fillRoundRect(bar, 7, Color(60, 62, 68));
    // How much has downloaded, under the played part (bytes stand in for
    // time). Not shown for videos played from the cache or once complete.
    if (m_videoStream && m_videoStream->ready() && !m_videoStream->failed()) {
        uint64_t total = m_videoStream->size(), have = m_videoStream->downloaded();
        if (total > 0 && have < total) {
            float d = std::clamp((float)((double)have / (double)total), 0.0f, 1.0f);
            if (d > 0)
                m_r.fillRoundRect({bar.x, bar.y, std::max(bar.h, bar.w * d), bar.h}, 7, Color(120, 123, 130));
        }
    }
    if (dur > 0) {
        float f = std::clamp((float)pos / (float)dur, 0.0f, 1.0f);
        if (f > 0)
            m_r.fillRoundRect({bar.x, bar.y, std::max(bar.h, bar.w * f), bar.h}, 7, col::accent);
        m_r.fillCircle(bar.x + bar.w * f, by, 9, light);
    }
    m_r.drawText(bar.x + bar.w + 16, by - 9, clockText(dur), 13, light);
    std::string hint = m_mouseMode ? "(Click) Play / pause   (Click the bar) Seek"
                                   : "(A) Play / pause   (Left/Right) 5s   (L/R) 15s   (B) Close";
    m_r.drawText(W - 24 - m_r.measureText(hint, 12), H - 22, hint, 12, dim);
}

// --- Image viewer ------------------------------------------------------------

void App::fitImage(int src_w, int src_h, float max_w, float max_h, bool allow_up, float &w, float &h)
{
    if (src_w <= 0 || src_h <= 0) {
        // Unknown size: a 16:9 box.
        w = std::min(max_w, max_h * 16 / 9);
        h = w * 9 / 16;
        return;
    }
    float k = std::min(max_w / src_w, max_h / src_h);
    if (!allow_up)
        k = std::min(k, 1.0f);
    w = std::max(16.0f, std::floor(src_w * k));
    h = std::max(16.0f, std::floor(src_h * k));
}

void App::openViewer(size_t layout, size_t image)
{
    if (layout < m_layout.size() && image < m_layout[layout].images.size() &&
        !m_layout[layout].images[image].video.empty()) {
        openVideo(m_layout[layout].images[image]);
        return;
    }
    m_viewerImages.clear();
    m_viewerIndex = 0;
    for (size_t li = 0; li < m_layout.size(); li++) {
        for (size_t ii = 0; ii < m_layout[li].images.size(); ii++) {
            if (!m_layout[li].images[ii].video.empty())
                continue;
            if (li == layout && ii == image)
                m_viewerIndex = m_viewerImages.size();
            m_viewerImages.push_back(m_layout[li].images[ii]);
        }
    }
    if (m_viewerImages.empty())
        return;
    m_revealed.insert(m_viewerImages[m_viewerIndex].source);
    m_viewerOpen = true;
}

Rect App::viewerSaveRect() const
{
    return {Renderer::width() - 24 - 120, 20, 120, 36};
}

void App::saveViewerImage()
{
    if (m_viewerIndex >= m_viewerImages.size())
        return;
    const ImageBlock &img = m_viewerImages[m_viewerIndex];
    if (img.spoiler && !m_revealed.count(img.source))
        return;
    // The GIF itself for Tenor/Giphy; otherwise the full-size original.
    std::string url = !img.animated.empty() ? img.animated : img.source;
    std::string name = img.name;
    if (name.empty()) {
        // The last part of the URL's path.
        std::string p = url.substr(0, url.find('?'));
        size_t slash = p.rfind('/');
        name = slash == std::string::npos ? p : p.substr(slash + 1);
    }
    m_saver.save(url, name);
    toast("Saving...");
}

void App::toast(const std::string &msg, bool ok)
{
    m_toast = msg;
    m_toastOk = ok;
    m_toastUntil = m_frameTime + (ok ? 2500 : 4000);
}

void App::drawToast()
{
    if (m_toast.empty() || m_frameTime >= m_toastUntil)
        return;
    float tw = m_r.measureText(m_toast, 15);
    Rect r{Renderer::width() / 2 - tw / 2 - 18, 18, tw + 36, 34};
    m_r.fillRoundRect(r, 17, m_toastOk ? Color::hex(0x248046) : col::danger);
    m_r.drawText(r.x + 18, r.y + 7, m_toast, 15, col::on_accent);
}

void App::handleViewerInput(u64 down)
{
    if (down & HidNpadButton_Y) {
        saveViewerImage();
        return;
    }
    if (down & (HidNpadButton_B | HidNpadButton_A)) {
        m_viewerOpen = false;
        return;
    }
    int step = 0;
    if (down & (HidNpadButton_Left | HidNpadButton_StickLLeft | HidNpadButton_L | HidNpadButton_ZL))
        step = -1;
    if (down & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_R | HidNpadButton_ZR))
        step = 1;
    if (step) {
        long next = (long)m_viewerIndex + step;
        if (next >= 0 && next < (long)m_viewerImages.size()) {
            m_viewerIndex = (size_t)next;
            m_revealed.insert(m_viewerImages[m_viewerIndex].source);
        }
    }
}

void App::drawViewer()
{
    const float W = Renderer::width(), H = Renderer::height();
    m_r.fillRect({0, 0, W, H}, Color(0, 0, 0, 225));
    if (m_viewerIndex >= m_viewerImages.size())
        return;
    const ImageBlock &img = m_viewerImages[m_viewerIndex];

    float w, h;
    fitImage(img.src_w, img.src_h, W - 100, H - 120, true, w, h);
    // Don't blow tiny images up past twice their size.
    if (img.src_w > 0 && w > img.src_w * 2) {
        h *= img.src_w * 2 / w;
        w = img.src_w * 2.0f;
    }
    Rect r{std::floor(W / 2 - w / 2), std::floor((H - 50) / 2 - h / 2), w, h};

    float s = m_r.scale();
    int rw = std::min((int)std::ceil(w * s), ImageCache::kMaxImageSide);
    int rh = std::min((int)std::ceil(h * s), ImageCache::kMaxImageSide);
    if (img.src_w > 0) {
        rw = std::min(rw, img.src_w);
        rh = std::min(rh, img.src_h);
    }
    bool failed = false;
    GLuint full = !img.animated.empty() ? m_images.get(img.animated, &failed)
                                        : m_images.get(discord::cdn::sizedImageUrl(img.source, rw, rh), &failed);
    // While the big version loads, stretch the list-sized one.
    GLuint tex = full ? full : m_images.get(img.url);
    if (tex)
        m_r.drawImage(tex, r, Shape::Rounded);
    else
        m_r.fillRoundRect(r, 6, col::bg_channels);
    if (!full) {
        const char *label = failed ? "Couldn't load the full image" : "Loading...";
        float lw = m_r.measureText(label, 13);
        Rect pill{W / 2 - lw / 2 - 12, r.y + r.h - 34, lw + 24, 24};
        m_r.fillRoundRect(pill, 12, Color(0, 0, 0, 170));
        m_r.drawText(pill.x + 12, pill.y + 4, label, 13, Color::hex(0xdcdee3));
    }

    std::string caption = img.name.empty() ? "Image" : img.name;
    if (m_viewerImages.size() > 1)
        caption += "   " + std::to_string(m_viewerIndex + 1) + " / " + std::to_string(m_viewerImages.size());
    caption = m_r.ellipsize(caption, kSmallSize, W / 2);
    // The viewer is always dark, whatever the theme.
    m_r.drawText(24, H - 34, caption, kSmallSize, Color::hex(0xdcdee3));
    std::string hint = m_mouseMode ? "(Click) Close"
                       : m_viewerImages.size() > 1 ? "(Left/Right) Previous / next   (Y) Save   (B) Close"
                                                   : "(Y) Save   (B) Close";
    if (!(img.spoiler && !m_revealed.count(img.source))) {
        Rect sb = viewerSaveRect();
        m_r.fillRoundRect(sb, 8, hovering(sb) ? col::accent_hover : col::accent);
        const char *st = m_saver.busy() ? "Saving..." : "Save";
        float stw = m_r.measureText(st, 15) + 24;
        drawIcon("download", {sb.x + sb.w / 2 - stw / 2, sb.y + 8, 18, 18}, col::on_accent);
        m_r.drawText(sb.x + sb.w / 2 - stw / 2 + 24, sb.y + 8, st, 15, col::on_accent);
    }
    m_r.drawText(W - 24 - m_r.measureText(hint, kSmallSize), H - 34, hint, kSmallSize, Color::hex(0x959ba5));
}

void App::drawHints(Rect area)
{
    m_r.fillRect(area, col::bg_messages);
    std::string hints;
    if (m_mouseMode) {
        hints = "Mouse mode   (Click) Open   (Stick / hold + drag) Scroll   (D-pad) Back to buttons";
        m_r.drawText(area.x + area.w - 18 - m_r.measureText(hints, 13), area.y + 7, hints, 13, col::faint);
        return;
    }
    if (m_emojiOpen) {
        hints = m_reactTo ? "(A) React   (L/R) Section   (X) Search   (B) Cancel"
                          : "(A) Add   (L/R) Section   (X) Search   (Y) Send   (B) Done";
        m_r.drawText(area.x + area.w - 18 - m_r.measureText(hints, 13), area.y + 7, hints, 13, col::faint);
        return;
    }
    if (m_statusMenuOpen) {
        hints = "(A) Set status   (Up/Down) Choose   (B) Close";
        m_r.drawText(area.x + area.w - 18 - m_r.measureText(hints, 13), area.y + 7, hints, 13, col::faint);
        return;
    }
    switch (m_pane) {
    case Pane::Guilds: hints = "(A) Open   (Right) Channel list   (L/R) Server   (-) Settings   (+) Exit"; break;
    case Pane::Channels:
        switch (m_panelFocus) {
        case PanelFocus::Disconnect: hints = "(A) Disconnect   (Up) Channels   (Down) Status   (B) Back"; break;
        case PanelFocus::Status: hints = "(A) Set status   (Right) Mute   (Up) Channels   (B) Back   (L3) Mute"; break;
        case PanelFocus::Mute:
        case PanelFocus::Deafen:
            hints = std::string(m_panelFocus == PanelFocus::Mute ? "(A) Mute" : "(A) Deafen") +
                    "   (Left/Right) Buttons   (Up) Channels   (B) Back   (L3) Mute";
            break;
        case PanelFocus::Gear: hints = "(A) Settings   (Left) Deafen   (Up) Channels   (B) Back   (+) Exit"; break;
        default:
            if (!m_channelsEntered) {
                hints = "(A) Choose a channel   (Down) Status, Mute, Deafen, Settings   (Left) Servers   (L/R) Server   (+) Exit";
            } else {
                bool voice_row = m_channelIndex >= 0 && (size_t)m_channelIndex < m_rows.size() && m_rows[m_channelIndex].voice;
                hints = voice_row ? "(A) Join voice   (B) Done   (L/R) Server   (L3) Mute   (-) Settings   (+) Exit"
                                  : "(A) Open   (B) Done   (L/R) Server   (-) Settings   (+) Exit";
            }
        }
        break;
    case Pane::Messages:
    {
        if (inForum()) {
            hints = "(A) Open post   (Up/Down) Post   (B) Back   (L/R) Server";
            break;
        }
        int sel = selectedIndex();
        std::string a;
        if (m_composeFocus) {
            switch (m_composeSel) {
            case ComposeItem::Attach: a = "Attach"; break;
            case ComposeItem::RemoveImage: a = "Remove attachment"; break;
            case ComposeItem::Text: a = "Write"; break;
            case ComposeItem::Mic: a = dictating() ? "Stop" : "Dictate"; break;
            case ComposeItem::Emoji: a = "Emoji"; break;
            case ComposeItem::Send: a = "Send"; break;
            case ComposeItem::CancelReply: a = "Cancel reply"; break;
            }
            hints = "(A) " + a + "   (Left/Right) Choose   (Up) Messages   (X) Menu   (Y) Send   (B) Back";
            break;
        }
        if (sel >= 0 && m_selPart.kind != PartKind::None) {
            switch (m_selPart.kind) {
            case PartKind::Avatar: a = "Profile"; break;
            case PartKind::More: a = "Menu"; break;
            case PartKind::Image:
                a = m_selPart.index < m_layout[sel].images.size() && !m_layout[sel].images[m_selPart.index].video.empty()
                        ? "Play video" : "View image";
                break;
            case PartKind::Thread: a = "Open thread"; break;
            case PartKind::Link: a = "Open link"; break;
            case PartKind::Reaction: a = "React"; break;
            case PartKind::None: break;
            }
            hints = "(A) " + a + "   (Left/Right) Choose   (Up/Down) Message   (X) Menu   (Y) Send   (B) Back";
            break;
        }
        bool image = sel >= 0 ? !m_layout[sel].images.empty() : !m_imageHits.empty();
        bool spoiler = false;
        if (sel >= 0)
            for (int i = 0; i < m_layout[sel].spoilers && !spoiler; i++)
                spoiler = !m_revealed.count(spoilerKey(m_layout[sel], i));
        Channel *here = m_openChannel ? m_client.findChannel(m_openChannel) : nullptr;
        bool can_reply = sel >= 0 && m_layout[sel].can_reply && here && m_client.canSend(*here);
        if (spoiler)
            hints = "(A) Show spoiler   ";
        else if (can_reply)
            hints = "(A) Reply   ";
        else if (image)
            hints = "(A) View image   ";
        if (sel >= 0 && !messageParts((size_t)sel).empty())
            hints += "(Right) Choose   ";
        hints += sel >= 0 ? "(Up/Down) Message   (RS click) Latest   " : "(Up) Messages   (Down) Text box   ";
        hints += "(X) Menu   (Y) Send   (B) Back";
    }
        break;
    }
    m_r.drawText(area.x + area.w - 18 - m_r.measureText(hints, 13), area.y + 7, hints, 13, col::faint);
}
