// SPDX-License-Identifier: MIT
#include "discord/client.h"

#include "discord/reactions.h"

#include <algorithm>
#include <ctime>

#include <switch.h>

#include "util/crypto.h"
#include "util/util.h"

namespace discord {

static constexpr size_t kMaxCachedMessages = 300;

Client::Client()
    : m_alive(std::make_shared<bool>(true)),
      m_rest([this](std::function<void()> fn) { post(std::move(fn)); }),
      m_gateway([this](std::function<void()> fn) { post(std::move(fn)); }, this)
{
    m_rest.onUnauthorized = [this] {
        m_gateway.stop();
        onStatus(GatewayStatus::AuthFailed, "Discord rejected the token (401).");
    };
}

Client::~Client()
{
    stop();
    *m_alive = false;
}

void Client::post(std::function<void()> fn)
{
    std::lock_guard<std::mutex> lock(m_postMutex);
    m_posted.push_back(std::move(fn));
}

void Client::update()
{
    std::vector<std::function<void()>> run;
    {
        std::lock_guard<std::mutex> lock(m_postMutex);
        run.swap(m_posted);
    }
    for (auto &fn : run)
        fn();
    // Acks held back by the once-a-second limit.
    for (auto it = m_ackPending.begin(); it != m_ackPending.end();) {
        if (nowMs() - m_lastAck[it->first] < 1000) {
            ++it;
            continue;
        }
        const Snowflake cid = it->first, mid = it->second;
        it = m_ackPending.erase(it);
        m_lastAck[cid] = nowMs();
        m_rest.request("POST", "/channels/" + std::to_string(cid) + "/messages/" + std::to_string(mid) + "/ack",
                       "{\"token\":null}", [](const HttpResponse &) {});
    }
    // The voice session expired: leave and join again for a new one.
    if (m_voice.takeRejoin() && inVoice()) {
        if (m_call.rejoins >= 3) {
            logf("client: no voice server worked after 3 tries, giving up");
            m_voice.stop();
            leaveVoice();
            if (onError)
                onError("Lost the voice connection.");
        } else {
            m_call.rejoins++;
            logf("client: rejoining voice (attempt %d)", m_call.rejoins);
            m_voice.stop();
            // The session id stays (it is the main gateway's); the new
            // VOICE_SERVER_UPDATE's token and endpoint restart the call.
            Snowflake channel = m_call.channel_id;
            m_call.token.clear();
            m_call.endpoint.clear();
            m_call.rejoining = true;
            m_call.channel_id = 0;
            sendVoiceState();
            m_call.channel_id = channel;
            sendVoiceState();
        }
    }
}

void Client::start(const std::string &token)
{
    stop();
    m_token = token;
    m_ready = false;
    m_guilds.clear();
    m_dms.clear();
    m_messages.clear();
    m_subscribed.clear();
    m_fetchingChannels.clear();
    m_lastSent.clear();
    m_readStates.clear();
    m_lastAck.clear();
    m_ackPending.clear();
    m_keptUnread.clear();
    m_status = GatewayStatus::Connecting;
    m_rest.start(token);
    m_gateway.start(token);
}

void Client::stop()
{
    m_voice.stop();
    m_call = VoiceCall{};
    m_gateway.stop();
    m_rest.stop();
    std::lock_guard<std::mutex> lock(m_postMutex);
    m_posted.clear();
}

Guild *Client::findGuild(Snowflake id)
{
    for (auto &g : m_guilds)
        if (g.id == id)
            return &g;
    return nullptr;
}

Channel *Client::findChannel(Snowflake id)
{
    for (auto &c : m_dms)
        if (c.id == id)
            return &c;
    for (auto &g : m_guilds)
        if (Channel *c = g.findChannel(id))
            return c;
    return nullptr;
}

bool Client::canView(const Channel &c)
{
    if (c.guild_id == 0)
        return true;
    Guild *g = findGuild(c.guild_id);
    if (!g)
        return true;
    return g->permissionsIn(c, m_me.id) & perm::ViewChannel;
}

bool Client::canSend(const Channel &c)
{
    if (c.guild_id == 0)
        return true;
    Guild *g = findGuild(c.guild_id);
    if (!g)
        return true;
    uint64_t p = g->permissionsIn(c, m_me.id);
    if (!(p & perm::ViewChannel))
        return false;
    if (c.isThread())
        return (p & perm::SendMessagesInThreads) && (!c.locked || (p & perm::ManageThreads));
    return p & perm::SendMessages;
}

void Client::loadForum(Snowflake forum_id)
{
    ForumPosts &f = m_forums[forum_id];
    if (f.loaded || f.loading)
        return;
    fetchForumPage(forum_id);
}

void Client::reloadForum(Snowflake forum_id)
{
    auto it = m_forums.find(forum_id);
    if (it != m_forums.end() && it->second.loading)
        return;
    if (it != m_forums.end())
        m_forums.erase(it);
    loadForum(forum_id);
}

void Client::loadMoreForum(Snowflake forum_id)
{
    ForumPosts &f = m_forums[forum_id];
    if (!f.loaded || f.loading || !f.has_more)
        return;
    fetchForumPage(forum_id);
}

void Client::fetchForumPage(Snowflake forum_id)
{
    ForumPosts &f = m_forums[forum_id];
    Channel *forum = findChannel(forum_id);
    if (!forum)
        return;
    f.loading = true;
    f.error.clear();
    Snowflake gid = forum->guild_id;
    // The search the official client uses for forums: active and archived
    // posts, newest activity first, with each post's first message.
    std::string path = "/channels/" + std::to_string(forum_id) +
                       "/threads/search?archived=true&sort_by=last_message_time&sort_order=desc&limit=25&offset=" +
                       std::to_string(f.offset);
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET", path, "", [this, alive, forum_id, gid](const HttpResponse &res) {
        if (alive.expired())
            return;
        ForumPosts &f = m_forums[forum_id];
        f.loading = false;
        json::Value v;
        if (res.status != 200 || !json::parse(res.body, v) || !v.isObject()) {
            f.error = res.status == 403 ? "You can't view this channel."
                      : res.status == 0 ? "Network error: " + res.error
                                        : "Couldn't load posts (HTTP " + std::to_string(res.status) + ")";
            logf("client: forum %llu failed (HTTP %d)", (unsigned long long)forum_id, res.status);
            m_structureVersion++;
            return;
        }
        Guild *g = findGuild(gid);
        std::set<Snowflake> joined;
        for (const auto &m : v["members"].items())
            joined.insert(m["id"].asId());
        size_t count = 0;
        for (const auto &t : v["threads"].items()) {
            count++;
            if (!g)
                continue;
            Snowflake id = t["id"].asId();
            Channel *c = g->findChannel(id);
            if (!c) {
                g->channels.emplace_back();
                c = &g->channels.back();
            }
            c->applyJson(t);
            c->guild_id = gid;
            if (joined.count(id))
                c->joined = true;
        }
        for (const auto &m : v["first_messages"].items()) {
            Message msg = Message::fromJson(m);
            f.first[msg.channel_id] = std::move(msg);
        }
        if (g)
            g->sortChannels();
        f.offset += (int)count;
        f.has_more = v["has_more"].asBool() && count > 0;
        f.loaded = true;
        m_structureVersion++;
    });
}

void Client::ensureThread(Snowflake thread_id, Snowflake parent_id, Snowflake guild_id, const std::string &name)
{
    if (findChannel(thread_id))
        return;
    Guild *g = findGuild(guild_id);
    if (!g)
        return;
    Channel c;
    c.id = thread_id;
    c.guild_id = guild_id;
    c.parent_id = parent_id;
    c.type = ChannelType_PublicThread;
    c.name = name;
    g->channels.push_back(std::move(c));
    g->sortChannels();
    m_structureVersion++;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET", "/channels/" + std::to_string(thread_id), "", [this, alive](const HttpResponse &res) {
        if (alive.expired() || res.status != 200)
            return;
        json::Value v;
        if (json::parse(res.body, v))
            handleChannelUpsert(v);
    });
}

void Client::onStatus(GatewayStatus status, const std::string &detail)
{
    m_status = status;
    m_statusDetail = detail;
}

void Client::sortDms()
{
    std::sort(m_dms.begin(), m_dms.end(), [](const Channel &a, const Channel &b) {
        Snowflake la = a.last_message_id ? a.last_message_id : a.id;
        Snowflake lb = b.last_message_id ? b.last_message_id : b.id;
        return la > lb;
    });
}

