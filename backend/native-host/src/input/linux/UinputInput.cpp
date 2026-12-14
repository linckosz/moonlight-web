/*
 * MoonlightWeb — native capture & encoding engine.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "UinputInput.h"

#include "../../core/Log.h"
#include "EvdevKeyMap.h"
#include "UinputPen.h"

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace mw::native::input {

static_assert(uinputpen::kEvSyn == EV_SYN && uinputpen::kEvKey == EV_KEY &&
                  uinputpen::kEvAbs == EV_ABS && uinputpen::kSynReport == SYN_REPORT,
              "uinputpen's event types drifted from evdev");
static_assert(uinputpen::kAbsX == ABS_X && uinputpen::kAbsY == ABS_Y &&
                  uinputpen::kAbsPressure == ABS_PRESSURE && uinputpen::kAbsTiltX == ABS_TILT_X &&
                  uinputpen::kAbsTiltY == ABS_TILT_Y,
              "uinputpen's axes drifted from evdev");
static_assert(uinputpen::kBtnToolPen == BTN_TOOL_PEN &&
                  uinputpen::kBtnToolRubber == BTN_TOOL_RUBBER &&
                  uinputpen::kBtnTouch == BTN_TOUCH && uinputpen::kBtnStylus == BTN_STYLUS &&
                  uinputpen::kBtnStylus2 == BTN_STYLUS2,
              "uinputpen's buttons drifted from evdev");
static_assert(uinputtouch::kEvSyn == EV_SYN && uinputtouch::kEvKey == EV_KEY &&
                  uinputtouch::kEvAbs == EV_ABS && uinputtouch::kSynReport == SYN_REPORT,
              "uinputtouch's event types drifted from evdev");
static_assert(uinputtouch::kAbsX == ABS_X && uinputtouch::kAbsY == ABS_Y &&
                  uinputtouch::kAbsMtSlot == ABS_MT_SLOT &&
                  uinputtouch::kAbsMtPositionX == ABS_MT_POSITION_X &&
                  uinputtouch::kAbsMtPositionY == ABS_MT_POSITION_Y &&
                  uinputtouch::kAbsMtToolType == ABS_MT_TOOL_TYPE &&
                  uinputtouch::kAbsMtTrackingId == ABS_MT_TRACKING_ID &&
                  uinputtouch::kAbsMtPressure == ABS_MT_PRESSURE,
              "uinputtouch's axes drifted from evdev");
static_assert(uinputtouch::kBtnTouch == BTN_TOUCH && uinputtouch::kMtToolFinger == MT_TOOL_FINGER &&
                  uinputtouch::kMtToolPalm == MT_TOOL_PALM,
              "uinputtouch's buttons and tools drifted from evdev");
namespace {

// ── The table is a kernel ABI, and this is where that claim is checked ──────
//
// EvdevKeyMap.h writes its codes as literals so it compiles and can be tested
// on a machine with no Linux headers — every machine this engine has been
// developed on. That is only safe because the codes are fixed ABI, so the claim
// is verified here rather than trusted: a sample spanning every group of the
// table is compared against <linux/input-event-codes.h> at compile time.
//
// A drift breaks the Linux build instead of typing the wrong letter on
// somebody's desktop.
static_assert(evdevKeyCode(0x41) == KEY_A, "letters");
static_assert(evdevKeyCode(0x5A) == KEY_Z, "letters");
static_assert(evdevKeyCode(0x30) == KEY_0, "digit row wraps at zero");
static_assert(evdevKeyCode(0x31) == KEY_1, "digit row");
static_assert(evdevKeyCode(0x39) == KEY_9, "digit row");
static_assert(evdevKeyCode(0x70) == KEY_F1, "function row");
static_assert(evdevKeyCode(0x79) == KEY_F10, "function row");
static_assert(evdevKeyCode(0x7B) == KEY_F12, "function row beyond F10");
static_assert(evdevKeyCode(0x60) == KEY_KP0, "numpad is laid out bottom-up");
static_assert(evdevKeyCode(0x69) == KEY_KP9, "numpad");
static_assert(evdevKeyCode(0x0D) == KEY_ENTER, "typewriter keys");
static_assert(evdevKeyCode(0x20) == KEY_SPACE, "typewriter keys");
static_assert(evdevKeyCode(0xDC) == KEY_BACKSLASH, "OEM keys");
static_assert(evdevKeyCode(0xA0) == KEY_LEFTSHIFT, "modifiers, left and right");
static_assert(evdevKeyCode(0xA5) == KEY_RIGHTALT, "modifiers, left and right");
static_assert(evdevKeyCode(0x5B) == KEY_LEFTMETA, "modifiers");
static_assert(evdevKeyCode(0x25) == KEY_LEFT, "arrows");
static_assert(evdevKeyCode(0x28) == KEY_DOWN, "arrows");
static_assert(evdevKeyCode(0x2E) == KEY_DELETE, "the block above the arrows");
static_assert(evdevKeyCode(0x90) == KEY_NUMLOCK, "lock keys");
static_assert(evdevKeyCode(0xE2) == KEY_102ND, "the 102-key extra");

// ── Keyboard diagnostics ────────────────────────────────────────────────────
//
// Only when NativeHost::setKeyboardDiagnostics(true) was called, only on a key
// down. Two verdicts, because a keystroke has two jobs that fail separately:
// Notepad (the character a text field shows) and Game (the physical key a title
// reading raw evdev sees, named by its US label, which is how bindings read).
//
// Unlike Windows there is no round trip to make here. XkbTextMap is built
// FORWARD — it walks the host's own keymap and records what each key produces —
// so a character that came back out of find() is one this layout really types
// at that key. The resolution cannot be wrong; what the line is for is saying
// WHICH key it landed on, which is the half a game cares about.

/// The US label of an evdev key code, found by searching the US table rather
/// than storing a second one that could drift from it.
std::string usKeyLabel(uint16_t code)
{
    for (int vk = 0x08; vk <= 0xFE; ++vk) {
        if (evdevKeyCode(vk) != code) continue;
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z'))
            return std::string(1, static_cast<char>(vk));
        switch (vk) {
        case 0x20: return "Space";
        case 0x0D: return "Enter";
        case 0x09: return "Tab";
        case 0x08: return "Backspace";
        case 0xBA: return ";";
        case 0xBB: return "=";
        case 0xBC: return ",";
        case 0xBD: return "-";
        case 0xBE: return ".";
        case 0xBF: return "/";
        case 0xC0: return "`";
        case 0xDB: return "[";
        case 0xDC: return "\\";
        case 0xDD: return "]";
        case 0xDE: return "'";
        case 0xE2: return "ISO <>";
        default: break;
        }
        break;
    }
    return "evdev " + std::to_string(code);
}

/// The modifier keys a stroke holds, spelled out. AltGr is named apart from Alt
/// because on the layouts this feature exists for it is a different key with a
/// different job.
std::string modifierText(const uint16_t mods[2])
{
    std::string out;
    for (int i = 0; i < 2; ++i) {
        switch (mods[i]) {
        case 0: continue;
        case KEY_LEFTSHIFT:
        case KEY_RIGHTSHIFT: out += "+Shift"; break;
        case KEY_RIGHTALT: out += "+AltGr"; break;
        case KEY_LEFTALT: out += "+Alt"; break;
        case KEY_LEFTCTRL:
        case KEY_RIGHTCTRL: out += "+Ctrl"; break;
        default: out += "+evdev " + std::to_string(mods[i]); break;
        }
    }
    return out;
}

/// One code point as UTF-8, for a log line.
std::string encodeUtf8(char32_t cp)
{
    std::string out;
    const uint32_t value = static_cast<uint32_t>(cp);
    if (value < 0x80) {
        out += static_cast<char>(value);
    } else if (value < 0x800) {
        out += static_cast<char>(0xC0 | (value >> 6));
        out += static_cast<char>(0x80 | (value & 0x3F));
    } else if (value < 0x10000) {
        out += static_cast<char>(0xE0 | (value >> 12));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (value & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (value >> 18));
        out += static_cast<char>(0x80 | ((value >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (value & 0x3F));
    }
    return out;
}

/// The browser's button numbering (1 left, 2 middle, 3 right, 4/5 side) to
/// evdev's. Not contiguous and not in the same order, which is exactly the kind
/// of thing that silently swaps middle-click and right-click.
uint16_t buttonCode(int button)
{
    switch (button) {
    case 1: return BTN_LEFT;
    case 2: return BTN_MIDDLE;
    case 3: return BTN_RIGHT;
    case 4: return BTN_SIDE;
    case 5: return BTN_EXTRA;
    default: return 0;
    }
}

/// The absolute pointer's coordinate space. 0..32767 is the tablet convention,
/// and using a fixed range rather than the display's pixels means a resolution
/// change does not need the device recreated.
constexpr int32_t kAbsMax = 32767;

int64_t steadyNowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string errnoText()
{
    char buffer[128] = {};
#if defined(__GLIBC__) && defined(_GNU_SOURCE)
    return strerror_r(errno, buffer, sizeof(buffer));
#else
    ::strerror_r(errno, buffer, sizeof(buffer));
    return buffer;
#endif
}

} // namespace

UinputInput::~UinputInput()
{
    stop();
}

bool UinputInput::createDevice(bool absolute, int& fd, std::string& error)
{
    fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        error = "cannot open /dev/uinput (" + errnoText() +
                "). The packaged install ships a udev rule that grants it; a host running from a "
                "tarball needs one, or to run as root.";
        return false;
    }

    if (absolute) {
        ::ioctl(fd, UI_SET_EVBIT, EV_ABS);
        ::ioctl(fd, UI_SET_ABSBIT, ABS_X);
        ::ioctl(fd, UI_SET_ABSBIT, ABS_Y);
        // Buttons on the absolute device too: a compositor that follows the
        // pointer here must be able to see the click that goes with it.
        ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
        for (uint16_t b : {BTN_LEFT, BTN_MIDDLE, BTN_RIGHT, BTN_SIDE, BTN_EXTRA})
            ::ioctl(fd, UI_SET_KEYBIT, b);
    } else {
        ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
        // Every key the map can produce. Announcing the whole KEY_ range would
        // also work and would have the device claim keys it can never send.
        for (int vk = 0; vk <= 0xFF; ++vk) {
            const uint16_t code = evdevKeyCode(vk);
            if (code != 0) ::ioctl(fd, UI_SET_KEYBIT, code);
        }
        for (uint16_t b : {BTN_LEFT, BTN_MIDDLE, BTN_RIGHT, BTN_SIDE, BTN_EXTRA})
            ::ioctl(fd, UI_SET_KEYBIT, b);

        ::ioctl(fd, UI_SET_EVBIT, EV_REL);
        ::ioctl(fd, UI_SET_RELBIT, REL_X);
        ::ioctl(fd, UI_SET_RELBIT, REL_Y);
        ::ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
        ::ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);
    }

    uinput_setup setup = {};
    setup.id.bustype = BUS_VIRTUAL;
    // Not a real vendor/product pair: nothing should recognise these as
    // hardware, and a made-up VID/PID is how a device announces that.
    setup.id.vendor = 0x1D6B;  // Linux Foundation
    setup.id.product = 0x0104; // arbitrary, distinct from the gamepad's
    setup.id.version = 1;
    std::snprintf(setup.name, sizeof(setup.name), "%s",
                  absolute ? "MoonlightWeb Pointer" : "MoonlightWeb Keyboard");

    if (absolute) {
        uinput_abs_setup abs = {};
        abs.absinfo.minimum = 0;
        abs.absinfo.maximum = kAbsMax;
        abs.code = ABS_X;
        ::ioctl(fd, UI_ABS_SETUP, &abs);
        abs.code = ABS_Y;
        ::ioctl(fd, UI_ABS_SETUP, &abs);
    }

    if (::ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ::ioctl(fd, UI_DEV_CREATE) < 0) {
        error = "the kernel refused the virtual input device (" + errnoText() + ")";
        ::close(fd);
        fd = -1;
        return false;
    }
    return true;
}

bool UinputInput::createPenDevice(int& fd, std::string& error)
{
    fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        error = "cannot open /dev/uinput (" + errnoText() + ")";
        return false;
    }
    // A pen tablet as libinput knows one: the tool, its tip, its two barrel
    // buttons, and its position, pressure and tilt. No INPUT_PROP_DIRECT:
    // a screen tablet is tied to one monitor of the desktop's choosing.
    ::ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_POINTER);
    ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (uint16_t b : {BTN_TOOL_PEN, BTN_TOOL_RUBBER, BTN_TOUCH, BTN_STYLUS, BTN_STYLUS2})
        ::ioctl(fd, UI_SET_KEYBIT, b);
    ::ioctl(fd, UI_SET_EVBIT, EV_ABS);
    for (uint16_t a : {ABS_X, ABS_Y, ABS_PRESSURE, ABS_TILT_X, ABS_TILT_Y})
        ::ioctl(fd, UI_SET_ABSBIT, a);

    uinput_setup setup = {};
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor = 0x1D6B;  // the same made-up pair as the other devices
    setup.id.product = 0x0104; // see createDevice()
    setup.id.version = 1;
    std::snprintf(setup.name, sizeof(setup.name), "%s", "MoonlightWeb Pen");

    const auto axis = [fd](uint16_t code, int32_t min, int32_t max, int32_t resolution) {
        uinput_abs_setup abs = {};
        abs.code = code;
        abs.absinfo.minimum = min;
        abs.absinfo.maximum = max;
        abs.absinfo.resolution = resolution;
        ::ioctl(fd, UI_ABS_SETUP, &abs);
    };
    // Position and pressure have no physical size to give; libinput wants
    // a resolution all the same, and any one works for a tablet mapped onto
    // the screen.
    axis(ABS_X, 0, uinputpen::kPosMax, 100);
    axis(ABS_Y, 0, uinputpen::kPosMax, 100);
    axis(ABS_PRESSURE, 0, uinputpen::kPressureMax, 0);
    axis(ABS_TILT_X, uinputpen::kTiltMin, uinputpen::kTiltMax, uinputpen::kTiltResolution);
    axis(ABS_TILT_Y, uinputpen::kTiltMin, uinputpen::kTiltMax, uinputpen::kTiltResolution);

    if (::ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ::ioctl(fd, UI_DEV_CREATE) < 0) {
        error = "the kernel refused the virtual pen (" + errnoText() + ")";
        ::close(fd);
        fd = -1;
        return false;
    }
    return true;
}

bool UinputInput::createTouchDevice(int& fd, std::string& error)
{
    fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        error = "cannot open /dev/uinput (" + errnoText() + ")";
        return false;
    }
    // A multi-touch screen as the kernel's type B protocol has one: ten
    // slots, each with its tracking id, position, tool and pressure, plus
    // the single-touch axes and BTN_TOUCH that go with them. Direct: the
    // contacts land where they are on the screen, not as a touchpad's.
    ::ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);
    ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ::ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
    ::ioctl(fd, UI_SET_EVBIT, EV_ABS);
    for (uint16_t a : {ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_POSITION_X, ABS_MT_POSITION_Y,
                       ABS_MT_TOOL_TYPE, ABS_MT_TRACKING_ID, ABS_MT_PRESSURE})
        ::ioctl(fd, UI_SET_ABSBIT, a);

    uinput_setup setup = {};
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor = 0x1D6B;  // the same made-up pair as the other devices
    setup.id.product = 0x0104; // see createDevice()
    setup.id.version = 1;
    std::snprintf(setup.name, sizeof(setup.name), "%s", "MoonlightWeb Touch");

    const auto axis = [fd](uint16_t code, int32_t min, int32_t max, int32_t resolution) {
        uinput_abs_setup abs = {};
        abs.code = code;
        abs.absinfo.minimum = min;
        abs.absinfo.maximum = max;
        abs.absinfo.resolution = resolution;
        ::ioctl(fd, UI_ABS_SETUP, &abs);
    };
    // As the pen's: no physical size to give, a resolution all the same.
    axis(ABS_X, 0, uinputtouch::kPosMax, 100);
    axis(ABS_Y, 0, uinputtouch::kPosMax, 100);
    axis(ABS_MT_POSITION_X, 0, uinputtouch::kPosMax, 100);
    axis(ABS_MT_POSITION_Y, 0, uinputtouch::kPosMax, 100);
    axis(ABS_MT_SLOT, 0, uinputtouch::kSlots - 1, 0);
    axis(ABS_MT_TRACKING_ID, 0, uinputtouch::kTrackingIdMax, 0);
    axis(ABS_MT_TOOL_TYPE, 0, MT_TOOL_MAX, 0);
    axis(ABS_MT_PRESSURE, 0, uinputtouch::kPressureMax, 0);

    if (::ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ::ioctl(fd, UI_DEV_CREATE) < 0) {
        error = "the kernel refused the virtual touch screen (" + errnoText() + ")";
        ::close(fd);
        fd = -1;
        return false;
    }
    return true;
}

bool UinputInput::takesTouch()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Touch >= 0 && oneScreenLocked();
}

bool UinputInput::oneScreenLocked() const
{
    return uinputtouch::oneScreen(m_Screens, m_RectLeft, m_RectTop, m_RectWidth, m_RectHeight,
                                  m_DeskLeft, m_DeskTop, m_DeskWidth, m_DeskHeight);
}

void UinputInput::setScreenCount(int count)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    // A screen added or taken away under fingers still down (setDisplayRect).
    if (count != m_Screens) releaseTouchLocked();
    m_Screens = count;
}

void UinputInput::emitTouchFrame(const TouchFrame& frame)
{
    if (m_Touch < 0) return;
    for (const uinputtouch::Event& e : uinputtouch::events(m_TouchState, frame))
        emit(m_Touch, e.type, e.code, e.value);
}

void UinputInput::injectTouchLocked(const InputEvent& event)
{
    if (m_Touch < 0) return;
    // No window gate on Linux, as for the mouse and the pen (injectPenLocked).
    // What is checked at every finger that goes down or moves is the layout:
    // a desktop that grew a second monitor since the page was told it may
    // touch would put the contacts on a screen of the compositor's choosing.
    // The first refusal cancels every contact, and the event is counted.
    bool layoutRefused = false;
    const TouchTrack::Gate gate = [this, &layoutRefused](const InputEvent::TouchPoint&) {
        if (oneScreenLocked()) return true;
        layoutRefused = true;
        return false;
    };
    const TouchFrame frame = m_TouchTrack.apply(event, gate);
    if (layoutRefused) ++m_TouchDropped;
    emitTouchFrame(frame);
}

void UinputInput::releaseTouchLocked()
{
    emitTouchFrame(m_TouchTrack.cancelAll());
}

bool UinputInput::takesPen()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Pen >= 0;
}

void UinputInput::penPosition(const InputEvent& step, int32_t& absX, int32_t& absY) const
{
    // As the absolute pointer: onto the display, origin included, then onto
    // the desktop the compositor stretches the device across.
    const int deskLeft = m_DeskWidth > 1 ? m_DeskLeft : m_RectLeft;
    const int deskTop = m_DeskHeight > 1 ? m_DeskTop : m_RectTop;
    const int deskRight = m_DeskWidth > 1 ? m_DeskLeft + m_DeskWidth : m_RectLeft + m_RectWidth;
    const int deskBottom = m_DeskHeight > 1 ? m_DeskTop + m_DeskHeight : m_RectTop + m_RectHeight;
    int onDeskX = 0;
    int onDeskY = 0;
    int x = 0;
    int y = 0;
    if (penPointOnDisplay(m_RectLeft, m_RectTop, m_RectLeft + m_RectWidth, m_RectTop + m_RectHeight,
                          step.penX, step.penY, onDeskX, onDeskY) &&
        desktopToAbsoluteRange(deskLeft, deskTop, deskRight, deskBottom, onDeskX, onDeskY,
                               uinputpen::kPosMax, x, y)) {
        absX = x;
        absY = y;
        return;
    }
    // No rectangle yet: the device's own space, as the absolute pointer does.
    const float fx = std::isfinite(step.penX) ? step.penX : 0.0f;
    const float fy = std::isfinite(step.penY) ? step.penY : 0.0f;
    absX = static_cast<int32_t>((fx < 0.0f ? 0.0f : (fx > 1.0f ? 1.0f : fx)) * uinputpen::kPosMax);
    absY = static_cast<int32_t>((fy < 0.0f ? 0.0f : (fy > 1.0f ? 1.0f : fy)) * uinputpen::kPosMax);
}

void UinputInput::injectPenLocked(const InputEvent& event)
{
    if (m_Pen < 0) return;
    // No gate on Linux: nothing here stands between a viewer and a window,
    // for the mouse either. A gate added to this sink one day holds the pen
    // back too, at every event, hover included, as Win32Input does.
    for (const InputEvent& step : m_PenTrack.apply(event, true)) {
        int32_t x = 0;
        int32_t y = 0;
        penPosition(step, x, y);
        for (const uinputpen::Event& e : uinputpen::events(m_PenState, step, x, y))
            emit(m_Pen, e.type, e.code, e.value);
    }
}

void UinputInput::releasePenLocked()
{
    const std::vector<InputEvent> lift = m_PenTrack.release();
    if (m_Pen < 0) return;
    for (const InputEvent& step : lift) {
        int32_t x = 0;
        int32_t y = 0;
        penPosition(step, x, y);
        for (const uinputpen::Event& e : uinputpen::events(m_PenState, step, x, y))
            emit(m_Pen, e.type, e.code, e.value);
    }
}

bool UinputInput::start(std::string& error)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_Keyboard >= 0) return true;

    if (!createDevice(false, m_Keyboard, error)) return false;
    if (!createDevice(true, m_Absolute, error)) {
        ::ioctl(m_Keyboard, UI_DEV_DESTROY);
        ::close(m_Keyboard);
        m_Keyboard = -1;
        return false;
    }

    // The pen, best effort too: a kernel that refuses it leaves keyboard and
    // pointer as they were, and the page keeps its pen as the mouse.
    {
        m_PenTrack = PenTrack{};
        m_PenState = uinputpen::State{};
        std::string why;
        if (createPenDevice(m_Pen, why))
            log::info("[native] input: uinput pen created");
        else
            log::info("[native] input: no pen: " + why);
    }

    // The touch screen, best effort like the pen: a kernel that refuses it
    // leaves the rest as it was, and the page keeps its fingers as the mouse.
    // It reaches what the compositor shows, as the pointer above does, the
    // lock screen included: no more than the mouse already reaches.
    {
        m_TouchTrack = TouchTrack{};
        m_TouchState = uinputtouch::State{};
        m_TouchDropped = 0;
        std::string why;
        if (createTouchDevice(m_Touch, why))
            log::info("[native] input: uinput touch screen created");
        else
            log::info("[native] input: no touch screen: " + why);
    }

    // Best effort, and never a reason to fail: without it relative motion is
    // exactly what it was before, which is right on the single-screen hosts
    // that are the common case.
    m_X11.open();
    m_Recentre.reset();

    // GNOME reverses the wheel of every mouse when its natural scrolling is on,
    // ours included: read the switch, off the session's path. See GnomeNaturalScroll.
    m_NaturalScroll.start();

    log::info("[native] input: uinput keyboard and pointer created");
    return true;
}

void UinputInput::stop()
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    // Lift everything still held BEFORE the devices go: a key released after
    // its device is destroyed is a key that stays down for the user.
    if (m_Keyboard >= 0) {
        for (uint16_t code : m_HeldKeys)
            emit(m_Keyboard, EV_KEY, code, 0);
        for (uint16_t code : m_HeldButtons)
            emit(m_Keyboard, EV_KEY, code, 0);
        if (!m_HeldKeys.empty() || !m_HeldButtons.empty()) emitSyn(m_Keyboard);
    }
    m_HeldKeys.clear();
    m_HeldButtons.clear();
    // The pen too, before its device goes: up, then out of range.
    releasePenLocked();
    if (m_PenTrack.rejected())
        log::info("[native] input: " + std::to_string(m_PenTrack.rejected()) +
                  " pen event(s) refused");
    // The fingers too, before their device goes: each contact cancelled.
    // Counts only: where they were is nobody's business in a log.
    releaseTouchLocked();
    if (m_Touch >= 0 && (m_TouchTrack.rejected() || m_TouchDropped))
        log::info("[native] input: our touch screen let go: " +
                  std::to_string(m_TouchTrack.rejected()) + " touch event(s) refused, " +
                  std::to_string(m_TouchDropped) + " dropped with more than one screen");

    for (int* fd : {&m_Keyboard, &m_Absolute, &m_Pen, &m_Touch}) {
        if (*fd < 0) continue;
        ::ioctl(*fd, UI_DEV_DESTROY);
        ::close(*fd);
        *fd = -1;
    }

    m_NaturalScroll.stop();
    m_X11.close();
    m_WarpLogged = false;
}

void UinputInput::emit(int fd, uint16_t type, uint16_t code, int32_t value)
{
    if (fd < 0) return;
    input_event event = {};
    event.type = type;
    event.code = code;
    event.value = value;
    // Timestamps are the kernel's to fill; writing our own is ignored.
    const ssize_t written = ::write(fd, &event, sizeof(event));
    (void)written; // a full pipe drops the event, which is not worth a log line
}

void UinputInput::emitSyn(int fd)
{
    emit(fd, EV_SYN, SYN_REPORT, 0);
}

void UinputInput::injectKey(const InputEvent& event, bool down)
{
    const uint16_t code = evdevKeyCode(event.keyCode);
    if (code == 0) return;
    emit(m_Keyboard, EV_KEY, code, down ? 1 : 0);
    emitSyn(m_Keyboard);
    if (down)
        m_HeldKeys.insert(code);
    else
        m_HeldKeys.erase(code);

    if (down && keyboardDiagnostics() && ensureTextMap()) {
        // Positional path: the key's US position went out and the host's layout
        // decides. What it decided is what the viewer wants to know when the
        // wrong character appears. No verdict — there is no client character
        // here to check it against; the transport's line for the same keystroke
        // carries that, and the two read together.
        const char32_t cp = m_TextMap.characterAt(code);
        if (cp != 0)
            log::info(
                "[KBD] host position evdev " + std::to_string(code) + " (US '" + usKeyLabel(code) +
                "') -> " + m_TextMap.description() + " types '" + encodeUtf8(cp) +
                "' | Notepad: no client character to check against | Game: OK real key, US '" +
                usKeyLabel(code) + "'");
    }
}

void UinputInput::injectButton(const InputEvent& event, bool down)
{
    const uint16_t code = buttonCode(event.button);
    if (code == 0) return;
    const int64_t startUs = m_ClickTrace && down ? steadyNowUs() : 0;
    emit(m_Keyboard, EV_KEY, code, down ? 1 : 0);
    emitSyn(m_Keyboard);
    if (startUs) m_ClickTrace->press(0, startUs, steadyNowUs());
    if (down)
        m_HeldButtons.insert(code);
    else
        m_HeldButtons.erase(code);
}

bool UinputInput::ensureTextMap()
{
    // The map is built on the first character ever typed, not at start(): a
    // viewer on a desktop browser whose layout matches ours sends key positions
    // and never comes through here, and there is no reason to compile
    // somebody's keymap for them.
    if (!m_TextMapTried) {
        m_TextMapTried = true;
        if (m_TextMap.open())
            log::info("[native] input: typing text with the host layout " +
                      m_TextMap.description() + ", " + std::to_string(m_TextMap.size()) +
                      " characters reachable");
    }
    return m_TextMap.isOpen();
}

void UinputInput::injectChar(const std::string& utf8, bool down, bool altGraph)
{
    if (utf8.empty() || !ensureTextMap()) return;

    std::vector<char32_t> points;
    decodeUtf8(utf8, points);
    if (points.size() != 1) return;

    XkbStroke strokes[2];
    int strokeCount = 0;
    if (!m_TextMap.find(points[0], strokes, strokeCount)) {
        if (!m_UntypableLogged) {
            m_UntypableLogged = true;
            log::info("[native] input: U+" + std::to_string(static_cast<uint32_t>(points[0])) +
                      " has no key on the host layout " + m_TextMap.description() +
                      " — characters this layout cannot type are dropped");
        }
        if (down && keyboardDiagnostics())
            log::warning("[KBD] host '" + utf8 + "' -> no key on " + m_TextMap.description() +
                         " | Notepad: KO dropped | Game: KO nothing was pressed");
        return;
    }
    // A dead-key character is two taps that must follow each other; there is no
    // single key to hold down for it. Type it whole on the press and let the
    // release do nothing — an accented letter is never a movement key.
    if (strokeCount != 1) {
        if (down) {
            injectText(utf8);
            if (keyboardDiagnostics())
                log::warning("[KBD] host '" + utf8 + "' -> dead key then base key on " +
                             m_TextMap.description() +
                             " | Notepad: OK | Game: KO two taps, no single key held");
        }
        return;
    }

    const XkbStroke& stroke = strokes[0];
    // The stroke's modifiers are the LEVEL modifiers the character needs on
    // THIS layout — Shift, and AltGr, which is Right Alt here. They are the
    // layout's decision, not the viewer's hand's: the viewer pressed Shift for
    // their own layout, where "1" on AZERTY is Shift+&, and on a US host that
    // character wants no Shift at all. Left in place, the viewer's Shift turned
    // every AZERTY digit into a US symbol. So a level modifier the viewer holds
    // and the stroke does not need is lifted around the key and put back after,
    // if the viewer still holds it then — m_HeldKeys knows, because nothing
    // pressed here is recorded in it. Ctrl and Left Alt are chords and stay.
    // The stroke's own key goes inside all of it: pressed after the modifiers
    // are set up, released before they are put back.
    const auto wants = [&stroke](uint16_t mod) {
        return stroke.mods[0] == mod || stroke.mods[1] == mod;
    };
    uint16_t lift[5] = {0, 0, 0, 0, 0}; // held by the viewer, unwanted by the stroke
    int lifts = 0;
    if (!wants(KEY_LEFTSHIFT)) {
        if (m_HeldKeys.count(KEY_LEFTSHIFT)) lift[lifts++] = KEY_LEFTSHIFT;
        if (m_HeldKeys.count(KEY_RIGHTSHIFT)) lift[lifts++] = KEY_RIGHTSHIFT;
    }
    if (!wants(KEY_RIGHTALT) && m_HeldKeys.count(KEY_RIGHTALT)) lift[lifts++] = KEY_RIGHTALT;
    // AltGr, or a Mac's Option, composed this character on the client: the
    // viewer's Alt, and the Ctrl a Windows AltGr comes with, are a level
    // here, not the chord a left Alt or a Ctrl otherwise is.
    if (altGraph && !wants(KEY_LEFTALT) && m_HeldKeys.count(KEY_LEFTALT))
        lift[lifts++] = KEY_LEFTALT;
    if (altGraph && !wants(KEY_LEFTCTRL) && m_HeldKeys.count(KEY_LEFTCTRL))
        lift[lifts++] = KEY_LEFTCTRL;

    uint16_t mine[2] = {0, 0}; // wanted by the stroke, not held by the viewer
    int count = 0;
    for (uint16_t mod : stroke.mods) {
        if (mod == 0 || m_HeldKeys.count(mod)) continue;
        mine[count++] = mod;
    }

    if (down) {
        for (int i = 0; i < lifts; ++i)
            emit(m_Keyboard, EV_KEY, lift[i], 0);
        for (int i = 0; i < count; ++i)
            emit(m_Keyboard, EV_KEY, mine[i], 1);
        if (lifts + count > 0) emitSyn(m_Keyboard);
        emit(m_Keyboard, EV_KEY, stroke.code, 1);
        emitSyn(m_Keyboard);
        m_HeldKeys.insert(stroke.code);

        if (keyboardDiagnostics()) {
            // No round trip to make: XkbTextMap is built by walking the host's
            // own keymap and recording what each key produces, so a character
            // that came back out of find() is one this layout really types
            // there. The line's job is naming the key it landed on.
            const std::string label = usKeyLabel(stroke.code);
            log::info("[KBD] host '" + utf8 + "' -> evdev " + std::to_string(stroke.code) +
                      modifierText(stroke.mods) + " on " + m_TextMap.description() +
                      " | Notepad: OK | Game: OK real key, US '" + label + "'");
        }
    } else {
        emit(m_Keyboard, EV_KEY, stroke.code, 0);
        emitSyn(m_Keyboard);
        m_HeldKeys.erase(stroke.code);
        for (int i = count - 1; i >= 0; --i)
            emit(m_Keyboard, EV_KEY, mine[i], 0);
        // `lift` was computed from what the viewer holds NOW, so a Shift they
        // let go of during the press is not put back under their fingers.
        for (int i = lifts - 1; i >= 0; --i)
            emit(m_Keyboard, EV_KEY, lift[i], 1);
        if (lifts + count > 0) emitSyn(m_Keyboard);
    }
}

void UinputInput::injectText(const std::string& utf8)
{
    if (utf8.empty() || !ensureTextMap()) return;

    std::vector<char32_t> points;
    decodeUtf8(utf8, points);

    for (char32_t cp : points) {
        // One stroke for a character with a key of its own, two when it is built
        // from a dead key — and the second is typed only because the first was.
        XkbStroke strokes[2];
        int strokeCount = 0;
        if (!m_TextMap.find(cp, strokes, strokeCount)) {
            if (!m_UntypableLogged) {
                m_UntypableLogged = true;
                log::info("[native] input: U+" + std::to_string(static_cast<uint32_t>(cp)) +
                          " has no key on the host layout " + m_TextMap.description() +
                          " — characters this layout cannot type are dropped");
            }
            continue;
        }

        for (int s = 0; s < strokeCount; ++s) {
            const XkbStroke& stroke = strokes[s];

            // Only the modifiers the viewer is not already holding, and only
            // those are released afterwards: a Shift latched on the client's
            // toolbar must still be down when this returns, or the next key
            // would come out lower case. The held set is the one stop() lifts,
            // so nothing pressed here is left behind by a session that ends
            // mid-word.
            uint16_t pressed[2] = {0, 0};
            int count = 0;
            for (uint16_t mod : stroke.mods) {
                if (mod == 0 || m_HeldKeys.count(mod)) continue;
                emit(m_Keyboard, EV_KEY, mod, 1);
                pressed[count++] = mod;
            }
            if (count > 0) emitSyn(m_Keyboard);

            emit(m_Keyboard, EV_KEY, stroke.code, 1);
            emitSyn(m_Keyboard);
            emit(m_Keyboard, EV_KEY, stroke.code, 0);
            emitSyn(m_Keyboard);

            for (int i = count - 1; i >= 0; --i)
                emit(m_Keyboard, EV_KEY, pressed[i], 0);
            if (count > 0) emitSyn(m_Keyboard);
        }
    }
}

void UinputInput::setDisplayRect(int left, int top, int right, int bottom)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    // A display that moved or changed size under fingers still down: the
    // contacts no longer mean where they were, so each is cancelled and
    // stays dead until the page lifts it (TouchTrack).
    if (left != m_RectLeft || top != m_RectTop || right - left != m_RectWidth ||
        bottom - top != m_RectHeight)
        releaseTouchLocked();
    m_RectLeft = left;
    m_RectTop = top;
    m_RectWidth = right - left;
    m_RectHeight = bottom - top;
    // A spot the pointer kept returning to on the old rectangle means nothing
    // on the new one, and only a spot on this one (in desktop coordinates,
    // which is what the X pointer reports) can be learnt from now on.
    m_Recentre.setDisplay(left, top, right, bottom);
}

void UinputInput::setDesktopRect(int left, int top, int right, int bottom)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    // The desktop too (setDisplayRect): a second screen added or taken away.
    if (left != m_DeskLeft || top != m_DeskTop || right - left != m_DeskWidth ||
        bottom - top != m_DeskHeight)
        releaseTouchLocked();
    m_DeskLeft = left;
    m_DeskTop = top;
    m_DeskWidth = right - left;
    m_DeskHeight = bottom - top;
}

void UinputInput::bringPointerOntoDisplay()
{
    // The caller holds m_Mutex, which is also what serialises Xlib here.
    if (!m_X11.isOpen() || m_RectWidth <= 0 || m_RectHeight <= 0) return;

    int x = 0;
    int y = 0;
    if (!m_X11.position(x, y)) return;

    // The rectangle comes from KMS and the position from X. They agree on any
    // ordinary desktop, where the X root is laid out over the same CRTCs — and
    // where they do not agree, the worst case is a pointer parked on an edge
    // rather than a pointer lost off-screen.
    int warpX = 0;
    int warpY = 0;
    if (!clampIntoRect(m_RectLeft, m_RectTop, m_RectLeft + m_RectWidth, m_RectTop + m_RectHeight, x,
                       y, warpX, warpY))
        return;

    if (!m_X11.warp(warpX, warpY)) return;

    const std::string where = "pointer was at " + std::to_string(x) + "," + std::to_string(y) +
                              ", off the captured display — brought back to " +
                              std::to_string(warpX) + "," + std::to_string(warpY);
    // Once at info, then quietly: see m_WarpLogged.
    if (!m_WarpLogged) {
        m_WarpLogged = true;
        log::info("[native] input: " + where);
    } else {
        log::debug("[native] input: " + where);
    }
}

void UinputInput::inject(const InputEvent& event)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_Keyboard < 0) return;

    using Type = InputEvent::Type;
    switch (event.type) {
    case Type::KeyDown: injectKey(event, true); break;
    case Type::KeyUp: injectKey(event, false); break;
    // A chord of the touch keyboard's bar keeps its US position here, as it
    // always went: the Windows host alone resolves it by its character.
    case Type::CharDown:
        if (event.chord)
            injectKey(event, true);
        else
            injectChar(event.text, true, event.altGraph);
        break;
    case Type::CharUp:
        if (event.chord)
            injectKey(event, false);
        else
            injectChar(event.text, false, event.altGraph);
        break;
    case Type::Utf8Text: injectText(event.text); break;
    case Type::MouseButtonDown: injectButton(event, true); break;
    case Type::MouseButtonUp: injectButton(event, false); break;

    case Type::MouseMoveRelative:
        // A delta moves the pointer from wherever it IS, and on a multi-monitor
        // host that may be a screen the viewer is not looking at — where they
        // can swipe forever without the cursor ever coming into view. So it is
        // brought home first, and the delta applied from there.
        //
        // Only when a delta arrives, never at session start: opening a stream
        // should not touch the host's mouse until the viewer moves it.
        if (event.deltaX != 0 || event.deltaY != 0) bringPointerOntoDisplay();
        if (event.deltaX != 0) emit(m_Keyboard, EV_REL, REL_X, event.deltaX);
        if (event.deltaY != 0) emit(m_Keyboard, EV_REL, REL_Y, event.deltaY);
        if (event.deltaX != 0 || event.deltaY != 0) emitSyn(m_Keyboard);
        break;

    case Type::MouseMoveAbsolute: {
        if (m_Absolute < 0) break;
        // The client sends a position inside a reference surface of its own
        // size, so a resolution change costs nothing here; the rectangle is
        // consulted for the reference only as a fallback.
        const int refW = event.referenceWidth > 0 ? event.referenceWidth : m_RectWidth;
        const int refH = event.referenceHeight > 0 ? event.referenceHeight : m_RectHeight;
        if (refW <= 0 || refH <= 0) break;

        // Onto the display, origin included, then onto the desktop the
        // compositor stretches this device across — see the rectangles in the
        // header. An unknown desktop is a host with one monitor, where the
        // display IS the desktop.
        const int deskLeft = m_DeskWidth > 1 ? m_DeskLeft : m_RectLeft;
        const int deskTop = m_DeskHeight > 1 ? m_DeskTop : m_RectTop;
        const int deskRight = m_DeskWidth > 1 ? m_DeskLeft + m_DeskWidth : m_RectLeft + m_RectWidth;
        const int deskBottom =
            m_DeskHeight > 1 ? m_DeskTop + m_DeskHeight : m_RectTop + m_RectHeight;

        int onDeskX = 0;
        int onDeskY = 0;
        int x = 0;
        int y = 0;
        const bool mapped = displayPointToDesktop(m_RectLeft, m_RectTop, m_RectLeft + m_RectWidth,
                                                  m_RectTop + m_RectHeight, event.positionX,
                                                  event.positionY, refW, refH, onDeskX, onDeskY) &&
                            desktopToAbsoluteRange(deskLeft, deskTop, deskRight, deskBottom,
                                                   onDeskX, onDeskY, kAbsMax, x, y);
        if (!mapped) {
            // No rectangle at all yet — before the first setDisplayRect, or a
            // capture that reported nothing. Aim at the device's own space and
            // let the compositor place it: wrong on a second monitor, but the
            // alternative is a pointer that does not move at all.
            const int64_t rawX = (static_cast<int64_t>(event.positionX) * kAbsMax) / refW;
            const int64_t rawY = (static_cast<int64_t>(event.positionY) * kAbsMax) / refH;
            x = static_cast<int>(rawX < 0 ? 0 : (rawX > kAbsMax ? kAbsMax : rawX));
            y = static_cast<int>(rawY < 0 ? 0 : (rawY > kAbsMax ? kAbsMax : rawY));
        }

        // A game that keeps warping the pointer to the middle of its window
        // reads the mouse as the distance from there — placing the client's
        // position would hand it half a screen per frame. Found by looking
        // where the pointer is before each placement (X11 only: Wayland will
        // not say, and the detector then never decides); see RecentreDetector
        // for the whole argument. From then on the client's motion goes in as
        // deltas on the relative device, exactly as gaming mode would send
        // them, until the game lets the pointer be.
        if (mapped) {
            int hereX = 0;
            int hereY = 0;
            const bool haveHere = m_X11.isOpen() && m_X11.position(hereX, hereY);
            const RecentreDetector::Verdict verdict =
                m_Recentre.observe(haveHere, hereX, hereY, onDeskX, onDeskY, steadyNowUs());
            if (verdict.changed) {
                if (verdict.relative)
                    log::info(RecentreDetector::enteredMessage(m_Recentre.anchorX(),
                                                               m_Recentre.anchorY()));
                else
                    log::info(RecentreDetector::leftMessage());
            }
            if (verdict.relative) {
                // A pointer that re-enters the picture far from where it left
                // is a jump the viewer did not make: no game should turn on it.
                if (RecentreDetector::isReentryJump(verdict.deltaX, verdict.deltaY, m_RectWidth))
                    break;
                if (verdict.deltaX == 0 && verdict.deltaY == 0) break;
                emit(m_Keyboard, EV_REL, REL_X, static_cast<int32_t>(verdict.deltaX));
                emit(m_Keyboard, EV_REL, REL_Y, static_cast<int32_t>(verdict.deltaY));
                emitSyn(m_Keyboard);
                break;
            }
        }

        emit(m_Absolute, EV_ABS, ABS_X, static_cast<int32_t>(x));
        emit(m_Absolute, EV_ABS, ABS_Y, static_cast<int32_t>(y));
        emitSyn(m_Absolute);
        break;
    }

    // The wire carries 120-unit notches, as Windows does. evdev's REL_WHEEL is
    // in whole notches, so the amount is divided rather than forwarded — sent
    // raw, one notch of the wheel would scroll a hundred and twenty lines. A
    // notch that arrives in pieces is added up first (WheelCarry): divided one
    // piece at a time, each was 0 and the wheel only moved now and then.
    //
    // Both axes go reversed while GNOME's natural scrolling is on: the delta
    // already carries the client's direction, and GNOME would turn it again.
    case Type::MouseScrollVertical: {
        const int32_t amount =
            m_NaturalScroll.reversed() ? -int32_t{event.scrollAmount} : int32_t{event.scrollAmount};
        const int32_t notches = m_WheelCarry.add(amount);
        if (notches != 0) {
            emit(m_Keyboard, EV_REL, REL_WHEEL, notches);
            emitSyn(m_Keyboard);
        }
        break;
    }
    case Type::MouseScrollHorizontal: {
        const int32_t amount =
            m_NaturalScroll.reversed() ? -int32_t{event.scrollAmount} : int32_t{event.scrollAmount};
        const int32_t notches = m_HWheelCarry.add(amount);
        if (notches != 0) {
            emit(m_Keyboard, EV_REL, REL_HWHEEL, notches);
            emitSyn(m_Keyboard);
        }
        break;
    }

    // Not this sink's business: the gamepad has its own device (UinputGamepad),
    // and aligning the host's lock keys would mean toggling CapsLock and NumLock
    // on somebody's real desktop from a state the client only thinks it knows.
    // Ignored rather than approximated.
    case Type::LockKeySync:
    // Ctrl+Alt+Suppr is a Windows notion (SendSAS on the secure desktop); the
    // key combination itself already arrives as three ordinary keys when a
    // viewer presses it, and there is nothing further to do here.
    case Type::SecureAttention:
    case Type::ControllerArrival:
    case Type::ControllerState:
    case Type::ControllerRemoval: break;
    case Type::Pen: injectPenLocked(event); break;
    case Type::Touch: injectTouchLocked(event); break;
    }
}

} // namespace mw::native::input
