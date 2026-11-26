#pragma once

#include <QColor>
#include <QCursor>
#include <QIcon>

// Vector icons drawn in code, so they stay sharp at any display scaling.
namespace icons {

enum class Id {
    Play, Pause, StepBack, StepForward, ToStart, ToEnd,
    Undo, Redo, Delete, RippleDelete, ZoomIn, ZoomOut, ZoomFit,
    Import, Export, Film, Audio,
    // timeline tools
    Select, TrackForward, Ripple, Rolling, Razor, Slip, Hand, ZoomTool, RateStretch, Pen, Type,
    // track controls
    Lock, Unlock, Eye, EyeOff, Magnet, Split, Plus, Link, Unlink,
};

QCursor cursor(Id id, int hotX, int hotY);

QIcon get(Id id, QColor color = QColor(0xd7, 0xda, 0xe0));
QIcon appIcon();

} // namespace icons
