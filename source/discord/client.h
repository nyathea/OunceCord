// SPDX-License-Identifier: MIT
//
// The Discord client: owns the cached state (guilds, DMs, messages), runs
// the gateway and REST workers, and applies their results on the UI thread
// in update().
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include "discord/gateway.h"
#include "discord/profile.h"
#include "discord/rest.h"
#include "discord/types.h"
#include "discord/upload.h"
#include "voice/voice.h"

namespace discord {

struct ChannelMessages {
    std::vector<Message> messages;  // oldest first
    bool loading = false;
    bool loaded = false;
    bool reached_start = false;  // no older messages left
    // Showing a stretch of history around an old message: there are newer
    // ones after the last, not loaded yet.
    bool has_newer = false;
    bool missed = false;   // a new message came in meanwhile (it isn't in the list)
    uint64_t request = 0;  // the page being loaded; answers to earlier ones are dropped
    uint64_t older_retry_at = 0;  // backoff after a failed page load
    uint64_t reload_at = 0;       // earliest manual reload
    std::string error;
};

// A forum or media channel's posts, as fetched (active and archived).
struct ForumPosts {
    std::map<Snowflake, Message> first;  // each post's opening message, by thread id
    bool loading = false;
    bool loaded = false;
    bool has_more = false;
    int offset = 0;  // posts fetched so far
    std::string error;
};

// The voice channel we're in (or joining). channel_id 0: not in one.
// Someone's status and what they're doing, from presence updates.
struct Presence {
    std::string status;    // "online", "idle", "dnd" or "offline"
    std::string custom;    // custom status text, with its emoji (a server's as <:name:id>)
    std::string activity;  // "Playing Minecraft", "Listening to Spotify"...
};

struct VoiceCall {
    Snowflake guild_id = 0;
    Snowflake channel_id = 0;
    bool muted = false;
    bool deafened = false;
    bool server_muted = false, server_deafened = false;  // by a moderator
    // From VOICE_STATE_UPDATE and VOICE_SERVER_UPDATE: the connection
    // starts once all three are known.
    std::string session_id, token, endpoint;
    int rejoins = 0;         // times the voice session expired and was asked for again
    bool rejoining = false;  // a leave-and-join is in flight
};

struct Typing {
    std::string name;
    uint64_t until_ms;
};

class Client : public GatewayListener {
public:
    Client();
    ~Client() override;

    void start(const std::string &token);
    void stop();
    // Runs queued results on the calling (UI) thread. Call once per frame.
    void update();

    GatewayStatus status() const { return m_status; }
    const std::string &statusDetail() const { return m_statusDetail; }
    bool ready() const { return m_ready; }
    const User &me() const { return m_me; }

    std::vector<Guild> &guilds() { return m_guilds; }
    // The server list as the user arranged it in Discord: folders, and lone
    // servers (id 0), top to bottom. guilds() is kept in the same order.
    struct GuildFolder {
        int64_t id = 0;  // 0: a single server, not in a folder
        std::string name;
        uint32_t color = 0;
        bool has_color = false;
        std::vector<Snowflake> guilds;
    };
    const std::vector<GuildFolder> &guildFolders() const { return m_folders; }
    std::vector<Channel> &dms() { return m_dms; }
    Guild *findGuild(Snowflake id);
    Channel *findChannel(Snowflake id);
    bool canView(const Channel &c);
    bool canSend(const Channel &c);

    // Forum/media channels: the posts are threads in its guild's channel
    // list (parent_id = the forum); this holds their first messages and
    // the paging state. loadForum fetches the first page once.
    ForumPosts &forum(Snowflake forum_id) { return m_forums[forum_id]; }
    void loadForum(Snowflake forum_id);
    // Drops the cached posts and fetches the first page again.
    void reloadForum(Snowflake forum_id);
    void loadMoreForum(Snowflake forum_id);
    // Makes sure a thread we only know by id (from a message) is in its
    // guild's channel list, and fetches its details.
    void ensureThread(Snowflake thread_id, Snowflake parent_id, Snowflake guild_id, const std::string &name);