void Client::handleReady(const json::Value &d)
{
    // A new gateway session: Discord drops our voice state with the old one.
    m_sessionId = d["session_id"].str();
    if (inVoice()) {
        m_voice.stop();
        VoiceCall keep;
        keep.muted = m_call.muted;
        keep.deafened = m_call.deafened;
        m_call = keep;
    }
    m_voiceVersion++;
    m_me = User::fromJson(d["user"]);
    m_guilds.clear();
    m_dms.clear();
    m_messages.clear();
    m_subscribed.clear();
    m_memberRequested.clear();

    std::vector<User> users;
    for (const auto &u : d["users"].items())
        users.push_back(User::fromJson(u));

    const auto &guilds = d["guilds"];
    const auto &merged = d["merged_members"];
    for (size_t i = 0; i < guilds.size(); i++) {
        Guild g;
        g.applyJson(guilds[i]);
        // Our own member entry: merged_members (aligned with guilds) or the
        // guild's members list.
        auto findRoles = [&](const json::Value &members) {
            for (const auto &m : members.items()) {
                Snowflake uid = m.has("user_id") ? m["user_id"].asId() : m["user"]["id"].asId();
                if (uid == m_me.id) {
                    for (const auto &r : m["roles"].items())
                        g.my_roles.push_back(r.asId());
                    return true;
                }
            }
            return false;
        };
        if (!findRoles(merged[i]))
            findRoles(guilds[i]["members"]);
        for (const auto &m : merged[i].items())
            g.setMember(m);
        for (const auto &m : guilds[i]["members"].items())
            g.setMember(m);
        // Names for the people in voice channels, from READY's users.
        for (const auto &[uid, vs] : g.voice_states) {
            Member &mem = g.members[uid];
            if (!mem.user.id)
                for (const auto &u : users)
                    if (u.id == uid)
                        mem.user = u;
        }
        m_guilds.push_back(std::move(g));
    }

    // Order guilds as the user arranged them, when settings say so
    // (guild_folders in the JSON user settings); otherwise keep READY order.
    m_accountStatus = d["user_settings"]["status"].str();
    // Friends' (and some members') presences, in whichever shape READY has them.
    m_presences.clear();
    m_presenceAsked.clear();
    readPresences(d["presences"]);
    readPresences(d["merged_presences"]["friends"]);
    for (const auto &list : d["merged_presences"]["guilds"].items())
        readPresences(list);
    for (const auto &g : d["guilds"].items())
        readPresences(g["presences"]);
    // What's been read, and mutes. Versioned shapes ({entries: [...]}) or
    // plain arrays, depending on the capabilities.
    m_readStates.clear();
    m_mutedGuilds.clear();
    m_mutedChannels.clear();
    m_noEveryone.clear();
    m_noRoles.clear();
    {
        const auto &rs = d["read_state"];
        const auto &entries = rs.isArray() ? rs : rs["entries"];
        for (const auto &e : entries.items()) {
            if (e["read_state_type"].isNumber() && e["read_state_type"].asInt() != 0)
                continue;  // not a channel's
            ReadState &r = m_readStates[e["id"].asId()];
            r.last_read = e["last_message_id"].asId();
            r.mentions = (int)e["mention_count"].asInt();
        }
        const auto &gs = d["user_guild_settings"];
        for (const auto &e : (gs.isArray() ? gs : gs["entries"]).items())
            readGuildSettings(e);
    }
    m_readVersion++;

    // Folders and order: from the settings protobuf (what this client asks
    // for), else the older JSON settings.
    m_folderSettings.clear();
    m_haveFolderSettings = readSettingsProto(d["user_settings_proto"].str());
    const auto &folders = d["user_settings"]["guild_folders"];
    if (!m_haveFolderSettings && folders.isArray() && folders.size()) {
        for (const auto &f : folders.items()) {
            GuildFolder gf;
            gf.id = f["id"].isNull() ? 0 : (int64_t)f["id"].asInt();
            gf.name = f["name"].str();
            if (!f["color"].isNull()) {
                gf.color = (uint32_t)f["color"].asInt();
                gf.has_color = true;
            }
            for (const auto &gid : f["guild_ids"].items())
                gf.guilds.push_back(gid.asId());
            m_folderSettings.push_back(std::move(gf));
        }
        m_haveFolderSettings = true;
    }
    applyGuildOrder();
    logf("client: %zu server folders", (size_t)std::count_if(m_folders.begin(), m_folders.end(),
                                                               [](const GuildFolder &f) { return f.id != 0; }));

    for (const auto &c : d["private_channels"].items()) {
        Channel ch;
        ch.applyJson(c, &users);
        m_dms.push_back(std::move(ch));
    }
    sortDms();

    std::string refreshed = d["auth_token"].str();
    if (!refreshed.empty() && refreshed != m_token) {
        m_token = refreshed;
        m_rest.setToken(refreshed);
        m_gateway.setToken(refreshed);
        if (onTokenRefresh)
            onTokenRefresh(refreshed);
    }

    m_ready = true;
    m_structureVersion++;
    logf("client: ready as %s, %zu guilds, %zu DMs", m_me.username.c_str(), m_guilds.size(),
         m_dms.size());
}

namespace {

// Just enough of protobuf's wire format to read the settings.
struct Proto {
    const uint8_t *p, *end;
    bool ok = true;
    bool more() const { return ok && p < end; }
    uint64_t varint()
    {
        uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p >= end) {
                ok = false;
                return 0;
            }
            uint8_t b = *p++;
            v |= (uint64_t)(b & 0x7f) << shift;
            if (!(b & 0x80))
                return v;
        }
        ok = false;
        return v;
    }
    uint64_t fixed64()
    {
        if (end - p < 8) {
            ok = false;
            return 0;
        }
        uint64_t v = 0;
        for (int i = 7; i >= 0; i--)
            v = v << 8 | p[i];
        p += 8;
        return v;
    }
    Proto bytes()
    {
        uint64_t n = varint();
        if (!ok || n > (uint64_t)(end - p)) {
            ok = false;
            return {p, p, false};
        }
        Proto sub{p, p + n};
        p += n;
        return sub;
    }
    void skip(int wire)
    {
        switch (wire) {
        case 0: varint(); break;
        case 1: if (end - p < 8) ok = false; else p += 8; break;
        case 2: bytes(); break;
        case 5: if (end - p < 4) ok = false; else p += 4; break;
        default: ok = false;
        }
    }
    // A wrapper message (Int64Value, StringValue...): its field 1.
    uint64_t wrappedVarint()
    {
        uint64_t v = 0;
        while (more()) {
            uint64_t key = varint();
            if (key == (1 << 3 | 0))
                v = varint();
            else
                skip((int)(key & 7));
        }
        return v;
    }
    std::string wrappedString()
    {
        std::string s;
        while (more()) {
            uint64_t key = varint();
            if (key == (1 << 3 | 2)) {
                Proto b = bytes();
                s.assign((const char *)b.p, b.end - b.p);
            } else {
                skip((int)(key & 7));
            }
        }
        return s;
    }
};

}  // namespace

bool Client::readSettingsProto(const std::string &base64)
{
    std::string raw;
    if (base64.empty() || !crypto::base64Decode(base64, raw))
        return false;
    // PreloadedUserSettings, field 14: GuildFolders { 1: repeated GuildFolder,
    // 2: guild_positions }. GuildFolder { 1: guild_ids (fixed64), 2: id
    // (Int64Value), 3: name (StringValue), 4: color (UInt64Value) }.
    Proto top{(const uint8_t *)raw.data(), (const uint8_t *)raw.data() + raw.size()};
    bool found = false;
    std::vector<GuildFolder> out;
    while (top.more()) {
        uint64_t key = top.varint();
        if (key != (14 << 3 | 2)) {
            top.skip((int)(key & 7));
            continue;
        }
        found = true;
        out.clear();
        Proto gfs = top.bytes();
        while (gfs.more()) {
            uint64_t k = gfs.varint();
            if (k != (1 << 3 | 2)) {
                gfs.skip((int)(k & 7));
                continue;
            }
            Proto f = gfs.bytes();
            GuildFolder gf;
            while (f.more()) {
                uint64_t fk = f.varint();
                switch (fk) {
                case 1 << 3 | 2: {  // packed guild ids
                    Proto ids = f.bytes();
                    while (ids.more())
                        gf.guilds.push_back(ids.fixed64());
                    break;
                }
                case 1 << 3 | 1: gf.guilds.push_back(f.fixed64()); break;
                case 2 << 3 | 2: { Proto w = f.bytes(); gf.id = (int64_t)w.wrappedVarint(); break; }
                case 3 << 3 | 2: { Proto w = f.bytes(); gf.name = w.wrappedString(); break; }
                case 4 << 3 | 2: {
                    Proto w = f.bytes();
                    gf.color = (uint32_t)w.wrappedVarint();
                    gf.has_color = true;
                    break;
                }
                default: f.skip((int)(fk & 7));
                }
            }
            if (!gf.guilds.empty())
                out.push_back(std::move(gf));
        }
    }
    if (!top.ok)
        logf("client: couldn't read the settings protobuf");
    if (!found || !top.ok)
        return false;
    m_folderSettings = std::move(out);
    return true;
}

