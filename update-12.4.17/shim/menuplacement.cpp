// Menu and popup placement at fractional scale (PR #15's report).
//
// Before Live opens a menu, a context menu or another popup, it asks for the
// rectangle of the screen under the click point and picks the first of four
// places (below or above, right or left) that fits inside it. The answer came
// from Live's own screen list, made once at start from RandR: each screen in X
// pixels. Live's points are in Qt's coordinates, which at 125 % are 1/1.25 of
// X pixels (Qt 5 keeps a screen's top-left and scales its size), so Live saw a
// 1920x1200 screen where it had 1536x960, never flipped a menu up or left, and
// menus near the bottom or right edge were cut off by the screen. The list
// also has no panels.
//
// The shim answers the question itself, when Live asks: the Qt screen under
// the point, its work area (window.cpp's
// nativeWorkArea(): X pixels, KWin's scaled _NET_WORKAREA units handled), in
// Qt's coordinates. Live's own placement then works as it does at 100 %, and
// keeps menus off panels. Live's other uses of its list (dialog placement,
// the per-frame screen scale, the screen count) are unchanged.
// LIVE_MENU_PLACEMENT=0 turns this off.
//
// The function (screen rectangle at a point; rectangle as left, top, right,
// bottom, right and bottom exclusive, returned in rax:rdx):
//   Live 12.4.7   0x1fe1af0 (called by 0x2017b10, which first checks Live's
//                 test modes)
//   Live 12.4.16  0x20473a0
//   Live 11.3.43  0x1b8a810
#include "livebuild.h"
#include <QGuiApplication>
#include <QScreen>
#include <QThread>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <link.h>

void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);
bool redirectFunction(uintptr_t fn, const unsigned char *prologue, size_t len, void *target); // hook.cpp
QRect screenWorkArea(QScreen *screen); // window.cpp

namespace {

struct LivePoint {
    int32_t x, y;
};

struct LiveRect {
    int32_t left, top, right, bottom; // right and bottom exclusive
};

// push rbx; mov rbx, rdi; call (the screen list's owner); mov rcx, [rax]
const unsigned char kScreenAtPrologue[] = {0x53, 0x48, 0x89, 0xfb, 0xe8, 0x67, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x08};
const unsigned char kScreenAtPrologue11[] = {0x53, 0x48, 0x89, 0xfb, 0xe8, 0x77, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x08};

uintptr_t listOwner; // Live's function returning the owner of its screen list (screenAt's first call)
QRect lastTraced;

// What Live's own function answers: the first screen of Live's list (X
// pixels, made at start) that holds the point, else an empty rectangle. The
// list's owner comes from `listOwner`; its virtual slot 1 returns the list
// (begin, end) of 20-byte records: left, top, right, bottom, scale.
LiveRect liveScreenAt(const LivePoint *point)
{
    struct Record {
        LiveRect rect;
        float scale;
    };
    static_assert(sizeof(Record) == 20, "Live's screen record");
    void *owner = reinterpret_cast<void *(*)()>(listOwner)();
    if (!owner)
        return {};
    using ListFn = Record **(*)(void *);
    Record **list = (*reinterpret_cast<ListFn **>(owner))[1](owner);
    for (Record *r = list[0]; r != list[1]; ++r)
        if (point->x >= r->rect.left && point->x < r->rect.right && point->y >= r->rect.top && point->y < r->rect.bottom)
            return r->rect;
    return {};
}

LiveRect screenAt(const LivePoint *point)
{
    if (!qApp || QThread::currentThread() != qApp->thread())
        return liveScreenAt(point); // Qt's screens belong to the GUI thread (Live 11 asks from another one too)
    // A point on no screen gets an empty rectangle, as from Live's own list
    // (Live 11 then centres its Preferences window on the main window).
    QScreen *screen = QGuiApplication::screenAt(QPoint(point->x, point->y));
    if (!screen)
        return {};
    // X pixels to Qt's coordinates: the top-left stays, distances shrink by the
    // scale. Rounded inwards, so the area never reaches past the screen.
    const QRect geometry = screen->geometry();
    const qreal scale = screen->devicePixelRatio() > 0 ? screen->devicePixelRatio() : 1;
    const QPoint origin = geometry.topLeft();
    const auto toLive = [&](const QRect &work) {
        LiveRect r;
        r.left = origin.x() + int(std::ceil((work.left() - origin.x()) / scale - 1e-6));
        r.top = origin.y() + int(std::ceil((work.top() - origin.y()) / scale - 1e-6));
        r.right = origin.x() + int(std::floor((work.left() + work.width() - origin.x()) / scale + 1e-6));
        r.bottom = origin.y() + int(std::floor((work.top() + work.height() - origin.y()) / scale + 1e-6));
        return r;
    };
    LiveRect r = toLive(screenWorkArea(screen));
    // A point outside the work area: Live finds no place for the menu in a
    // rectangle without the point and squeezes it to an empty, flickering
    // scroll stub, so the whole screen is used. This happens with a
    // full-screen window over a panel, and with several screens under a window
    // manager that gives only one work area for the whole desktop, which can
    // end in the middle of a larger screen (window.cpp's nativeWorkArea).
    if (point->x < r.left || point->x >= r.right || point->y < r.top || point->y >= r.bottom)
        r = toLive(QRect(origin, geometry.size() * scale));
    const QRect traced(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
    if (traced != lastTraced) {
        lastTraced = traced;
        menufixTrace("menuplacement: screen area %d,%d", r.left, r.top);
        menufixTrace(" to %d,%d (scale %d/100)\n", r.right, r.bottom, qRound(scale * 100));
    }
    return r;
}

uintptr_t mainProgram()
{
    uintptr_t base = 0;
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *out) {
            *static_cast<uintptr_t *>(out) = info->dlpi_addr; // first entry = main program
            return 1;
        },
        &base);
    return base;
}

} // namespace

void installMenuPlacement()
{
    const char *off = getenv("LIVE_MENU_PLACEMENT");
    if (off && !strcmp(off, "0"))
        return;
    const uintptr_t at = liveAddress(0x1fe1af0, 0x1b8a810, 0x20473a0);
    if (!at)
        return;
    const bool live11 = liveBuild() == LiveBuild::Live11_3_43;
    const unsigned char *prologue = live11 ? kScreenAtPrologue11 : kScreenAtPrologue;
    const uintptr_t fn = mainProgram() + at;
    int32_t call; // the prologue's call rel32 (bytes 5..8, checked below with the rest)
    memcpy(&call, reinterpret_cast<const void *>(fn + 5), 4);
    listOwner = fn + 9 + call;
    const bool ok = redirectFunction(fn, prologue, sizeof kScreenAtPrologue, reinterpret_cast<void *>(&screenAt));
    menufixTrace("menuplacement: screen lookup replaced %d\n", ok);
}
