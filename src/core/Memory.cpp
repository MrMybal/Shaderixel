#include "core/Memory.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <fstream>
#endif

namespace sx {

std::string MissingMemory(double bytes) {
    double available = 0;
#ifdef _WIN32
    MEMORYSTATUSEX status{sizeof(status)};
    if (GlobalMemoryStatusEx(&status)) available = double(status.ullAvailPhys);
#else
    std::ifstream info("/proc/meminfo");
    std::string key, unit;
    for (double value; info >> key >> value; std::getline(info, unit)) if (key == "MemAvailable:") available = value * 1024;
#endif
    if (!(available > 0) || bytes <= available * .9) return {};
    return "Mémoire insuffisante : environ " + std::to_string((long long)(bytes / 1048576)) + " Mio nécessaires, " +
           std::to_string((long long)(available / 1048576)) + " Mio libres. Réduisez la taille de la texture.";
}

}  // namespace sx
