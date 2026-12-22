// SPDX-License-Identifier: MIT
//
// The OunceCord UI: login screen, then a three-pane layout (servers,
// channels, messages) driven by the controller or the touch screen.
#pragma once

#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include <switch.h>

#include "discord/auth.h"
#include "discord/client.h"
#include "discord/links.h"
#include "discord/emotes.h"
#include "discord/mentions.h"
#include "discord/remoteauth.h"
#include "media/stream.h"
#include "media/videocache.h"
#include "speech/dictation.h"
#include "util/boost.h"
#include "speech/textrules.h"
#include "media/player.h"
#include "settings.h"
#include "ui/album.h"
#include "ui/images.h"
#include "ui/saver.h"
#include "ui/render.h"
#include "util/qr.h"
#include "util/scroller.h"

class App {
public:
    bool init();
    void exit();
    // Runs one frame. Returns false to quit.
    bool frame();

private:
    enum class Screen { Login, Main };
    enum class Pane { Guilds, Channels, Messages };
    enum class LoginStep { Credentials, Mfa };
    enum class LoginAction { EditLogin, EditPassword, Submit, Totp, Sms, Backup, Back };
    enum class Kbd { Message, Line, Password, Digits };

    struct LoginItem {
        LoginAction action;
        Rect rect;
        std::string label;  // field caption, or button text
        std::string value;  // field contents (masked for the password)
        bool field = false;
        bool primary = false;
        bool enabled = true;
    };

    // A server's banner tops its channel list, and scrolls away with it
    // down to the usual header. 0 when it has none.
    float channelBannerExtra() const;
    float channelRowH() const;  // DMs are taller: a picture, the status and what they're up to
    struct ChannelRow {
        Snowflake id = 0;
        std::string label;
        bool header = false;  // category title, not selectable
        bool voice = false;   // shown, but cannot be opened
        std::string icon;     // CDN path for DMs
        const char *kind = nullptr;  // built-in icon before the name ("hash", "voice"...)
        int indent = 0;              // threads sit under their channel
        bool member = false;  // someone in the voice channel above (id: the user), not selectable
        bool selectable() const { return !header && !member; }
    };

    // A picture in a message (attachment or embed image).
    struct ImageBlock {
        std::string source;  // proxy URL, unsized
        std::string url;     // sized for the message list
        std::string name;    // file name, if any
        std::string animated;  // Tenor/Giphy GIF to play instead of the still
        std::string video;     // a video attachment's URL: the picture is its poster
        uint64_t video_size = 0;
        float w = 0, h = 0;  // display size in the list
        int src_w = 0, src_h = 0;  // original size (0 if unknown)
        bool spoiler = false;
        mutable float top = -1;  // from the message's top, as last drawn (-1: not yet)
        // In an embed card: where, from the text's top left (x from the text's left).
        bool in_card = false;
        float x = 0, y = 0;
        std::string link;  // a video we can't play here (YouTube): opened as a link
    };

    struct ImageHit {
        Rect rect;
        size_t layout = 0, image = 0;
    };

