#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QStyleFactory>
#include <QVBoxLayout>

namespace theme {

void apply(QApplication& app)
{
    app.setStyle(QStyleFactory::create("Fusion"));
    QFont font("Segoe UI", 9);
    font.setHintingPreference(QFont::PreferNoHinting);
    app.setFont(font);

    QPalette p;
    const QColor text(kText), dim(kTextDim), accent(kAccent);
    p.setColor(QPalette::Window, QColor(kPanel));
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, QColor(kBackground));
    p.setColor(QPalette::AlternateBase, QColor(kPanel));
    p.setColor(QPalette::ToolTipBase, QColor(0x2a, 0x2d, 0x33));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(0x2e, 0x31, 0x37));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Link, accent);
    for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
        p.setColor(QPalette::Disabled, role, QColor(0x5a, 0x5e, 0x66));
    app.setPalette(p);

    app.setStyleSheet(R"(
        QMainWindow { background: #141518; }
        QSplitter::handle { background: #141518; }
        QSplitter::handle:horizontal { width: 4px; }
        QSplitter::handle:vertical { height: 4px; }

        QWidget#panel { background: #1f2125; border-radius: 6px; }
        QWidget#panelHeader { background: #25282d; border-top-left-radius: 6px; border-top-right-radius: 6px; }
        QLabel#panelTitle { color: #a3a8b2; font-size: 8pt; font-weight: 600; letter-spacing: 1px; }

        QMenuBar { background: #141518; padding: 2px 4px; }
        QMenuBar::item { padding: 5px 10px; border-radius: 4px; background: transparent; }
        QMenuBar::item:selected { background: #2a2d33; }
        QMenu { background: #24272c; border: 1px solid #34373e; padding: 5px; border-radius: 6px; }
        QMenu::item { padding: 6px 28px 6px 14px; border-radius: 4px; }
        QMenu::item:selected { background: #4c8dff; color: white; }
        QMenu::item:disabled { color: #5a5e66; }
        QMenu::separator { height: 1px; background: #34373e; margin: 5px 8px; }
        QMenu::indicator { width: 14px; height: 14px; left: 6px; }

        QStatusBar { background: #141518; color: #8a8f99; }
        QStatusBar::item { border: none; }
        QStatusBar QLabel { color: #8a8f99; padding: 0 8px; }

        QToolButton { border: none; border-radius: 5px; padding: 4px; color: #d7dae0; background: transparent; }
        QToolButton:hover { background: #33373e; }
        QToolButton:pressed { background: #3d4350; }
        QToolButton:disabled { background: transparent; }
        QToolButton#playButton { background: #4c8dff; border-radius: 19px; }
        QToolButton#playButton:hover { background: #6aa0ff; }
        QToolButton#playButton:pressed { background: #3b78e6; }
        QToolButton#textButton { padding: 4px 10px; color: #d7dae0; }

        QLabel#timecode { font-family: Consolas, monospace; font-size: 17px; color: #f1f3f5; }
        QLabel#duration { font-family: Consolas, monospace; font-size: 12px; color: #6e737d; }

        QListWidget { background: #1f2125; border: none; outline: none; }

        QScrollBar:horizontal { background: transparent; height: 10px; margin: 0 2px; }
        QScrollBar::handle:horizontal { background: #3a3e46; border-radius: 4px; min-width: 40px; margin: 2px 0; }
        QScrollBar::handle:horizontal:hover { background: #4a4f58; }
        QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 0; }
        QScrollBar::handle:vertical { background: #3a3e46; border-radius: 4px; min-height: 40px; margin: 0 2px; }
        QScrollBar::handle:vertical:hover { background: #4a4f58; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

        QPushButton { background: #2e3137; border: 1px solid #3a3e46; border-radius: 5px; padding: 6px 16px; }
        QPushButton:hover { background: #383c43; }
        QPushButton:pressed { background: #2a2d33; }
        QPushButton:default { background: #4c8dff; border-color: #4c8dff; color: white; }
        QPushButton:default:hover { background: #6aa0ff; }
        QPushButton:disabled { color: #5a5e66; background: #26292e; border-color: #2e3137; }
        QComboBox, QLineEdit { background: #16171a; border: 1px solid #34373e; border-radius: 5px; padding: 5px 8px; }
        QComboBox:focus, QLineEdit:focus { border-color: #4c8dff; }
        QComboBox QAbstractItemView { background: #24272c; border: 1px solid #34373e; selection-background-color: #4c8dff; }
        QProgressBar { background: #16171a; border: 1px solid #34373e; border-radius: 5px; text-align: center; height: 18px; }
        QProgressBar::chunk { background: #4c8dff; border-radius: 4px; }
        QToolTip { background: #2a2d33; color: #d7dae0; border: 1px solid #3a3e46; padding: 6px; border-radius: 4px; }
    )");
}

QWidget* panel(const QString& title, QWidget* content, QWidget* headerTools)
{
    auto* w = new QWidget;
    w->setObjectName("panel");
    w->setAttribute(Qt::WA_StyledBackground);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);

    auto* header = new QWidget;
    header->setObjectName("panelHeader");
    header->setAttribute(Qt::WA_StyledBackground);
    header->setFixedHeight(32);
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(12, 0, 6, 0);
    hl->setSpacing(2);
    auto* label = new QLabel(title.toUpper());
    label->setObjectName("panelTitle");
    hl->addWidget(label);
    hl->addStretch(1);
    if (headerTools)
        hl->addWidget(headerTools);

    l->addWidget(header);
    l->addWidget(content, 1);
    return w;
}

} // namespace theme
