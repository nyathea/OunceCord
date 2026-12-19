#include "util/boost.h"

#include <algorithm>
#include <cstring>

#include <kaihen.h>

#include "util/util.h"

namespace perf {
namespace {

constexpr int kClocks = 3;
constexpr const char *kNames[kClocks] = {"cpu", "gpu", "mem"};
constexpr PcvModuleId kModules[kClocks] = {PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC};

constexpr uint64_t kHoldMs = 500;      // re-check held clocks this often
constexpr uint64_t kIdleMs = 2000;     // and the others (for the status)
constexpr uint64_t kLingerMs = 3000;   // keep a boost this long after the need ends
constexpr uint64_t kOvrRetryMs = 60000;

// Light: about the docked clocks. Full: the top of what clkrst allows for the
// CPU and GPU, but memory stays at 3200 MHz: ovrclock found rates near the
// top of its range can crash games, and nothing here needs more.
constexpr uint32_t kLight[kClocks] = {1408000000u, 1007250000u, 3200000000u};
constexpr uint32_t kFullMem = 3200000000u;

// The parts of the ovrclock plugin's IPC protocol used here (its
// common/ovrclock_ipc.h, protocol version 4, MIT): GetStatus, to leave alone
// the clocks it holds for the running game.
constexpr char kOvrService[] = "ovrclock";
constexpr u32 kOvrCmdGetStatus = 0;
constexpr u16 kOvrMinVersion = 4;
struct OvrStatus {
    u16 version;
    u16 flags;
    u16 reserved[2];
    u64 program_id;
    u32 current_hz[3];
    u32 target_hz[3];  // what the plugin holds each clock at, 0 = nothing
    u32 system_hz[3];
    s16 soc_temp_dc;
    s16 pcb_temp_dc;
    u32 cpu_voltage_uv;
};
static_assert(sizeof(OvrStatus) <= 64, "fits a plugin reply");

}  // namespace

const char *levelName(Level l)
{
    switch (l) {
    case Level::Off: return "Off";
    case Level::Light: return "Light";
    case Level::Full: return "Full";
    }
    return "Off";
}

Booster::~Booster() { stop(); }

void Booster::start(Level level)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_level = level;
    if (m_running)
        return;
    m_running = true;
    m_stop = false;
    m_thread = std::thread([this] { run(); });
}

void Booster::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_running)
            return;
        m_stop = true;
    }
    m_cv.notify_all();
    m_thread.join();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_running = false;
}

void Booster::setLevel(Level level)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_level == level)
            return;
        m_level = level;
    }
    m_cv.notify_all();
}

void Booster::want(Reason reason, unsigned needs)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        unsigned &n = m_needs[(int)reason];
        if (n == needs)
            return;
        n = needs;
    }
    m_cv.notify_all();
}

BoostStatus Booster::status()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

uint32_t Booster::target(int m, Level level) const
{
    const Clock &c = m_clocks[m];
    uint32_t hz = level == Level::Full ? (m == 2 ? kFullMem : c.max_hz) : kLight[m];
    return std::clamp(hz, c.min_hz, c.max_hz);
}