    struct MessageLayout {
        Snowflake id = 0;
        Snowflake author_id = 0;
        std::string avatar;  // CDN path
        std::string username;  // account name, for the profile card
        bool bot = false, webhook = false;
        bool show_header = false;
        float height = 0;
        float top = 0;  // from the top of the whole layout
        std::string author, time;
        Color author_color;  // highest coloured role, else the normal name colour
        std::vector<std::pair<std::string, Color>> extras;  // reply/attachments/embeds
        std::string reply;
        float reply_w = 0;   // width the reply line is cut to
        Color text_color;
        std::vector<ImageBlock> images;
        // The text (markdown laid out): styled runs at positions relative to
        // the text's top left, plus code block boxes and quote bars.
        float text_size = 17;  // larger for emote-only ("jumbo") messages
        std::vector<std::string> emotes;  // CDN paths
        struct Run {
            float x = 0, y = 0, w = 0, h = 0;  // h: the line's height
            float size = 17;
            std::string text;
            uint16_t style = 0;  // discord::md::Style, plus kCodeBlockRun
            int span = -1;       // mention: index into span_styles
            int spoiler = -1;
            int link = -1;       // index into links
            bool bold = false;   // headings
            bool on_card = false;  // in an embed card
            // A link to a channel or message in Discord, shown as a tag:
            // the channel's icon, its name, and a speech bubble for a message.
            const char *tag_icon = nullptr;
            bool tag_message = false;
            float inset = 0;  // where the text starts in it
            Color fg;
        };
        struct EmoteAt {
            float x = 0, y = 0, size = 0;
            uint32_t index = 0;
            int spoiler = -1;
        };
        struct SpanStyle {
            Color fg, bg;
        };
        std::vector<Run> runs;
        std::vector<EmoteAt> emote_at;
        std::vector<Rect> code_boxes, quote_bars;
        std::vector<SpanStyle> span_styles;
        // URLs in the text, in order. A mentioned person is "user:<id>:<name>".
        std::vector<std::string> links;
        float text_h = 0;
        mutable float text_top = -1;  // the text's offset from the message's top, as last drawn
        int spoilers = 0;
        bool mentions_me = false;  // drawn with a highlighted background
        bool can_reply = false;    // a sent, ordinary message
        // Reactions, as chips under the message (rows wrap at the text width).
        struct Chip {
            Reaction reaction;
            std::string image;  // CDN path or Twemoji URL, empty if none
            std::string count;
            float x = 0, w = 0;
            int row = 0;
        };
        std::vector<Chip> chips;
        // Embed cards (link previews, bot embeds): boxes from the text's top
        // left. Their words are in runs, their pictures in images.
        struct Card {
            Rect r;
            Color bar;
        };
        std::vector<Card> cards;
        float cards_h = 0;  // the room they take below the pictures
        // A thread started from this message, shown as a box under it.
        Snowflake thread_id = 0;
        std::string thread_name, thread_info;
    };
    struct ReactionHit {
        Rect rect;
        size_t layout = 0, chip = 0;
    };
    struct SpoilerHit {
        Rect rect;
        size_t layout = 0;
        int spoiler = 0;
    };
    struct LinkHit {
        Rect rect;
        size_t layout = 0;
        int link = 0;
    };
    std::vector<LinkHit> m_linkHits;  // links drawn this frame
    // Opens a web link in the system browser (the full one when running as
    // a title, else the Wi-Fi sign-in browser).
    // Links to Discord's own servers, channels and messages go there in the
    // app instead.
    void openLink(const std::string &url);
    void openPlace(const discord::PlaceLink &p, bool fetched = false);
    // Picks a channel's server and its row in the channel list. False if
    // we aren't in its server.
    bool showInSidebar(Snowflake channel, Snowflake also = 0);
    // The channel a link in a message goes to, when it can be shown as a
    // tag. Ones we don't know (archived threads) are looked up, once each.
    Channel *linkedChannel(const discord::PlaceLink &p);
    std::set<Snowflake> m_linkLookups;
    uint32_t m_placeSeq = 0;      // the last place asked for, as looking it up takes a moment
    Snowflake m_jumpMessage = 0;  // scroll to this message once it's loaded
    bool m_jumpSelect = false;    // and highlight it, when on the controller
    bool m_tapping = false;       // handling a tap on the touch screen
    Snowflake m_flashMessage = 0;  // and light it up for a moment
    uint64_t m_flashUntil = 0;
    bool m_layoutNewer = false;   // the layout ends before the present (has_newer)
    // Lays out a message's text (markdown) into L.runs etc.
    void layoutText(MessageLayout &L, const Message &m, const std::string &content, bool system, float width);
    // Lays out a message's embeds as cards from y (below its text and pictures).
    void layoutEmbeds(MessageLayout &L, const Message &m, float y, float max_w);
    std::string spoilerKey(const MessageLayout &L, int spoiler) const;
    bool revealSpoilers(size_t layout);  // false if none were hidden
    // A focusable part of the highlighted message, picked with left/right.
    enum class PartKind { None, Avatar, More, Link, Image, Thread, Reaction };
    struct Part {
        PartKind kind = PartKind::None;
        size_t index = 0;  // image or chip
        bool operator==(const Part &o) const { return kind == o.kind && index == o.index; }
    };
    // Focusable things in the bar under the messages, picked with left/right.
    // Pictures and videos attached to the draft show in a row inside the
    // text box, above the text; it grows by this much to hold them.
    float composeTrayH() const;
    static constexpr float kTrayThumb = 108, kTrayGap = 14;
    static constexpr size_t kMaxAttachments = 10;  // Discord's limit for a message
    Rect trayThumbRect(size_t i) const;
    Rect removeImageRect(size_t i) const;  // its x
    int m_composeImage = 0;   // which thumbnail's x has the controller focus
    float m_trayScroll = 0;   // the tray's row, when it's wider than the box
    // A picture cropped to fill r (the middle of it, keeping its shape).
    void drawImageCover(const std::string &path, Rect r, Shape shape);
    enum class ComposeItem { Attach, RemoveImage, Text, Mic, Emoji, Send, CancelReply };
    // Resolves names for mentions in a message (null: no message context).
    discord::MentionLookup mentionLookup(const Message *m);

    Renderer m_r;
    ImageCache m_images;
    discord::Client m_client;
    discord::Auth m_auth;
    discord::RemoteAuth m_remote;
    bool m_remoteStarted = false;
    qr::Code m_qr;
    uint32_t m_qrVersion = 0;
    PadState m_pad{};
    Screen m_screen = Screen::Login;
    Pane m_pane = Pane::Guilds;
    std::string m_token;

    // Login screen.
    LoginStep m_loginStep = LoginStep::Credentials;
    std::string m_loginName, m_loginPassword;
    int m_loginFocus = 0;
    std::string m_loginError, m_loginInfo;
    bool m_mfaTotp = false, m_mfaSms = false, m_mfaBackup = false, m_mfaWebauthn = false;
    bool m_smsSent = false;
    bool m_quit = false;
    uint64_t m_frameTime = 0;