// Puts guilds() in the order of the folders, and m_folders to match: servers
// the settings don't list yet (just joined) go at the top, as Discord does.
void Client::applyGuildOrder()
{
    std::set<Snowflake> have, listed;
    for (const auto &g : m_guilds)
        have.insert(g.id);
    m_folders.clear();
    for (const auto &f : m_folderSettings) {
        GuildFolder gf = f;
        gf.guilds.clear();
        for (Snowflake id : f.guilds)
            if (have.count(id) && listed.insert(id).second)
                gf.guilds.push_back(id);
        if (!gf.guilds.empty())
            m_folders.push_back(std::move(gf));
    }
    std::vector<GuildFolder> fresh;
    for (const auto &g : m_guilds)
        if (!listed.count(g.id)) {
            GuildFolder gf;
            gf.guilds.push_back(g.id);
            fresh.push_back(std::move(gf));
        }
    // Without settings, READY's order; with them, new servers first.
    m_folders.insert(m_haveFolderSettings ? m_folders.begin() : m_folders.end(), fresh.begin(), fresh.end());
    std::map<Snowflake, size_t> rank;
    for (const auto &f : m_folders)
        for (Snowflake id : f.guilds)
            rank.emplace(id, rank.size());
    std::stable_sort(m_guilds.begin(), m_guilds.end(),
                     [&](const Guild &a, const Guild &b) { return rank[a.id] < rank[b.id]; });
}

void Client::handleGuildCreate(const json::Value &d)
{
    Snowflake id = d["id"].asId();
    Guild *g = findGuild(id);
    bool added = false;
    if (!g) {
        m_guilds.emplace_back();
        g = &m_guilds.back();
        added = true;
    }
    std::vector<Snowflake> roles = g->my_roles;
    g->applyJson(d);
    g->my_roles = roles;
    for (const auto &m : d["members"].items()) {
        g->setMember(m);
        if (m["user"]["id"].asId() == m_me.id) {
            g->my_roles.clear();
            for (const auto &r : m["roles"].items())
                g->my_roles.push_back(r.asId());
        }
    }
    if (added)
        applyGuildOrder();
    m_structureVersion++;
}

void Client::handleChannelUpsert(const json::Value &d)
{
    Snowflake id = d["id"].asId();
    Snowflake gid = d["guild_id"].asId();
    if (gid == 0) {
        auto it = std::find_if(m_dms.begin(), m_dms.end(), [id](const Channel &c) { return c.id == id; });
        if (it == m_dms.end()) {
            m_dms.emplace_back();
            it = m_dms.end() - 1;
        }
        it->applyJson(d);
        sortDms();
    } else if (Guild *g = findGuild(gid)) {
        Channel *c = g->findChannel(id);
        if (!c) {
            g->channels.emplace_back();
            c = &g->channels.back();
        }
        c->applyJson(d);
        c->guild_id = gid;
        g->sortChannels();
    }
    m_structureVersion++;
}

void Client::handleChannelDelete(const json::Value &d)
{
    Snowflake id = d["id"].asId();
    m_dms.erase(std::remove_if(m_dms.begin(), m_dms.end(), [id](const Channel &c) { return c.id == id; }),
                m_dms.end());
    for (auto &g : m_guilds)
        g.channels.erase(std::remove_if(g.channels.begin(), g.channels.end(),
                                        [id](const Channel &c) { return c.id == id; }),
                         g.channels.end());
    m_messages.erase(id);
    m_structureVersion++;
}

namespace {

// Whether a mute (muted + mute_config) is still on: until its end time, if
// it has one. Times are compared as ISO 8601 text in UTC.
bool muteOn(const json::Value &e)
{
    if (!e["muted"].asBool())
        return false;
    std::string end = e["mute_config"]["end_time"].str();
    if (end.empty())
        return true;
    time_t now = time(nullptr);
    struct tm tm;
    gmtime_r(&now, &tm);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm);
    return end.compare(0, 19, buf) > 0;
}

}  // namespace

void Client::readGuildSettings(const json::Value &e)
{
    const Snowflake gid = e["guild_id"].asId();  // 0 for DMs
    if (muteOn(e))
        m_mutedGuilds.insert(gid);
    else
        m_mutedGuilds.erase(gid);
    auto flag = [gid](std::set<Snowflake> &set, bool on) {
        if (on)
            set.insert(gid);
        else
            set.erase(gid);
    };
    flag(m_noEveryone, e["suppress_everyone"].asBool());
    flag(m_noRoles, e["suppress_roles"].asBool());
    for (const auto &o : e["channel_overrides"].items()) {
        const Snowflake cid = o["channel_id"].asId();
        if (muteOn(o))
            m_mutedChannels.insert(cid);
        else
            m_mutedChannels.erase(cid);
    }
}

bool Client::guildMuted(Snowflake guild_id)
{
    return guild_id && m_mutedGuilds.count(guild_id);
}

bool Client::muted(const Channel &c)
{
    if (m_mutedChannels.count(c.id) || (c.parent_id && m_mutedChannels.count(c.parent_id)))
        return true;
    return guildMuted(c.guild_id);
}

bool Client::unread(const Channel &c)
{
    if (!c.isDm() && c.type != ChannelType_GuildText && c.type != ChannelType_GuildVoice &&
        c.type != ChannelType_GuildAnnouncement)
        return false;
    if (!c.last_message_id)
        return false;
    auto it = m_readStates.find(c.id);
    // Never opened: only DMs count (servers have years of those).
    if (it == m_readStates.end())
        return c.isDm();
    return c.last_message_id > it->second.last_read;
}

bool Client::guildUnread(Guild &g)
{
    if (guildMuted(g.id))
        return false;
    for (const auto &c : g.channels)
        if (unread(c) && !muted(c) && canView(c))
            return true;
    return false;
}

int Client::guildMentions(Guild &g)
{
    int n = 0;
    for (const auto &c : g.channels)
        if (int m = mentions(c.id); m && canView(c))
            n += m;
    return n;
}

int Client::dmMentions()
{
    int n = 0;
    for (const auto &c : m_dms)
        n += mentions(c.id);
    return n;
}

void Client::ack(Snowflake channel_id, Snowflake message_id)
{
    if (m_keptUnread.count(channel_id))
        return;
    ReadState &r = m_readStates[channel_id];
    if (message_id <= r.last_read && !r.mentions && !m_ackPending.count(channel_id))
        return;
    if (message_id > r.last_read)
        r.last_read = message_id;
    r.mentions = 0;
    m_readVersion++;
    const uint64_t now = nowMs();
    uint64_t &last = m_lastAck[channel_id];
    if (last && now - last < 1000) {
        m_ackPending[channel_id] = r.last_read;  // sent from update()
        return;
    }
    last = now;
    m_ackPending.erase(channel_id);
    m_rest.request("POST",
                   "/channels/" + std::to_string(channel_id) + "/messages/" + std::to_string(r.last_read) + "/ack",
                   "{\"token\":null}", [](const HttpResponse &) {});
}

bool Client::mentionsMe(const json::Value &d)
{
    const Snowflake gid = d["guild_id"].asId();
    if (d["mention_everyone"].asBool() && !m_noEveryone.count(gid))
        return true;
    for (const auto &u : d["mentions"].items())
        if (u["id"].asId() == m_me.id)
            return true;
    if (Guild *g = m_noRoles.count(gid) ? nullptr : findGuild(gid))
        for (const auto &r : d["mention_roles"].items())
            if (std::find(g->my_roles.begin(), g->my_roles.end(), r.asId()) != g->my_roles.end())
                return true;
    return false;
}

void Client::handleMessageCreate(const json::Value &d)
{
    Message m = Message::fromJson(d);
    if (d["member"].isObject())
        if (Guild *g = findGuild(m.guild_id))
            g->setMember(d["member"], m.author.id);
    // Unread: our own messages are read; others' may mention us (every DM
    // message counts as one, as in Discord).
    if (m.author.id == m_me.id) {
        ReadState &r = m_readStates[m.channel_id];
        r.last_read = std::max(r.last_read, m.id);
        r.mentions = 0;
        m_keptUnread.erase(m.channel_id);
    } else if (d["guild_id"].isNull() || mentionsMe(d)) {
        Channel *c = findChannel(m.channel_id);
        if (!c || !muted(*c) || mentionsMe(d))
            m_readStates[m.channel_id].mentions++;
    }
    m_readVersion++;
    if (Channel *c = findChannel(m.channel_id)) {
        c->last_message_id = m.id;
        if (c->isDm()) {
            sortDms();
            m_structureVersion++;
        }
    } else if (d["guild_id"].isNull() && !m_fetchingChannels.count(m.channel_id)) {
        // A DM we did not know about; fetch it (once) so it shows up.
        Snowflake cid = m.channel_id;
        m_fetchingChannels.insert(cid);
        std::weak_ptr<bool> alive = m_alive;
        m_rest.request("GET", "/channels/" + std::to_string(cid), "",
                       [this, alive, cid](const HttpResponse &res) {
                           if (alive.expired())
                               return;
                           m_fetchingChannels.erase(cid);
                           if (res.status != 200)
                               return;
                           json::Value v;
                           if (json::parse(res.body, v))
                               handleChannelUpsert(v);
                       });
    }

    // Clear the author's typing indicator.
    auto tit = m_typing.find(m.channel_id);
    if (tit != m_typing.end())
        tit->second.erase(std::remove_if(tit->second.begin(), tit->second.end(),
                                         [&](const auto &t) { return t.first == m.author.id; }),
                          tit->second.end());

    auto it = m_messages.find(m.channel_id);
    if (it != m_messages.end() && it->second.has_newer) {
        it->second.missed = true;  // loadNewer gets to it
        return;
    }
    if (it == m_messages.end() || !it->second.loaded)
        return;
    auto &list = it->second.messages;
    // Replace our pending copy, matched by nonce.
    if (!m.nonce.empty()) {
        for (auto &existing : list) {
            if (existing.pending && existing.nonce == m.nonce) {
                existing = std::move(m);
                m_messagesVersion++;
                return;
            }
        }
    }
    for (const auto &existing : list)
        if (existing.id == m.id)
            return;
    list.push_back(std::move(m));
    if (list.size() > kMaxCachedMessages) {
        list.erase(list.begin(), list.begin() + (list.size() - kMaxCachedMessages));
        it->second.reached_start = false;
    }
    m_messagesVersion++;
}

