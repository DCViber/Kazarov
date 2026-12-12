// A touchpad stands in for the buttons the Vita lacks: touching its left half is L2, its right half R2. Read with the
// pad, each pad read (src/cpp/platform/input.cpp). Based on sycorange's Chronicle Vita port, which used the rear pad.
//
// KZ_VITA_TOUCH picks the pad: front (the screen, the default), back (the rear pad, top half only, so holding the
// Vita presses nothing) or off.

#include <psp2/touch.h>

#include <cstdlib>
#include <string_view>

namespace {

enum class TouchPad { Front, Back, Off };

TouchPad Chosen() {
    const char *setting = std::getenv("KZ_VITA_TOUCH");
    if (setting == nullptr) {
        return TouchPad::Front;
    }
    const std::string_view value{setting};
    return value == "back" ? TouchPad::Back : value == "off" ? TouchPad::Off : TouchPad::Front;
}

} // namespace

extern "C" unsigned VitaTouchButtons() {
    static const TouchPad pad = Chosen();
    if (pad == TouchPad::Off) {
        return 0;
    }
    const SceTouchPortType port = pad == TouchPad::Front ? SCE_TOUCH_PORT_FRONT : SCE_TOUCH_PORT_BACK;
    static bool started = false;
    if (!started) {
        sceTouchSetSamplingState(port, SCE_TOUCH_SAMPLING_STATE_START);
        started = true;
    }
    SceTouchData touch{};
    if (sceTouchPeek(port, &touch, 1) < 1) {
        return 0;
    }
    unsigned buttons = 0;
    for (unsigned i = 0; i < touch.reportNum && i < SCE_TOUCH_MAX_REPORT; i++) {
        // Both panels report x from 0 to 1919; the back panel's y runs from about 108 to 889.
        const int x = touch.report[i].x, y = touch.report[i].y;
        if (pad == TouchPad::Back && y >= 500) {
            continue;
        }
        buttons |= x < 960 ? 0x0001u /* L2 */ : 0x0002u /* R2 */;
    }
    return buttons;
}