    // Selection. Guild index 0 is the direct messages list.
    int m_guildIndex = 0;
    float m_guildScroll = 0;
    // The server bar's rows: Direct Messages, servers and folders (an open
    // folder's servers follow it). guild is an m_guildIndex value, or -1 for
    // a folder; folder indexes the client's guildFolders(), or -1.
    struct BarItem {
        int guild = -1;
        int folder = -1;
        bool inside = false;  // a server in an open folder
        Snowflake dm = 0;     // a DM with unread pings, under Direct Messages
    };
    std::vector<BarItem> guildBarItems();
    int guildBarSel(const std::vector<BarItem> &items);  // the highlighted row
    std::set<int64_t> m_openFolders;
    int64_t m_folderFocus = 0;    // a folder highlighted in the bar
    Snowflake m_dmFocus = 0;      // or a pinging DM (also ended by moving off)
    void openBarDm(Snowflake dm);
    int m_folderFocusFrom = -1;   // m_guildIndex then (moving off it ends it)
    void focusBarItem(const BarItem &it);
    void toggleFolder(int64_t id);
    int m_channelIndex = 0;
    float m_channelScroll = 0;
    Snowflake m_openChannel = 0;
    // A forum/media channel shows its posts while no post is open; a post
    // (a thread) opens as a chat, and B goes back to the posts.
    Snowflake m_openForum = 0;
    // A thread opened from a message: B goes back to that channel.
    Snowflake m_threadReturn = 0;
    // Where the user last was: saved so the next launch reopens it, and used
    // to put a thread back after a reconnect drops it from the lists.
    struct LastPlace {
        Snowflake user = 0, guild = 0, channel = 0;
        Snowflake parent = 0;  // a thread's channel or forum
        Snowflake ret = 0;     // the channel a thread was opened from
        std::string name;      // a thread's name
    };
    LastPlace m_place;
    bool m_restorePending = false;  // reopen m_place once the client is ready
    uint64_t m_restoreSince = 0;
    uint32_t m_seenConnections = 0;
    bool m_woke = false;  // set by the applet hook on resume from sleep
    // The server/channel sidebar: pinned beside the chat, or collapsed.
    // Collapsed, it comes in as a sheet over the chat
    // while it has the focus, and goes when a channel is picked.
    bool sidebarCollapsed() const;
    bool drawerWanted() const;  // collapsed, and the sidebar has the focus
    bool sidebarShown() const;  // can be seen and tapped now
    float chatX() const;        // where the chat starts
    // Sizes picked in the settings: applies the interface's (per frame),
    // and the chat's text and profile pictures.
    void updateScale();
    float textScale() const { return m_settings.text_scale / 100.0f; }
    float msgAvatarR() const;  // an author's picture: radius, its centre's x,
    float msgAvatarX() const;  // and where the text beside it starts
    float msgTextX() const;
    Rect sidebarButtonRect() const;
    void toggleSidebar();
    void drawSidebarButton();
    // While connecting: shimmering placeholders where the servers, channels
    // and messages will be.
    void drawLoading();
    float m_drawerT = 0;  // the sheet: 0 away .. 1 all the way in
    AppletHookCookie m_appletHook{};
    static void onAppletHook(AppletHookType type, void *param);
    void trackPlace();
    void restorePlace();
    void refreshAfterReconnect();
    int m_forumIndex = 0;
    float m_forumScroll = 0, m_forumContentH = 0;
    bool m_forumScrollPending = false;
    Scroller m_forumScroller;
    std::vector<Snowflake> m_forumPosts;                 // in display order
    std::vector<std::pair<Rect, size_t>> m_forumHits;   // cards drawn this frame
    std::vector<std::pair<Rect, size_t>> m_threadHits;  // thread boxes drawn this frame (layout index)
    bool inForum() const { return m_openForum && !m_openChannel; }
    void openForum(Snowflake id);
    void openThread(Snowflake thread_id, Snowflake parent_id, const std::string &name);
    void buildForumPosts();
    void drawForum(Rect area);
    std::vector<ChannelRow> m_rows;
    uint32_t m_rowsVersion = ~0u;
    uint32_t m_rowsVoiceVersion = ~0u;
    int m_rowsGuild = -1;