void Client::onDispatch(const std::string &type, const json::Value &d)
{
    if (type == "READY" || type == "RESUMED")
        m_connectionCount++;
    if (type == "READY") {
        handleReady(d);
    } else if (type == "MESSAGE_CREATE") {
        handleMessageCreate(d);
    } else if (type == "MESSAGE_UPDATE") {
        auto it = m_messages.find(d["channel_id"].asId());
        if (it == m_messages.end())
            return;
        Snowflake id = d["id"].asId();
        for (auto &m : it->second.messages) {
            if (m.id == id) {
                m.applyUpdate(d);
                m_messagesVersion++;
            }
        }
    } else if (type == "MESSAGE_REACTION_ADD" || type == "MESSAGE_REACTION_REMOVE" ||
               type == "MESSAGE_REACTION_REMOVE_ALL" || type == "MESSAGE_REACTION_REMOVE_EMOJI") {
        if (Message *m = findMessage(d["channel_id"].asId(), d["message_id"].asId())) {
            bool by_me = d["user_id"].asId() == m_me.id;
            if (type == "MESSAGE_REACTION_ADD")
                discord::reactionAdded(*m, d["emoji"], by_me);
            else if (type == "MESSAGE_REACTION_REMOVE")
                discord::reactionRemoved(*m, d["emoji"], by_me);
            else if (type == "MESSAGE_REACTION_REMOVE_ALL")
                m->reactions.clear();
            else
                discord::reactionCleared(*m, d["emoji"]);
            m_messagesVersion++;
        }
    } else if (type == "MESSAGE_DELETE") {
        auto it = m_messages.find(d["channel_id"].asId());
        if (it == m_messages.end())
            return;
        Snowflake id = d["id"].asId();
        auto &list = it->second.messages;
        list.erase(std::remove_if(list.begin(), list.end(), [id](const Message &m) { return m.id == id; }),
                   list.end());
        m_messagesVersion++;
    } else if (type == "CHANNEL_CREATE" || type == "CHANNEL_UPDATE" ||
               type == "THREAD_CREATE" || type == "THREAD_UPDATE") {
        handleChannelUpsert(d);
    } else if (type == "THREAD_LIST_SYNC") {
        // Active threads of a guild (sent after subscribing to a channel).
        std::set<Snowflake> joined;
        for (const auto &m : d["members"].items())
            joined.insert(m["id"].asId());
        Snowflake gid = d["guild_id"].asId();
        for (const auto &t : d["threads"].items()) {
            json::Value copy = t;
            copy.set("guild_id", json::Value::string(std::to_string(gid)));
            handleChannelUpsert(copy);
            if (joined.count(t["id"].asId()))
                if (Channel *c = findChannel(t["id"].asId()))
                    c->joined = true;
        }
    } else if (type == "THREAD_MEMBER_UPDATE") {
        // Ours: we joined this thread.
        if (Channel *c = findChannel(d["id"].asId()))
            c->joined = true;
        m_structureVersion++;
    } else if (type == "THREAD_MEMBERS_UPDATE") {
        if (Channel *c = findChannel(d["id"].asId())) {
            if (d.has("member_count"))
                c->member_count = (int)d["member_count"].asInt();
            for (const auto &rid : d["removed_member_ids"].items())
                if (rid.asId() == m_me.id)
                    c->joined = false;
            for (const auto &m : d["added_members"].items())
                if (m["user_id"].asId() == m_me.id)
                    c->joined = true;
            m_structureVersion++;
        }
    } else if (type == "CHANNEL_DELETE" || type == "THREAD_DELETE") {
        handleChannelDelete(d);
    } else if (type == "GUILD_CREATE") {
        handleGuildCreate(d);
    } else if (type == "GUILD_UPDATE") {
        if (Guild *g = findGuild(d["id"].asId())) {
            const json::Value &props = d.has("properties") ? d["properties"] : d;
            if (props.has("name"))
                g->name = props["name"].str();
            if (props.has("owner_id"))
                g->owner_id = props["owner_id"].asId();
            if (props.has("icon"))
                g->icon = props["icon"].str();
            if (props.has("premium_tier"))
                g->premium_tier = (int)props["premium_tier"].asInt();
            if (d.has("emojis")) {
                g->emojis.clear();
                for (const auto &e : d["emojis"].items())
                    g->emojis.push_back(GuildEmoji::fromJson(e));
            }
            m_structureVersion++;
        }
    } else if (type == "GUILD_EMOJIS_UPDATE") {
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            g->emojis.clear();
            for (const auto &e : d["emojis"].items())
                g->emojis.push_back(GuildEmoji::fromJson(e));
            m_structureVersion++;
        }
    } else if (type == "GUILD_DELETE") {
        Snowflake id = d["id"].asId();
        if (d["unavailable"].asBool()) {
            if (Guild *g = findGuild(id))
                g->unavailable = true;
        } else {
            m_guilds.erase(std::remove_if(m_guilds.begin(), m_guilds.end(),
                                          [id](const Guild &g) { return g.id == id; }),
                           m_guilds.end());
            applyGuildOrder();
        }
        m_structureVersion++;
    } else if (type == "MESSAGE_ACK") {
        // Read on another device (or our own ack echoed back).
        const Snowflake cid = d["channel_id"].asId();
        ReadState &r = m_readStates[cid];
        if (d["manual"].asBool()) {
            // "Mark unread": back to an earlier message.
            r.last_read = d["message_id"].asId();
            m_ackPending.erase(cid);
            m_keptUnread.insert(cid);
        } else {
            r.last_read = std::max(r.last_read, d["message_id"].asId());
            m_keptUnread.erase(cid);
        }
        r.mentions = d["mention_count"].isNumber() ? (int)d["mention_count"].asInt() : 0;
        m_readVersion++;
    } else if (type == "CHANNEL_UNREAD_UPDATE") {
        // The latest message of a server's channels (after subscribing).
        for (const auto &u : d["channel_unread_updates"].items())
            if (Channel *c = findChannel(u["id"].asId()))
                c->last_message_id = std::max(c->last_message_id, u["last_message_id"].asId());
        m_readVersion++;
    } else if (type == "USER_GUILD_SETTINGS_UPDATE") {
        readGuildSettings(d);
        m_readVersion++;
    } else if (type == "USER_SETTINGS_PROTO_UPDATE") {
        // Folders changed on another device (type 1 is the main settings).
        const auto &s = d["settings"];
        if (s["type"].asInt() == 1 && readSettingsProto(s["proto"].str())) {
            m_haveFolderSettings = true;
            applyGuildOrder();
            m_structureVersion++;
        }
    } else if (type == "GUILD_ROLE_CREATE" || type == "GUILD_ROLE_UPDATE") {
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            const auto &r = d["role"];
            Snowflake rid = r["id"].asId();
            Role *role = nullptr;
            for (auto &x : g->roles)
                if (x.id == rid)
                    role = &x;
            if (!role) {
                g->roles.emplace_back();
                role = &g->roles.back();
            }
            *role = Role::fromJson(r);
            m_structureVersion++;
            m_messagesVersion++;
        }
    } else if (type == "GUILD_ROLE_DELETE") {
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            Snowflake rid = d["role_id"].asId();
            g->roles.erase(std::remove_if(g->roles.begin(), g->roles.end(),
                                          [rid](const Role &r) { return r.id == rid; }),
                           g->roles.end());
            m_structureVersion++;
            m_messagesVersion++;
        }
    } else if (type == "VOICE_STATE_UPDATE") {
        handleVoiceState(d);
    } else if (type == "VOICE_SERVER_UPDATE") {
        Snowflake gid = d["guild_id"].asId();
        if (inVoice() && gid == m_call.guild_id) {
            m_call.token = d["token"].str();
            m_call.endpoint = d["endpoint"].str();  // null while the server is being reassigned
            startVoiceIfReady();
        }
    } else if (type == "PRESENCE_UPDATE") {
        setPresenceFrom(d);
    } else if (type == "GUILD_MEMBERS_CHUNK") {
        if (d["presences"].isArray()) {
            // Asked with presences: anyone without one is offline.
            std::set<Snowflake> seen;
            for (const auto &p : d["presences"].items()) {
                setPresenceFrom(p);
                seen.insert(p["user"]["id"].asId());
            }
            for (const auto &m : d["members"].items()) {
                Snowflake uid = m["user"]["id"].asId();
                if (uid && !seen.count(uid) && m_presenceAsked.count(uid))
                    m_presences[uid] = Presence{"offline", {}, {}};
            }
        }
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            for (const auto &m : d["members"].items())
                g->setMember(m);
            m_messagesVersion++;
            m_voiceVersion++;
        }
    } else if (type == "GUILD_MEMBER_ADD") {
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            g->setMember(d);
            m_messagesVersion++;
        }
    } else if (type == "GUILD_MEMBER_UPDATE") {
        if (Guild *g = findGuild(d["guild_id"].asId())) {
            g->setMember(d);
            m_messagesVersion++;
        }
        if (d["user"]["id"].asId() == m_me.id) {
            if (Guild *g = findGuild(d["guild_id"].asId())) {
                g->my_roles.clear();
                for (const auto &r : d["roles"].items())
                    g->my_roles.push_back(r.asId());
                m_structureVersion++;
            }
        }
    } else if (type == "TYPING_START") {
        Snowflake uid = d["user_id"].asId();
        if (uid == m_me.id)
            return;
        std::string name;
        const auto &member = d["member"];
        if (member.isObject()) {
            if (Guild *g = findGuild(d["guild_id"].asId()))
                g->setMember(member, uid);
            name = member["nick"].str();
            if (name.empty())
                name = User::fromJson(member["user"]).displayName();
        }
        if (name.empty()) {
            if (Channel *c = findChannel(d["channel_id"].asId()))
                for (const auto &r : c->recipients)
                    if (r.id == uid)
                        name = r.displayName();
        }
        if (name.empty())
            name = "Someone";
        auto &list = m_typing[d["channel_id"].asId()];
        list.erase(std::remove_if(list.begin(), list.end(), [uid](const auto &t) { return t.first == uid; }),
                   list.end());
        list.push_back({uid, {name, nowMs() + 10000}});
    } else if (type == "AUTH_TOKEN_REFRESH") {
        std::string token = d["token"].str();
        if (!token.empty()) {
            m_token = token;
            m_rest.setToken(token);
            m_gateway.setToken(token);
            if (onTokenRefresh)
                onTokenRefresh(token);
        }
    }
}

