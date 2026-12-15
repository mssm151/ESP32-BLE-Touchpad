#pragma once

#include <stddef.h>
#include <stdint.h>

struct Fa401MouseReport {
    int16_t x = 0, y = 0;
    int8_t wheel = 0, horizontalWheel = 0;
    bool leftDown = false, buttonChanged = false, tap = false, rightTap = false;
};

class Fa401Gestures {
public:
    void reset() { *this = Fa401Gestures{}; }

    // nowMs is monotonic. Call reset() when the input device or host reconnects.
    bool process(const uint8_t *frame, size_t length, uint32_t nowMs, Fa401MouseReport &out,
                 uint8_t gainPercent=100) {
        out = {};
        if (!frame || length < 52 || le16(frame) != 52 || frame[2] != 4 || frame[30] > 5)
            return false;

        Contacts current;
        for (unsigned i = 0; i < frame[30]; ++i) {
            const uint8_t *slot = frame + 3 + 5 * i;
            if (!(slot[0] & 2)) continue;  // Tip off can still be included in Contact Count.
            if (!(slot[0] & 1)) {
                current.untrusted = true;
                continue;
            }
            const uint16_t idBit = uint16_t(1u << (slot[0] >> 4));
            const int x = le16(slot + 1), y = le16(slot + 3);
            if ((current.ids & idBit) || x > 4010 || y > 2443) return false;
            if (current.count < 2) current.points[current.count] = {idBit, x, y};
            current.ids |= idBit;
            current.x += x;
            current.y += y;
            ++current.count;
        }

        out.leftDown = (frame[31] & 1) != 0;
        out.buttonChanged = out.leftDown != leftDown;
        leftDown = out.leftDown;
        const bool gap = previous.count && nowMs - lastFrameMs > 350;
        const bool sameContacts = current.ids == previous.ids && !gap &&
                                  !current.untrusted && !previous.untrusted;
        if (!sameContacts || out.buttonChanged) scrollRemainderX = scrollRemainderY = 0;

        updateTap(current, frame, nowMs, gap, out);

        if (!sameContacts || current.count!=1 || gainPercent!=lastGain) {
            fractionX=fractionY=0;
            lastGain=gainPercent;
        }
        if (current.count == 1) {
            if (sameContacts) {
                out.x = scale(pointerSteps(current.x, pointerX),gainPercent,fractionX);
                out.y = scale(pointerSteps(current.y, pointerY),gainPercent,fractionY);
            } else {
                pointerX = current.x;
                pointerY = current.y;
            }
        } else if (sameContacts && current.count == 2 && !leftDown) {
            // Position sums are twice the centroid. A slot reorder has no effect.
            out.horizontalWheel = scrollSteps(current.x - previous.x, scrollRemainderX);
            // Flip the y sign to match the host's expected scroll direction.
            out.wheel = scrollSteps(current.y - previous.y, scrollRemainderY);
        }
        previous = current;
        lastFrameMs = nowMs;
        return true;
    }

private:
    static int16_t scale(int delta, unsigned percent, int &fraction) {
        const int total=delta*int(percent)+fraction;
        fraction=total%100;
        return int16_t(total/100);
    }
    int fractionX=0, fractionY=0;
    unsigned lastGain=100;
    struct Point {
        uint16_t idBit;
        int x, y;
    };

    struct Contacts {
        Point points[2] = {};
        int x = 0, y = 0;
        uint16_t ids = 0;
        unsigned count = 0;
        bool untrusted = false;
    };

    static int le16(const uint8_t *p) { return int(p[0]) | (int(p[1]) << 8); }

    static bool near(const Point &origin, int x, int y) {
        const int dx = x - origin.x, dy = y - origin.y;
        return dx * dx + dy * dy <= 24 * 24;
    }

    void updateTap(const Contacts &current, const uint8_t *frame, uint32_t nowMs,
                   bool gap, Fa401MouseReport &out) {
        if (!previous.count && !previous.untrusted && current.count) {
            tapCandidate = true;
            tapFingers = 0;
            liftedIds = 0;
            downMs = nowMs;
        }
        const uint32_t age = nowMs - downMs;
        if (current.count > 2 || current.untrusted || leftDown || out.buttonChanged || gap ||
            (current.ids & liftedIds) || age > 400)
            tapCandidate = false;
        if (!tapCandidate) return;

        // If a finger lifts before a second one lands, the replacement cannot
        // form a two-finger tap. Two captures may report the two lifts in turn.
        liftedIds |= previous.ids & ~current.ids;
        for (unsigned i = 0; i < current.count; ++i) {
            const Point &point = current.points[i];
            unsigned j = 0;
            while (j < tapFingers && origin[j].idBit != point.idBit) ++j;
            if (j == tapFingers) {
                if (tapFingers == 2 || liftedIds || age > 175) {
                    tapCandidate = false;
                    return;
                }
                origin[tapFingers++] = point;
            } else if (!near(origin[j], point.x, point.y)) {
                tapCandidate = false;
                return;
            }
        }
        // A lift packet can carry the last coordinate seen by the sensor.
        for (unsigned i = 0; i < frame[30]; ++i) {
            const uint8_t *slot = frame + 3 + 5 * i;
            if ((slot[0] & 3) != 1) continue;
            const uint16_t idBit = uint16_t(1u << (slot[0] >> 4));
            if (!(previous.ids & idBit)) continue;
            const int x = le16(slot + 1), y = le16(slot + 3);
            for (unsigned j = 0; j < tapFingers; ++j) {
                if (origin[j].idBit == idBit && (x > 4010 || y > 2443 || !near(origin[j], x, y)))
                    tapCandidate = false;
            }
        }
        if (!current.count) {
            out.tap = tapCandidate && tapFingers == 1 && age <= 250;
            out.rightTap = tapCandidate && tapFingers == 2;
            tapCandidate = false;
        }
    }

    static int16_t pointerSteps(int raw, int &tracked) {
        // Output every sensor count. A previous ±1 dead zone swallowed slow
        // motion entirely: the pointer only moved once a frame jumped two counts.
        // Half-counts carry across frames so fine motion stays smooth.
        const int delta = (raw * 5) / 2 - (tracked * 5) / 2;
        tracked = raw;
        return int16_t(delta);
    }

    static int8_t scrollSteps(int delta, int &remainder) {
        // delta is the change of the two-contact coordinate sum, i.e. twice the
        // centroid travel. 192 sum-units therefore equal 96 units of centroid.
        constexpr int unitsPerStep = 192;
        const int total = remainder + delta;
        const int whole = total / unitsPerStep;
        remainder = total % unitsPerStep;
        if (whole > 127) return 127;
        if (whole < -127) return -127;
        return int8_t(whole);
    }

    Contacts previous;
    uint32_t lastFrameMs = 0, downMs = 0;
    Point origin[2] = {};
    unsigned tapFingers = 0;
    uint16_t liftedIds = 0;
    int pointerX = 0, pointerY = 0;
    int scrollRemainderX = 0, scrollRemainderY = 0;
    bool tapCandidate = false, leftDown = false;
};