    // Messages pane.
    float m_msgScroll = 0;  // distance from the bottom, in logical px
    std::vector<MessageLayout> m_layout;
    float m_layoutHeight = 0;
    uint32_t m_layoutVersion = ~0u;
    Snowflake m_layoutChannel = 0;
    std::vector<ImageHit> m_imageHits;    // images drawn this frame
    std::set<std::string> m_revealed;     // spoilers the user opened
    std::vector<ReactionHit> m_reactionHits;              // chips drawn this frame
    std::vector<SpoilerHit> m_spoilerHits;                // hidden spoilers drawn this frame
    std::vector<std::pair<Rect, size_t>> m_messageHits;  // visible messages, for taps
    std::vector<std::pair<Rect, size_t>> m_avatarHits;   // avatars drawn this frame
    Rect m_moreButton{};                                  // "...": the highlighted/hovered message's menu
    int m_moreButtonLayout = -1;                          // -1: not shown
    Part m_selPart;                       // part of the highlighted message with focus
    bool m_composeFocus = false;          // focus is in the text box row
    ComposeItem m_composeSel = ComposeItem::Text;
    // Buttons below the channel list: Disconnect on the voice panel (while
    // in a call), then Mute, Deafen and Settings on the user panel.
    enum class PanelFocus { None, Disconnect, Status, Mute, Deafen, Gear };
    PanelFocus m_panelFocus = PanelFocus::None;
    // The channel list is one block for the controller until (A) goes into
    // it, so Down reaches the panel buttons below it at once.
    bool m_channelsEntered = false;
    bool panelFocused() const { return m_panelFocus != PanelFocus::None; }
    void activatePanel(PanelFocus f);
    void drawVoicePanel(Rect area);
    void drawPanelButton(PanelFocus f, const char *icon, bool off);
    void drawVoiceMember(const Guild &g, Snowflake user_id, Rect r, const std::set<Snowflake> &speaking);
    float bottomPanelH() const;  // user panel, plus the voice panel in a call
    Rect panelButtonRect(PanelFocus f) const;
    std::vector<Part> messageParts(size_t layout) const;
    bool partFocused(size_t layout, PartKind kind, size_t index = 0) const;
    bool stepPart(int dir);     // along the focused row; false at either end
    // Controller focus moves like on a web page: up/down go to the row
    // above or below (within a message, then the next message, then the
    // text box row), landing on what is nearest to the column we came from.
    struct NavSpot {
        Part part;            // in a message
        ComposeItem item{};   // in the text box rows
        int index = 0;        // which thumbnail, for ComposeItem::RemoveImage
        float x = 0;          // centre, on screen
        int row = 0;          // top to bottom within the message (or text box rows)
    };
    static int stepInRow(const std::vector<NavSpot> &spots, size_t at, int dir);
    static int nearestInRow(const std::vector<NavSpot> &spots, int row, float x);
    std::vector<NavSpot> messageSpots(size_t layout) const;
    std::vector<NavSpot> composeSpots();
    struct NavKey {
        bool compose = false;
        ComposeItem item{};
        int index = 0;
        Snowflake message = 0;
        Part part;
        bool operator==(const NavKey &o) const
        {
            return compose == o.compose &&
                   (compose ? item == o.item && index == o.index : message == o.message && part == o.part);
        }
    };
    NavKey navKey() const;
    float focusX();
    float m_navX = 0;     // the column up/down keeps to
    NavKey m_navAt;       // where m_navX was last set (recomputed if focus moved some other way)
    bool m_navValid = false;
    void moveSpatial(int dir);
    void selectMessageAt(int layout, Part part);
    int newestVisibleMessage() const;
    void activatePart();
    std::vector<ComposeItem> composeItems();
    bool composeFocused(ComposeItem item) const;
    bool trayFocused(size_t i) const;  // that thumbnail's x
    bool trayTap(float x, float y);  // true when on the attachments (an x takes one off)
    bool stepCompose(int dir);  // along the focused row; false at either end
    void composeActivate(ComposeItem item);
    // The controller's focus: an animated gradient outline just outside
    // what has the focus, following its shape (round, squircle or rounded box).
    // r is the focused thing's own rectangle and radius its own corner
    // radius, so the outline keeps the same distance from it all round.
    void drawFocusRing(Rect r, float radius);
    void drawFocusCircle(float cx, float cy, float radius);
    void drawFocusShape(Rect r, Shape shape, float radius = 0);
    // Profile card for a message's author.
    struct Profile {
        Snowflake id = 0, guild = 0;
        std::string name, username, avatar;
        Color color;
        bool bot = false, webhook = false;
        bool partial = false;  // from a mention: filled in once the profile loads
    };
    bool m_profileOpen = false;
    Profile m_profile;
    float m_profileScroll = 0, m_profileContentH = 0;
    // What can be highlighted on the card, top to bottom: badges (pressing
    // one shows its name), links in the bio, then connections. Filled while drawing; y is from the top of the content.
    struct ProfileLink {
        std::string url;  // empty: nothing to open
        std::vector<Rect> rects;  // one per line of text it's on
        bool badge = false;
    };
    std::vector<ProfileLink> m_profileLinks;
    int m_profileSel = -1;  // the highlighted one, -1 for none
    // The badge that was pressed: shows its name for a moment, then fades out.
    int m_profileTip = -1;
    uint64_t m_profileTipUntil = 0;
    static constexpr uint64_t kTipShownMs = 2000, kTipFadeMs = 400;  // shown: with the fade
    void showProfileTip(int badge)
    {
        m_profileTip = badge;
        m_profileTipUntil = m_frameTime + kTipShownMs;
    }
    void fadeProfileTip() { m_profileTipUntil = std::min(m_profileTipUntil, m_frameTime + kTipFadeMs); }
    // Scrolling the card to the highlighted link.
    bool m_profileGliding = false;
    float m_profileGlideTo = 0, m_profileGlideAt = 0;  // where to, and where it has got
    float profileScrollPos() const { return m_profileGliding ? m_profileGlideTo : m_profileScroll; }
    bool profileLinkVisible(int i) const;  // once any glide is done
    void handleProfileInput(u64 down, u64 held, u64 ignore);
    void openProfile(size_t layout);
    void openProfileOf(Snowflake user, const std::string &name);  // name: until it's known better
    void showProfile();  // m_profile, from the top
    Rect profileCardRect() const;
    void drawProfile();
    // Unsent text (and screenshot) per channel: the keyboard and the picker
    // fill it, (Y) or the send button sends it.
    struct Draft {
        std::string text;
        std::vector<Album::Item> images;  // attachments, in the order they'll be sent
        Snowflake reply_to = 0;  // message being replied to
        std::string reply_name;
    };
    std::map<Snowflake, Draft> m_drafts;
    std::string m_composeError;  // shown under the text box for a while
    uint64_t m_composeErrorUntil = 0;

