#include "core/SysStats.h"
#include <fstream>
#include <mutex>
#include <thread>
#include <stop_token>
namespace sx::sys {
namespace {
struct Monitor {
    std::mutex mutex;
    Load load;
    std::jthread worker{[this](std::stop_token stop) {
        u64 previousTotal = 0, previousIdle = 0;
        while (!stop.stop_requested()) {
            std::ifstream f("/proc/stat");
            std::string name;
            u64 user = 0, nice = 0, system = 0, idle = 0, wait = 0, irq = 0, softirq = 0, steal = 0;
            if (f >> name >> user >> nice >> system >> idle >> wait >> irq >> softirq >> steal) {
                auto total = user + nice + system + idle + wait + irq + softirq + steal, rest = idle + wait;
                std::lock_guard lock(mutex);
                if (previousTotal && total > previousTotal)
                    load.cpu = std::clamp(1.f - float(rest - previousIdle) / float(total - previousTotal), 0.f, 1.f);
                previousTotal = total;
                previousIdle = rest;
            }
            for (int i = 0; i < 10 && !stop.stop_requested(); ++i)
                Sleep(100);
        }
    }};
};
Monitor &Get() {
    static Monitor monitor;
    return monitor;
}
} // namespace
void WatchAdapter(u64) { Get(); }
Load CurrentLoad() {
    auto &m = Get();
    std::lock_guard lock(m.mutex);
    return m.load;
}
} // namespace sx::sys
