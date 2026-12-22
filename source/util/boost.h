#pragma once
// Raises the CPU, GPU and memory clocks (clkrst) while something heavy runs,
// such as dictation, sending a file or playing a video, and puts back the
// system's rates once nothing needs them.
//
// A worker thread holds the clocks, as the ovrclock plugin does: when the
// system moves a clock it holds (dock change, sleep), it remembers the new
// rate as the one to go back to and sets its own again. A clock the ovrclock
// plugin holds for the running game is left to it.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include <switch.h>

namespace perf {

enum Need : unsigned { Cpu = 1, Gpu = 2, Mem = 4 };

// What asks for a boost; each sets its own needs.
enum class Reason { Dictation, Upload, Video, Count };

class Booster {
public:
    ~Booster();
    void start(bool on);
    // Puts back every clock it holds and waits for that.
    void stop();
    void setEnabled(bool on);
    // Needs for one reason (0: none). Cheap; call whenever.
    void want(Reason reason, unsigned needs);

private:
    struct Clock {
        bool open = false;
        uint32_t min_hz = 0, max_hz = 0;
        uint32_t system_hz = 0;     // the rate to put back
        uint32_t applied_hz = 0;    // what the clock read after our set
        uint32_t requested_hz = 0;
        uint32_t failed_hz = 0;     // logged once
        bool holding = false;
        uint64_t release_at = 0;    // lingers briefly after the need ends
        ClkrstSession session{};
    };

    void run();
    bool openClocks();
    void closeClocks();
    void tick(bool stopping);
    void update(int m, uint32_t want, bool ovr_holds);
    void release(int m);
    uint32_t target(int m) const;
    void pollOvrclock();

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_running = false, m_stop = false;
    bool m_on = false;
    unsigned m_needs[(int)Reason::Count] = {};

    // Worker only.
    Clock m_clocks[3];
    bool m_clkrst = false;
    Service m_ovr{};  // the ovrclock plugin's service
    bool m_ovrOpen = false;
    uint64_t m_ovrRetryAt = 0;
    unsigned m_ovrHeld = 0;
};

}  // namespace perf