    // The (X) menu: write a message, attach or remove a screenshot.
    // The menu (X): for the text box, or for a message when m_menuMessage is set.
    enum class ComposeAction { Write, Dictate, Emoji, Attach, Clear, Remove, CancelReply, Reply, React, Profile, Thread };
    Snowflake m_menuMessage = 0;  // the message the menu is for (0: the text box)
    Rect m_menuAnchor{};          // the message's "..." button: the menu opens from it
    int menuLayout() const;       // the menu's message in m_layout, or -1
    void openMessageMenu(size_t layout, Rect anchor);
    // (A) on a message: reply to it, straight into the keyboard.
    void replyWithKeyboard(size_t layout);
    // The emoji picker adds a reaction to this message instead of typing.
    Snowflake m_reactTo = 0;
    bool m_composeMenuOpen = false;
    int m_composeMenuIndex = 0;

    // Emote picker: the emotes we may send here, by server and category.
    struct EmojiItem {
        std::string insert;  // added to the draft: ":name:" for custom emotes, the emoji itself
        std::string image;   // CDN path or Twemoji URL
        std::string name;    // shown under the grid
        Snowflake emoji_id = 0;  // custom emotes, for reacting
        bool animated = false;
    };
    struct EmojiSection {
        std::string title;
        std::vector<EmojiItem> items;
    };
    struct EmojiCell {
        Rect rect;  // in content space (before scrolling)
        size_t section = 0, item = 0;
    };
    bool m_emojiOpen = false;
    std::vector<EmojiSection> m_emojiSections;
    std::vector<EmojiCell> m_emojiCells;  // flat, in order
    std::vector<std::pair<float, std::string>> m_emojiHeaders;  // y, title
    float m_emojiContentH = 0;
    int m_emojiIndex = 0;  // into m_emojiCells
    float m_emojiScroll = 0;
    bool m_emojiScrollPending = false;
    Scroller m_emojiScroller;
    std::string m_emojiQuery;
    void openEmojiPicker(Snowflake react_to = 0);  // react_to: add a reaction to it
    void buildEmojiSections();  // for the open channel and m_emojiQuery
    void layoutEmojiGrid();
    Rect emojiCardRect() const;
    Rect emojiGridRect() const;
    void emojiInsert(int index);
    void emojiMove(int dx, int dy);
    void handleEmojiInput(u64 down);
    void drawEmojiPicker();
    Rect emojiButtonRect() const;  // in the message bar
    Rect micButtonRect() const;    // dictation, left of the emoji button

    // Dictation: speak into the microphone, and the words go in the text box
    // of the channel it started in (at the caret). In a voice call it takes
    // the call's microphone, which sends nothing meanwhile.
    speech::Dictation m_dictation;
    Snowflake m_dictChannel = 0;
    bool m_dictAsk = false;  // asking to download the model first
    bool m_dictVoice = false;  // the voice call's microphone is lent to it
    bool dictating() const { return m_dictAsk || m_dictation.active(); }
    void toggleDictation();
    void startDictation(bool confirmed = false);  // confirmed: the download
    void updateDictation();  // per frame
    perf::Booster m_booster;
    // Develop builds: the latest log lines in a corner, over everything.
    // It only shows; taps and buttons go to what's under it.
    void drawLogWindow();
    uint64_t m_logSeen = 0;
    std::vector<std::pair<std::string, bool>> m_logLines;  // wrapped; true: looks like an error
    void updateBoost();      // per frame: what needs faster clocks now
    void insertDictated(Snowflake channel, const std::string &text);
    // The last dictation put in a draft, for "scratch that" next time.
    struct LastDictation {
        Snowflake channel = 0;
        size_t at = 0;
        std::string text;
    } m_lastDict;
    // Words to expect, for the model: the channel's people, emotes and
    // latest messages.
    bool dictationGpu() const;  // unless it crashed there in this build
    std::string dictationPrompt(Snowflake channel);
    // ":skull:" for an emoji or one of the channel's emotes by name.
    std::string dictationEmoji(Snowflake channel, const std::string &name);
    speech::TextStyle dictationStyle() const;
    bool handleDictationInput(u64 down);  // true: it took the input
    void drawDictation(const Rect &area);  // inside the text box
    // Turns :shortcodes: into emotes and emoji for sending in channel ch.
    std::string convertShortcodes(const std::string &text, const Channel &ch);