bool Booster::openClocks()
{
    Result rc = clkrstInitialize();
    if (R_FAILED(rc)) {
        logf("boost: clkrst isn't available (0x%08X): clocks stay with the system", rc);
        std::lock_guard<std::mutex> lock(m_mutex);
        char buf[64];
        snprintf(buf, sizeof(buf), "Clock service unavailable (0x%08X)", rc);
        m_status.error = buf;
        return false;
    }
    m_clkrst = true;
    int opened = 0;
    for (int m = 0; m < kClocks; m++) {
        Clock &c = m_clocks[m];
        rc = clkrstOpenSession(&c.session, kModules[m], 3);
        if (R_FAILED(rc)) {
            logf("boost: %s: open failed 0x%08X", kNames[m], rc);
            continue;
        }
        u32 rates[8] = {};
        PcvClockRatesListType type = PcvClockRatesListType_Invalid;
        s32 count = 0;
        rc = clkrstGetPossibleClockRates(&c.session, rates, 8, &type, &count);
        if (R_FAILED(rc) || count <= 0) {
            logf("boost: %s: rates failed 0x%08X", kNames[m], rc);
            clkrstCloseSession(&c.session);
            continue;
        }
        count = std::min<s32>(count, 8);
        if (type == PcvClockRatesListType_Range && count >= 2) {
            c.min_hz = rates[0], c.max_hz = rates[1];
        } else {
            c.min_hz = c.max_hz = rates[0];
            for (s32 i = 1; i < count; i++)
                c.min_hz = std::min(c.min_hz, rates[i]), c.max_hz = std::max(c.max_hz, rates[i]);
        }
        clkrstGetClockRate(&c.session, &c.system_hz);
        c.open = true;
        opened++;
        logf("boost: %s: %u-%u Hz, now %u Hz", kNames[m], c.min_hz, c.max_hz, c.system_hz);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status.available = opened > 0;
    if (!opened)
        m_status.error = "Couldn't open the clocks";
    return opened > 0;
}

void Booster::closeClocks()
{
    for (auto &c : m_clocks) {
        if (c.open)
            clkrstCloseSession(&c.session);
        c.open = false;
    }
    if (m_clkrst)
        clkrstExit();
    m_clkrst = false;
    if (m_ovrOpen)
        serviceClose(&m_ovr);
    m_ovrOpen = false;
}

// Which clocks the ovrclock plugin holds. It is reached through kaiHEN's
// homebrew session, never through sm: a lookup of a service that doesn't
// exist would stall kaiHEN.
void Booster::pollOvrclock()
{
    uint64_t now = nowMs();
    if (!m_ovrOpen && now >= m_ovrRetryAt) {
        m_ovrRetryAt = now + kOvrRetryMs;
        Service ro{}, hen{};
        if (R_SUCCEEDED(kaihenGetRoSession(&ro)) && R_SUCCEEDED(kaihenOpenHomebrewSession(&ro, &hen))) {
            HenPluginName name{};
            memcpy(name.name, kOvrService, sizeof(kOvrService));
            if (R_SUCCEEDED(henOpenPlugin(&hen, &name, &m_ovr))) {
                m_ovrOpen = true;
                logf("boost: the ovrclock plugin is running: its clocks are left to it");
            }
            serviceClose(&hen);
        }
    }
    m_ovrHeld = 0;
    if (!m_ovrOpen)
        return;
    OvrStatus s{};
    if (R_FAILED(serviceDispatchOut(&m_ovr, kOvrCmdGetStatus, s)) || s.version < kOvrMinVersion) {
        serviceClose(&m_ovr);
        m_ovrOpen = false;
        return;
    }
    for (int m = 0; m < kClocks; m++)
        if (s.target_hz[m])
            m_ovrHeld |= 1u << m;
}

void Booster::release(int m)
{
    Clock &c = m_clocks[m];
    if (!c.holding)
        return;
    if (c.system_hz)
        clkrstSetClockRate(&c.session, c.system_hz);
    c.holding = false;
    c.requested_hz = c.applied_hz = 0;
    logf("boost: %s back to %u Hz", kNames[m], c.system_hz);
}

void Booster::update(int m, uint32_t want, bool ovr_holds)
{
    Clock &c = m_clocks[m];
    u32 now = 0;
    if (R_FAILED(clkrstGetClockRate(&c.session, &now)))
        return;
    if (!c.holding) {
        c.system_hz = now;
    } else if (now != c.applied_hz) {
        // The system moved it (dock change, sleep): that's the rate to go back to.
        logf("boost: %s: the system set %u Hz; holding %u Hz again", kNames[m], now, c.requested_hz);
        c.system_hz = now;
    }
    // ovrclock's profile wins. Putting the system's rate back first lets
    // ovrclock see it as the one to restore later, rather than ours.
    if (ovr_holds || !want || want <= c.system_hz) {
        release(m);
        return;
    }
    if (c.holding && want == c.requested_hz && now == c.applied_hz)
        return;
    Result rc = clkrstSetClockRate(&c.session, want);
    u32 after = 0;
    clkrstGetClockRate(&c.session, &after);
    if (R_FAILED(rc)) {
        if (c.failed_hz != want)
            logf("boost: %s: set %u Hz failed 0x%08X", kNames[m], want, rc);
        c.failed_hz = want;
        c.holding = false;
        return;
    }
    if (!c.holding || want != c.requested_hz)
        logf("boost: %s: %u -> %u Hz", kNames[m], c.system_hz, after);
    c.failed_hz = 0;
    c.holding = true;
    c.requested_hz = want;
    c.applied_hz = after;
}

void Booster::tick(bool stopping)
{
    Level level;
    unsigned needs = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        level = m_level;
        for (unsigned n : m_needs)
            needs |= n;
    }
    if (stopping || level == Level::Off)
        needs = 0;

    bool holding = false;
    for (auto &c : m_clocks)
        holding |= c.holding;
    if (needs || holding)
        pollOvrclock();

    uint64_t now = nowMs();
    BoostStatus st;
    st.available = true;
    st.ovrclock = m_ovrOpen;
    st.ovrclock_held = m_ovrHeld;
    st.wanted = needs;
    for (int m = 0; m < kClocks; m++) {
        Clock &c = m_clocks[m];
        if (!c.open)
            continue;
        unsigned bit = 1u << m;
        if (needs & bit)
            c.release_at = now + kLingerMs;
        bool keep = (needs & bit) || (!stopping && level != Level::Off && c.holding && now < c.release_at);
        update(m, keep ? target(m, level) : 0, m_ovrHeld & bit);
        if (c.holding)
            st.boosted |= bit;
        u32 hz = 0;
        clkrstGetClockRate(&c.session, &hz);
        st.current_mhz[m] = hz / 1000000;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = st;
}

void Booster::run()
{
    if (!openClocks()) {
        closeClocks();
        return;  // stop() still joins
    }
    std::unique_lock<std::mutex> lock(m_mutex);
    while (!m_stop) {
        lock.unlock();
        tick(false);
        bool busy = false;
        for (auto &c : m_clocks)
            busy |= c.holding;
        lock.lock();
        unsigned needs = 0;
        for (unsigned n : m_needs)
            needs |= n;
        busy |= needs && m_level != Level::Off;
        // Woken early by want(), setLevel() and stop().
        m_cv.wait_for(lock, std::chrono::milliseconds(busy ? kHoldMs : kIdleMs));
    }
    lock.unlock();
    tick(true);
    closeClocks();
}

}  // namespace perf