    ChannelMessages &messages(Snowflake channel_id) { return m_messages[channel_id]; }
    void loadMessages(Snowflake channel_id);  // latest page, if not loaded
    void loadOlder(Snowflake channel_id);
    // The messages around one, replacing what's loaded; loadNewer then goes
    // on towards the present. The latest page is loaded if that fails.
    void loadAround(Snowflake channel_id, Snowflake message_id);
    void loadNewer(Snowflake channel_id);
    // Back to the latest messages, when looking at older ones (has_newer).
    void jumpToLatest(Snowflake channel_id);
    // Looks up a channel we don't have (like an archived thread) and adds
    // it. done(false): it doesn't exist or we can't see it.
    void fetchChannel(Snowflake channel_id, std::function<void(bool ok)> done);
    // Refetches the latest page; ignored while on cooldown unless forced.
    void reloadMessages(Snowflake channel_id, bool force = false);
    // Bumped on every READY or RESUMED, so the UI can refresh what it shows
    // after a reconnect.
    uint32_t connectionCount() const { return m_connectionCount; }
    // Drops the gateway connection and resumes right away (after sleep).
    void reconnectNow() { m_gateway.reconnectNow(); }
    // Milliseconds until slowmode lets us send in this channel (0 = now).
    uint64_t sendCooldownMs(const Channel &c);
    // Largest file we may upload in this channel (Nitro and server boosts).
    uint64_t uploadLimit(const Channel &c);
    // Messages with a file still being sent.
    int uploadsInFlight() const { return m_uploads; }
    // Sends a message, with a file when upload is given (content may then be empty).
    // reply_to: the message this replies to (0 for none).
    // With any files in uploads, sent together as the message's attachments.
    void sendMessage(Snowflake channel_id, const std::string &content, const std::vector<Upload> &uploads = {},
                     Snowflake reply_to = 0);
    // Adds our reaction with this emoji, or takes it away if we already reacted.
    void toggleReaction(Snowflake channel_id, Snowflake message_id, const Reaction &reaction);
    Message *findMessage(Snowflake channel_id, Snowflake message_id);
    // A user's profile (bio, banner, connections...), with their server
    // profile for guild_id. Fetched on first use, once per session: null
    // while loading; failed is set when it couldn't be loaded.
    const UserProfile *profile(Snowflake user_id, Snowflake guild_id, bool *failed = nullptr);
    // Someone's presence, or null while unknown. When it isn't known it is
    // asked for (through guild_id, else a server we share with them).
    const Presence *presenceOf(Snowflake user_id, Snowflake guild_id, const UserProfile *profile = nullptr);
    // What we've heard already (READY's friends, updates), without asking.
    const Presence *knownPresence(Snowflake user_id) const
    {
        auto it = m_presences.find(user_id);
        return it == m_presences.end() ? nullptr : &it->second;
    }
    // Whether we may send this server's emote in channel ch (null: anywhere):
    // without Nitro only the channel's own server's non-animated emotes;
    // role-locked and unavailable ones never.
    bool canUseEmoji(const Guild &source, const GuildEmoji &e, const Channel *ch);
    bool hasNitro() const { return m_me.premium_type != 0; }
    // Voice channels. joinVoice asks the gateway to put us in the channel
    // (leaving any other); the call connects once Discord answers.
    bool canJoinVoice(const Channel &c);
    void joinVoice(Snowflake channel_id);
    void leaveVoice();
    void setVoiceMuted(bool muted);
    // Unread messages and mentions, from READY's read states, kept up to date
    // by new messages and acks (ours and other devices').
    // A channel with messages past the last one read (text, voice chat,
    // announcements and DMs only; not muted ones unless mentions > 0).
    bool unread(const Channel &c);
    int mentions(Snowflake channel_id) const
    {
        auto it = m_readStates.find(channel_id);
        return it == m_readStates.end() ? 0 : it->second.mentions;
    }
    bool guildUnread(Guild &g);  // any unmuted channel we can see
    int guildMentions(Guild &g);
    int dmMentions();            // all DMs' together
    bool muted(const Channel &c);
    bool guildMuted(Snowflake guild_id);
    // Marks a channel read up to message_id (its latest): tells Discord, at
    // most once a second per channel.
    void ack(Snowflake channel_id, Snowflake message_id);
    // The channel was opened: one marked unread elsewhere can be read again.
    void allowAck(Snowflake channel_id) { m_keptUnread.erase(channel_id); }
    // Bumped when anything unread changes.
    uint32_t readVersion() const { return m_readVersion; }

    // Shows "is typing..." to others; sent at most every 8 seconds a channel.
    void sendTyping(Snowflake channel_id);
    // Our status: "online", "idle", "dnd" or "invisible". Sent now when
    // connected and on every connect after; sync also saves it to the
    // account, so Discord's other apps show it too. Empty: the account's.
    void setPresence(const std::string &status, bool sync);
    const std::string &presence() const
    {
        static const std::string online = "online";
        return !m_presence.empty() ? m_presence : !m_accountStatus.empty() ? m_accountStatus : online;
    }
    void setVoiceDeafened(bool deafened);
    const VoiceCall &voiceCall() const { return m_call; }
    bool inVoice() const { return m_call.channel_id != 0; }
    voice::CallStatus voiceStatus() { return m_voice.status(); }
    // Dictation borrowing the call's microphone (see voice::Connection).
    void setVoiceDictating(bool on) { m_voice.setDictating(on); }
    void takeDictationAudio(std::vector<int16_t> &out) { m_voice.takeDictationAudio(out); }
    // Who is talking in our call (user ids), ourselves included.
    std::set<Snowflake> voiceSpeaking();
    // Bumped when anyone joins, leaves or changes state in a voice channel.
    uint32_t voiceVersion() const { return m_voiceVersion; }