    // Screenshot picker.
    Album m_album;
    bool m_pickerOpen = false;
    int m_pickerTab = 0;  // 0 album, 1 saved
    const std::vector<Album::Item> &pickerItems() const;
    Rect pickerTabRect(int tab) const;
    void setPickerTab(int tab);
    // Saving pictures from the viewer.
    Saver m_saver;
    Rect viewerSaveRect() const;
    void saveViewerImage();
    // A short message at the top of the screen.
    std::string m_toast;
    bool m_toastOk = true;
    uint64_t m_toastUntil = 0;
    void toast(const std::string &msg, bool ok = true);
    void drawToast();
    int m_pickerIndex = 0;
    // What's ticked, in the order it was (starting with what's attached
    // already); (Y) or the Attach button makes it the draft's attachments.
    std::vector<Album::Item> m_pickerChosen;
    int pickerChosenAt(const Album::Item &it) const;  // its place in that, -1 if not ticked
    void pickerConfirm();
    Rect pickerAttachRect() const;
    float m_pickerScroll = 0;
    bool m_pickerScrollPending = false;
    u64 m_pickerRepeatKey = 0;
    uint64_t m_pickerRepeatAt = 0;
    // The message highlighted by the stick/d-pad; none means following the
    // newest messages.
    bool m_selActive = false;
    Snowflake m_selId = 0;
    size_t m_selHint = 0;           // its last known index, for pending messages without ids
    bool m_selScrollPending = false;
    bool m_selScrollRetried = false;  // looked again for a part not drawn yet  // scroll it into view on the next draw
    uint64_t m_stickRepeatAt = 0;

    // Full-screen video player: plays the video while it downloads.
    bool m_videoOpen = false;
    ImageBlock m_videoBlock;
    VideoCache m_videoCache;  // before the streams: they save into it
    std::shared_ptr<StreamSource> m_videoStream;
    // Closed streams whose download thread hasn't ended yet: dropped once it
    // has, so closing never waits on the network.
    std::vector<std::shared_ptr<StreamSource>> m_oldStreams;
    VideoPlayer m_player;
    std::string m_videoError;
    void openVideo(const ImageBlock &block);
    void closeVideo();
    void updateVideo();  // per frame: advances the player
    void handleVideoInput(u64 down);
    void videoTap(float x, float y);
    // Photos and videos fill the screen; their controls and text show for a
    // moment after anything is done, then fade (tap to bring them back).
    uint64_t m_mediaUiAt = 0;  // last activity; 0 hidden
    void mediaActivity() { m_mediaUiAt = m_frameTime ? m_frameTime : 1; }
    void hideMediaUi() { m_mediaUiAt = 0; }
    float mediaUiAlpha(bool keep);  // keep: always shown (paused, loading...)
    Rect videoPlayRect() const;     // the big play/pause button in the middle
    Rect viewerCloseRect() const;
    // Unread: a red pill with the mention count, its right edge at right;
    // returns its width. And the white pill at a list's left edge.
    float drawMentionBadge(float right, float cy, int count, Color behind);
    void drawUnreadPill(float x, float cy, float h = 8);
    // Per server: unread and mentions, worked out again only when read
    // states or channels change (it checks every channel's permissions).
    struct GuildUnread {
        bool unread = false;
        int mentions = 0;
    };
    std::unordered_map<Snowflake, GuildUnread> m_guildUnread;
    uint32_t m_guildUnreadRead = ~0u, m_guildUnreadStructure = ~0u;
    const GuildUnread &guildUnread(Guild &g);
    Rect videoSaveRect() const;
    void saveVideo();
    // A round, see-through button with an icon, for the photo and video views.
    void drawMediaButton(Rect r, const char *icon, float alpha);
    Rect videoBarRect() const;   // the seek bar
    Rect videoCloseRect() const;
    void drawVideo();

    // Full-screen image viewer.
    bool m_viewerOpen = false;
    std::vector<ImageBlock> m_viewerImages;  // the channel's images, oldest first
    size_t m_viewerIndex = 0;
    // Zoom in the photo viewer: 1 fits the screen; pan moves the picture's
    // centre from the screen's.
    float m_viewZoom = 1, m_viewPanX = 0, m_viewPanY = 0;
    bool m_pinching = false;
    bool m_pinched = false;  // this touch has been a pinch: not a swipe
    float m_pinchDist0 = 1, m_pinchZoom0 = 1, m_pinchX = 0, m_pinchY = 0;
    float m_touchLastX = 0, m_mouseLastX = 0;
    uint64_t m_lastTapAt = 0;
    float m_lastTapX = 0, m_lastTapY = 0;
    Rect viewerFitRect() const;  // the picture fitted to the screen, unzoomed
    void viewerZoomAt(float zoom, float x, float y);
    void viewerPan(float dx, float dy);
    void viewerStep(int dir);
    void resetViewerZoom();
    // Touch while the photo or video viewer is open: never reaches what's under it.
    void mediaTouch(const HidTouchScreenState &state, bool down);
    // A finger or button held while a viewer opens or closes belongs to
    // neither side: it's ignored until let go.
    bool m_touchMedia = false, m_mouseMedia = false, m_touchSwallow = false;
    void dropPointer();
    u64 m_padIgnore = 0;  // pad input that belongs to the mouse Joy-Con this frame
    // Dragging along the video's seek bar: where to (0..1), or -1.
    float m_videoScrub = -1;
    bool startVideoScrub(float x, float y);
    void moveVideoScrub(float x);
    void endVideoScrub();