std::string Client::typingText(Snowflake channel_id)
{
    auto it = m_typing.find(channel_id);
    if (it == m_typing.end())
        return {};
    uint64_t now = nowMs();
    auto &list = it->second;
    list.erase(std::remove_if(list.begin(), list.end(), [now](const auto &t) { return t.second.until_ms < now; }),
               list.end());
    if (list.empty())
        return {};
    if (list.size() == 1)
        return list[0].second.name + " is typing...";
    if (list.size() == 2)
        return list[0].second.name + " and " + list[1].second.name + " are typing...";
    return "Several people are typing...";
}

void Client::loadMessages(Snowflake channel_id)
{
    ChannelMessages &cm = m_messages[channel_id];
    if (cm.loaded || cm.loading)
        return;
    cm.loading = true;
    cm.error.clear();
    const uint64_t request = cm.request = ++m_lastRequest;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET", "/channels/" + std::to_string(channel_id) + "/messages?limit=50", "",
                   [this, alive, channel_id, request](const HttpResponse &res) {
                       if (alive.expired())
                           return;
                       ChannelMessages &cm = m_messages[channel_id];
                       if (cm.request != request)
                           return;
                       cm.loading = false;
                       json::Value v;
                       if (res.status != 200 || !json::parse(res.body, v) || !v.isArray()) {
                           cm.error = res.status == 403   ? "You can't view this channel."
                                      : res.status == 0 ? "Network error: " + res.error
                                                        : "Couldn't load messages (HTTP " +
                                                              std::to_string(res.status) + ")";
                           m_messagesVersion++;
                           return;
                       }
                       // Keep messages that arrived over the gateway meanwhile.
                       std::vector<Message> live = std::move(cm.messages);
                       cm.messages.clear();
                       for (size_t i = v.size(); i-- > 0;)
                           cm.messages.push_back(Message::fromJson(v[i]));
                       Snowflake newest = cm.messages.empty() ? 0 : cm.messages.back().id;
                       for (auto &m : live)
                           if (m.id > newest || m.pending)
                               cm.messages.push_back(std::move(m));
                       cm.reached_start = v.size() < 50;
                       cm.loaded = true;
                       requestMembers(channel_id);
                       m_messagesVersion++;
                   });
}

void Client::loadOlder(Snowflake channel_id)
{
    ChannelMessages &cm = m_messages[channel_id];
    if (!cm.loaded || cm.loading || cm.reached_start || cm.messages.empty() ||
        nowMs() < cm.older_retry_at)
        return;
    Snowflake before = 0;
    for (const auto &m : cm.messages) {
        if (!m.pending) {
            before = m.id;
            break;
        }
    }
    if (!before)
        return;
    cm.loading = true;
    const uint64_t request = cm.request = ++m_lastRequest;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET",
                   "/channels/" + std::to_string(channel_id) + "/messages?limit=50&before=" +
                       std::to_string(before),
                   "", [this, alive, channel_id, request](const HttpResponse &res) {
                       if (alive.expired())
                           return;
                       ChannelMessages &cm = m_messages[channel_id];
                       if (cm.request != request)
                           return;
                       cm.loading = false;
                       json::Value v;
                       if (res.status != 200 || !json::parse(res.body, v) || !v.isArray()) {
                           // Don't retry every frame: the UI asks whenever
                           // the view is near the top.
                           cm.older_retry_at = nowMs() + (res.status == 403 ? 60000 : 5000);
                           if (res.status == 403)
                               cm.reached_start = true;
                           return;
                       }
                       std::vector<Message> older;
                       for (size_t i = v.size(); i-- > 0;)
                           older.push_back(Message::fromJson(v[i]));
                       cm.messages.insert(cm.messages.begin(), older.begin(), older.end());
                       cm.reached_start = v.size() < 50;
                       requestMembers(channel_id);
                       m_messagesVersion++;
                   });
}

void Client::loadAround(Snowflake channel_id, Snowflake message_id)
{
    ChannelMessages &cm = m_messages[channel_id];
    cm.messages.clear();
    cm.loading = true;
    cm.loaded = false;
    cm.reached_start = false;
    cm.has_newer = true;
    cm.missed = false;
    cm.older_retry_at = 0;
    cm.error.clear();
    m_messagesVersion++;
    const uint64_t request = cm.request = ++m_lastRequest;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET",
                   "/channels/" + std::to_string(channel_id) + "/messages?limit=50&around=" +
                       std::to_string(message_id),
                   "", [this, alive, channel_id, request](const HttpResponse &res) {
                       if (alive.expired())
                           return;
                       ChannelMessages &cm = m_messages[channel_id];
                       if (cm.request != request)
                           return;
                       cm.loading = false;
                       json::Value v;
                       if (res.status != 200 || !json::parse(res.body, v) || !v.isArray() || v.size() == 0) {
                           logf("client: couldn't load around a message (HTTP %d)", res.status);
                           cm.has_newer = false;
                           loadMessages(channel_id);
                           return;
                       }
                       for (size_t i = v.size(); i-- > 0;)
                           cm.messages.push_back(Message::fromJson(v[i]));
                       // At the present already, if this has the channel's latest.
                       Channel *c = findChannel(channel_id);
                       cm.has_newer = cm.missed || !c || !c->last_message_id ||
                                      cm.messages.back().id < c->last_message_id;
                       cm.loaded = true;
                       requestMembers(channel_id);
                       m_messagesVersion++;
                   });
}

