#pragma once

#include <QString>

class QApplication;
class QWidget;

namespace theme {

void apply(QApplication& app);

// A titled panel: a slim header bar (title on the left, optional tool buttons on the right)
// above the content.
QWidget* panel(const QString& title, QWidget* content, QWidget* headerTools = nullptr);

inline constexpr unsigned kWindow = 0x141518;
inline constexpr unsigned kBackground = 0x1b1d21;
inline constexpr unsigned kPanel = 0x1f2125;
inline constexpr unsigned kPanelHeader = 0x25282d;
inline constexpr unsigned kTrackHeader = 0x24272c;
inline constexpr unsigned kTrackLane = 0x1c1e22;
inline constexpr unsigned kTrackLaneAlt = 0x1a1c20;
inline constexpr unsigned kRuler = 0x23262b;
inline constexpr unsigned kText = 0xd7dae0;
inline constexpr unsigned kTextDim = 0x8a8f99;
inline constexpr unsigned kVideoClip = 0x3a63a8;
inline constexpr unsigned kAudioClip = 0x2f7a55;
inline constexpr unsigned kSelection = 0xffc857;
inline constexpr unsigned kPlayhead = 0xff5a5f;
inline constexpr unsigned kAccent = 0x4c8dff;

} // namespace theme