    // Input repeat and touch.
    uint64_t m_repeatAt = 0;
    u64 m_repeatKey = 0;
    bool m_touching = false;
    float m_touchStartX = 0, m_touchStartY = 0, m_touchLastY = 0;
    bool m_touchDragged = false;
    // Scrolling physics (momentum and rubber banding) for touch and mouse drags.
    Scroller m_msgScroller, m_channelScroller, m_guildScroller, m_pickerScroller, m_profileScroller;
    struct ScrollTarget {
        Scroller *scroller;
        float *pos;
        float sign;  // offset change per pixel the pointer moves down
    };
    ScrollTarget scrollTarget(float start_x);
    VelocityTracker m_dragVelocity;
    ScrollTarget m_dragTarget{nullptr, nullptr, 1};  // grabbed on press, released on lift
    bool m_dragStoppedGlide = false;  // the press stopped a glide: not a tap
    float m_frameDt = 1 / 60.0f;      // seconds since the last frame
    int m_guildShown = -1, m_channelShown = -1;  // selection last scrolled into view
    void pointerDown(float x, float y);
    void pointerUp(float y, bool dragged);

    // Mouse mode (Switch 2 Joy-Con optical pointer).
#if defined(__SWITCH2__)
    PadPointer m_pointer{};
    bool m_pointerReady = false;
#endif
    bool m_mouseMode = false;       // engaged: cursor shown, pointer drives the UI
    int m_mouseSide = 0;            // PadPointerSide of the mouse Joy-Con
    bool m_mouseStickSeen = false;  // its stick position comes through (else the wheel value scrolls)
    float m_mouseX = 640, m_mouseY = 360;
    float m_mouseTravel = 0;        // movement while not engaged
    uint64_t m_mouseMovedAt = 0;    // last movement while not engaged
    uint64_t m_mouseActiveAt = 0;   // last activity while engaged
    bool m_mouseDown = false, m_mouseDragged = false;
    float m_mouseStartX = 0, m_mouseStartY = 0, m_mouseLastY = 0;
    uint64_t m_logoutArmedUntil = 0;  // "press again to log out", in settings

    // Settings pane, opened with (-) or the gear by the user panel.
    Settings m_settings;
    bool m_settingsOpen = false;
    int m_settingsIndex = 0;
    // The main page lists the sections (each its own page) and Log out.
    enum class SettingPage { Main, Appearance, Time, Mouse, Dictation, Experimental, About };
    enum class SettingRow {
        PageAppearance, PageTime, PageMouse, PageDictation, PageExperimental, PageAbout, LogOut,
        DictSilence, DictCasual, DictLanguage,
        Theme, UiScale, TextScale, AvatarScale, Clock, Date, Mouse, MouseHand, Boost,
        LogWindow,  // develop builds: the log on screen
        SpeechModel,
        Info,  // a line of the About page
    };
    struct SettingItem {
        SettingRow row;
        Rect rect;
        int info = 0;  // Info: which line
    };
    SettingPage m_settingsPage = SettingPage::Main;
    void openSettingsPage(SettingPage page);
    void settingsBack();  // to the main page, or closes
    Rect settingsBackRect() const;
    // The back arrow in the chat header, in a forum post or a thread opened
    // from a channel (to return to the forum or the channel).
    bool hasMessagesBack() const;
    Rect messagesBackRect() const;
    std::vector<SettingItem> settingItems() const;  // in screen space (scrolled)
    Rect settingsListRect() const;  // the scrolling part, under the title
    float m_settingsScroll = 0, m_settingsContentH = 0;
    bool m_settingsScrollPending = false;
    Scroller m_settingsScroller;
    Rect settingsGearRect() const;
    Rect settingsCardRect() const;
    void openSettings();
    void changeSetting(SettingRow row, int dir);  // dir: -1/+1 (left/right, pickers only), 0 = A/tap
    void handleSettingsInput(u64 down);
    void drawSettings();
    void applySettings();  // theme etc. after a change