void Client::loadNewer(Snowflake channel_id)
{
    ChannelMessages &cm = m_messages[channel_id];
    if (!cm.loaded || cm.loading || !cm.has_newer || cm.messages.empty() || nowMs() < cm.older_retry_at)
        return;
    cm.loading = true;
    cm.missed = false;
    const uint64_t request = cm.request = ++m_lastRequest;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET",
                   "/channels/" + std::to_string(channel_id) + "/messages?limit=50&after=" +
                       std::to_string(cm.messages.back().id),
                   "", [this, alive, channel_id, request](const HttpResponse &res) {
                       if (alive.expired())
                           return;
                       ChannelMessages &cm = m_messages[channel_id];
                       if (cm.request != request)
                           return;
                       cm.loading = false;
                       json::Value v;
                       if (res.status != 200 || !json::parse(res.body, v) || !v.isArray()) {
                           cm.older_retry_at = nowMs() + 5000;
                           return;
                       }
                       Snowflake newest = cm.messages.empty() ? 0 : cm.messages.back().id;
                       for (size_t i = v.size(); i-- > 0;) {
                           Message m = Message::fromJson(v[i]);
                           if (m.id > newest)
                               cm.messages.push_back(std::move(m));
                       }
                       // Caught up, unless one came in while this was loading.
                       cm.has_newer = v.size() >= 50 || cm.missed;
                       requestMembers(channel_id);
                       m_messagesVersion++;
                   });
}

void Client::jumpToLatest(Snowflake channel_id)
{
    auto it = m_messages.find(channel_id);
    if (it == m_messages.end() || !it->second.has_newer)
        return;
    ChannelMessages &cm = it->second;
    cm.messages.clear();
    cm.has_newer = cm.missed = cm.loaded = cm.loading = cm.reached_start = false;
    m_messagesVersion++;
    loadMessages(channel_id);
}

void Client::fetchChannel(Snowflake channel_id, std::function<void(bool ok)> done)
{
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET", "/channels/" + std::to_string(channel_id), "",
                   [this, alive, channel_id, done = std::move(done)](const HttpResponse &res) {
                       if (alive.expired())
                           return;
                       json::Value v;
                       if (res.status == 200 && json::parse(res.body, v) && v.isObject())
                           handleChannelUpsert(v);
                       done(findChannel(channel_id) != nullptr);
                   });
}

Message *Client::findMessage(Snowflake channel_id, Snowflake message_id)
{
    auto it = m_messages.find(channel_id);
    if (it == m_messages.end() || !message_id)
        return nullptr;
    for (auto &m : it->second.messages)
        if (m.id == message_id)
            return &m;
    return nullptr;
}

void Client::toggleReaction(Snowflake channel_id, Snowflake message_id, const Reaction &reaction)
{
    Message *m = findMessage(channel_id, message_id);
    if (!m)
        return;
    // Show the change now; the gateway's echo of it is ignored, and a
    // failed request puts it back.
    json::Value emoji = json::Value::object();
    emoji.set("id", reaction.emoji_id ? json::Value::string(std::to_string(reaction.emoji_id)) : json::Value());
    emoji.set("name", json::Value::string(reaction.emoji_name));
    emoji.set("animated", json::Value::boolean(reaction.animated));
    bool adding = !reaction.me;
    if (adding)
        discord::reactionAdded(*m, emoji, true);
    else
        discord::reactionRemoved(*m, emoji, true);
    m_messagesVersion++;

    std::string path = "/channels/" + std::to_string(channel_id) + "/messages/" + std::to_string(message_id) +
                       "/reactions/" + discord::reactionRoute(reaction) + "/@me";
    if (adding)
        path += "?location=Message%20Reaction%20Picker&type=0";
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request(adding ? "PUT" : "DELETE", path, "",
                   [this, alive, channel_id, message_id, emoji, adding](const HttpResponse &res) {
                       if (alive.expired() || res.status == 204 || res.status == 200)
                           return;
                       logf("client: reaction %s failed (HTTP %d)", adding ? "add" : "remove", res.status);
                       if (Message *m = findMessage(channel_id, message_id)) {
                           if (adding)
                               discord::reactionRemoved(*m, emoji, true);
                           else
                               discord::reactionAdded(*m, emoji, true);
                           m_messagesVersion++;
                       }
                       if (onError)
                           onError(res.status == 403 ? "You can't react in this channel."
                                                     : "Couldn't change the reaction.");
                   });
}

bool Client::canUseEmoji(const Guild &source, const GuildEmoji &e, const Channel *ch)
{
    if (!e.available)
        return false;
    // Role-locked emotes: one of our roles in its server.
    if (!e.roles.empty()) {
        bool ok = false;
        for (Snowflake r : e.roles)
            ok |= std::find(source.my_roles.begin(), source.my_roles.end(), r) != source.my_roles.end();
        if (!ok)
            return false;
    }
    bool here = ch && ch->guild_id == source.id;
    if (m_me.premium_type == 0)
        return here && !e.animated;  // no Nitro: this server's still emotes only
    if (here || !ch || ch->isDm())
        return true;
    // Nitro, another server's emote: the channel must allow external emotes.
    constexpr uint64_t kUseExternalEmojis = 1ull << 18;
    Guild *g = findGuild(ch->guild_id);
    return g && (g->permissionsIn(*ch, m_me.id) & kUseExternalEmojis);
}

const UserProfile *Client::profile(Snowflake user_id, Snowflake guild_id, bool *failed)
{
    auto key = std::make_pair(user_id, guild_id);
    auto it = m_profiles.find(key);
    if (it != m_profiles.end()) {
        if (failed)
            *failed = it->second.failed;
        return it->second.loaded ? &it->second.profile : nullptr;
    }
    m_profiles[key];
    if (failed)
        *failed = false;
    std::weak_ptr<bool> alive = m_alive;
    m_rest.request("GET", profilePath(user_id, guild_id), "", [this, alive, key](const HttpResponse &res) {
        if (alive.expired())
            return;
        ProfileEntry &e = m_profiles[key];
        json::Value v;
        if (res.status == 200 && json::parse(res.body, v) && parseProfile(v, key.first, key.second, e.profile)) {
            e.loaded = true;
        } else {
            logf("client: profile of %llu failed (HTTP %d)", (unsigned long long)key.first, res.status);
            e.failed = true;
        }
    });
    return nullptr;
}

void Client::readPresences(const json::Value &list)
{
    if (!list.isArray())
        return;
    for (const auto &p : list.items())
        setPresenceFrom(p);
}

void Client::setPresenceFrom(const json::Value &p, Snowflake user_id)
{
    if (!user_id)
        user_id = p["user"]["id"].asId();
    if (!user_id)
        user_id = p["user_id"].asId();
    if (!user_id || !p["status"].isString())
        return;
    Presence out;
    out.status = p["status"].str();
    for (const auto &a : p["activities"].items()) {
        int type = (int)a["type"].asInt();
        if (type == 4) {
            // A server's emote is kept as its <:name:id> token, so it's drawn
            // as a picture like in messages.
            const json::Value &e = a["emoji"];
            std::string emoji = e["name"].str();
            if (Snowflake id = e["id"].asId())
                emoji = std::string(e["animated"].asBool() ? "<a:" : "<:") + (emoji.empty() ? "emote" : emoji) + ":" +
                        std::to_string(id) + ">";
            std::string text = a["state"].str();
            out.custom = emoji.empty() ? text : text.empty() ? emoji : emoji + " " + text;
            continue;
        }
        if (!out.activity.empty())
            continue;
        std::string name = a["name"].str();
        if (name.empty())
            continue;
        switch (type) {
        case 0: out.activity = "Playing " + name; break;
        case 1: out.activity = "Streaming " + (a["details"].str().empty() ? name : a["details"].str()); break;
        case 2: out.activity = "Listening to " + name; break;
        case 3: out.activity = "Watching " + name; break;
        case 5: out.activity = "Competing in " + name; break;
        default: out.activity = name; break;
        }
    }
    m_presences[user_id] = std::move(out);
}

const Presence *Client::presenceOf(Snowflake user_id, Snowflake guild_id, const UserProfile *profile)
{
    auto it = m_presences.find(user_id);
    uint64_t now = nowMs();
    auto asked = m_presenceAsked.find(user_id);
    // Ask again after a while, so an open profile doesn't go stale.
    bool fresh = asked != m_presenceAsked.end() && now - asked->second < 60000;
    if (fresh || m_status != GatewayStatus::Connected)
        return it == m_presences.end() ? nullptr : &it->second;
    if (it != m_presences.end() && asked == m_presenceAsked.end())
        return &it->second;  // from READY or an update, kept current by updates
    // A server to ask through: the one we're in, else one we share.
    Guild *g = guild_id ? findGuild(guild_id) : nullptr;
    if (!g && profile)
        for (Snowflake id : profile->mutual_guild_ids)
            if ((g = findGuild(id)))
                break;
    if (!g)
        for (auto &guild : m_guilds)
            if (guild.member(user_id)) {
                g = &guild;
                break;
            }
    if (!g)
        return it == m_presences.end() ? nullptr : &it->second;
    m_presenceAsked[user_id] = now;
    using json::Value;
    Value ids = Value::array();
    ids.push(Value::string(std::to_string(user_id)));
    Value guild_ids = Value::array();
    guild_ids.push(Value::string(std::to_string(g->id)));
    Value d = Value::object();
    d.set("guild_id", std::move(guild_ids));
    d.set("user_ids", std::move(ids));
    d.set("presences", Value::boolean(true));
    Value payload = Value::object();
    payload.set("op", Value::number((int64_t)8));
    payload.set("d", std::move(d));
    m_gateway.send(std::move(payload));
    return it == m_presences.end() ? nullptr : &it->second;
}

