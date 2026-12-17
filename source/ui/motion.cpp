// SPDX-License-Identifier: MIT
#include "ui/motion.h"

#include <cmath>

#include <switch.h>

#include "util/util.h"

namespace {

// Which value of the acceleration runs along the console's long side, and
// which way is "clockwise". Gravity moves onto this axis when the console
// is turned on its side. A guess until a log confirms it: swap here.
constexpr int kLongAxis = 0;
constexpr float kLongAxisSign = 1.0f;

// How much of gravity must lie along the long side: more than this turns
// to portrait, less than the landscape limit turns back (in between keeps
// what it is, so it doesn't flicker near 45 degrees).
constexpr float kPortraitShare = 0.75f;
constexpr float kLandscapeShare = 0.45f;
// The new way must hold this long before the screen follows.
constexpr uint64_t kSettleMs = 450;
// Raw samples are logged this often, for this long after starting.
constexpr uint64_t kLogEveryMs = 2000;
constexpr uint64_t kLogForMs = 90000;

}  // namespace

const char *orientationName(Orientation o)
{
    switch (o) {
    case Orientation::PortraitCW: return "portrait (clockwise)";
    case Orientation::PortraitCCW: return "portrait (counter-clockwise)";
    default: return "landscape";
    }
}

bool ConsoleMotion::start()
{
    if (m_running)
        return true;
    Result rc = hidInitializeSevenSixAxisSensor();
    if (R_FAILED(rc)) {
        logf("motion: the console sensor can't start (initialize 0x%x)", rc);
        return false;
    }
    rc = hidStartSevenSixAxisSensor();
    if (R_FAILED(rc)) {
        logf("motion: the console sensor can't start (start 0x%x)", rc);
        hidFinalizeSevenSixAxisSensor();
        return false;
    }
    float strength = 0;
    hidGetSevenSixAxisSensorFusionStrength(&strength);
    logf("motion: console sensor started (fusion strength %.3f)", strength);
    m_running = true;
    m_startedAt = 0;
    m_samples = 0;
    m_lastSampling = 0;
    m_noSamplesLogged = false;
    return true;
}

void ConsoleMotion::stop()
{
    if (!m_running)
        return;
    hidStopSevenSixAxisSensor();
    hidFinalizeSevenSixAxisSensor();
    m_running = false;
    logf("motion: console sensor stopped after %llu samples", (unsigned long long)m_samples);
}

void ConsoleMotion::update(uint64_t now, bool handheld)
{
    if (!m_running)
        return;
    if (!m_startedAt)
        m_startedAt = now;
    if (!m_modeKnown || handheld != m_handheld) {
        m_modeKnown = true;
        m_handheld = handheld;
        logf("motion: %s", handheld ? "handheld" : "docked (staying landscape)");
    }

    HidSevenSixAxisSensorState st{};
    size_t total = 0;
    Result rc = hidGetSevenSixAxisSensorStates(&st, 1, &total);
    if (R_FAILED(rc) || total == 0 || st.sampling_number == m_lastSampling) {
        if (!m_samples && !m_noSamplesLogged && now - m_startedAt > 3000) {
            m_noSamplesLogged = true;
            logf("motion: no samples from the console sensor after 3 s (rc 0x%x, total %zu)", rc, total);
        }
        return;
    }
    m_lastSampling = st.sampling_number;
    const float *v = st.unk_x18;
    const float ax = v[0], ay = v[1], az = v[2];
    const float g = std::sqrt(ax * ax + ay * ay + az * az);
    if (m_samples++ == 0 || (now - m_startedAt < kLogForMs && now - m_lastLog >= kLogEveryMs)) {
        m_lastLog = now;
        logf("motion: #%llu accel %.3f %.3f %.3f (|g| %.3f)  gyro %.3f %.3f %.3f  quat %.3f %.3f %.3f %.3f  "
             "(unk %llu, t %llu)",
             (unsigned long long)st.sampling_number, ax, ay, az, g, v[3], v[4], v[5], v[6], v[7], v[8], v[9],
             (unsigned long long)st.unk_x10, (unsigned long long)st.timestamp0);
    }

    // Which way it's held: how much of gravity lies along the long side.
    // Lying flat (little gravity in any direction we use) keeps the last.
    Orientation want = m_orientation;
    if (!handheld) {
        want = Orientation::Landscape;
    } else if (g > 0.0001f) {
        float share = v[kLongAxis] * kLongAxisSign / g;
        if (share > kPortraitShare)
            want = Orientation::PortraitCW;
        else if (share < -kPortraitShare)
            want = Orientation::PortraitCCW;
        else if (std::fabs(share) < kLandscapeShare)
            want = Orientation::Landscape;
    }
    if (want == m_orientation) {
        m_candidate = want;
        return;
    }
    if (want != m_candidate) {
        m_candidate = want;
        m_candidateSince = now;
        return;
    }
    if (now - m_candidateSince < kSettleMs && handheld)
        return;
    m_orientation = want;
    logf("motion: now %s (accel %.3f %.3f %.3f)", orientationName(want), ax, ay, az);
}
