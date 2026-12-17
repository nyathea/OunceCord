// SPDX-License-Identifier: MIT
//
// The console's own motion sensor (hid's "SevenSixAxisSensor", the one in
// the Switch tablet itself, not the Joy-Cons), used to tell which way the
// console is held: landscape, or turned on its side for portrait.
//
// The sensor's state is undocumented in libnx (ten floats). We read it the
// way emulators lay it out: acceleration (x, y, z), then angular velocity,
// then an orientation quaternion. Raw samples are logged so the layout and
// the axis used below can be checked against real readings.
#pragma once

#include <cstdint>

enum class Orientation {
    Landscape,
    PortraitCW,   // turned a quarter turn clockwise from landscape
    PortraitCCW,  // turned a quarter turn counter-clockwise
};

const char *orientationName(Orientation o);

class ConsoleMotion {
public:
    // Starts the sensor. False (and logged) when the system refuses.
    bool start();
    void stop();
    // Reads the newest sample and updates the orientation. Call each frame.
    // Docked, the orientation stays landscape.
    void update(uint64_t now_ms, bool handheld);

    bool running() const { return m_running; }
    bool hasSamples() const { return m_samples > 0; }
    Orientation orientation() const { return m_orientation; }

private:
    bool m_running = false;
    uint64_t m_startedAt = 0;
    uint64_t m_lastSampling = 0;
    uint64_t m_samples = 0;
    bool m_noSamplesLogged = false;
    uint64_t m_lastLog = 0;
    bool m_handheld = true;
    bool m_modeKnown = false;
    Orientation m_orientation = Orientation::Landscape;
    Orientation m_candidate = Orientation::Landscape;
    uint64_t m_candidateSince = 0;
};
