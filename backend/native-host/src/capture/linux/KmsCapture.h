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

#include "../CaptureTypes.h"
#include "../Orientation.h"
#include "../OrientedPointer.h"
#include "../ScanoutWindow.h"
#include "IScreenCapture.h"
#include "KmsHelperClient.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Screen capture on Linux, from the kernel's own scanout buffer.
//
// ── Why KMS and not the display server ──────────────────────────────────────
//
// The compositor composes the desktop into a framebuffer and hands it to the
// kernel to scan out. DRM/KMS lets a privileged process read WHICH buffer is on
// the screen right now (GETFB2) and export it as a DMA-BUF — the picture the
// panel shows, at the moment it shows it, with nothing copied. That is the
// Desktop Duplication of Linux: the same place in the pipeline, the same
// zero-copy property, and the same "wake on the display's own clock" through
// the vblank event.
//
// It needs CAP_SYS_ADMIN (the kernel refuses buffer handles to anyone else).
// The package delivers it through a launcher that carries the file capability
// and execs the app with it in the ambient set (a capability on the app itself
// would put glibc in secure mode and break its $ORIGIN rpath); the app keeps it
// PERMITTED only, and this file raises it into the calling thread's effective
// set around the one ioctl that checks it — Sunshine's posture. It does not need
// a display server at all — X11, Wayland or a bare console look identical from
// here — and it does not need to be inside anybody's session, which is what
// lets a host start before anyone logs in. The portal route (PipeWire) has
// neither property; it is the fallback, not the default.
//
// ── What KMS does not give ──────────────────────────────────────────────────
//
// The pointer is on its own hardware plane, so the primary buffer does not
// contain it — exactly as with Desktop Duplication — and it is read from that
// plane here: its ARGB image and its position. Its hotspot, however, is mostly
// unknown: the compositor has already applied it before placing the plane, so
// what KMS reports is where the image goes, not where it aims. The composited
// pointer is therefore exact; a CLIENT-drawn pointer lands hotspot-offset by a
// few pixels — except on a virtual machine, whose adapter (virtio-gpu, QXL,
// vmwgfx, vboxvideo) carries the hotspot on the plane as HOTSPOT_X/Y, because
// the hypervisor draws the pointer itself and needs it. Those planes are
// hidden from a client that does not declare DRM_CLIENT_CAP_CURSOR_PLANE_HOTSPOT
// (Linux 6.8+), which start() does — see the note there.
//
// And the scanout buffer is TILED — on AMD with DCC metadata in extra planes —
// so it cannot be handed to VA-API directly (radeonsi refuses the modifier on
// import, measured 04/09/2026). It goes through EGL, which accepts it: see
// GlConvert.
//
// ── A display turned against its panel ──────────────────────────────────────
//
// The scanout is the PANEL's picture. When the desktop is turned on it (a
// monitor stood on its side; issue #54 on Windows), the compositor turns it
// into the buffer itself — Mutter for a quarter turn, wlroots and an X server
// always — or has the primary plane turn it (its "rotation" property; Mutter
// does a half turn that way where the plane can). Either way the buffer holds
// the desktop as P⁻¹∘T says (Orientation.h): T the compositor's transform,
// which only the compositor knows and the session reads from it
// (setDesktopTransform), P the plane's rotation, read here. The capture then
// reports the desktop's own size, upright, hands its frames out with that
// orientation for the converters to undo as they read, and turns the pointer
// back itself (OrientedPointer.h): its plane is placed in the panel's pixels.

