// Build: g++ -std=c++17 -O2 -static fa401_fixed_windows.cpp -o fa401_fixed_windows.exe -luser32
// Run only after the UART confirms the desired mode. Every complete window
// is printed; use its local time limits to exclude any later mode changes.
#define main fa401_existing_monitor_main
#include "windows_input_rate.cpp"
#undef main
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

struct Event { double ms; DWORD messageMs; bool burst; };
static std::vector<Event> events;
static LARGE_INTEGER origin, frequency;
static ULARGE_INTEGER wall;
static unsigned rejected;

static double qpcMs(LONGLONG ticks) {
    return 1000.0 * double(ticks - origin.QuadPart) / double(frequency.QuadPart);
}

static std::string localTime(double ms) {
    ULARGE_INTEGER t = wall;
    t.QuadPart += static_cast<ULONGLONG>(std::llround(ms * 10000.0));
    FILETIME utc{t.LowPart, t.HighPart}, local{};
    SYSTEMTIME s{};
    FileTimeToLocalFileTime(&utc, &local);
    FileTimeToSystemTime(&local, &s);
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02u.%03u",
                  s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond, s.wMilliseconds);
    return text;
}

static void recordMotion(double ms, DWORD messageMs) {
    events.push_back({ms, messageMs, events.empty() || ms - events.back().ms >= 2.0});
}

static LRESULT CALLBACK receiveFixed(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT_DEVICE_CHANGE) matched.erase(reinterpret_cast<HANDLE>(lp));
    if (msg == WM_INPUT) {
        LARGE_INTEGER q{};
        QueryPerformanceCounter(&q);
        RAWINPUT in{};
        UINT sz = sizeof(in);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &in, &sz, sizeof(RAWINPUTHEADER)) == UINT(-1)) ++rejected;
        else if (in.header.dwType == RIM_TYPEMOUSE && match(in.header.hDevice)) {
            const auto &m = in.data.mouse;
            if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {
                const double ms = qpcMs(q.QuadPart);
                recordMotion(ms, static_cast<DWORD>(GetMessageTime()));
            }
        }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void summary(int fromSec, int length) {
    const double from = fromSec * 1000.0, to = (fromSec + length) * 1000.0;
    size_t moves = 0, bursts = 0;
    std::vector<unsigned> perSecond(length, 0);
    std::vector<double> between;
    double last = from, worst = 0, previousXY = 0, minXY = 0;
    auto first = std::lower_bound(events.begin(), events.end(), from,
                                  [](const Event &e, double time) { return e.ms < time; });
    for (auto it = first; it != events.end(); ++it) {
        const auto &e = *it;
        if (e.ms >= to) break;
        if (moves) minXY = moves == 1 ? e.ms - previousXY : std::min(minXY, e.ms - previousXY);
        previousXY = e.ms;
        ++moves;
        if (!e.burst) continue;
        const double gap = e.ms - last;
        if (bursts) between.push_back(gap);
        worst = std::max(worst, gap);
        ++perSecond[static_cast<size_t>((e.ms - from) / 1000)];
        ++bursts;
        last = e.ms;
    }
    worst = std::max(worst, to - last); // include idle time at both window edges
    std::sort(between.begin(), between.end());
    auto pct = [&](double p) {
        return between.empty() ? -1.0 : between[static_cast<size_t>(std::ceil(p * between.size())) - 1];
    };
    std::printf("WINDOW local=[%s,%s) seconds=%d xy=%zu xy_hz=%.1f bursts=%zu burst_hz=%.1f min_1s_bursts=%u "
                "xy_min_ms=%.3f burst_min_ms=%.3f burst_p50_ms=%.2f burst_p95_ms=%.2f worst_including_edges_ms=%.2f continuous_150ms=%d\n",
                localTime(from).c_str(), localTime(to).c_str(), length, moves, double(moves) / length,
                bursts, double(bursts) / length, *std::min_element(perSecond.begin(), perSecond.end()),
                moves > 1 ? minXY : -1.0, between.empty() ? -1.0 : between.front(),
                pct(.5), pct(.95), worst, worst <= 150.0);
}

#ifdef FA401_LIVE_WINDOWS
static void showCompletedWindows(int endSec) {
    bool printed = false;
    for (int length : {5, 10}) {
        if (endSec < length) continue;
        const double from = (endSec - length) * 1000.0;
        auto first = std::lower_bound(events.begin(), events.end(), from,
                                      [](const Event &e, double t) { return e.ms < t; });
        if (first != events.end() && first->ms < endSec * 1000.0) {
            summary(endSec - length, length);
            printed = true;
        }
    }
    if (!printed && endSec % 30 == 0)
        std::printf("IDLE local=%s last10s_xy=0 total_xy=%zu\n", localTime(endSec * 1000.0).c_str(), events.size());
}
#endif

