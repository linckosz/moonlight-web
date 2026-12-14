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

#pragma once

#include "../../core/ClickTrace.h"
#include "../IInputSink.h"
#include "../RecentreDetector.h"
#include "../WheelCarry.h"
#include "GnomeNaturalScroll.h"
#include "UinputPen.h"
#include "UinputTouch.h"
#include "X11Pointer.h"
#include "XkbTextMap.h"

#include <mutex>
#include <set>
#include <string>

// Keyboard and mouse injection on Linux, through uinput.
//
// ── Why uinput and not the display server ───────────────────────────────────
//
// XTEST works on X11 and nowhere else; Wayland has no injection protocol at all
// and is not going to grow one. uinput creates a REAL input device in the
// kernel, below both — so the same code drives X11, every Wayland compositor,
// and a bare console, and the compositor applies the user's own keyboard layout
// on top exactly as it would for a physical keyboard.
//
// It is also what the virtual gamepad already uses (UinputGamepad), so a Linux
// host ends up presenting three ordinary devices rather than three special
// cases.
//
// ── Two devices, not one ────────────────────────────────────────────────────
//
// A device that reports both relative and absolute pointer axes is read
// differently by different compositors — some pick one and ignore the other,
// some treat it as a tablet. Splitting them is what every other project doing
// this settled on, and it costs one more file descriptor.
//
// ── Permissions ─────────────────────────────────────────────────────────────
//
// /dev/uinput is root-only by default. The Linux packages already ship the udev
// rule and the modules-load.d entry that the gamepad needed (§8.3), so a host
// installed from them has access; one running from a tarball does not, and
// start() says so plainly rather than failing at the first keystroke.

namespace mw::native::input {

class UinputInput final : public IInputSink
{
public:
    UinputInput() = default;
    ~UinputInput() override;

    UinputInput(const UinputInput&) = delete;
    UinputInput& operator=(const UinputInput&) = delete;

    bool start(std::string& error) override;
    void stop() override;
    void inject(const InputEvent& event) override;
    void setDisplayRect(int left, int top, int right, int bottom) override;
    void setDesktopRect(int left, int top, int right, int bottom) override;
    /// The bench's click trace (clicktrace=1): each press timed around its
    /// write to the uinput device. Set before start(); null, the product.
    void setClickTrace(ClickTrace* trace) { m_ClickTrace = trace; }
    /// Whether start() made the host's pen (UinputPen.h).
    bool takesPen() override;
    /// Whether start() made the host's touch screen (UinputTouch.h) AND the
    /// captured display is the whole desktop: a direct device is tied to one
    /// monitor, so on a host with several the page keeps its fingers as the
    /// mouse.
    bool takesTouch() override;
    void setScreenCount(int count) override;

private:
    /// Create one uinput device. @p absolute selects the pointer that reports
    /// positions rather than deltas.
    bool createDevice(bool absolute, int& fd, std::string& error);

    /// One event, then the SYN_REPORT that makes the kernel deliver the batch.
    /// Without the SYN nothing is seen at all — the single most common way to
    /// get a uinput device that exists and does nothing.
    void emit(int fd, uint16_t type, uint16_t code, int32_t value);
    void emitSyn(int fd);

    void injectKey(const InputEvent& event, bool down);
    void injectButton(const InputEvent& event, bool down);

    /// Type a string the way a person would: for each character, the key that
    /// produces it on the HOST's layout, held modifiers included. See
    /// XkbTextMap for why Linux needs a layout here when Windows and macOS can
    /// inject the character itself.
    void injectText(const std::string& utf8);

    /// One character the client's layout produced, HELD as the host key that
    /// carries it rather than typed and let go — so it is a real key with a
    /// real repeat, unlike injectText. Falls back to injectText for a character
    /// only a dead-key pair can reach, which no single key can hold.
    void injectChar(const std::string& utf8, bool down, bool altGraph = false);

    /// Compile the host's keymap on first use. False when it is unreadable, in
    /// which case nothing character-based can be typed at all.
    bool ensureTextMap();

    /// Bring the pointer back onto the captured display before a delta is
    /// applied from it — X11 only, and a no-op everywhere else. See X11Pointer.
    void bringPointerOntoDisplay();

    int m_Keyboard = -1; ///< keys + relative pointer + wheel
    int m_Absolute = -1; ///< absolute pointer only
    /// The host's pen (UinputPen.h), -1 when the kernel refused it: then no
    /// pen, and the rest goes on as before. Under m_Mutex like the others.
    int m_Pen = -1;
    PenTrack m_PenTrack;
    uinputpen::State m_PenState;