namespace mw::native::capture {

// KmsFrame has moved to CaptureTypes.h: two captures produce it now — this one
// and PortalCapture — so it belongs with the rest of the vocabulary the session
// is written against rather than in one producer's header. The name is kept
// because it is what every converter and the whole Linux session already say.

/// One display as KMS sees it, for the probe and for choosing what to capture.
struct KmsOutput
{
    std::string cardPath; ///< /dev/dri/cardN
    uint32_t connectorId = 0;
    uint32_t crtcId = 0;
    std::string name; ///< "HDMI-A-1", "DP-2"…
    int width = 0;
    int height = 0;
    int refreshMilliHz = 0;
    int x = 0; ///< position on the virtual desktop
    int y = 0;
    bool connected = false;
    bool active = false;       ///< has a CRTC with a framebuffer — something is shown
    std::vector<uint8_t> edid; ///< the monitor's, when connected and it has one
};

class KmsCapture final : public IScreenCapture
{
public:
    /// Every connector of one card, connected or not. Cheap; no capability
    /// needed. The probe calls this per card; the test uses it to find a display.
    static std::vector<KmsOutput> listOutputs(const std::string& cardPath, std::string& error);

    /// Whether this process may read framebuffer handles — CAP_SYS_ADMIN, or
    /// DRM master. Answered by trying, on the first CRTC that has a buffer:
    /// GETFB2 succeeds for anyone, but hands a zero handle to the unprivileged.
    static bool canReadFramebuffers(const std::string& cardPath, std::string& why);

    /// The modes this card's CRTCs are showing, as one comparable string —
    /// empty when the card cannot be read. For noticing a mode change from a
    /// route that does not capture through KMS (the portal, which on GNOME 42
    /// stops delivering frames at a mode change instead of renegotiating).
    /// CRTCs only: reading a connector probes it, which reads the monitor's
    /// EDID over the wire, and this is asked every second.
    static std::string modeSignature(const std::string& cardPath);

    /// The render node of the GPU behind @p cardPath — what a route that reads
    /// no scanout (the portal) converts and encodes on. Empty when the card
    /// cannot be opened or names none. No capability needed.
    static std::string renderNodeFor(const std::string& cardPath);

    KmsCapture(std::string cardPath, uint32_t connectorId);
    ~KmsCapture();

    KmsCapture(const KmsCapture&) = delete;
    KmsCapture& operator=(const KmsCapture&) = delete;

    /// How the compositor shows the desktop on this display's panel — its
    /// output transform, which the session reads from the Wayland or X layout
    /// (CompositorTransform.h) — for the next start(). @p source names where
    /// it was read, for the log. Never set, the primary plane's own rotation
    /// stands for it: a compositor that turns the panel in hardware, or
    /// nothing turned at all.
    void setDesktopTransform(Orientation transform, std::string source)
    {
        m_DesktopKnown = true;
        m_DesktopTransform = transform;
        m_DesktopSource = std::move(source);
    }
    /// The compositor's transform start() went by — what a later read of the
    /// layout is compared with, to follow a display turned during a session.
    Orientation panelTransform() const { return m_PanelTransform; }
    /// How the frames hold the picture (KmsFrame::orientation).
    Orientation orientation() const { return m_Orientation; }

    bool start(std::string& error) override;

    /// Wait up to @p timeoutMs for a NEW scanout buffer. Blocks on the CRTC's
    /// vblank, not on a timer: the compositor page-flips at vblank, so this
    /// wakes on the display's own clock and sees the new buffer within one
    /// vblank of it being shown. A still desktop flips nothing and answers
    /// Timeout — or PointerOnly when only the cursor plane moved.
    AcquireStatus acquire(int timeoutMs, KmsFrame& frame) override;

    /// Close the frame's fds early. Optional: acquire() closes the previous
    /// frame itself when a new buffer replaces it, and a caller that wants to
    /// re-convert the last picture (pointer moved, screen did not) simply keeps
    /// it. Call this to give the buffer back sooner than that.
    void release() override;
    void stop() override;

    /// The DRM card fd, for callers that need the same device — the render
    /// node path is what EGL and VA-API want, and it is derived from this.
    int cardFd() const { return m_Card; }
    std::string renderNodePath() const override { return m_RenderNode; }

    int width() const override { return m_Width; }
    int height() const override { return m_Height; }
    int refreshMilliHz() const override { return m_RefreshMilliHz; }
    uint32_t fourcc() const override { return m_Fourcc; }
    DesktopRect desktopRect() const override { return m_Rect; }

    const CursorState& cursor() const override { return m_Cursor; }