    // Marks a channel as being viewed: subscribes to its guild's events.
    void focusChannel(Snowflake channel_id);
    std::string typingText(Snowflake channel_id);

    // Bumped whenever guilds/channels change, so the UI can rebuild lists.
    uint32_t structureVersion() const { return m_structureVersion; }
    // Bumped when a channel's messages change.
    uint32_t messagesVersion() const { return m_messagesVersion; }

    // Called when Discord hands out a refreshed token (AUTH_TOKEN_REFRESH).
    std::function<void(const std::string &)> onTokenRefresh;
    // Called with a short message when an action (like reacting) fails.
    std::function<void(const std::string &)> onError;

    // GatewayListener
    void onDispatch(const std::string &type, const json::Value &d) override;
    void onStatus(GatewayStatus status, const std::string &detail) override;

private:
    std::mutex m_postMutex;
    std::vector<std::function<void()>> m_posted;
    std::shared_ptr<bool> m_alive;

    RestWorker m_rest;
    Gateway m_gateway;
    std::string m_token;
    std::string m_sessionId;  // the main gateway's, from READY

    GatewayStatus m_status = GatewayStatus::Idle;
    std::string m_statusDetail;
    bool m_ready = false;
    std::string m_presence;       // picked in the app
    std::string m_accountStatus;  // the account's, from READY
    uint32_t m_connectionCount = 0;
    User m_me;
    std::vector<Guild> m_guilds;
    struct ReadState {
        Snowflake last_read = 0;
        int mentions = 0;
    };
    std::unordered_map<Snowflake, ReadState> m_readStates;
    std::unordered_map<Snowflake, uint64_t> m_lastAck;  // when we last told Discord
    std::unordered_map<Snowflake, Snowflake> m_ackPending;  // waiting out that second
    uint32_t m_readVersion = 0;
    // Mutes: servers (DMs under 0), and channels or categories by id.
    std::set<Snowflake> m_mutedGuilds, m_mutedChannels;
    std::set<Snowflake> m_noEveryone, m_noRoles;  // servers whose @everyone / role pings are off
    std::set<Snowflake> m_keptUnread;  // marked unread on another device: not acked until opened again
    void readGuildSettings(const json::Value &entry);
    bool mentionsMe(const json::Value &d);
    std::vector<GuildFolder> m_folderSettings;  // from the user's settings
    std::vector<GuildFolder> m_folders;         // those, for the servers we have
    bool m_haveFolderSettings = false;
    // Reads guild_folders from the settings protobuf (base64); false if it
    // has none.
    bool readSettingsProto(const std::string &base64);
    void applyGuildOrder();
    std::vector<Channel> m_dms;
    std::map<Snowflake, ChannelMessages> m_messages;
    uint64_t m_lastRequest = 0;  // numbers ChannelMessages::request
    std::map<Snowflake, ForumPosts> m_forums;
    std::map<Snowflake, std::vector<std::pair<Snowflake, Typing>>> m_typing;
    std::map<Snowflake, std::set<Snowflake>> m_subscribed;  // guild -> channels
    std::set<Snowflake> m_fetchingChannels;
    std::map<Snowflake, std::set<Snowflake>> m_memberRequested;  // guild -> users asked for
    struct ProfileEntry {
        bool loaded = false, failed = false;
        UserProfile profile;
    };
    std::map<std::pair<Snowflake, Snowflake>, ProfileEntry> m_profiles;  // (user, guild)
    std::map<Snowflake, Presence> m_presences;
    std::map<Snowflake, uint64_t> m_presenceAsked;  // user -> when we asked
    void setPresenceFrom(const json::Value &p, Snowflake user_id = 0);
    void readPresences(const json::Value &list);
    std::map<Snowflake, uint64_t> m_lastSent;  // channel -> time, for slowmode
    int m_uploads = 0;
    std::map<Snowflake, uint64_t> m_lastTyping;  // channel -> when we last said we're typing
    uint32_t m_structureVersion = 0;
    uint32_t m_messagesVersion = 0;
    uint32_t m_voiceVersion = 0;
    VoiceCall m_call;
    voice::Connection m_voice;

    void post(std::function<void()> fn);
    void handleReady(const json::Value &d);
    void handleMessageCreate(const json::Value &d);
    void handleChannelUpsert(const json::Value &d);
    void handleChannelDelete(const json::Value &d);
    void handleGuildCreate(const json::Value &d);
    void sortDms();
    void fetchForumPage(Snowflake forum_id);
    void requestMembers(Snowflake channel_id);
    void sendVoiceState();
    void startVoiceIfReady();
    void handleVoiceState(const json::Value &d);
    void requestUsers(Guild &g, const std::vector<Snowflake> &users);
};

}  // namespace discord
