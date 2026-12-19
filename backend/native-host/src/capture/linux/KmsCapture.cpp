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

#include "KmsCapture.h"

#include "../ScanoutWindow.h"
#include "../../core/Log.h"
#include "../../platform/linux/ScopedCapability.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

// Linux 6.8 (libdrm 2.4.120). Ubuntu 22.04's libdrm predates it; the value is
// ABI and the kernel simply refuses it where it does not exist.
#ifndef DRM_CLIENT_CAP_CURSOR_PLANE_HOTSPOT
#define DRM_CLIENT_CAP_CURSOR_PLANE_HOTSPOT 6
#endif

namespace mw::native::capture {
namespace {

/// CAP_SYS_ADMIN in the effective set of THIS thread for the scope, when the
/// process holds it permitted. The app deliberately runs with the capability
/// permitted but not effective (the HTTP server and everything else in the
/// process never carry it), so the ioctl that checks it — GETFB2 — is wrapped
/// in one of these (platform/linux/ScopedCapability.h).
///
/// A process without the capability at all is left alone: GETFB2 then hands
/// back zero handles and the callers say why.
class ScopedSysAdmin
{
public:
    ScopedSysAdmin()
        : m_Capability(CAP_SYS_ADMIN)
    {}

private:
    platform::ScopedCapability m_Capability;
};

const char* const kNeedsCapability =
    "the kernel withholds framebuffer handles: this process needs CAP_SYS_ADMIN, or the "
    "package's moonlightweb-kms next to it, which holds it (a build run by hand or the "
    "AppImage has neither)";

int64_t steadyNowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string errnoText()
{
    return std::strerror(errno);
}

/// GETFB2, and one export per DISTINCT buffer object, by this process: what it
/// does when it holds CAP_SYS_ADMIN itself (a build given it directly, a package
/// set up before moonlightweb-kms). A DCC buffer's three planes share one GEM
/// object and differ by offset; exporting it three times would be three
/// descriptors to close for one buffer.
bool readOwnFramebuffer(int card, uint32_t fbId, KmsBuffer& out, std::string& error)
{
    out = KmsBuffer{};
    ScopedSysAdmin privilege;
    drmModeFB2* fb = drmModeGetFB2(card, fbId);
    if (!fb) {
        error = "GETFB2 failed (" + errnoText() + ")";
        return false;
    }
    if (!fb->handles[0]) {
        error = kNeedsCapability;
        drmModeFreeFB2(fb);
        return false;
    }
    out.width = fb->width;
    out.height = fb->height;
    out.fourcc = fb->pixel_format;
    out.modifier = (fb->flags & DRM_MODE_FB_MODIFIERS) ? fb->modifier : 0;
    bool ok = true;
    for (int i = 0; i < 4 && fb->handles[i]; ++i) {
        int index = -1;
        for (int j = 0; j < i; ++j)
            if (fb->handles[j] == fb->handles[i]) index = out.fdIndex[j];
        if (index < 0) {
            int fd = -1;
            if (drmPrimeHandleToFD(card, fb->handles[i], DRM_CLOEXEC | DRM_RDWR, &fd) != 0) {
                error = "PrimeHandleToFD failed (" + errnoText() + ")";
                ok = false;
                break;
            }
            index = out.fdCount;
            out.fds[out.fdCount++] = fd;
        }
        out.fdIndex[i] = index;
        out.pitches[i] = fb->pitches[i];
        out.offsets[i] = fb->offsets[i];
        out.planeCount = i + 1;
    }
    // GETFB2 hands back GEM handles the caller now owns a reference to; they
    // are per-process and must be closed or they accumulate, one per frame.
    for (int i = 0; i < 4 && fb->handles[i]; ++i) {
        bool dup = false;
        for (int j = 0; j < i; ++j)
            if (fb->handles[j] == fb->handles[i]) dup = true;
        if (!dup) {
            struct drm_gem_close close = {};
            close.handle = fb->handles[i];
            drmIoctl(card, DRM_IOCTL_GEM_CLOSE, &close);
        }
    }
    drmModeFreeFB2(fb);
    if (!ok) out.close();
    return ok;
}

const char* connectorTypeName(uint32_t type)
{
    switch (type) {
    case DRM_MODE_CONNECTOR_HDMIA: return "HDMI-A";
    case DRM_MODE_CONNECTOR_HDMIB: return "HDMI-B";
    case DRM_MODE_CONNECTOR_DisplayPort: return "DP";
    case DRM_MODE_CONNECTOR_eDP: return "eDP";
    case DRM_MODE_CONNECTOR_DVID: return "DVI-D";
    case DRM_MODE_CONNECTOR_DVII: return "DVI-I";
    case DRM_MODE_CONNECTOR_VGA: return "VGA";
    case DRM_MODE_CONNECTOR_LVDS: return "LVDS";
    case DRM_MODE_CONNECTOR_DSI: return "DSI";
    case DRM_MODE_CONNECTOR_VIRTUAL: return "Virtual";
    default: return "Unknown";
    }
}

/// A CRTC's index within the card's list — what the vblank ioctl wants, and
/// not the CRTC's object id.
int crtcIndex(int card, uint32_t crtcId)
{
    drmModeRes* res = drmModeGetResources(card);
    if (!res) return -1;
    int index = -1;
    for (int i = 0; i < res->count_crtcs; ++i)
        if (res->crtcs[i] == crtcId) index = i;
    drmModeFreeResources(res);
    return index;
}

/// Read one property's current value from a plane.
bool planeProperty(int card, uint32_t planeId, uint32_t propId, uint64_t& value)
{
    drmModeObjectProperties* props =
        drmModeObjectGetProperties(card, planeId, DRM_MODE_OBJECT_PLANE);
    if (!props) return false;
    bool found = false;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        if (props->props[i] == propId) {
            value = props->prop_values[i];
            found = true;
            break;
        }
    }
    drmModeFreeObjectProperties(props);
    return found;
}

/// Find a plane property's id by name, and the plane's "type" value.
struct PlaneProps
{
    uint32_t type = 0;
    uint32_t crtcX = 0;
    uint32_t crtcY = 0;
    uint32_t crtcW = 0;
    uint32_t crtcH = 0;
    uint32_t fbId = 0;
    /// Only a virtualized adapter's cursor plane has these (see start()).
    uint32_t hotspotX = 0;
    uint32_t hotspotY = 0;
    /// The window of its buffer the plane scans out (ScanoutWindow.h).
    uint32_t srcX = 0;
    uint32_t srcY = 0;
    uint32_t srcW = 0;
    uint32_t srcH = 0;
    /// How it turns that window onto the screen (Orientation.h).
    uint32_t rotation = 0;
    uint64_t typeValue = 0;
};

bool readPlaneProps(int card, uint32_t planeId, PlaneProps& out)
{
    drmModeObjectProperties* props =
        drmModeObjectGetProperties(card, planeId, DRM_MODE_OBJECT_PLANE);
    if (!props) return false;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        drmModePropertyRes* p = drmModeGetProperty(card, props->props[i]);
        if (!p) continue;
        if (std::strcmp(p->name, "type") == 0) {
            out.type = p->prop_id;
            out.typeValue = props->prop_values[i];
        } else if (std::strcmp(p->name, "CRTC_X") == 0) {
            out.crtcX = p->prop_id;
        } else if (std::strcmp(p->name, "CRTC_Y") == 0) {
            out.crtcY = p->prop_id;
        } else if (std::strcmp(p->name, "CRTC_W") == 0) {
            out.crtcW = p->prop_id;
        } else if (std::strcmp(p->name, "CRTC_H") == 0) {
            out.crtcH = p->prop_id;
        } else if (std::strcmp(p->name, "FB_ID") == 0) {
            out.fbId = p->prop_id;
        } else if (std::strcmp(p->name, "HOTSPOT_X") == 0) {
            out.hotspotX = p->prop_id;
        } else if (std::strcmp(p->name, "HOTSPOT_Y") == 0) {
            out.hotspotY = p->prop_id;
        } else if (std::strcmp(p->name, "SRC_X") == 0) {
            out.srcX = p->prop_id;
        } else if (std::strcmp(p->name, "SRC_Y") == 0) {
            out.srcY = p->prop_id;
        } else if (std::strcmp(p->name, "SRC_W") == 0) {
            out.srcW = p->prop_id;
        } else if (std::strcmp(p->name, "SRC_H") == 0) {
            out.srcH = p->prop_id;
        } else if (std::strcmp(p->name, "rotation") == 0) {
            out.rotation = p->prop_id;
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return out.type != 0;
}

/// The connector's EDID blob as the kernel holds it — what an X driver reads
/// too, byte for byte (input/linux/X11Layout.h). Empty when it has none.
std::vector<uint8_t> connectorEdid(int card, const drmModeConnector* c)
{
    std::vector<uint8_t> edid;
    for (int i = 0; i < c->count_props && edid.empty(); ++i) {
        drmModePropertyRes* p = drmModeGetProperty(card, c->props[i]);
        if (!p) continue;
        if ((p->flags & DRM_MODE_PROP_BLOB) && std::strcmp(p->name, "EDID") == 0 &&
            c->prop_values[i] != 0) {
            drmModePropertyBlobRes* blob =
                drmModeGetPropertyBlob(card, static_cast<uint32_t>(c->prop_values[i]));
            if (blob) {
                const auto* data = static_cast<const uint8_t*>(blob->data);
                if (data) edid.assign(data, data + blob->length);
                drmModeFreePropertyBlob(blob);
            }
        }
        drmModeFreeProperty(p);
    }
    return edid;
}

} // namespace

// ── Enumeration ─────────────────────────────────────────────────────────────

std::string KmsCapture::modeSignature(const std::string& cardPath)
{
    std::string signature;
    const int card = ::open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (card < 0) return signature;
    if (drmModeRes* res = drmModeGetResources(card)) {
        for (int i = 0; i < res->count_crtcs; ++i) {
            drmModeCrtc* crtc = drmModeGetCrtc(card, res->crtcs[i]);
            if (!crtc) continue;
            if (crtc->mode_valid)
                signature += std::to_string(crtc->crtc_id) + ":" + std::to_string(crtc->width) +
                             "x" + std::to_string(crtc->height) + "+" + std::to_string(crtc->x) +
                             "+" + std::to_string(crtc->y) + ";";
            drmModeFreeCrtc(crtc);
        }
        drmModeFreeResources(res);
    }
    ::close(card);
    return signature;
}

std::string KmsCapture::renderNodeFor(const std::string& cardPath)
{
    const int card = ::open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (card < 0) return {};
    char* render = drmGetRenderDeviceNameFromFd(card);
    std::string node = render ? render : "";
    if (render) ::free(render);
    ::close(card);
    return node;
}

std::vector<KmsOutput> KmsCapture::listOutputs(const std::string& cardPath, std::string& error)
{
    std::vector<KmsOutput> outputs;
    const int card = ::open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (card < 0) {
        error = "cannot open " + cardPath + " (" + errnoText() + ")";
        return outputs;
    }
    drmModeRes* res = drmModeGetResources(card);
    if (!res) {
        error = cardPath + " has no mode-setting resources (a render-only node?)";
        ::close(card);
        return outputs;
    }

    for (int i = 0; i < res->count_connectors; ++i) {
        drmModeConnector* c = drmModeGetConnector(card, res->connectors[i]);
        if (!c) continue;
        KmsOutput out;
        out.cardPath = cardPath;
        out.connectorId = c->connector_id;
        out.name = std::string(connectorTypeName(c->connector_type)) + "-" +
                   std::to_string(c->connector_type_id);
        out.connected = c->connection == DRM_MODE_CONNECTED;
        if (out.connected) out.edid = connectorEdid(card, c);
        if (out.connected && c->encoder_id) {
            drmModeEncoder* e = drmModeGetEncoder(card, c->encoder_id);
            if (e && e->crtc_id) {
                out.crtcId = e->crtc_id;
                drmModeCrtc* crtc = drmModeGetCrtc(card, e->crtc_id);
                if (crtc) {
                    out.width = static_cast<int>(crtc->width);
                    out.height = static_cast<int>(crtc->height);
                    out.x = crtc->x;
                    out.y = crtc->y;
                    out.active = crtc->buffer_id != 0 && crtc->mode_valid;
                    if (crtc->mode_valid) {
                        // vrefresh is rounded to whole hertz; the exact rate is
                        // clock / (htotal × vtotal), which is what a 59.94 Hz
                        // panel really runs at and what the cadence wants.
                        const drmModeModeInfo& m = crtc->mode;
                        if (m.htotal > 0 && m.vtotal > 0)
                            out.refreshMilliHz =
                                static_cast<int>((static_cast<int64_t>(m.clock) * 1000 * 1000) /
                                                 (static_cast<int64_t>(m.htotal) * m.vtotal));
                        else
                            out.refreshMilliHz = static_cast<int>(m.vrefresh) * 1000;
                    }
                    drmModeFreeCrtc(crtc);
                }
            }
            if (e) drmModeFreeEncoder(e);
        }
        outputs.push_back(out);
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    ::close(card);
    return outputs;
}

bool KmsCapture::canReadFramebuffers(const std::string& cardPath, std::string& why)
{
    const int card = ::open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (card < 0) {
        why = "cannot open " + cardPath + " (" + errnoText() + ")";
        return false;
    }
    drmSetClientCap(card, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmModePlaneRes* planes = drmModeGetPlaneResources(card);
    bool sawBuffer = false;
    bool readable = false;
    // A package's moonlightweb-kms, when this process does not hold the
    // capability itself: asked exactly what a capture would ask it.
    const int index = KmsHelperClient::cardIndex(cardPath);
    const bool helper = index >= 0 && KmsHelperClient::wanted();
    KmsHelperClient client;
    std::string helperWhy;
    ScopedSysAdmin privilege;
    for (uint32_t i = 0; planes && i < planes->count_planes && !readable; ++i) {
        drmModePlane* p = drmModeGetPlane(card, planes->planes[i]);
        if (!p) continue;
        if (p->fb_id) {
            sawBuffer = true;
            if (helper) {
                KmsBuffer buffer;
                readable = client.read(static_cast<uint32_t>(index), p->crtc_id, p->plane_id,
                                       p->fb_id, buffer, helperWhy);
                buffer.close();
            } else if (drmModeFB2* fb = drmModeGetFB2(card, p->fb_id)) {
                // The metadata is public; the HANDLE is what the kernel
                // withholds from an unprivileged process. That is the test.
                readable = fb->handles[0] != 0;
                drmModeFreeFB2(fb);
            }
        }
        drmModeFreePlane(p);
    }
    if (planes) drmModeFreePlaneResources(planes);
    ::close(card);

    if (!sawBuffer) {
        why = "no framebuffer is being scanned out on " + cardPath +
              " (no display, or the screen is off)";
        return false;
    }
    if (!readable) {
        why = helper && !helperWhy.empty() ? helperWhy : std::string(kNeedsCapability);
        return false;
    }
    return true;
}

// ── The capture ─────────────────────────────────────────────────────────────

KmsCapture::KmsCapture(std::string cardPath, uint32_t connectorId)
    : m_CardPath(std::move(cardPath))
    , m_ConnectorId(connectorId)
{}

KmsCapture::~KmsCapture()
{
    stop();
}

bool KmsCapture::resolveTopology(std::string& error)
{
    drmModeConnector* c = drmModeGetConnector(m_Card, m_ConnectorId);
    if (!c) {
        error = "connector " + std::to_string(m_ConnectorId) + " is gone";
        return false;
    }
    if (c->connection != DRM_MODE_CONNECTED || !c->encoder_id) {
        error = "the display is disconnected";
        drmModeFreeConnector(c);
        return false;
    }
    drmModeEncoder* e = drmModeGetEncoder(m_Card, c->encoder_id);
    drmModeFreeConnector(c);
    if (!e || !e->crtc_id) {
        error = "the display has no CRTC (screen off, or being reconfigured)";
        if (e) drmModeFreeEncoder(e);
        return false;
    }
    m_CrtcId = e->crtc_id;
    drmModeFreeEncoder(e);

    drmModeCrtc* crtc = drmModeGetCrtc(m_Card, m_CrtcId);
    if (!crtc || !crtc->mode_valid) {
        error = "the CRTC has no mode";
        if (crtc) drmModeFreeCrtc(crtc);
        return false;
    }
    // The panel's size; start() stands it the way the desktop is.
    m_ModeWidth = static_cast<int>(crtc->width);
    m_ModeHeight = static_cast<int>(crtc->height);
    m_Width = m_ModeWidth;
    m_Height = m_ModeHeight;
    m_Rect.left = crtc->x;
    m_Rect.top = crtc->y;
    m_Rect.right = crtc->x + m_Width;
    m_Rect.bottom = crtc->y + m_Height;
    const drmModeModeInfo& m = crtc->mode;
    m_RefreshMilliHz = (m.htotal > 0 && m.vtotal > 0)
                           ? static_cast<int>((static_cast<int64_t>(m.clock) * 1000 * 1000) /
                                              (static_cast<int64_t>(m.htotal) * m.vtotal))
                           : static_cast<int>(m.vrefresh) * 1000;
    drmModeFreeCrtc(crtc);

    m_CrtcIndex = crtcIndex(m_Card, m_CrtcId);
    if (m_CrtcIndex < 0) {
        error = "the CRTC is not in the card's list";
        return false;
    }

    // The planes of this CRTC: one primary, one cursor (if the compositor uses
    // a hardware cursor — GNOME does, and on the VM that did not, the pointer
    // was simply inside the primary buffer).
    //
    // The primary is found by what it is doing: it holds the buffer being
    // scanned out, so it is attached to our CRTC right now. The cursor plane is
    // found by what it CAN do — possible_crtcs — and never by its attachment:
    // a cursor plane is attached only while the pointer is shown, and the
    // moment a session opens is exactly when it tends not to be. X does not
    // light it before the first pointer motion; GNOME unplugs it while the
    // user types. Read by attachment, the plane was then missed, the capture
    // said "no cursor plane (pointer is in the picture)", and the pointer was
    // in neither — a mouse that vanished the moment it entered the stream.
    // Measured 12/09/2026 on a virtio-gpu guest (issue #15): plane 33 was the
    // CRTC's cursor plane, crtc_id 0 at start, fb 45 once the mouse moved.
    // A plane that is not lit costs nothing to watch: updateCursor() reads
    // FB_ID 0 and reports the pointer hidden until it appears.
    m_PrimaryPlane = m_CursorPlane = 0;
    m_PropSrcX = m_PropSrcY = m_PropSrcW = m_PropSrcH = 0;
    m_PropPrimaryCrtcX = m_PropPrimaryCrtcY = m_PropPrimaryCrtcW = m_PropPrimaryCrtcH = 0;
    m_PropRotation = m_PropCursorRotation = 0;
    const uint32_t crtcBit = 1u << static_cast<unsigned>(m_CrtcIndex);
    bool cursorAttached = false;
    drmModePlaneRes* planes = drmModeGetPlaneResources(m_Card);
    for (uint32_t i = 0; planes && i < planes->count_planes; ++i) {
        drmModePlane* p = drmModeGetPlane(m_Card, planes->planes[i]);
        if (!p) continue;
        const bool attached = p->crtc_id == m_CrtcId;
        const bool possible = (p->possible_crtcs & crtcBit) != 0;
        if (attached || possible) {
            PlaneProps props;
            if (readPlaneProps(m_Card, p->plane_id, props)) {
                if (props.typeValue == DRM_PLANE_TYPE_PRIMARY) {
                    if (attached) {
                        m_PrimaryPlane = p->plane_id;
                        m_PropSrcX = props.srcX;
                        m_PropSrcY = props.srcY;
                        m_PropSrcW = props.srcW;
                        m_PropSrcH = props.srcH;
                        m_PropPrimaryCrtcX = props.crtcX;
                        m_PropPrimaryCrtcY = props.crtcY;
                        m_PropPrimaryCrtcW = props.crtcW;
                        m_PropPrimaryCrtcH = props.crtcH;
                        m_PropRotation = props.rotation;
                    }
                } else if (props.typeValue == DRM_PLANE_TYPE_CURSOR) {
                    // One attached to us beats one that merely could be: a
                    // card with several CRTCs has a cursor plane per CRTC,
                    // each able to serve any of them.
                    if (!m_CursorPlane || (attached && !cursorAttached)) {
                        m_CursorPlane = p->plane_id;
                        m_PropCrtcX = props.crtcX;
                        m_PropCrtcY = props.crtcY;
                        m_PropFbId = props.fbId;
                        m_PropHotspotX = props.hotspotX;
                        m_PropHotspotY = props.hotspotY;
                        m_PropCursorRotation = props.rotation;
                        cursorAttached = attached;
                    }
                }
            }
        }
        drmModeFreePlane(p);
    }
    if (planes) drmModeFreePlaneResources(planes);

    if (!m_PrimaryPlane) {
        error = "no primary plane on the display's CRTC";
        return false;
    }
    return true;
}

bool KmsCapture::start(std::string& error)
{
    stop();

    m_Card = ::open(m_CardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (m_Card < 0) {
        error = "cannot open " + m_CardPath + " (" + errnoText() + ")";
        return false;
    }
    // A package gives the capability GETFB2 needs to moonlightweb-kms and to
    // nothing else; this process then asks it for each buffer.
    if (KmsHelperClient::wanted()) {
        m_CardIndex = KmsHelperClient::cardIndex(m_CardPath);
        if (m_CardIndex >= 0) m_Helper = std::make_unique<KmsHelperClient>();
    }
    // Universal planes is what exposes the primary and cursor planes as
    // objects; without it only overlays are listed and the CRTC's buffer has
    // to be read through the legacy CRTC ioctl, which cannot see the cursor.
    drmSetClientCap(m_Card, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    // And atomic, for reading only. A plane's state lives in its properties —
    // FB_ID, CRTC_X, CRTC_Y — and the kernel hands those out as ZERO to a
    // client that has not asked for atomic, whatever the compositor actually
    // put on the plane. Measured on a 780M under GNOME (07/09/2026): the same
    // read returns FB_ID 0 without the cap and FB_ID 162 with it. Without it
    // updateCursor() therefore sees "no framebuffer" forever, calls the pointer
    // invisible, and the mouse exists on no client at all — not composited into
    // the picture on a phone, not handed to a desktop browser to draw. We never
    // modeset, so the cap only changes what we are allowed to read; a driver
    // without atomic refuses it and we are no worse off than before.
    drmSetClientCap(m_Card, DRM_CLIENT_CAP_ATOMIC, 1);
    // And the virtualized cursor plane. Since Linux 6.8 the drivers of the
    // virtual machines' adapters — virtio-gpu, QXL, vmwgfx, vboxvideo — HIDE
    // their cursor plane from every client that has not declared this: their
    // pointer is drawn by the hypervisor, which needs the hotspot to place it,
    // and a client unaware of that would set the plane without one. Without
    // the cap the plane list holds the primary alone, this capture concludes
    // "no cursor plane (pointer is in the picture)", and on a guest whose X
    // server uses the hardware cursor the pointer is in the picture no more
    // than it is on the plane: the mouse simply vanishes over the stream —
    // issue #15, measured 12/09/2026 on a virtio-gpu guest under Linux 6.12
    // (the plane is 33; listed only with the cap). Declared, the plane comes
    // back and brings HOTSPOT_X/Y with it, the one thing this route lacked. A
    // kernel or driver without the cap refuses it, and nothing changes.
    drmSetClientCap(m_Card, DRM_CLIENT_CAP_CURSOR_PLANE_HOTSPOT, 1);

    char* render = drmGetRenderDeviceNameFromFd(m_Card);
    m_RenderNode = render ? render : "";
    if (render) ::free(render);

    if (!resolveTopology(error)) {
        stop();
        return false;
    }

    // Prove the privilege now, at start, rather than on the first frame: a
    // capture that opens fine and then hands out zero handles is the confusing
    // version of this failure.
    drmModePlane* p = drmModeGetPlane(m_Card, m_PrimaryPlane);
    if (!p) {
        error = "the primary plane vanished";
        stop();
        return false;
    }
    if (p->fb_id) {
        KmsBuffer buffer;
        uint32_t fbId = p->fb_id;
        int errorCode = 0;
        if (!readPrimaryFramebuffer(fbId, buffer, error, errorCode)) {
            drmModeFreePlane(p);
            stop();
            return false;
        }
        m_Fourcc = buffer.fourcc;
        buffer.close();
    }
    drmModeFreePlane(p);

    // A display turned against its panel (see the header): the buffer holds
    // the desktop as P⁻¹∘T says, and everything this capture reports — its
    // size, its rectangle, the pointer — is the desktop's, upright. Unread, T
    // is P: a compositor that turns the panel in hardware, or nothing turned.
    m_RotationValue = 0;
    m_PlaneOrientation = Orientation{};
    if (m_PropRotation && planeProperty(m_Card, m_PrimaryPlane, m_PropRotation, m_RotationValue))
        m_PlaneOrientation = orientationFromDrmRotation(m_RotationValue);
    m_PanelTransform = m_DesktopKnown ? m_DesktopTransform : m_PlaneOrientation;
    m_Orientation = compose(inverse(m_PlaneOrientation), m_PanelTransform);
    orientedSize(m_ModeWidth, m_ModeHeight, m_PanelTransform, m_Width, m_Height);
    m_Rect.right = m_Rect.left + m_Width;
    m_Rect.bottom = m_Rect.top + m_Height;
    m_PointerTurns = !m_PanelTransform.upright();
    m_HeldPointer = HeldPointer{};
    m_PointerCut = UprightPointerCut{};

    m_LastFbId = 0;
    m_WindowSaid = false;
    m_ScaledSaid = false;
    m_LostReason.clear();
    m_LeftPlane.read();
    m_LeftPlaneSaid = false;
    m_InPlaceSaid = false;
    m_InPlaceFrames = 0;
    m_CursorFbId = 0;
    m_Cursor = CursorState{};
    m_SteadyOriginUs = steadyNowUs();

    std::string turned;
    if (!m_PanelTransform.upright())
        turned = ", the display turned " + std::to_string(m_PanelTransform.degrees()) + "°" +
                 (m_PanelTransform.mirrored ? " and mirrored" : "") + " against its panel (" +
                 (m_DesktopKnown ? m_DesktopSource : std::string("the plane's own rotation")) +
                 (m_Orientation.upright() ? "), turned by the plane itself: its buffer is upright"
                                          : "): its pictures are turned upright in the conversion");
    log::info("[native] KMS capture started: " + std::to_string(m_Width) + "x" +
              std::to_string(m_Height) + " @ " + std::to_string(m_RefreshMilliHz / 1000) +
              " Hz on " + m_CardPath + " connector " + std::to_string(m_ConnectorId) + ", crtc " +
              std::to_string(m_CrtcId) + ", primary plane " + std::to_string(m_PrimaryPlane) +
              (m_CursorPlane ? ", cursor plane " + std::to_string(m_CursorPlane)
                             : ", no cursor plane (pointer is in the picture)") +
              ", render node " + m_RenderNode + turned);
    return true;
}

bool KmsCapture::readFramebuffer(uint32_t planeId, uint32_t fbId, KmsBuffer& out,
                                 std::string& error, int* errorCode)
{
    if (errorCode) *errorCode = 0;
    if (m_Helper)
        return m_Helper->read(static_cast<uint32_t>(m_CardIndex), m_CrtcId, planeId, fbId, out,
                              error, errorCode);
    return readOwnFramebuffer(m_Card, fbId, out, error);
}

bool KmsCapture::readPrimaryFramebuffer(uint32_t& fbId, KmsBuffer& out, std::string& error,
                                        int& errorCode)
{
    // The helper only hands out the buffer the plane shows when it reads it.
    // A compositor that flips right after the vblank (a fullscreen app shown
    // directly, issue #81) can replace it in between: its new one is taken.
    for (int reread = 0;; ++reread) {
        if (readFramebuffer(m_PrimaryPlane, fbId, out, error, &errorCode)) return true;
        if (errorCode != ENOENT || reread == kLeftPlaneRereads) return false;
        drmModePlane* p = drmModeGetPlane(m_Card, m_PrimaryPlane);
        if (!p) return false;
        const uint32_t shown = p->fb_id;
        const uint32_t crtc = p->crtc_id;
        drmModeFreePlane(p);
        if (!shown || crtc != m_CrtcId) return false;
        fbId = shown;
    }
}

bool KmsCapture::exportFramebuffer(uint32_t& fbId, KmsFrame& frame, std::string& error,
                                   int& errorCode)
{
    KmsBuffer buffer;
    if (!readPrimaryFramebuffer(fbId, buffer, error, errorCode)) return false;

    // The previous buffer's fds go now, with the new one replacing them — see
    // the note in acquire(). Not before: a buffer that could not be read
    // leaves the last picture whole.
    closeFrameFds();
    frame = KmsFrame{};
    frame.width = static_cast<int>(buffer.width);
    frame.height = static_cast<int>(buffer.height);
    frame.fourcc = buffer.fourcc;
    frame.modifier = buffer.modifier;
    // Held until the frame is released (closeFrameFds): one per buffer object.
    m_HeldCount = 0;
    for (int i = 0; i < buffer.fdCount; ++i)
        m_HeldFds[m_HeldCount++] = buffer.fds[i];
    for (int i = 0; i < buffer.planeCount; ++i) {
        frame.fds[i] = buffer.fdOf(i);
        frame.offsets[i] = buffer.offsets[i];
        frame.pitches[i] = buffer.pitches[i];
    }
    frame.planeCount = buffer.planeCount;
    return true;
}

ScanoutWindow KmsCapture::primaryWindow(int bufferWidth, int bufferHeight)
{
    uint64_t srcX = 0, srcY = 0, srcW = 0, srcH = 0;
    // CRTC_X/Y are signed in the kernel's uAPI: a plane hanging off the
    // top-left reads as a huge unsigned value, which never matches 0.
    uint64_t dstX = 0, dstY = 0, dstW = 0, dstH = 0;
    uint64_t rotation = m_RotationValue;
    if ((m_PropSrcW && m_PropSrcH) || m_PropRotation) {
        // One read for them all: a buffer changes at every flip, and a name
        // lookup per property would be a dozen ioctls each time.
        drmModeObjectProperties* props =
            drmModeObjectGetProperties(m_Card, m_PrimaryPlane, DRM_MODE_OBJECT_PLANE);
        for (uint32_t i = 0; props && i < props->count_props; ++i) {
            const uint32_t id = props->props[i];
            const uint64_t value = props->prop_values[i];
            if (id == m_PropSrcX)
                srcX = value;
            else if (id == m_PropSrcY)
                srcY = value;
            else if (id == m_PropSrcW)
                srcW = value;
            else if (id == m_PropSrcH)
                srcH = value;
            else if (id == m_PropRotation)
                rotation = value;
            else if (id == m_PropPrimaryCrtcX)
                dstX = value;
            else if (id == m_PropPrimaryCrtcY)
                dstY = value;
            else if (id == m_PropPrimaryCrtcW)
                dstW = value;
            else if (id == m_PropPrimaryCrtcH)
                dstH = value;
        }
        if (props) drmModeFreeObjectProperties(props);
    }
    // The plane turned another way than at start: the compositor configured
    // the display anew (Mutter stops turning in hardware what it turns in its
    // own drawing, or the other way round). A new configuration: the caller
    // starts over, as it does for a mode change.
    if (rotation != m_RotationValue) {
        log::info("[native] KMS: the primary plane's rotation changed (" +
                  std::to_string(m_RotationValue) + " -> " + std::to_string(rotation) +
                  ") — starting the capture over");
        m_LostReason = "the primary plane's rotation changed";
        return ScanoutWindow{};
    }
    // The window the plane reads is the panel's size, turned as the plane
    // turns it: a buffer held upright on a panel the plane turns a quarter is
    // the panel's height wide. 16.16 fixed point; an X server places its
    // screens on whole pixels.
    int windowWidth = 0, windowHeight = 0;
    orientedSize(m_ModeWidth, m_ModeHeight, m_PlaneOrientation, windowWidth, windowHeight);
    // A scaling plane (issue #81): only upright, where CRTC_* and SRC_* are
    // in the same axes, and only where the caller can scale it back.
    ScanoutTarget target;
    target.acceptScaled = m_AcceptScaled && m_PlaneOrientation.upright() &&
                          m_Orientation.upright() && m_PropPrimaryCrtcX && m_PropPrimaryCrtcY &&
                          m_PropPrimaryCrtcW && m_PropPrimaryCrtcH;
    target.x = static_cast<int64_t>(static_cast<int32_t>(dstX));
    target.y = static_cast<int64_t>(static_cast<int32_t>(dstY));
    target.width = static_cast<int64_t>(dstW);
    target.height = static_cast<int64_t>(dstH);
    const ScanoutWindow window =
        scanoutWindow(bufferWidth, bufferHeight, windowWidth, windowHeight,
                      static_cast<int64_t>(srcX >> 16), static_cast<int64_t>(srcY >> 16),
                      static_cast<int64_t>(srcW >> 16), static_cast<int64_t>(srcH >> 16), target);
    if (!window.usable)
        m_LostReason = "the primary plane shows a " + std::to_string(srcW >> 16) + "x" +
                       std::to_string(srcH >> 16) + " window at " + std::to_string(srcX >> 16) +
                       "," + std::to_string(srcY >> 16) + " of a " + std::to_string(bufferWidth) +
                       "x" + std::to_string(bufferHeight) + " buffer onto " +
                       std::to_string(static_cast<int32_t>(dstX)) + "," +
                       std::to_string(static_cast<int32_t>(dstY)) + " " + std::to_string(dstW) +
                       "x" + std::to_string(dstH) + " of a " + std::to_string(windowWidth) + "x" +
                       std::to_string(windowHeight) + " display" +
                       (m_AcceptScaled ? "" : " (scaling not available on this conversion)");
    return window;
}

bool KmsCapture::updateCursor()
{
    if (!m_CursorPlane) return false;

    uint64_t fbId = 0, x = 0, y = 0, hotX = 0, hotY = 0;
    if (!planeProperty(m_Card, m_CursorPlane, m_PropFbId, fbId)) return false;
    planeProperty(m_Card, m_CursorPlane, m_PropCrtcX, x);
    planeProperty(m_Card, m_CursorPlane, m_PropCrtcY, y);
    // The hotspot, where the plane has one (virtualized adapters, see start()).
    // Read with the position: a shape keeps its hotspot, but the compositor
    // sets the two together and a stale one aims the pointer wrong.
    if (m_PropHotspotX) planeProperty(m_Card, m_CursorPlane, m_PropHotspotX, hotX);
    if (m_PropHotspotY) planeProperty(m_Card, m_CursorPlane, m_PropHotspotY, hotY);

    bool changed = false;
    // A new image was read for a turned display's pointer (m_PointerTurns).
    bool shapeRead = false;
    const bool visible = fbId != 0;
    // CRTC_X/Y are signed in the kernel (a cursor can be half off the left
    // edge) but the property carries them as unsigned 64-bit.
    const int px = static_cast<int>(static_cast<int32_t>(x));
    const int py = static_cast<int>(static_cast<int32_t>(y));
    const int hx = static_cast<int>(static_cast<int32_t>(hotX));
    const int hy = static_cast<int>(static_cast<int32_t>(hotY));

    if (visible && fbId != m_CursorFbId) {
        // The pointer's image changed. It is a small linear ARGB buffer, read
        // once per shape through a CPU mapping — rare (a shape lasts thousands
        // of frames), and a GPU path for 256 KB would be a lot of machinery for
        // no latency anyone could measure.
        KmsBuffer buffer;
        std::string why;
        if (readFramebuffer(m_CursorPlane, static_cast<uint32_t>(fbId), buffer, why) &&
            buffer.planeCount > 0) {
            const size_t size =
                static_cast<size_t>(buffer.pitches[0]) * buffer.height + buffer.offsets[0];
            void* map = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, buffer.fdOf(0), 0);
            if (map != MAP_FAILED) {
                const int w = static_cast<int>(buffer.width);
                const int h = static_cast<int>(buffer.height);
                const auto* base = static_cast<const uint8_t*>(map) + buffer.offsets[0];
                if (m_PointerTurns) {
                    // A display turned against its panel: the image is kept as
                    // the plane holds it, and stood upright below with the
                    // hotspot (OrientedPointer.h).
                    m_HeldPointer.width = w;
                    m_HeldPointer.height = h;
                    m_HeldPointer.pixels.assign(static_cast<size_t>(w) * h * 4, 0);
                    for (int row = 0; row < h; ++row)
                        std::memcpy(&m_HeldPointer.pixels[static_cast<size_t>(row) * w * 4],
                                    base + static_cast<size_t>(row) * buffer.pitches[0],
                                    static_cast<size_t>(w) * 4);
                    shapeRead = true;
                } else {
                    m_Cursor.width = w;
                    m_Cursor.height = h;
                    m_Cursor.pixels.assign(static_cast<size_t>(w) * h * 4, 0);
                    m_Cursor.invert.assign(static_cast<size_t>(w) * h, 0);
                    int inkW = 0, inkH = 0;
                    for (int row = 0; row < h; ++row) {
                        const uint8_t* src = base + static_cast<size_t>(row) * buffer.pitches[0];
                        uint8_t* dst = &m_Cursor.pixels[static_cast<size_t>(row) * w * 4];
                        // ARGB8888 little-endian is B,G,R,A in memory: BGRA, as
                        // CursorState wants it. Straight copy.
                        std::memcpy(dst, src, static_cast<size_t>(w) * 4);
                        for (int col = 0; col < w; ++col) {
                            if (dst[col * 4 + 3] != 0) {
                                if (col + 1 > inkW) inkW = col + 1;
                                if (row + 1 > inkH) inkH = row + 1;
                            }
                        }
                    }
                    m_Cursor.inkWidth = inkW;
                    m_Cursor.inkHeight = inkH;
                    ++m_Cursor.shapeVersion;
                }
                changed = true;
                ::munmap(map, size);
            }
        }
        buffer.close();
        m_CursorFbId = static_cast<uint32_t>(fbId);
    } else if (!visible) {
        m_CursorFbId = 0;
    }

    if (m_PointerTurns) {
        // The image stood upright when it or its hotspot changed, from how the
        // plane holds it: turned for the panel by the compositor, and by the
        // plane itself where it has a rotation of its own.
        if (shapeRead || m_HeldPointer.hotspotX != hx || m_HeldPointer.hotspotY != hy) {
            Orientation plane;
            uint64_t rotation = 0;
            if (m_PropCursorRotation &&
                planeProperty(m_Card, m_CursorPlane, m_PropCursorRotation, rotation))
                plane = orientationFromDrmRotation(rotation);
            m_HeldPointer.hotspotKnown = m_PropHotspotX != 0 && m_PropHotspotY != 0;
            m_HeldPointer.hotspotX = hx;
            m_HeldPointer.hotspotY = hy;
            standPointerUpright(m_HeldPointer, compose(inverse(plane), m_PanelTransform), m_Cursor,
                                m_PointerCut);
            ++m_Cursor.shapeVersion;
            changed = true;
        }
        // The plane's place on the panel, as a place on the upright desktop.
        int ux = 0, uy = 0;
        placeUprightPointer(px, py, m_PointerCut, m_PanelTransform, m_Width, m_Height, ux, uy);
        if (m_Cursor.visible != visible || m_Cursor.x != ux || m_Cursor.y != uy) changed = true;
        m_Cursor.visible = visible;
        m_Cursor.x = ux;
        m_Cursor.y = uy;
        return changed;
    }

    if (m_Cursor.visible != visible || m_Cursor.x != px || m_Cursor.y != py) changed = true;
    // A hotspot change without a shape change does not happen; counted as a
    // shape change anyway, so the consumer that caches the shape by version
    // re-reads the hotspot beside it.
    if (m_Cursor.hotspotX != hx || m_Cursor.hotspotY != hy) {
        m_Cursor.hotspotX = hx;
        m_Cursor.hotspotY = hy;
        ++m_Cursor.shapeVersion;
        changed = true;
    }
    m_Cursor.visible = visible;
    // KMS positions the plane where the IMAGE goes — the compositor subtracted
    // the hotspot before placing it — which is exactly what CursorState::x/y
    // means. No hotspot to subtract here; the one reported above says where
    // inside the image the pointer aims, for whoever draws it elsewhere.
    m_Cursor.x = px;
    m_Cursor.y = py;
    return changed;
}

AcquireStatus KmsCapture::acquire(int timeoutMs, KmsFrame& frame)
{
    if (m_Card < 0) return AcquireStatus::Failed;
    // The frame handed out last time is NOT closed here. It stays valid until
    // a new buffer is exported (below), so a caller that only got a PointerOnly
    // or a Timeout can re-convert the picture it already has with the pointer
    // at its new place — the KMS equivalent of the desktop copy the Windows
    // session keeps for the same purpose, at the cost of no copy at all: the
    // compositor rotates between buffers, and holding the fd of one keeps it.

    const int64_t deadlineUs = steadyNowUs() + static_cast<int64_t>(timeoutMs) * 1000;
    bool cursorMoved = false;
    const int64_t periodUs = m_RefreshMilliHz > 0 ? 1000000000LL / m_RefreshMilliHz : 16667;

    for (;;) {
        int64_t vblankUs = 0;
        int64_t vblankSeq = -1;
        if (!m_Polled) {
            // Wait for the next vblank on OUR crtc. This is the display's
            // clock: the compositor flips at vblank, so a new buffer is visible
            // here within one vblank of being shown — the KMS equivalent of DDA
            // waking the caller on the present.
            drmVBlank vbl = {};
            vbl.request.type = static_cast<drmVBlankSeqType>(
                DRM_VBLANK_RELATIVE |
                ((static_cast<unsigned>(m_CrtcIndex) << DRM_VBLANK_HIGH_CRTC_SHIFT) &
                 DRM_VBLANK_HIGH_CRTC_MASK));
            vbl.request.sequence = 1;
            if (drmWaitVBlank(m_Card, &vbl) != 0) {
                const int err = errno;
                // On the FIRST wait of a capture, before any frame was handed
                // out, a refusal is a driver with no vblank at all (hyperv_drm
                // answers EOPNOTSUPP) rather than a CRTC going away: switch to
                // polling — see the header. Later in the session the same
                // errors mean what they always did.
                if (m_LastFbId == 0 &&
                    (err == EOPNOTSUPP || err == ENOTSUP || err == ENOTTY || err == EINVAL)) {
                    m_Polled = true;
                    m_NextPollUs = steadyNowUs() + periodUs;
                    log::info("[native] KMS: this driver has no vblank (" + errnoText() +
                              ") — polling the scanout buffer at " +
                              std::to_string(m_RefreshMilliHz / 1000) +
                              " Hz and fingerprinting its content");
                    continue;
                }
                // EINVAL/EBUSY here is the CRTC going away: a mode change, the
                // screen turning off. Recoverable through start().
                m_LostReason = "the vblank wait failed (" + errnoText() + ")";
                return AcquireStatus::Lost;
            }
            vblankUs = static_cast<int64_t>(vbl.reply.tval_sec) * 1000000 + vbl.reply.tval_usec;
            vblankSeq = vbl.reply.sequence;
        } else {
            // Our own clock at the display's rate; re-anchored when we fell
            // behind rather than catching up in a burst.
            const int64_t now = steadyNowUs();
            if (m_NextPollUs <= now) m_NextPollUs = now + periodUs;
            std::this_thread::sleep_for(std::chrono::microseconds(m_NextPollUs - now));
            m_NextPollUs += periodUs;
            vblankUs = steadyNowUs();
        }

        cursorMoved |= updateCursor();

        drmModePlane* p = drmModeGetPlane(m_Card, m_PrimaryPlane);
        if (!p) {
            m_LostReason = "the primary plane could not be read";
            return AcquireStatus::Lost;
        }
        const uint32_t fbId = p->fb_id;
        const uint32_t crtc = p->crtc_id;
        drmModeFreePlane(p);
        if (!fbId || crtc != m_CrtcId) {
            m_LostReason = !fbId ? "the primary plane shows no buffer"
                                 : "the primary plane moved to another CRTC";
            return AcquireStatus::Lost;
        }

        // The same buffer with a new picture in it: an X server that draws into
        // the buffer it scans out instead of flipping says so by its damage
        // (X11Damage) — read again, exactly as a new buffer is.
        const bool redrawn = fbId == m_LastFbId && !m_Polled && m_InPlace && m_InPlace();
        if (fbId != m_LastFbId || redrawn) {
            // A flip shows whatever was drawn before it: the flag goes with it.
            if (!redrawn && m_InPlace) m_InPlace();
            // The previous buffer's fds go once a new one is read (in
            // exportFramebuffer) — see the note at the top.
            std::string error;
            int errorCode = 0;
            uint32_t readFb = fbId;
            if (!exportFramebuffer(readFb, frame, error, errorCode)) {
                // Every buffer left the plane before it was read: the last
                // picture stays, the next vblank tries again — for a while.
                if (errorCode == ENOENT && m_LeftPlane.missed(steadyNowUs())) {
                    if (!m_LeftPlaneSaid) {
                        m_LeftPlaneSaid = true;
                        log::info("[native] KMS: the plane's buffer was replaced before it "
                                  "could be read — keeping the last picture and trying again "
                                  "at the next vblank");
                    }
                    if (steadyNowUs() >= deadlineUs)
                        return cursorMoved ? AcquireStatus::PointerOnly : AcquireStatus::Timeout;
                    continue;
                }
                log::warning("[native] KMS: " + error);
                m_LostReason = errorCode == ENOENT
                                   ? "the plane's buffers kept being replaced before they "
                                     "could be read"
                                   : "the buffer could not be exported";
                return AcquireStatus::Lost;
            }
            m_LeftPlane.read();
            // The picture's window of the buffer: all of it, or — an X11
            // desktop over several screens — this display's part of the root
            // window (ScanoutWindow.h). Anything else is the mode changing
            // under us: the caller rebuilds everything.
            const ScanoutWindow window = primaryWindow(frame.width, frame.height);
            if (!window.usable) {
                closeFrameFds();
                return AcquireStatus::Lost;
            }
            if (window.windowed) {
                frame.bufferWidth = frame.width;
                frame.bufferHeight = frame.height;
                frame.sourceX = window.x;
                frame.sourceY = window.y;
                frame.width = m_Width;
                frame.height = m_Height;
                if (window.scaled) {
                    // The plane scales this window onto the whole display
                    // (issue #81): the converter samples it at its own size.
                    frame.scaledWidth = window.width;
                    frame.scaledHeight = window.height;
                    if (!m_ScaledSaid) {
                        m_ScaledSaid = true;
                        log::info("[native] KMS: the primary plane scales a " +
                                  std::to_string(window.width) + "x" +
                                  std::to_string(window.height) + " window of a " +
                                  std::to_string(frame.bufferWidth) + "x" +
                                  std::to_string(frame.bufferHeight) + " buffer onto this " +
                                  std::to_string(m_Width) + "x" + std::to_string(m_Height) +
                                  " display (a fullscreen app shown directly) — converting "
                                  "that window to the display's size");
                    }
                } else if (!m_WindowSaid) {
                    m_WindowSaid = true;
                    log::info("[native] KMS: this display is a " + std::to_string(m_Width) + "x" +
                              std::to_string(m_Height) + " window at " + std::to_string(window.x) +
                              "," + std::to_string(window.y) + " of a " +
                              std::to_string(frame.bufferWidth) + "x" +
                              std::to_string(frame.bufferHeight) +
                              " buffer (an X11 desktop over several screens) — converting that "
                              "window");
                }
            }
            // A display turned against its panel: the buffer holds the desktop
            // turned, in the panel's shape. The frame is the desktop's size,
            // and says how the buffer holds it.
            frame.orientation = m_Orientation;
            if (!m_Orientation.upright() && !window.windowed) {
                frame.bufferWidth = frame.width;
                frame.bufferHeight = frame.height;
                frame.width = m_Width;
                frame.height = m_Height;
            }
            m_LastFbId = readFb;
            // The vblank timestamp is CLOCK_MONOTONIC, which is what
            // steady_clock is on Linux: same domain, no conversion.
            frame.capturedUs = steadyNowUs();
            frame.presentUs = vblankUs;
            frame.presentRawUs = vblankUs;
            frame.sequence = vblankSeq;
            frame.accumulated = 1;
            // ⚠️ Capped at "now", for the same reason as WgcCapture. The kernel
            // does not read the vblank's time off a clock when the interrupt
            // fires: it PREDICTS the edge from the scanout position, and the
            // prediction lands a few hundred microseconds ahead of the wake-up
            // (measured: 406 µs on a 780M at 60 Hz). Left alone that is a
            // negative capture latency, and the link governor reads the
            // client's one-way delay off (arrival − present) — a present in the
            // future has it cut the bitrate on a healthy link.
            if (frame.presentUs > frame.capturedUs) frame.presentUs = frame.capturedUs;
            if (redrawn) {
                ++m_InPlaceFrames;
                if (!m_InPlaceSaid) {
                    m_InPlaceSaid = true;
                    log::info("[native] KMS: the X server draws into the scanned-out buffer "
                              "without flipping — the same buffer is read again on its damage");
                }
            }
            m_LastFrame = frame;
            if (m_Polled) {
                // Map the held buffer once for the hold, and remember what it
                // looks like now.
                const size_t length = static_cast<size_t>(frame.offsets[0]) +
                                      static_cast<size_t>(frame.pitches[0]) *
                                          static_cast<size_t>(frame.importHeight());
                void* map = ::mmap(nullptr, length, PROT_READ, MAP_SHARED, frame.fds[0], 0);
                if (map != MAP_FAILED) {
                    m_HeldMap = map;
                    m_HeldMapLength = length;
                }
                m_LastFingerprint = fingerprintHeld();
            }
            return AcquireStatus::Ok;
        }

        if (m_Polled && m_HeldMap) {
            // Same buffer id. On a single-buffer driver the compositor drew into
            // it in place, so the id can never say; the content does.
            const uint64_t now = fingerprintHeld();
            if (now != m_LastFingerprint) {
                m_LastFingerprint = now;
                frame = m_LastFrame;
                frame.capturedUs = steadyNowUs();
                frame.presentUs = vblankUs > frame.capturedUs ? frame.capturedUs : vblankUs;
                return AcquireStatus::Ok;
            }
        }

        if (steadyNowUs() >= deadlineUs)
            return cursorMoved ? AcquireStatus::PointerOnly : AcquireStatus::Timeout;
    }
}

uint64_t KmsCapture::fingerprintHeld()
{
    if (!m_HeldMap) return 0;
    // A fold, not a hash: every word contributes, so a change anywhere in the
    // picture — a caret, a clock digit — moves the result; the multiply keeps
    // two swapped words from cancelling. Memory-bound, about a millisecond for
    // 1080p, and it vectorises.
    dma_buf_sync sync = {};
    sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
    ::ioctl(m_LastFrame.fds[0], DMA_BUF_IOCTL_SYNC, &sync);
    const auto* words = reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(m_HeldMap) +
                                                          m_LastFrame.offsets[0]);
    // A turned display's picture is the buffer's width tall — more rows than
    // the mapping holds — so its buffer is read by the buffer's own rows.
    const int rows =
        m_LastFrame.orientation.upright() ? m_LastFrame.height : m_LastFrame.importHeight();
    // Never past the mapping, whatever the rows say: the bound is the mapping's
    // own length, so a later change to either cannot read beyond it.
    const size_t mapped = m_HeldMapLength > m_LastFrame.offsets[0]
                              ? m_HeldMapLength - static_cast<size_t>(m_LastFrame.offsets[0])
                              : 0;
    const size_t wanted = static_cast<size_t>(m_LastFrame.pitches[0]) * static_cast<size_t>(rows);
    const size_t count = (wanted < mapped ? wanted : mapped) / sizeof(uint64_t);
    uint64_t acc = 0x9E3779B97F4A7C15ULL;
    for (size_t i = 0; i < count; ++i)
        acc = (acc ^ words[i]) * 0x100000001B3ULL;
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ::ioctl(m_LastFrame.fds[0], DMA_BUF_IOCTL_SYNC, &sync);
    return acc;
}

void KmsCapture::closeFrameFds()
{
    if (m_HeldMap) ::munmap(m_HeldMap, m_HeldMapLength);
    m_HeldMap = nullptr;
    m_HeldMapLength = 0;
    for (int i = 0; i < m_HeldCount; ++i)
        if (m_HeldFds[i] >= 0) ::close(m_HeldFds[i]);
    m_HeldCount = 0;
}

void KmsCapture::release()
{
    closeFrameFds();
}

void KmsCapture::stop()
{
    closeFrameFds();
    m_Helper.reset();
    m_CardIndex = -1;
    if (m_Card >= 0) ::close(m_Card);
    m_Card = -1;
    m_CrtcId = 0;
    m_PrimaryPlane = m_CursorPlane = 0;
    m_LastFbId = 0;
}

} // namespace mw::native::capture