    void startClient();
    bool promptText(const char *header, const char *guide, std::string &out, Kbd kind,
                    int max_len = 0);
    std::vector<LoginItem> loginItems() const;
    void handleLoginInput(u64 down);
    void loginActivate(LoginAction action);
    void submitLogin();
    void onAuthResult(const discord::AuthResult &r);
    void finishLogin(const std::string &token);
    void logOut(const std::string &message);
    // Opens the keyboard on the channel's draft; it doesn't send.
    bool composeMessage();  // false if the keyboard was cancelled
    void sendDraft();
    // A USB keyboard types straight into the message box: the first key
    // that types starts it, Enter sends, Esc leaves.
    bool m_kbdTyping = false;
    Snowflake m_kbdChannel = 0;
    size_t m_caret = 0;             // byte offset in the draft's text
    uint64_t m_caretMovedAt = 0;    // the caret shows solid while typing
    uint64_t m_kbdKeys[4] = {};     // keys down last frame
    int m_kbdRepeatKey = 0;
    uint64_t m_kbdRepeatAt = 0;
    float m_inputExtraH = 0;        // the box grows for more lines
    // The draft's wrapped lines as last drawn (byte ranges), for Up/Down,
    // and the x Up/Down keep to across short lines (-1: none yet).
    std::vector<std::pair<size_t, size_t>> m_kbdLines;
    float m_caretX = -1;
    bool m_kbdLogged = false;
    void handleKeyboard();
    void keyboardKey(int key, uint64_t mods);
    bool keyboardCanType() const;
    void stopKeyboardTyping();
    Draft *currentDraft();  // null when there is none
    bool draftHasContent(const Draft *d) const;
    Rect attachButtonRect() const;
    std::vector<ComposeAction> composeActions();
    Rect composeMenuRect(size_t count) const;
    void openComposeMenu();
    void composeMenuChoose(ComposeAction a);
    void handleComposeMenuInput(u64 down);
    // The status menu, opened from the avatar and name in the user panel.
    bool m_statusMenuOpen = false;
    int m_statusMenuIndex = 0;
    Rect statusMenuRect() const;
    Rect statusMenuItemRect(int i) const;
    void handleStatusMenuInput(u64 down);
    void drawStatusMenu();
    void chooseStatus(int i);
    void saveVoiceButtons();
    // Discord's status marks: a dot, a moon, a bar, a ring.
    void drawStatusDot(float cx, float cy, float r, const std::string &status, Color bg);
    void drawComposeMenu();
    void drawChip(Rect r, const MessageLayout::Chip &c, bool focus);
    void startReply(size_t layout);  // shows the "Replying to" bar
    void toggleReaction(size_t layout, size_t chip);
    bool replying() const;  // the open channel's draft is a reply
    Rect replyBarRect() const;
    Rect cancelReplyRect() const;
    void openPicker();
    void pickerPick(int index);
    void handlePickerInput(u64 down, u64 held);
    void drawPicker();
    // Grid geometry.
    static constexpr int kPickerCols = 5;
    Rect pickerGridArea() const;
    Rect pickerCellRect(int index) const;  // in screen space, with scroll
    int hitPicker(float x, float y) const;
    bool canSendNow();
    Rect inputBoxRect() const;
    Rect sendButtonRect() const;
    int selectedIndex() const;  // into m_layout, or -1
    void moveMessageSelection(int delta);
    void clearMessageSelection();

    void handleInput();
    void handleTouch();
    // Updates mouse mode. Returns pad buttons to ignore this frame (the mouse
    // Joy-Con's shoulders and stick, which act as its buttons and wheel).
    u64 handlePointer();
    void updateClient();  // and keeps the server bar's selection on what it was
    // Shared by touch and mouse.
    void tapAt(float x, float y);
    void dragScroll(float start_x, float dy, bool rubber = true);
    void wheelScroll(float x, float y, float amount);
    int hitGuild(float x, float y) const;       // guild bar index, or -1
    int hitChannelRow(float x, float y) const;  // row index, or -1
    Rect jumpPillRect() const;
    bool hovering(Rect r) const;
    void drawCursor();
    void moveSelection(int delta);
    void activate();
    void back();
    void openChannel(Snowflake id, Snowflake message = 0);  // message: scrolled to it

    void rebuildRows();
    Snowflake currentGuildId() const;
    void rebuildLayout(float width);

    void drawLogin();
    void drawQrPanel(Rect area);
    Rect qrPanelRect() const;
    void drawMain();
    void drawGuildBar(Rect area);
    void drawChannelList(Rect area);
    void drawUserPanel(Rect area);
    void drawMessages(Rect area);
    void drawHints(Rect area);
    void openViewer(size_t layout, size_t image);
    void handleViewerInput(u64 down);
    void drawViewer();
    // Fits a src_w x src_h image inside max_w x max_h (no upscaling unless
    // allow_up); unknown sizes get a 16:9 box.
    static void fitImage(int src_w, int src_h, float max_w, float max_h, bool allow_up, float &w, float &h);
    // Draws the image at icon (a CDN path) as a circle, or a coloured circle
    // with the name's first letter while it loads or when there is none.
    // Draws a built-in icon (tools/pack_assets.py) into r, tinted (masks are
    // white, so the tint is their colour). Nothing while it loads.
    void drawIcon(const char *name, Rect r, Color tint = Color(255, 255, 255));
    // Text with its emoji drawn as Twemoji pictures (fonts have none), cut
    // with "..." to max_w when that's above 0. Returns the width drawn.
    float drawLabel(float x, float y, std::string_view text, float size, Color c, float max_w = 0);
    // Draws s, a piece of et.text, with its emotes as pictures.
    float drawEmoteText(float x, float y, const discord::EmoteText &et, std::string_view s, float size, Color c);
    // The draft as it'll be sent: :name: emotes and emoji ready to draw.
    discord::EmoteText draftEmotes(std::string_view raw, const Channel *ch);
    void drawAvatar(float cx, float cy, float radius, const std::string &name, Snowflake id,
                    const std::string &icon = {});
};