void Client::sendMessage(Snowflake channel_id, const std::string &content, const std::vector<Upload> &uploads,
                         Snowflake reply_to)
{
    if (content.empty() && uploads.empty())
        return;
    if (Channel *c = findChannel(channel_id)) {
        if (sendCooldownMs(*c) > 0)
            return;
    }
    m_lastSent[channel_id] = nowMs();
    // Discord nonces are snowflake-shaped: the current time in the high bits.
    u64 unix_now = 0;
    timeGetCurrentTime(TimeType_Default, &unix_now);
    uint64_t nonce_value = ((unix_now * 1000ULL - 1420070400000ULL) << 22);
    uint32_t low;
    randomBytes(&low, sizeof(low));
    nonce_value |= low & 0x3FFFFF;
    std::string nonce = std::to_string(nonce_value);

    ChannelMessages &cm = m_messages[channel_id];
    Message pending;
    pending.channel_id = channel_id;
    pending.author = m_me;
    pending.content = content;
    pending.nonce = nonce;
    pending.pending = true;
    if (uploads.size() == 1)
        pending.uploading = uploads[0].filename;
    else if (!uploads.empty())
        pending.uploading = std::to_string(uploads.size()) + " files";
    if (const Message *ref = reply_to ? findMessage(channel_id, reply_to) : nullptr) {
        pending.has_reply = true;
        pending.reply_author = ref->author.displayName();
        pending.reply_author_id = ref->author.id;
        pending.reply_content = ref->content;
        pending.mention_names = ref->mention_names;
    }
    jumpToLatest(channel_id);  // it goes after the latest, not where we're reading
    cm.messages.push_back(pending);
    m_messagesVersion++;

    json::Value body = json::Value::object();
    body.set("content", json::Value::string(content));
    body.set("nonce", json::Value::string(nonce));
    body.set("tts", json::Value::boolean(false));
    body.set("flags", json::Value::number((int64_t)0));
    body.set("mobile_network_type", json::Value::string("unknown"));
    if (reply_to) {
        json::Value ref = json::Value::object();
        ref.set("channel_id", json::Value::string(std::to_string(channel_id)));
        ref.set("message_id", json::Value::string(std::to_string(reply_to)));
        if (Channel *c = findChannel(channel_id))
            if (c->guild_id)
                ref.set("guild_id", json::Value::string(std::to_string(c->guild_id)));
        body.set("message_reference", std::move(ref));
    }
    std::string request_body;
    HttpHeaders extra = {{"X-Context-Properties", base64Encode(std::string("{\"location\":\"chat_input\"}"))}};
    if (!uploads.empty()) {
        json::Value list = json::Value::array();
        for (size_t i = 0; i < uploads.size(); i++) {
            json::Value att = json::Value::object();
            att.set("id", json::Value::string(std::to_string(i)));
            att.set("filename", json::Value::string(safeFilename(uploads[i].filename)));
            list.push(std::move(att));
        }
        body.set("attachments", std::move(list));
        unsigned char rnd[16];
        randomBytes(rnd, sizeof(rnd));
        std::string boundary = multipartBoundary(rnd);
        request_body = multipartBody(boundary, body.dump(), uploads);
        extra.emplace_back("Content-Type", "multipart/form-data; boundary=" + boundary);
    } else {
        request_body = body.dump();
    }

    std::weak_ptr<bool> alive = m_alive;
    bool with_file = !uploads.empty();
    if (with_file)
        m_uploads++;
    m_rest.request(
        "POST", "/channels/" + std::to_string(channel_id) + "/messages", std::move(request_body),
        [this, alive, channel_id, nonce, with_file](const HttpResponse &res) {
            if (alive.expired())
                return;
            if (with_file && m_uploads > 0)
                m_uploads--;
            auto &list = m_messages[channel_id].messages;
            for (auto &m : list) {
                if (!m.pending || m.nonce != nonce)
                    continue;
                json::Value v;
                if (res.status == 200 && json::parse(res.body, v)) {
                    m = Message::fromJson(v);
                } else {
                    m.pending = false;
                    m.failed = true;
                    json::Value err;
                    json::parse(res.body, err);
                    if (res.status == 429) {
                        double after = err["retry_after"].asDouble(0);
                        m.error = "Slow down: try again in " + std::to_string((int)after + 1) + "s.";
                        // Respect what the server said for our own cooldown.
                        m_lastSent[channel_id] = nowMs() + (uint64_t)(after * 1000);
                    } else if (res.status == 0) {
                        m.error = "Network error.";
                    } else if (!err["message"].str().empty()) {
                        m.error = err["message"].str();
                    } else {
                        m.error = "HTTP " + std::to_string(res.status);
                    }
                }
                m_messagesVersion++;
                break;
            }
        },
        std::move(extra));
}

void Client::focusChannel(Snowflake channel_id)
{
    Channel *c = findChannel(channel_id);
    if (!c || c->guild_id == 0)
        return;
    // Ask for this guild's live events (op 37, guild subscriptions bulk), as
    // the official client does when a guild is opened. Large accounts get no
    // MESSAGE_CREATE for guilds they have not subscribed to.
    Snowflake gid = c->guild_id;
    // Subscribe once per channel per session; repeats would only spend the
    // gateway's send budget (120 per minute).
    std::set<Snowflake> &subs_for_guild = m_subscribed[gid];
    if (subs_for_guild.count(channel_id))
        return;
    subs_for_guild.insert(channel_id);
    using json::Value;
    Value range = Value::array();
    range.push(Value::number((int64_t)0));
    range.push(Value::number((int64_t)99));
    Value ranges = Value::array();
    ranges.push(std::move(range));
    Value channels = Value::object();
    channels.set(std::to_string(channel_id), std::move(ranges));
    Value sub = Value::object();
    sub.set("typing", Value::boolean(true));
    sub.set("threads", Value::boolean(true));
    sub.set("activities", Value::boolean(true));
    sub.set("channels", std::move(channels));
    Value subs = Value::object();
    subs.set(std::to_string(gid), std::move(sub));
    Value d = Value::object();
    d.set("subscriptions", std::move(subs));
    Value payload = Value::object();
    payload.set("op", Value::number((int64_t)37));
    payload.set("d", std::move(d));
    m_gateway.send(std::move(payload));
}

void Client::requestMembers(Snowflake channel_id)
{
    // Messages from the REST API carry no member objects, so ask the gateway
    // (op 8, request guild members) for the authors we don't know yet: their
    // nicknames and roles come back in GUILD_MEMBERS_CHUNK.
    Channel *c = findChannel(channel_id);
    Guild *g = c && c->guild_id ? findGuild(c->guild_id) : nullptr;
    if (!g)
        return;
    std::set<Snowflake> &asked = m_memberRequested[g->id];
    std::vector<Snowflake> want;
    auto consider = [&](Snowflake uid) {
        if (uid && !g->member(uid) && !asked.count(uid)) {
            asked.insert(uid);
            want.push_back(uid);
        }
    };
    for (const auto &m : m_messages[channel_id].messages) {
        if (m.webhook)
            continue;  // webhooks aren't members
        consider(m.author.id);
        consider(m.reply_author_id);
    }
    using json::Value;
    for (size_t i = 0; i < want.size(); i += 100) {
        Value ids = Value::array();
        for (size_t j = i; j < want.size() && j < i + 100; j++)
            ids.push(Value::string(std::to_string(want[j])));
        Value guild_ids = Value::array();
        guild_ids.push(Value::string(std::to_string(g->id)));
        Value d = Value::object();
        d.set("guild_id", std::move(guild_ids));
        d.set("user_ids", std::move(ids));
        d.set("presences", Value::boolean(false));
        Value payload = Value::object();
        payload.set("op", Value::number((int64_t)8));
        payload.set("d", std::move(d));
        m_gateway.send(std::move(payload));
    }
    if (!want.empty())
        logf("client: asked for %zu members of guild %llu", want.size(), (unsigned long long)g->id);
}

void Client::reloadMessages(Snowflake channel_id, bool force)
{
    ChannelMessages &cm = m_messages[channel_id];
    if (cm.has_newer) {
        cm.missed = true;  // reading older messages: keep them, and catch up from there
        return;
    }
    uint64_t now = nowMs();
    if (cm.loading || (!force && now < cm.reload_at))
        return;
    cm.reload_at = now + 3000;
    cm.loaded = false;
    loadMessages(channel_id);
}

uint64_t Client::uploadLimit(const Channel &c)
{
    int nitro = m_me.premium_type;
    uint64_t limit = nitro == 2 ? 500ull << 20 : (nitro == 1 || nitro == 3) ? 50ull << 20 : 20ull << 20;
    if (c.guild_id)
        if (Guild *g = findGuild(c.guild_id))
            limit = std::max(limit, g->uploadLimit());
    return limit;
}