    /// Where the display server can say that the picture changed inside the
    /// same buffer — an X server drawing into the one it scans out (X11Damage)
    /// — the question to ask at a vblank that brought no new buffer: true, and
    /// that buffer is read again as a new frame. Takes the answer (the flag is
    /// cleared by asking). Unset: a new buffer is the only new picture.
    void setInPlaceChanges(std::function<bool()> takeChanged)
    {
        m_InPlace = std::move(takeChanged);
    }
    /// Frames read again that way since start().
    uint64_t inPlaceFrames() const { return m_InPlaceFrames; }

    /// Whoever converts the frames can scale a window of the buffer onto the
    /// picture (KmsFrame::scaledWidth): a primary plane that scales its source
    /// onto the whole display is then captured, not taken for a mode change
    /// (ScanoutWindow.h, issue #81). Off by default: the CPU pair cannot.
    void setAcceptScaledPlane(bool accept) { m_AcceptScaled = accept; }

    std::string lostReason() const override { return m_LostReason; }

private:
    /// Resolve connector → encoder → CRTC → the primary and cursor planes
    /// attached to that CRTC. Re-run on every start(), because a mode change
    /// can re-route all of it.
    bool resolveTopology(std::string& error);
    /// Export the primary plane's current buffer into @p frame. @p fbId is
    /// the buffer read in the end (see readPrimaryFramebuffer); the previous
    /// frame's fds are kept when nothing could be read.
    bool exportFramebuffer(uint32_t& fbId, KmsFrame& frame, std::string& error, int& errorCode);
    /// The buffers of @p fbId, on @p planeId of this capture's CRTC: read here
    /// when this process holds CAP_SYS_ADMIN, else by moonlightweb-kms
    /// (KmsHelperClient.h), which a package gives the capability to instead.
    /// @p errorCode is the helper's errno (ENOENT: the buffer left the plane).
    bool readFramebuffer(uint32_t planeId, uint32_t fbId, KmsBuffer& out, std::string& error,
                         int* errorCode = nullptr);
    /// readFramebuffer() on the primary plane, where a buffer that left the
    /// plane before the helper read it is followed: the plane is read again
    /// and its new buffer taken, up to kLeftPlaneRereads times. @p fbId is
    /// updated to the buffer read.
    bool readPrimaryFramebuffer(uint32_t& fbId, KmsBuffer& out, std::string& error, int& errorCode);
    /// Which window of a buffer of that size the primary plane scans out for
    /// this display — the whole of it, or its part of an X11 root window.
    ScanoutWindow primaryWindow(int bufferWidth, int bufferHeight);
    /// Read the cursor plane: position every time, image when its buffer changed.
    /// Returns true when anything visible about the pointer moved.
    bool updateCursor();
    void closeFrameFds();

    std::string m_CardPath;
    std::string m_RenderNode;
    uint32_t m_ConnectorId = 0;

    int m_Card = -1;
    /// moonlightweb-kms, when framebuffers are read through it, and the index
    /// of m_CardPath it is asked about.
    std::unique_ptr<KmsHelperClient> m_Helper;
    int m_CardIndex = -1;
    uint32_t m_CrtcId = 0;
    int m_CrtcIndex = -1;
    uint32_t m_PrimaryPlane = 0;
    uint32_t m_CursorPlane = 0;
    /// Property ids of the cursor plane, looked up once: the position is read
    /// every acquire, and a name lookup per read would be a dozen ioctls.
    uint32_t m_PropCrtcX = 0;
    uint32_t m_PropCrtcY = 0;
    uint32_t m_PropFbId = 0;
    /// Zero where the plane has no hotspot properties (a real GPU).
    uint32_t m_PropHotspotX = 0;
    uint32_t m_PropHotspotY = 0;
    /// The primary plane's source rectangle; zero where the driver has none.
    uint32_t m_PropSrcX = 0;
    uint32_t m_PropSrcY = 0;
    uint32_t m_PropSrcW = 0;
    uint32_t m_PropSrcH = 0;
    /// Where the primary plane shows that rectangle; zero where the driver
    /// has none, and then a scaling plane is never taken.
    uint32_t m_PropPrimaryCrtcX = 0;
    uint32_t m_PropPrimaryCrtcY = 0;
    uint32_t m_PropPrimaryCrtcW = 0;
    uint32_t m_PropPrimaryCrtcH = 0;
    /// See setAcceptScaledPlane(); the scaling plane said once per start.
    bool m_AcceptScaled = false;
    bool m_ScaledSaid = false;
    /// See lostReason().
    std::string m_LostReason;
    /// Vblanks whose buffers all left the plane before they were read; the
    /// first such vblank said once per start.
    LeftPlaneStreak m_LeftPlane;
    bool m_LeftPlaneSaid = false;
    /// The primary and cursor planes' "rotation"; zero where the driver has
    /// none, which is a plane that never turns.
    uint32_t m_PropRotation = 0;
    uint32_t m_PropCursorRotation = 0;
    /// The primary plane's rotation value at start(): a change is a new
    /// configuration, and the capture starts over (acquire).
    uint64_t m_RotationValue = 0;

