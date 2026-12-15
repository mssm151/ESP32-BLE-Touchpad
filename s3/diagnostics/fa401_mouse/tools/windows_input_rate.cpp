// Windows host-side observer for the FA401 BLE mouse prototype.
// g++ -std=c++17 -O2 -static windows_input_rate.cpp -o windows_input_rate.exe -luser32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using Clock = std::chrono::steady_clock;
struct Movement {
    uint32_t messageMs;
    double receivedMs;
};

static std::map<HANDLE, bool> matched;
static std::vector<Movement> motion;
static Clock::time_point started;
static unsigned reports, buttonOrWheelReports, readErrors;

static std::string rawName(HANDLE handle) {
    UINT size = 0;
    if (GetRawInputDeviceInfoA(handle, RIDI_DEVICENAME, nullptr, &size) == UINT(-1) || !size)
        return {};
    std::vector<char> name(size + 1);
    if (GetRawInputDeviceInfoA(handle, RIDI_DEVICENAME, name.data(), &size) == UINT(-1))
        return {};
    return name.data();
}

static bool isTarget(std::string path) {
    for (char &c : path)
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    // Observed Windows HID child ID from this firmware's 7-byte PnP ID.
    return path.find("{00001812-0000-1000-8000-00805F9B34FB}") != path.npos &&
           path.find("_DEV_VID&01FFFF_PID&0001_REV&0100_") != path.npos;
}

static bool match(HANDLE handle) {
    auto cached = matched.find(handle);
    if (cached != matched.end()) return cached->second;
    const std::string name = rawName(handle);
    if (name.empty()) return false;
    const bool target = isTarget(name);
    matched[handle] = target;
    if (target) std::printf("Matched FA401 Raw Input device: %s\n", name.c_str());
    return target;
}

static bool enumerate() {
    for (int tries = 0; tries < 3; ++tries) {
        UINT count = 0;
        if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1)) break;
        if (count == 0) return true;
        std::vector<RAWINPUTDEVICELIST> list(count);
        const UINT n = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
        if (n == UINT(-1)) {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) continue;
            break;
        }
        unsigned total = 0, target = 0;
        for (UINT i = 0; i < n; ++i) {
            if (list[i].dwType != RIM_TYPEMOUSE) continue;
            ++total;
            if (match(list[i].hDevice)) ++target;
        }
        std::printf("Raw Input mouse devices: %u; matching FA401: %u\n", total, target);
        return true;
    }
    std::fprintf(stderr, "Raw Input enumeration failed: %lu\n", GetLastError());
    return false;
}

