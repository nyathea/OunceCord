// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "util/json.h"

using Snowflake = uint64_t;

namespace perm {
constexpr uint64_t Administrator = 1ULL << 3;
constexpr uint64_t ManageChannels = 1ULL << 4;
constexpr uint64_t ManageMessages = 1ULL << 13;
constexpr uint64_t ViewChannel = 1ULL << 10;
constexpr uint64_t SendMessages = 1ULL << 11;
constexpr uint64_t ReadMessageHistory = 1ULL << 16;
constexpr uint64_t Connect = 1ULL << 20;
constexpr uint64_t Speak = 1ULL << 21;
constexpr uint64_t MoveMembers = 1ULL << 24;
constexpr uint64_t ManageThreads = 1ULL << 34;
constexpr uint64_t SendMessagesInThreads = 1ULL << 38;
constexpr uint64_t All = ~0ULL;
}  // namespace perm

enum ChannelType : int {
    ChannelType_GuildText = 0,
    ChannelType_DM = 1,
    ChannelType_GuildVoice = 2,
    ChannelType_GroupDM = 3,
    ChannelType_GuildCategory = 4,
    ChannelType_GuildAnnouncement = 5,
    ChannelType_AnnouncementThread = 10,
    ChannelType_PublicThread = 11,
    ChannelType_PrivateThread = 12,
    ChannelType_GuildStageVoice = 13,
    ChannelType_GuildForum = 15,
    ChannelType_GuildMedia = 16,
};

struct User {
    Snowflake id = 0;
    std::string username;
    std::string global_name;
    std::string avatar;         // CDN hash, empty for the default avatar
    std::string discriminator;  // "0" for users on the new username system
    bool bot = false;
    int premium_type = 0;  // Nitro: 0 none, 1 Classic, 2 Nitro, 3 Basic (only for ourselves)

    const std::string &displayName() const { return global_name.empty() ? username : global_name; }
    static User fromJson(const json::Value &v);
};

struct Role {
    Snowflake id = 0;
    std::string name;
    uint64_t permissions = 0;
    int position = 0;
    uint32_t color = 0;  // 0 = no colour

    static Role fromJson(const json::Value &v);
};

// A server's custom emote.
struct GuildEmoji {
    Snowflake id = 0;
    std::string name;
    bool animated = false;
    bool available = true;          // false when the server lost the boost it needs
    std::vector<Snowflake> roles;   // only these roles may use it (empty: everyone)

    static GuildEmoji fromJson(const json::Value &v);
};

// A user's membership of one server: their server nickname and roles.
struct Member {
    std::string nick;
    std::vector<Snowflake> roles;
    User user;  // id 0 until a member object with the user came
};

// Someone in a voice channel (VOICE_STATE_UPDATE, and the guild's
// voice_states).
struct VoiceState {
    Snowflake user_id = 0;
    Snowflake channel_id = 0;
    std::string session_id;
    bool mute = false, deaf = false;            // by a moderator
    bool self_mute = false, self_deaf = false;
    bool self_stream = false, self_video = false;
    bool suppress = false;                      // stage audience

    static VoiceState fromJson(const json::Value &v);
};

struct Overwrite {
    Snowflake id = 0;
    int type = 0;  // 0 role, 1 member
    uint64_t allow = 0;
    uint64_t deny = 0;
};

// A forum or media channel's post tag.
struct ForumTag {
    Snowflake id = 0;
    std::string name;
    std::string emoji;       // a standard emoji, or empty
    Snowflake emoji_id = 0;  // a custom emote, or 0
};

struct Channel {
    Snowflake id = 0;
    Snowflake guild_id = 0;
    Snowflake parent_id = 0;
    Snowflake last_message_id = 0;
    int type = 0;
    int position = 0;
    int rate_limit_per_user = 0;  // slowmode, seconds
    std::string name;
    std::string topic;
    std::string icon;  // group DM icon hash
    std::vector<Overwrite> overwrites;
    std::vector<User> recipients;  // DMs
    // Threads (and forum posts).
    Snowflake owner_id = 0;
    int message_count = 0;
    int member_count = 0;
    int flags = 0;  // 2: pinned post
    bool archived = false;
    bool locked = false;
    bool joined = false;  // we are a member of this thread
    std::vector<Snowflake> applied_tags;
    // Forum and media channels: the tags posts can have.
    std::vector<ForumTag> available_tags;

    bool isThread() const
    {
        return type == ChannelType_PublicThread || type == ChannelType_PrivateThread ||
               type == ChannelType_AnnouncementThread;
    }
    bool isForum() const { return type == ChannelType_GuildForum || type == ChannelType_GuildMedia; }
    bool pinned() const { return flags & 2; }

    bool isText() const
    {
        return type == ChannelType_GuildText || type == ChannelType_GuildAnnouncement ||
               type == ChannelType_DM || type == ChannelType_GroupDM ||
               type == ChannelType_PublicThread || type == ChannelType_PrivateThread ||
               type == ChannelType_AnnouncementThread;
    }
    bool isDm() const { return type == ChannelType_DM || type == ChannelType_GroupDM; }
    // Name to show in lists ("#general", or the DM recipients).
    std::string label() const;

    // Updates the fields present in v. users resolves recipient_ids.
    void applyJson(const json::Value &v, const std::vector<User> *users = nullptr);
};

struct Guild {
    Snowflake id = 0;
    Snowflake owner_id = 0;
    std::string name;
    std::string icon;  // CDN hash
    std::string banner;  // CDN hash, empty if none
    int premium_tier = 0;  // server boost level, 0-3
    std::vector<Role> roles;
    std::vector<Channel> channels;  // sorted for display by sortChannels
    std::vector<Snowflake> my_roles;
    std::vector<GuildEmoji> emojis;
    // Members we have seen (message authors, member chunks...), by user id.
    std::map<Snowflake, Member> members;
    std::map<Snowflake, VoiceState> voice_states;  // by user, only those in a channel
    bool unavailable = false;