int main(int argc, char **argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--self-test")) {
        // Two distinct XY records in each synthetic 7.5 ms delivery burst.
        // At the 5s boundary, a burst's second record belongs to the next
        // window, but that record must never count as a new burst.
        for (double t = 4.9; t < 10000.0; t += 7.5) {
            recordMotion(t, 0);
            if (t + .2 < 10000.0) recordMotion(t + .2, 0);
        }
        if (events.size() != 2666 || events[1333].ms <= 5000 || events[1333].burst) return 1;
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        wall.LowPart = now.dwLowDateTime;
        wall.HighPart = now.dwHighDateTime;
        summary(0, 5);
        summary(0, 10);
        return 0;
    }
    char *end = nullptr;
    long seconds = argc >= 2 ? std::strtol(argv[1], &end, 10) : 15;
#ifdef FA401_LIVE_WINDOWS
    constexpr long maxSeconds = 3600;
#else
    constexpr long maxSeconds = 300;
#endif
    if (argc > 3 || (argc >= 2 && (!*argv[1] || *end)) || seconds < 5 || seconds > maxSeconds) {
        std::fprintf(stderr, "usage: %s [5..%ld] [new-event-file.csv]\n", argv[0], maxSeconds);
        return 2;
    }
    FILE *csv = nullptr;
    setvbuf(stdout, nullptr, _IONBF, 0);
    HANDLE mutex = CreateMutexA(nullptr, FALSE, "Local\\FA401WindowsRawMouseRate");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr, "Another Raw Input sample is active.\n"); return 1;
    }
    WNDCLASSA cls{};
    cls.lpfnWndProc = receiveFixed;
    cls.hInstance = GetModuleHandleA(nullptr);
    cls.lpszClassName = "Fa401FixedWindows";
    if (!RegisterClassA(&cls)) return 1;
    HWND wnd = CreateWindowExA(0, cls.lpszClassName, "", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    RAWINPUTDEVICE device{0x01, 0x02, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, wnd};
    if (!wnd || !RegisterRawInputDevices(&device, 1, sizeof(device))) return 1;
    if (argc == 3) {
        int fd = _open(argv[2], _O_CREAT | _O_EXCL | _O_WRONLY | _O_TEXT, _S_IREAD | _S_IWRITE);
        if (fd < 0 || !(csv = _fdopen(fd, "w"))) {
            std::fprintf(stderr, "Could not create a new event file.\n"); return 1;
        }
    }
    QueryPerformanceFrequency(&frequency);
    LARGE_INTEGER before{}, after{}, current{};
    QueryPerformanceCounter(&before);
    FILETIME startTime{};
    GetSystemTimePreciseAsFileTime(&startTime);
    QueryPerformanceCounter(&after);
    origin.QuadPart = before.QuadPart + (after.QuadPart - before.QuadPart) / 2;
    wall.LowPart = startTime.dwLowDateTime; wall.HighPart = startTime.dwHighDateTime;
    std::printf("READY local=%s duration=%ld s; QPC / local-time anchor uncertainty <= %.3f ms\n",
                localTime(0).c_str(), seconds, qpcMs(after.QuadPart));
#ifdef FA401_LIVE_WINDOWS
    int nextEnd = 1;
    size_t savedEvents = 0;
#endif
    while (QueryPerformanceCounter(&current) && qpcMs(current.QuadPart) < seconds * 1000.0) {
        MSG m{};
        for (int i = 0; i < 128 && PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE); ++i) DispatchMessageA(&m);
#ifdef FA401_LIVE_WINDOWS
        if (qpcMs(current.QuadPart) >= nextEnd * 1000.0) {
            do {
                showCompletedWindows(nextEnd++);
            } while (qpcMs(current.QuadPart) >= nextEnd * 1000.0);
            if (csv) {
                if (nextEnd > 1 && !std::ftell(csv)) std::fputs("local_time,qpc_ms,message_ms,burst_start\n", csv);
                for (; savedEvents < events.size(); ++savedEvents) {
                    const auto &e = events[savedEvents];
                    std::fprintf(csv, "%s,%.6f,%lu,%d\n", localTime(e.ms).c_str(), e.ms, e.messageMs, e.burst);
                }
                std::fflush(csv);
            }
        }
#endif
        MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    if (csv) {
#ifdef FA401_LIVE_WINDOWS
        for (size_t i = savedEvents; i < events.size(); ++i) {
            const auto &e = events[i];
            std::fprintf(csv, "%s,%.6f,%lu,%d\n", localTime(e.ms).c_str(), e.ms, e.messageMs, e.burst);
        }
#else
        std::fputs("local_time,qpc_ms,message_ms,burst_start\n", csv);
        for (const auto &e : events) std::fprintf(csv, "%s,%.6f,%lu,%d\n", localTime(e.ms).c_str(), e.ms, e.messageMs, e.burst);
#endif
        std::fclose(csv);
    }
#ifdef FA401_LIVE_WINDOWS
    while (nextEnd <= seconds) showCompletedWindows(nextEnd++);
#else
    for (int length : {5, 10}) for (int i = 0; i + length <= seconds; ++i) summary(i, length);
#endif
    std::printf("END XY=%zu raw_read_errors=%u\n", events.size(), rejected);
    DestroyWindow(wnd);
    CloseHandle(mutex);
    return 0;
}