uint64_t Client::sendCooldownMs(const Channel &c)
{
    uint64_t until = 0;
    auto it = m_lastSent.find(c.id);
    if (it == m_lastSent.end())
        return 0;
    // A server-imposed wait (stored in the future) always applies.
    if (it->second > nowMs())
        until = it->second;
    if (c.rate_limit_per_user > 0 && c.guild_id) {
        Guild *g = findGuild(c.guild_id);
        uint64_t p = g ? g->permissionsIn(c, m_me.id) : 0;
        if (!(p & (perm::ManageMessages | perm::ManageChannels)))
            until = std::max(until, it->second + (uint64_t)c.rate_limit_per_user * 1000);
    }
    uint64_t now = nowMs();
    return until > now ? until - now : 0;
}

// --- Voice ---------------------------------------------------------------------

bool Client::canJoinVoice(const Channel &c)
{
    if (c.type != ChannelType_GuildVoice && c.type != ChannelType_GuildStageVoice)
        return false;
    Guild *g = findGuild(c.guild_id);
    if (!g)
        return false;
    uint64_t p = g->permissionsIn(c, m_me.id);
    return (p & perm::ViewChannel) && (p & perm::Connect);
}

void Client::sendVoiceState()
{
    using json::Value;
    Value d = Value::object();
    d.set("guild_id", m_call.guild_id ? Value::string(std::to_string(m_call.guild_id)) : Value());
    d.set("channel_id", m_call.channel_id ? Value::string(std::to_string(m_call.channel_id)) : Value());
    d.set("self_mute", Value::boolean(m_call.muted || m_call.deafened));
    d.set("self_deaf", Value::boolean(m_call.deafened));
    d.set("self_video", Value::boolean(false));
    Value payload = Value::object();
    payload.set("op", Value::number((int64_t)4));
    payload.set("d", std::move(d));
    m_gateway.send(std::move(payload));
}

void Client::joinVoice(Snowflake channel_id)
{
    Channel *c = findChannel(channel_id);
    if (!c || !canJoinVoice(*c))
        return;
    if (m_call.channel_id == channel_id)
        return;
    // Joining moves us out of any other channel, on any server.
    m_voice.stop();
    m_call.guild_id = c->guild_id;
    m_call.channel_id = channel_id;
    m_call.session_id.clear();
    m_call.token.clear();
    m_call.endpoint.clear();
    m_call.server_muted = m_call.server_deafened = false;
    m_call.rejoins = 0;
    m_call.rejoining = false;
    logf("client: joining voice channel %llu", (unsigned long long)channel_id);
    sendVoiceState();
    m_voiceVersion++;
}

void Client::leaveVoice()
{
    if (!inVoice())
        return;
    m_voice.stop();
    m_call.channel_id = 0;
    sendVoiceState();
    m_call.guild_id = 0;
    m_call.session_id.clear();
    m_call.token.clear();
    m_call.endpoint.clear();
    m_voiceVersion++;
}

void Client::setPresence(const std::string &status, bool sync)
{
    using json::Value;
    m_presence = status;
    m_gateway.setPresence(status);
    if (status.empty())
        return;
    if (m_status == GatewayStatus::Connected) {
        Value d = Value::object();
        d.set("status", Value::string(status));
        d.set("since", Value::number((int64_t)0));
        d.set("activities", Value::array());
        d.set("afk", Value::boolean(false));
        Value payload = Value::object();
        payload.set("op", Value::number((int64_t)3));
        payload.set("d", std::move(d));
        m_gateway.send(std::move(payload));
    }
    if (sync) {
        Value body = Value::object();
        body.set("status", Value::string(status));
        m_rest.request("PATCH", "/users/@me/settings", body.dump(), [status](const HttpResponse &res) {
            if (res.status != 200)
                logf("client: saving status %s to the account failed (HTTP %d)", status.c_str(), res.status);
        });
    }
    logf("client: status %s", status.c_str());
}

void Client::sendTyping(Snowflake channel_id)
{
    uint64_t now = nowMs();
    uint64_t &last = m_lastTyping[channel_id];
    if (last && now - last < 8000)
        return;
    last = now;
    m_rest.request("POST", "/channels/" + std::to_string(channel_id) + "/typing", "", [](const HttpResponse &) {});
}

void Client::setVoiceMuted(bool muted)
{
    m_call.muted = muted;
    // Unmuting while deafened undeafens too, as in Discord.
    if (!muted)
        m_call.deafened = false;
    m_voice.setMuted(m_call.muted || m_call.server_muted);
    m_voice.setDeafened(m_call.deafened || m_call.server_deafened);
    if (inVoice())
        sendVoiceState();
    m_voiceVersion++;
}

void Client::setVoiceDeafened(bool deafened)
{
    m_call.deafened = deafened;
    m_voice.setMuted(m_call.muted || m_call.deafened || m_call.server_muted);
    m_voice.setDeafened(m_call.deafened || m_call.server_deafened);
    if (inVoice())
        sendVoiceState();
    m_voiceVersion++;
}

void Client::startVoiceIfReady()
{
    if (!inVoice() || m_call.session_id.empty() || m_call.token.empty() || m_call.endpoint.empty())
        return;
    voice::JoinInfo info;
    info.server_id = m_call.guild_id;
    info.channel_id = m_call.channel_id;
    info.user_id = m_me.id;
    info.session_id = m_call.session_id;
    info.token = m_call.token;
    info.endpoint = m_call.endpoint;
    m_voice.start(info, m_call.muted || m_call.deafened || m_call.server_muted,
                  m_call.deafened || m_call.server_deafened);
    // A token is good for one connection.
    m_call.token.clear();
}

void Client::handleVoiceState(const json::Value &d)
{
    Snowflake gid = d["guild_id"].asId();
    Guild *g = gid ? findGuild(gid) : nullptr;
    if (!g)
        return;  // DM calls aren't supported yet
    Snowflake uid = d.has("user_id") ? d["user_id"].asId() : d["member"]["user"]["id"].asId();
    g->applyVoiceState(d);
    m_voiceVersion++;
    if (uid && (!g->member(uid) || !g->member(uid)->user.id))
        requestUsers(*g, {uid});
    if (uid != m_me.id || !inVoice() || gid != m_call.guild_id)
        return;
    Snowflake ch = d["channel_id"].asId();
    std::string session = d["session_id"].str();
    if (!session.empty() && !m_sessionId.empty() && session != m_sessionId) {
        // Our account on another device (the phone or PC app). If it joined
        // voice, Discord moved the call there; its leaving doesn't affect us.
        if (ch) {
            logf("client: voice moved to another device");
            m_voice.stop();
            m_call.channel_id = 0;
            m_call.guild_id = 0;
            m_call.session_id.clear();
            m_call.token.clear();
            m_call.endpoint.clear();
            if (onError)
                onError("You joined voice on another device.");
        }
        return;
    }
    if (!ch && m_call.rejoining)
        return;  // the leave half of a rejoin
    m_call.rejoining = false;
    if (!ch) {
        // Kicked or disconnected (from here or another device).
        logf("client: removed from the voice channel");
        m_voice.stop();
        m_call.channel_id = 0;
        m_call.guild_id = 0;
        return;
    }
    if (ch != m_call.channel_id) {
        // Moved by a moderator: a new VOICE_SERVER_UPDATE follows.
        m_voice.stop();
        m_call.channel_id = ch;
    }
    m_call.server_muted = d["mute"].asBool() || d["suppress"].asBool();
    m_call.server_deafened = d["deaf"].asBool();
    m_voice.setMuted(m_call.muted || m_call.deafened || m_call.server_muted);
    m_voice.setDeafened(m_call.deafened || m_call.server_deafened);
    if (!session.empty() && session != m_call.session_id) {
        m_call.session_id = session;
        startVoiceIfReady();
    }
}

std::set<Snowflake> Client::voiceSpeaking()
{
    std::set<Snowflake> out = m_voice.speaking();
    if (m_voice.selfSpeaking())
        out.insert(m_me.id);
    return out;
}

void Client::requestUsers(Guild &g, const std::vector<Snowflake> &users)
{
    std::set<Snowflake> &asked = m_memberRequested[g.id];
    using json::Value;
    Value ids = Value::array();
    for (Snowflake u : users)
        if (u && !asked.count(u)) {
            asked.insert(u);
            ids.push(Value::string(std::to_string(u)));
        }
    if (!ids.size())
        return;
    Value guild_ids = Value::array();
    guild_ids.push(Value::string(std::to_string(g.id)));
    Value d = Value::object();
    d.set("guild_id", std::move(guild_ids));
    d.set("user_ids", std::move(ids));
    d.set("presences", Value::boolean(false));
    Value payload = Value::object();
    payload.set("op", Value::number((int64_t)8));
    payload.set("d", std::move(d));
    m_gateway.send(std::move(payload));
}

}  // namespace discord