    // ── A display turned against its panel (see the file comment) ──
    bool m_DesktopKnown = false;
    Orientation m_DesktopTransform;
    std::string m_DesktopSource;
    /// P: how the primary plane turns its buffer onto the panel.
    Orientation m_PlaneOrientation;
    /// T: how the panel shows the upright desktop — what the session said, or
    /// P when it said nothing.
    Orientation m_PanelTransform;
    /// P⁻¹∘T: how the buffer holds the upright desktop.
    Orientation m_Orientation;
    /// The CRTC's mode: the panel's size, as it scans out.
    int m_ModeWidth = 0;
    int m_ModeHeight = 0;
    /// The pointer turned back (OrientedPointer.h): set when T is not upright.
    bool m_PointerTurns = false;
    HeldPointer m_HeldPointer;
    UprightPointerCut m_PointerCut;
    /// The windowed buffer said once per start, not at every flip.
    bool m_WindowSaid = false;
    /// See setInPlaceChanges().
    std::function<bool()> m_InPlace;
    uint64_t m_InPlaceFrames = 0;
    bool m_InPlaceSaid = false;

    int m_Width = 0;
    int m_Height = 0;
    int m_RefreshMilliHz = 0;
    uint32_t m_Fourcc = 0;
    DesktopRect m_Rect;

    /// The buffer last handed out, so an unchanged one is a Timeout and not a
    /// duplicate frame.
    uint32_t m_LastFbId = 0;

    // ── Drivers without a vblank ────────────────────────────────────────────
    //
    // A virtual display adapter (hyperv_drm, the Hyper-V bench) has no vblank
    // interrupt to wait on — drmWaitVBlank fails on the first call — and ONE
    // framebuffer the compositor draws into in place, so its id never changes
    // either. Neither of the two signals acquire() normally reads exists. What
    // does exist is the picture: in this mode the capture wakes on its own
    // clock at the display's rate and folds the mapped buffer into a
    // fingerprint; a new fingerprint is a new frame, the same one is a Timeout.
    // About a millisecond per poll for an 8 MB buffer, on a machine that has
    // no GPU to spare it anyway.
    bool m_Polled = false;
    int64_t m_NextPollUs = 0;
    /// The frame last exported, re-handed out in polled mode when its content
    /// changed under the same id.
    KmsFrame m_LastFrame;
    uint64_t m_LastFingerprint = 0;
    /// The held buffer's first plane, mapped for the life of the hold.
    void* m_HeldMap = nullptr;
    size_t m_HeldMapLength = 0;
    /// Fold the held mapping into one number; 0 when nothing is mapped.
    uint64_t fingerprintHeld();
    /// The vblank sequence at start, for converting reply timestamps.
    int64_t m_SteadyOriginUs = 0;

    /// fds of the frame currently held, closed by release().
    int m_HeldFds[4] = {-1, -1, -1, -1};
    int m_HeldCount = 0;

    CursorState m_Cursor;
    uint32_t m_CursorFbId = 0;
    int m_CursorPlaneX = 0;
    int m_CursorPlaneY = 0;
};

} // namespace mw::native::capture
