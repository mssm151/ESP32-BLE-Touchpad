#include "../../diagnostics/fa401_mouse/fa401_gestures.h"

#include <array>
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <string>

struct Contact {
    int flags, x, y;
};
using Frame = std::array<uint8_t, 52>;

static Frame packet(std::initializer_list<Contact> contacts, bool pressed = false) {
    Frame frame{};
    frame[0] = 52;
    frame[2] = 4;
    frame[30] = uint8_t(contacts.size());
    frame[31] = pressed;
    unsigned offset = 3;
    for (const auto &c : contacts) {
        frame[offset++] = uint8_t(c.flags);
        frame[offset++] = uint8_t(c.x);
        frame[offset++] = uint8_t(c.x >> 8);
        frame[offset++] = uint8_t(c.y);
        frame[offset++] = uint8_t(c.y >> 8);
    }
    return frame;
}

static void replay(const char *path) {
    std::ifstream file(path);
    assert(file);
    Fa401Gestures gestures;
    Fa401MouseReport out;
    std::string line;
    int frames = 0, moves = 0, distanceX = 0, distanceY = 0;
    uint32_t ms = 0;
    while (std::getline(file, line)) {
        if (line.find("# fa401-touch-") == 0) gestures.reset();
        const auto start = line.find(" frame: ");
        if (start == std::string::npos) continue;
        std::istringstream hex(line.substr(start + 8));
        Frame frame{};
        for (uint8_t &b : frame) {
            unsigned value;
            assert(hex >> std::hex >> value);
            assert(value <= 255);
            b = uint8_t(value);
        }
        std::string extra;
        assert(!(hex >> extra));
        assert(gestures.process(frame.data(), frame.size(), ms += 123, out));
        ++frames;
        if (out.x || out.y) ++moves;
        distanceX += std::abs(out.x);
        distanceY += std::abs(out.y);
        assert(!out.tap && !out.rightTap && !out.buttonChanged && !out.wheel);
    }
    assert(frames == 23 && moves == 15 && distanceX == 248 && distanceY == 322);
    std::cout << "Archived reports: " << frames << ", movement reports: " << moves
              << ", absolute X/Y counts: " << distanceX << "/" << distanceY << "\n";
}

int main(int argc, char **argv) {
    assert(argc == 2);
    replay(argv[1]);
    Fa401Gestures gestures;
    Fa401MouseReport out;
    const auto step = [&](const Frame &f, uint32_t ms) {
        assert(gestures.process(f.data(), f.size(), ms, out));
    };
    const Contact one{3, 500, 600}, two{0x13, 1000, 1100}, upOne{1, 500, 600};
    const Frame none = packet({});
    step(packet({one}), 0);
    step(packet({upOne}), 24);
    assert(out.tap && !out.rightTap);
    step(none, 32);
    assert(!out.tap);
    step(packet({one}), 100);
    step(packet({one, two}), 222);
    assert(!out.x && !out.y);
    step(packet({two, upOne}), 344);
    step(none, 466);
    assert(!out.tap && out.rightTap);
    step(packet({one, two}), 1000);
    step(packet({two, one}), 1122);
    assert(!out.wheel && !out.horizontalWheel);
    step(packet({{3, 548, 648}, {0x13, 1048, 1148}}), 1244);
    assert(out.wheel == -1 && out.horizontalWheel == 1 && !out.x && !out.y);
    step(packet({two}), 1260);
    assert(!out.x && !out.y);
    step(none, 1280);
    assert(!out.tap && !out.rightTap);

    // Replacing a lone contact, a palm, and a large move only visible in the
    // lift frame cannot create a click. A held switch follows every report.
    step(packet({one}), 2000);
    step(packet({two}), 2040);
    assert(!out.x && !out.y);
    step(none, 2080);
    assert(!out.tap && !out.rightTap);
    step(packet({one}), 2100);
    step(packet({{2, 500, 600}}), 2120);
    assert(!out.tap);
    step(none, 2130);
    step(packet({one}), 2140);
    step(packet({{1, 600, 600}}), 2160);
    assert(!out.tap);
    step(packet({one}, true), 2200);
    assert(out.leftDown && out.buttonChanged);
    step(packet({{3, 530, 630}}, true), 2210);
    assert(out.leftDown && !out.buttonChanged && out.x == 72 && out.y == 72);
    step(none, 2220);
    assert(!out.leftDown && out.buttonChanged && !out.tap);

    step(packet({one}), 3000);
    step(packet({{3, 1500, 1700}}), 3500);
    assert(!out.x && !out.y);
    step(none, 3510);
    assert(!out.tap);
    const Frame duplicate = packet({one, one});
    assert(!gestures.process(duplicate.data(), duplicate.size(), 3520, out));
    assert(!gestures.process(none.data(), 51, 3520, out));

    // The gesture layer must preserve motion larger than a signed 8-bit HID axis,
    // including both signs and a held drag.
    step(packet({{3, 0, 2443}}, true), 4000);
    step(packet({{3, 4010, 0}}, true), 4020);
    assert(out.leftDown && out.x == 10022 && out.y == -6105);
    step(packet({{3, 0, 2443}}, true), 4040);
    assert(out.leftDown && out.x == -10020 && out.y == 6103);
    step(packet({{3, 1, 2442}}, true), 4060);
    assert(!out.x && !out.y);
    step(none, 4080);
    assert(out.buttonChanged && !out.leftDown && !out.x && !out.y);

    // Alternating one-count jitter stays within the slack around a fresh landing.
    step(packet({one}), 5000);
    for (int i = 1; i <= 10; ++i) {
        const int noise = (i % 2) ? 1 : -1;
        step(packet({{3, 500 + noise, 600 - noise}}), 5000 + i * 5);
        assert(!out.x && !out.y);
    }
    // Sustained one-count steps accumulate at 2.5x after the one-count slack.
    // Replaying the same motion at a different cadence must preserve travel.
    for (uint32_t interval : {8u, 120u}) {
        gestures.reset();
        step(packet({one}), 6000);
        int x = 0, y = 0;
        for (int i = 1; i <= 9; ++i) {
            step(packet({{3, 500 + i, 600 - i}}), 6000 + i * interval);
            x += out.x;
            y += out.y;
        }
        assert(x == 20 && y == -20);
    }
    std::cout << "Pointer, scroll, taps, physical drag and transition tests passed\n";
}
