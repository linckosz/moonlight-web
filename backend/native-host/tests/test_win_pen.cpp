/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#if defined(_WIN32)
#include "input/windows/WinPen.h"
#endif

// The host's pen on Windows (issue #50): what each pen event becomes as a
// synthetic pointer frame. Read without making a device, so this runs on any
// Windows, one without a pen included. The frame's flags are the ones
// Windows' own pens send; a wrong one is a stroke that never starts, or one
// that never ends.

void run_win_pen_tests()
{
#if defined(_WIN32)
    using namespace mw::native;
    using namespace mw::native::input;
    using Phase = InputEvent::PenPhase;

    SECTION("Windows pen — one pen event, one synthetic pointer frame");

    const auto step = [](Phase phase, float pressure = 0.5f) {
        InputEvent e;
        e.type = InputEvent::Type::Pen;
        e.penPhase = phase;
        e.penTool = InputEvent::PenTool::Pen;
        e.penX = 0.5f;
        e.penY = 0.5f;
        e.penPressure = pressure;
        return e;
    };

    // The layout Windows reads: a whole POINTER_TYPE_INFO.
    {
        WinPenFrame f = winPenFrame(step(Phase::Down), 10, 20);
        CHECK_EQ(f.type, DWORD(PT_PEN));
        CHECK_EQ(f.pen.pointerInfo.pointerType, POINTER_INPUT_TYPE(PT_PEN));
        CHECK_EQ(f.pen.pointerInfo.pointerId, UINT32(0));
        CHECK_EQ(f.pen.pointerInfo.ptPixelLocation.x, LONG(10));
        CHECK_EQ(f.pen.pointerInfo.ptPixelLocation.y, LONG(20));
        CHECK(sizeof(WinPenFrame) >= sizeof(DWORD) + sizeof(POINTER_TOUCH_INFO));
    }

    // Each phase's flags.
    {
        const POINTER_FLAGS hover =
            winPenFrame(step(Phase::Hover), 0, 0).pen.pointerInfo.pointerFlags;
        CHECK_EQ(hover, POINTER_FLAGS(POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE));
        const POINTER_FLAGS down =
            winPenFrame(step(Phase::Down), 0, 0).pen.pointerInfo.pointerFlags;
        CHECK_EQ(down,
                 POINTER_FLAGS(POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN));
        const POINTER_FLAGS move =
            winPenFrame(step(Phase::Move), 0, 0).pen.pointerInfo.pointerFlags;
        CHECK_EQ(move, POINTER_FLAGS(POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                                     POINTER_FLAG_UPDATE));
        const POINTER_FLAGS up = winPenFrame(step(Phase::Up), 0, 0).pen.pointerInfo.pointerFlags;
        CHECK_EQ(up, POINTER_FLAGS(POINTER_FLAG_UP));
        const POINTER_FLAGS leave =
            winPenFrame(step(Phase::Leave), 0, 0).pen.pointerInfo.pointerFlags;
        CHECK_EQ(leave, POINTER_FLAGS(POINTER_FLAG_UPDATE));

        // Sent again, a down keeps its contact, not its edge; an up and a
        // leave are out of range, so nothing keeps them alive.
        CHECK_EQ(winPenRepeatFlags(down),
                 POINTER_FLAGS(POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT));
        CHECK((winPenRepeatFlags(up) & POINTER_FLAG_INRANGE) == 0);
        CHECK((winPenRepeatFlags(leave) & POINTER_FLAG_INRANGE) == 0);
    }

    // Pressure: 0..1024 in contact, none above the screen.
    {
        WinPenFrame f = winPenFrame(step(Phase::Move, 1.0f), 0, 0);
        CHECK_EQ(f.pen.pressure, UINT32(1024));
        CHECK((f.pen.penMask & PEN_MASK_PRESSURE) != 0);
        f = winPenFrame(step(Phase::Move, 0.5f), 0, 0);
        CHECK_EQ(f.pen.pressure, UINT32(512));
        f = winPenFrame(step(Phase::Hover, 0.7f), 0, 0);
        CHECK_EQ(f.pen.pressure, UINT32(0));
        CHECK((f.pen.penMask & PEN_MASK_PRESSURE) == 0);
    }

    // The eraser end: inverted above the screen, erasing on it.
    {
        InputEvent e = step(Phase::Hover);
        e.penTool = InputEvent::PenTool::Eraser;
        WinPenFrame f = winPenFrame(e, 0, 0);
        CHECK_EQ(f.pen.penFlags, PEN_FLAGS(PEN_FLAG_INVERTED));
        e.penPhase = Phase::Move;
        f = winPenFrame(e, 0, 0);
        CHECK_EQ(f.pen.penFlags, PEN_FLAGS(PEN_FLAG_INVERTED | PEN_FLAG_ERASER));
    }

    // The barrel button, in range only.
    {
        InputEvent e = step(Phase::Move);
        e.penButtons = 1;
        CHECK((winPenFrame(e, 0, 0).pen.penFlags & PEN_FLAG_BARREL) != 0);
        e.penButtons = 2;
        CHECK((winPenFrame(e, 0, 0).pen.penFlags & PEN_FLAG_BARREL) != 0);
        e.penPhase = Phase::Leave;
        CHECK((winPenFrame(e, 0, 0).pen.penFlags & PEN_FLAG_BARREL) == 0);
    }

    // Tilt along each axis when the page measured it; never Windows'
    // rotation, which is the barrel's twist.
    {
        InputEvent e = step(Phase::Move);
        WinPenFrame f = winPenFrame(e, 0, 0);
        CHECK((f.pen.penMask & (PEN_MASK_TILT_X | PEN_MASK_TILT_Y)) == 0);
        e.penTilt = 30;
        e.penRotation = 270; // leaning right
        f = winPenFrame(e, 0, 0);
        CHECK((f.pen.penMask & PEN_MASK_TILT_X) != 0);
        CHECK_EQ(f.pen.tiltX, INT32(30));
        CHECK_EQ(f.pen.tiltY, INT32(0));
        CHECK((f.pen.penMask & PEN_MASK_ROTATION) == 0);
    }
#endif
}