    /// The pen device, made beside the other two. False with @p error.
    bool createPenDevice(int& fd, std::string& error);
    /// One pen event through PenTrack, then onto the device. Under m_Mutex.
    void injectPenLocked(const InputEvent& event);
    /// The pen lifted and taken out of range, for stop(). Under m_Mutex.
    void releasePenLocked();
    /// A pen event's position in the device's range: onto the captured
    /// display, then onto the desktop, as the absolute pointer's.
    void penPosition(const InputEvent& step, int32_t& absX, int32_t& absY) const;

    /// The host's touch screen (UinputTouch.h), -1 when the kernel refused
    /// it: then no touch, and the rest goes on as before. Under m_Mutex.
    /// Like the other three, the kernel destroys it when its descriptor
    /// closes, so a worker that dies takes it, and the contacts on it, along.
    int m_Touch = -1;
    TouchTrack m_TouchTrack;
    uinputtouch::State m_TouchState;
    /// Touch events that came while the display was not the whole desktop:
    /// counted, never injected. Under m_Mutex.
    uint64_t m_TouchDropped = 0;
    /// The desktop's screens (setScreenCount), 0 unknown: touch only at 1.
    int m_Screens = 0;

    /// The touch screen, made beside the others. False with @p error.
    bool createTouchDevice(int& fd, std::string& error);
    /// Whether the captured display is the whole desktop. Under m_Mutex.
    bool oneScreenLocked() const;
    /// One touch event through TouchTrack, then onto the device. Under m_Mutex.
    void injectTouchLocked(const InputEvent& event);
    /// Every contact still down cancelled, for stop() and for a display or a
    /// desktop that changed under the fingers. Under m_Mutex.
    void releaseTouchLocked();
    void emitTouchFrame(const TouchFrame& frame);

    /// Everything currently held down, so stop() can lift it. A session that
    /// ends mid-keypress would otherwise leave the host with a key stuck and
    /// nobody left to release it — the same reason Win32Input keeps its own.
    std::set<uint16_t> m_HeldKeys;
    std::set<uint16_t> m_HeldButtons;

    /// What is left of a notch the browser sent in pieces. See WheelCarry.
    WheelCarry m_WheelCarry;
    WheelCarry m_HWheelCarry;

    /// GNOME applies its natural scrolling to our mouse too: when it is on, the
    /// wheel goes reversed so the page still scrolls the way the client asked.
    GnomeNaturalScroll m_NaturalScroll;

    /// Guards the descriptors and the held sets. inject() is documented as
    /// callable from any thread, and on the native path it really is called
    /// from the libdatachannel thread while stop() runs on another.
    std::mutex m_Mutex;

    /// The captured display's rectangle, and the desktop it sits on. Both are
    /// needed to place an absolute position, and neither is enough alone.
    ///
    /// The absolute device is created with a fixed 0..32767 range — the
    /// convention a tablet uses — and the compositor stretches that range over
    /// the WHOLE desktop, exactly as it would a tablet's surface. So a position
    /// is scaled onto the display, offset by the display's ORIGIN, and only then
    /// expressed as a fraction of the desktop. Scaling straight onto the device
    /// range instead — which is what this did until the multi-monitor case was
    /// looked at — aims every display as if it were the entire desktop: correct
    /// on a host with one monitor, and nowhere else.
    ///
    /// The desktop is also what the warp speaks, since X reports the pointer in
    /// root coordinates. Unknown desktop means "one monitor": the display is
    /// then the desktop, and the mapping reduces to what it always was.
    int m_RectLeft = 0;
    int m_RectTop = 0;
    int m_RectWidth = 0;
    int m_RectHeight = 0;
    int m_DeskLeft = 0;
    int m_DeskTop = 0;
    int m_DeskWidth = 0;
    int m_DeskHeight = 0;

    /// The X pointer, when there is an X server. Absent on Wayland and on a
    /// headless host, where relative motion keeps behaving as it did.
    X11Pointer m_X11;
    /// Whether the application under the pointer keeps warping it back to one
    /// spot — the one case where placing the client's position is wrong (see
    /// RecentreDetector). Fed from the X pointer, so it only ever decides on
    /// X11: Wayland lets nobody read the pointer, and a re-centring game there
    /// keeps the behaviour it has — gaming mode, which sends deltas itself.
    RecentreDetector m_Recentre;
    /// The host's keyboard layout, read once and only if a client ever sends
    /// text: a viewer on a desktop browser sends keys, and never pays for this.
    XkbTextMap m_TextMap;
    bool m_TextMapTried = false;
    /// Whether a character with no key on this layout has already been reported.
    /// One line names the layout and the character; a hundred would only repeat
    /// it, once per keystroke.
    bool m_UntypableLogged = false;

    /// Whether a warp has already been reported this session. The first one is
    /// worth an info line; the rest are not, and a display rectangle that does
    /// not match the X root would otherwise log on every single movement.
    bool m_WarpLogged = false;

    ClickTrace* m_ClickTrace = nullptr;
};

} // namespace mw::native::input
