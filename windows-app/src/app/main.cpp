#include "MainWindow.h"
#include "NewProjectDialog.h"
#include "PlaybackEngine.h"
#include "Theme.h"
#include "TitleRenderer.h"
#include "engine/Renderer.h"

#include "engine/FFmpeg.h"

#include <QApplication>
#include "Icons.h"

#include <QBuffer>
#include <QCommandLineParser>
#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

// Laptops with two graphics cards: ask Windows to run CineLens on the fast one (OpenGL preview).
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("CineLens");
    QApplication::setOrganizationName("Dyumant Labs");
    QApplication::setApplicationVersion(CINELENS_VERSION); // from project(... VERSION) in CMakeLists.txt
    av_log_set_level(AV_LOG_ERROR);
    theme::apply(app);
    cl::setTitleRasterizer(rasterizeTitle);

    // Developer options, used for automated checks.
    QCommandLineParser args;
    args.addHelpOption();
    QCommandLineOption importOpt("import", "Import a file and add it to the timeline.", "file");
    QCommandLineOption seekOpt("seek", "Move the playhead to a frame.", "frame");
    QCommandLineOption shotOpt("screenshot", "Save a screenshot of the window and quit.", "png");
    QCommandLineOption playOpt("playback-test", "Play for N seconds, write timing stats and quit.", "seconds");
    QCommandLineOption reportOpt("report", "File for --playback-test results.", "file");
    QCommandLineOption demoOpt("demo-edit", "Build a sample multi-track edit from the imported files.");
    QCommandLineOption sizeOpt("window-size", "Window size for screenshots, e.g. 1400x700.", "WxH");
    QCommandLineOption iconOpt("write-icon", "Write the app icon as a Windows .ico file and quit.", "ico");
    QCommandLineOption saveOpt("save-project", "Save the project to a file (after the other steps).", "file");
    QCommandLineOption dialogShotOpt("screenshot-start-screen", "Save a picture of the start screen and quit.", "png");
    QCommandLineOption formatOpt("format", "Timeline format before importing, e.g. 1080x1920:fill.", "WxH[:fill]");
    QCommandLineOption selectOpt("select-first-clip", "Select the first video clip (opens Effect Controls).");
    QCommandLineOption scrollOpt("effects-scroll", "Scroll Effect Controls down by this many pixels (with --screenshot).", "px");
    QCommandLineOption scopesOpt("scopes", "Show the scopes panel: 0 waveform, 1 parade, 2 vectorscope, 3 histogram.", "mode");
    QCommandLineOption noGpuOpt("no-gpu-compositing", "Draw the preview on the CPU only (for comparing speed).");
    QCommandLineOption effectsOpt("demo-effects", "Put heavy effects (colour, LUT, curves, blend) on every clip; takes a .cube file.", "lut");
    QCommandLineOption exportShotOpt("screenshot-export-dialog", "Save pictures of the Export dialog (and of its size estimate) and quit.", "png");
    args.addOption(exportShotOpt);
    args.addOptions({effectsOpt, noGpuOpt, importOpt, seekOpt, shotOpt, playOpt, reportOpt, demoOpt, sizeOpt, iconOpt, saveOpt, dialogShotOpt, formatOpt,
                     selectOpt, scrollOpt, scopesOpt});
    args.addPositionalArgument("project", "A .cinelens project to open.");
    args.process(app);

    // Automated checks get their own settings and autosave folder, so they never touch the
    // user's recent projects or crash-recovery state.
    const bool devRun = args.isSet(shotOpt) || args.isSet(playOpt) || args.isSet(saveOpt) || args.isSet(iconOpt)
                        || args.isSet(demoOpt) || args.isSet(dialogShotOpt) || args.isSet(effectsOpt) || args.isSet(exportShotOpt);
    if (devRun)
        QApplication::setApplicationName("CineLens-DevCheck");

    // A lock left behind by the previous session means it did not close properly.
    const QString autosaveDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Autosave";
    if (!devRun && QFile::exists(autosaveDir + "/session.lock")) {
        QFile::remove(autosaveDir + "/session.lock.previous");
        QFile::rename(autosaveDir + "/session.lock", autosaveDir + "/session.lock.previous");
    }

    if (args.isSet(iconOpt)) {
        // .ico with PNG-compressed entries (supported since Windows Vista).
        const QIcon icon = icons::appIcon();
        const int sizes[] = {16, 24, 32, 48, 64, 128, 256};
        QList<QByteArray> pngs;
        for (int s : sizes) {
            QByteArray png;
            QBuffer buf(&png);
            buf.open(QIODevice::WriteOnly);
            icon.pixmap(s, s).toImage().save(&buf, "PNG");
            pngs << png;
        }
        QByteArray ico;
        QDataStream out(&ico, QIODevice::WriteOnly);
        out.setByteOrder(QDataStream::LittleEndian);
        out << quint16(0) << quint16(1) << quint16(pngs.size());
        quint32 offset = 6 + 16 * quint32(pngs.size());
        for (int i = 0; i < pngs.size(); ++i) {
            const int s = sizes[i];
            out << quint8(s >= 256 ? 0 : s) << quint8(s >= 256 ? 0 : s) << quint8(0) << quint8(0) << quint16(1) << quint16(32)
                << quint32(pngs[i].size()) << offset;
            offset += quint32(pngs[i].size());
        }
        for (const QByteArray& png : pngs)
            out.writeRawData(png.constData(), int(png.size()));
        QFile f(args.value(iconOpt));
        return f.open(QIODevice::WriteOnly) && f.write(ico) == ico.size() ? 0 : 1;
    }

    MainWindow window;
    if (args.isSet(sizeOpt)) {
        const QStringList wh = args.value(sizeOpt).split('x');
        if (wh.size() == 2)
            window.resize(wh[0].toInt(), wh[1].toInt());
    }
    window.show();

    if (args.isSet(dialogShotOpt)) {
        auto* dlg = new NewProjectDialog(NewProjectDialog::Mode::NewProject, nullptr, &window);
        dlg->show();
        const QString png = args.value(dialogShotOpt);
        QTimer::singleShot(800, dlg, [dlg, png] {
            dlg->grab().save(png);
            QApplication::quit();
        });
        return app.exec();
    }
    if (args.isSet(formatOpt)) {
        const QStringList parts = args.value(formatOpt).split(':');
        const QStringList wh = parts.first().split('x');
        if (wh.size() == 2)
            window.devSetFormat(wh[0].toInt(), wh[1].toInt(), parts.size() > 1 && parts[1] == "fill");
    }

    const QStringList positional = args.positionalArguments();
    if (!positional.isEmpty())
        window.openProject(positional.first());
    else if (!devRun)
        QTimer::singleShot(400, &window, [&window] {
            if (!window.checkRecovery())
                window.startScreen(true);
        });

    const QStringList imports = args.values(importOpt);
    for (int i = 0; i < imports.size(); ++i)
        window.importFiles({imports[i]}, !args.isSet(demoOpt) || i == 0);
    if (args.isSet(demoOpt))
        window.buildDemoEdit();
    if (args.isSet(effectsOpt))
        window.buildDemoEffects(args.value(effectsOpt));
    if (args.isSet(noGpuOpt))
        window.playback()->setGpuCompositing(false);
    if (args.isSet(seekOpt))
        window.seek(args.value(seekOpt).toLongLong());
    if (args.isSet(selectOpt))
        window.devSelectFirstClip();
    if (args.isSet(scopesOpt))
        window.devShowScopes(args.value(scopesOpt).toInt());
    if (args.isSet(exportShotOpt))
        window.devShotExportDialog(args.value(exportShotOpt));
    if (args.isSet(saveOpt) && !window.saveProjectTo(args.value(saveOpt)))
        return 3;
    if (args.isSet(playOpt)) {
        const double seconds = args.value(playOpt).toDouble();
        const QString report = args.value(reportOpt);
        PlaybackEngine* engine = window.playback();
        auto* shown = new int(0);
        auto* clock = new QElapsedTimer;
        QObject::connect(engine, &PlaybackEngine::frameReady, &window, [shown, engine] {
            if (engine->isPlaying())
                ++*shown;
        });
        QTimer::singleShot(1000, &window, [=] {
            const qint64 startPos = engine->position();
            clock->start();
            engine->play();
            QTimer::singleShot(int(seconds * 1000), engine, [=] {
                const double wall = clock->nsecsElapsed() / 1e9;
                const qint64 advanced = engine->position() - startPos;
                engine->pause();
                QFile f(report);
                if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    QTextStream(&f) << "audio_device " << (engine->audioAvailable() ? "yes" : "no") << "\n"
                                    << "wall_seconds " << wall << "\n"
                                    << "frames_advanced " << advanced << "\n"
                                    << "frames_shown " << *shown << "\n";
                }
                QApplication::quit();
            });
        });
    }
    if (args.isSet(shotOpt)) {
        const QString png = args.value(shotOpt);
        const int scrollBy = args.value(scrollOpt).toInt();
        QTimer::singleShot(1500, &window, [&window, png, scrollBy] {
            if (scrollBy > 0)
                for (QScrollArea* area : window.findChildren<QScrollArea*>())
                    if (area->verticalScrollBar())
                        area->verticalScrollBar()->setValue(scrollBy);
            QTimer::singleShot(300, &window, [&window, png] {
                window.grab().save(png);
                QApplication::quit();
            });
        });
    }
    return app.exec();
}