static LRESULT CALLBACK receive(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT_DEVICE_CHANGE) matched.erase(reinterpret_cast<HANDLE>(lp));
    if (msg == WM_INPUT) {
        RAWINPUT input{};
        UINT size = sizeof(input);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &input, &size,
                            sizeof(RAWINPUTHEADER)) == UINT(-1)) {
            ++readErrors;
        } else if (input.header.dwType == RIM_TYPEMOUSE && match(input.header.hDevice)) {
            const auto &mouse = input.data.mouse;
            ++reports;
            if (mouse.usButtonFlags) ++buttonOrWheelReports;
            if (!(mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && (mouse.lLastX || mouse.lLastY)) {
                double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
                motion.push_back({static_cast<uint32_t>(GetMessageTime()), elapsed});
            }
        }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void printCadence(const char *label, const std::vector<double> &times) {
    if (times.size() < 2 || times.back() <= times.front()) {
        std::printf("%s: %zu point(s); insufficient span\n", label, times.size());
        return;
    }
    std::vector<double> gaps;
    for (size_t i = 1; i < times.size(); ++i) gaps.push_back(times[i] - times[i - 1]);
    const double span = times.back() - times.front();
    std::sort(gaps.begin(), gaps.end());
    auto percentile = [&](double p) { return gaps[static_cast<size_t>(std::ceil(p * gaps.size())) - 1]; };
    const size_t over = gaps.end() - std::upper_bound(gaps.begin(), gaps.end(), 1000.0 / 60.0);
    std::printf("%s: %zu over %.1f ms, %.1f Hz; gap ms p50 %.2f p95 %.2f max %.2f; "
                "gaps >16.67ms %zu/%zu\n", label, times.size(), span,
                1000 * gaps.size() / span, percentile(0.5), percentile(0.95), gaps.back(), over, gaps.size());
}

static void summarize() {
    std::printf("FA401 mouse reports %u; relative XY motion reports %zu; button/wheel reports %u; "
                "Raw Input read errors %u\n", reports, motion.size(), buttonOrWheelReports, readErrors);
    if (motion.empty()) return;
    // Longest span of observed motion, restarting whenever Windows timestamps show a pause.
    size_t first = 0, last = 0, begin = 0;
    for (size_t i = 0; i < motion.size(); ++i) {
        if (i && motion[i].messageMs - motion[i - 1].messageMs > 150) begin = i;
        const uint32_t span = motion[i].messageMs - motion[begin].messageMs;
        const uint32_t bestSpan = motion[last].messageMs - motion[first].messageMs;
        if (span > bestSpan || (span == bestSpan && i - begin > last - first)) {
            first = begin;
            last = i;
        }
    }
    std::vector<double> queued{0}, delivered{motion[first].receivedMs};
    for (size_t i = first + 1; i <= last; ++i) {
        if (motion[i].messageMs != motion[i - 1].messageMs)
            queued.push_back(double(motion[i].messageMs - motion[first].messageMs));
        if (motion[i].receivedMs - motion[i - 1].receivedMs >= 2.0)
            delivered.push_back(motion[i].receivedMs);
    }
    std::printf("Longest motion segment (pause >150 ms splits): %zu raw motion reports, %.0f ms.\n",
                last - first + 1, queued.back());
    if (queued.back() < 1000) std::puts("Short sample; repeat with at least 1 s of continuous movement.");
    printCadence("Distinct Windows message timestamps", queued);
    printCadence("Host delivery bursts (successive dispatch gaps <2ms grouped)", delivered);
    std::puts("Raw Input has no sequence number. Gaps and bursts describe host observations; "
              "packet loss, BLE notification times and touch-controller scan rate are not measurable here.");
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 2 && !std::strcmp(argv[1], "--list")) return enumerate() ? 0 : 1;
    char *end = nullptr;
    long seconds = argc == 2 ? std::strtol(argv[1], &end, 10) : 15;
    if (argc > 2 || (argc == 2 && (!*argv[1] || *end)) || seconds < 1 || seconds > 300) {
        std::fprintf(stderr, "Usage: windows_input_rate [1..300 seconds | --list]\n");
        return 2;
    }
    HANDLE singleton = CreateMutexA(nullptr, FALSE, "Local\\FA401WindowsRawMouseRate");
    if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr, "Could not obtain exclusive FA401 monitor.\n");
        return 1;
    }
    if (!enumerate()) return 1;
    WNDCLASSA cls{};
    cls.lpfnWndProc = receive;
    cls.hInstance = GetModuleHandleA(nullptr);
    cls.lpszClassName = "FA401RawInputRate";
    if (!RegisterClassA(&cls)) return 1;
    HWND hwnd = CreateWindowExA(0, cls.lpszClassName, "", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                nullptr, cls.hInstance, nullptr);
    RAWINPUTDEVICE device{0x01, 0x02, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, hwnd};
    if (!hwnd || !RegisterRawInputDevices(&device, 1, sizeof(device))) {
        std::fprintf(stderr, "Cannot register background mouse input: %lu\n", GetLastError());
        return 1;
    }
    started = Clock::now();
    const auto until = started + std::chrono::seconds(seconds);
    std::printf("READY: listening for %ld s. Move one finger continuously on FA401.\n", seconds);
    while (Clock::now() < until) {
        MSG msg{};
        // Check the deadline between batches even if other mice keep the queue busy.
        for (int i = 0; i < 128 && PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE); ++i)
            DispatchMessageA(&msg);
        MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    summarize();
    DestroyWindow(hwnd);
    CloseHandle(singleton);
    return 0;
}