    void applyJson(const json::Value &v);
    Channel *findChannel(Snowflake id);
    // Permissions of the current user in a channel of this guild.
    uint64_t permissionsIn(const Channel &c, Snowflake me) const;
    // Sorts channels as the official client does: categories by position,
    // with their children beneath them, uncategorised channels first.
    void sortChannels();

    // Stores a member object (from MESSAGE_CREATE, GUILD_MEMBER_UPDATE,
    // GUILD_MEMBERS_CHUNK...). user_id is used when the object has no user.
    void setMember(const json::Value &m, Snowflake user_id = 0);
    const Member *member(Snowflake user_id) const;
    // Applies a voice state (removing it when channel_id is null), with its
    // member object if any. Returns the user's previous channel (0: none).
    Snowflake applyVoiceState(const json::Value &v);
    // Who is in a voice channel, in the order they joined (by user id).
    std::vector<const VoiceState *> voiceIn(Snowflake channel_id) const;
    // The name to show for a user here: nickname, else display name.
    std::string nameFor(const User &u) const;
    // The colour of the user's highest coloured role, or 0.
    uint32_t colorFor(Snowflake user_id) const;
    // Largest upload the boost level allows here (0 when it adds nothing).
    uint64_t uploadLimit() const;
};

struct Attachment {
    std::string filename;
    std::string url;
    std::string proxy_url;     // media.discordapp.net, which can resize
    std::string content_type;  // "image/png", may be empty
    uint64_t size = 0;
    int width = 0, height = 0;  // images and videos
    bool spoiler = false;

    // Shown inline as a picture (not a video or other file).
    bool isImage() const;
    // A video (shown as its poster with a play button).
    bool isVideo() const;
};

// A picture from an embed (a link preview, or a posted image/GIF link).
struct EmbedImage {
    std::string url;  // proxied (images-ext-N.discordapp.net or media.discordapp.net)
    int width = 0, height = 0;
    // For Tenor/Giphy/Klipy GIF links ("gifv" embeds, which Discord only
    // offers as MP4 plus a still): the provider's own GIF file, if we know
    // how to find it. Empty otherwise.
    std::string animated_url;
    bool gifv = false;
    // The embed's link, and whether the embed is just that picture (an
    // image or GIF link), in which case Discord hides a link-only message.
    std::string link;
    bool media_only = false;
    std::string provider;     // "Tenor", "KLIPY"... (for the log)
    std::string video_url;    // gifv: the MP4 (for the log)
    std::string video;        // a direct video link: the file to play (this is its poster)
    bool is_video = false;
};

// A link preview or bot embed, shown as a card: everything but the plain
// image/GIF links, which stay in EmbedImage.
struct EmbedMedia {
    std::string url;  // proxied when Discord gives a proxy URL
    int width = 0, height = 0;
};
struct EmbedField {
    std::string name, value;
    bool inline_ = false;
};
struct Embed {
    std::string type;  // "rich", "link", "article", "video"...
    std::string url;   // the title's link
    std::string title, description;
    std::string provider, provider_url;
    std::string author, author_url;
    std::string footer;
    uint32_t color = 0;
    bool has_color = false;
    EmbedMedia thumbnail, image;
    std::string video;  // a playable video (proxied MP4), if any
    std::vector<EmbedField> fields;
};

// The GIF file behind a Tenor/Giphy embed's MP4 URL, or empty.
std::string gifvAnimatedUrl(const std::string &video_url);

// A reaction under a message: one emoji, how many reacted with it, and
// whether we did.
struct Reaction {
    Snowflake emoji_id = 0;  // custom emote, or 0 for a standard emoji
    std::string emoji_name;  // emote name, or the emoji itself
    bool animated = false;
    int count = 0;
    bool me = false;

    static Reaction fromJson(const json::Value &v);
};

struct Message {
    Snowflake id = 0;
    Snowflake channel_id = 0;
    Snowflake guild_id = 0;
    User author;
    std::string content;
    int type = 0;
    bool edited = false;
    bool webhook = false;  // sent by a webhook (no member behind it)
    std::vector<Attachment> attachments;
    int embed_count = 0;
    std::string embed_summary;  // title/description of the first embed
    std::vector<EmbedImage> embed_images;
    std::vector<Embed> embeds;  // link previews and bot embeds, as cards
    // Replied-to message, if any.
    bool has_reply = false;
    std::string reply_author;
    Snowflake reply_author_id = 0;
    std::string reply_content;
    // Who and what the message mentions. Names cover the reply preview's
    // mentions too: user id -> name (server nickname when known).
    std::vector<std::pair<Snowflake, std::string>> mention_names;
    std::vector<Snowflake> mention_users;  // this message's own user mentions
    std::vector<Snowflake> mention_roles;
    bool mention_everyone = false;
    std::vector<Reaction> reactions;
    // A thread started from this message.
    Snowflake thread_id = 0;
    std::string thread_name;
    int thread_count = 0;  // messages in it
    const std::string *mentionName(Snowflake id) const;
    // Local bookkeeping for messages we sent and are waiting on.
    std::string nonce;
    bool pending = false;
    std::string uploading;  // file being sent with a pending message
    bool failed = false;
    std::string error;  // why sending failed

    static Message fromJson(const json::Value &v);
    // True when the text is nothing but the link of an image/GIF embed that
    // is shown below it (the official client hides the link then).
    bool contentIsEmbedLink() const;
    void applyUpdate(const json::Value &v);
};
