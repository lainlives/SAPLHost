// SPDX-License-Identifier: GPL-3.0-only

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <cstdio>
#include <vector>

#if defined(Q_OS_LINUX)
#include <X11/Xlib.h>
#endif

#include "app/MainWindow.h"
#include "audio/AudioEngine.h"
#include "audio/AudioTypes.h"
#include "audio/PortAudioDriver.h"
#include "host/vst3/Vst3Host.h"
#include "host/vst3/Vst3Instance.h"

#ifndef SAPLHOST_VERSION
#define SAPLHOST_VERSION "0.0.0"
#endif

namespace {

void configurePlatformPlugin()
{
#if defined(Q_OS_LINUX)
    // VST3/CLAP window embedding is an X11 affair. Wayland has no stable
    // cross-process surface embedding, so force Qt onto xcb unless the user
    // explicitly asks for another platform plugin.
    const QByteArray requested = qgetenv("SAPLHOST_QPA_PLATFORM");
    if (requested.isEmpty()) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("xcb"));
    } else {
        qputenv("QT_QPA_PLATFORM", requested);
    }

    if (qgetenv("DISPLAY").isEmpty()) {
        std::fputs("SAPLHost: DISPLAY is not set; the xcb platform plugin "
                   "needs an X server (XWayland counts).\n",
                   stderr);
    }

    // VST3 editors use Xlib; some (Surge XT) touch X from worker threads.
    XInitThreads();
#endif
}

int listAudioDevices()
{
    PortAudioDriver driver;
    QString error;
    const std::vector<AudioDeviceInfo> devices = driver.devices(&error);

    if (!error.isEmpty()) {
        qCritical().noquote() << "PortAudio:" << error;
        return 1;
    }
    if (devices.empty()) {
        qInfo().noquote() << "PortAudio: no output devices";
        return 0;
    }

    for (const AudioDeviceInfo& device : devices) {
        qInfo().noquote() << QStringLiteral("%1  [%2]  %3  (%4 in / %5 out)%6")
                                 .arg(device.id, device.hostApi, device.name)
                                 .arg(device.maxInputChannels)
                                 .arg(device.maxOutputChannels)
                                 .arg(device.isDefault ? QStringLiteral("  [default]")
                                                        : QString());
    }
    return 0;
}

int runAudioSmokeTest(QApplication& app, bool useNullDriver, bool useInput,
                       int sampleRate, int blockFrames)
{
    AudioConfig config;
    config.sampleRate = sampleRate;
    config.blockFrames = blockFrames;
    config.enableInput = useInput;
    config.inputChannels = useInput ? 2 : 0;
    if (useNullDriver) {
        config.driver = AudioDriverType::Null;
        config.deviceId = QStringLiteral("null");
    }

    AudioEngine engine;
    QString error;
    if (!engine.start(config, &error)) {
        qCritical().noquote() << "audio smoke test: could not start:" << error;
        return 2;
    }

    engine.setTestToneEnabled(true);
    QTimer::singleShot(1500, &app, [&app, &engine] {
        qInfo().noquote()
            << QStringLiteral("audio smoke test: %1 | %2 Hz | %3 frames | latency %4 ms | DSP %5% | xruns %6 | time %7 s")
                   .arg(engine.driverName())
                   .arg(engine.config().sampleRate)
                   .arg(engine.config().blockFrames)
                   .arg(engine.latencyMs(), 0, 'f', 1)
                   .arg(engine.dspLoad() * 100.0, 0, 'f', 1)
                   .arg(engine.xruns())
                   .arg(engine.streamTimeSeconds(), 0, 'f', 2);
        engine.stop();
        app.quit();
    });
    return app.exec();
}

int runVst3SmokeTest(QApplication& app, const QString& bundlePath, int classIndex)
{
    QString error;
    const std::vector<Vst3PluginInfo> classes = Vst3Host::scan(bundlePath, &error);
    if (classes.empty()) {
        qCritical().noquote() << "VST3 scan failed:" << error;
        return 2;
    }
    for (const Vst3PluginInfo& info : classes) {
        qInfo().noquote() << QStringLiteral("  [%1] %2 — %3 (%4)")
                                 .arg(info.classIndex)
                                 .arg(info.name, info.vendor, info.subCategories);
    }

    if (classIndex < 0 || classIndex >= static_cast<int>(classes.size())) {
        classIndex = 0;
    }

    auto instance = Vst3Host::instantiate(bundlePath, classIndex, 48000.0, 512, &error);
    if (!instance) {
        qCritical().noquote() << "VST3 instantiate failed:" << error;
        return 2;
    }
    instance->prepare(48000.0, 512);

    QWidget* editorWindow = nullptr;
    if (app.arguments().contains(QStringLiteral("--vst3-editor"))) {
        editorWindow = new QWidget;
        editorWindow->setWindowTitle(classes.front().name);
        editorWindow->setAttribute(Qt::WA_NativeWindow);
        editorWindow->resize(360, 490);
        editorWindow->show();
        QCoreApplication::processEvents();
        QString editorError;
        if (instance->attachEditor(
                static_cast<std::uintptr_t>(editorWindow->winId()),
                [editorWindow](int width, int height) {
                    editorWindow->resize(width, height);
                },
                &editorError)) {
        } else {
            qWarning().noquote() << "VST3 editor:" << editorError;
            editorWindow->close();
            delete editorWindow;
            editorWindow = nullptr;
        }
    }

    AudioEngine engine;
    AudioConfig config;
    config.sampleRate = 48000;
    config.blockFrames = 512;
    config.enableInput = true;
    config.inputChannels = 2;
    engine.setProcessor(instance.get());
    if (!engine.start(config, &error)) {
        qCritical().noquote() << "audio start failed:" << error;
        return 2;
    }

    QTimer::singleShot(100, &app, [&engine] {
        engine.enqueueMidi(HostMidiEvent{0, 0x90, 60, 100});
    });
    QTimer::singleShot(800, &app, [&engine] {
        engine.enqueueMidi(HostMidiEvent{0, 0x80, 60, 0});
    });
    const int smokeDurationMs = editorWindow != nullptr ? 5000 : 1500;
    QTimer::singleShot(smokeDurationMs, &app,
                       [&app, &engine, &instance, &classes, editorWindow] {
        qInfo().noquote()
            << QStringLiteral("VST3 smoke: %1 | parameters %2 | latency %3 samples | "
                             "DSP %4% | xruns %5 | frames %6")
                   .arg(classes.empty() ? QString() : classes.front().name)
                   .arg(instance->parameterCount())
                   .arg(instance->latencySamples())
                   .arg(engine.dspLoad() * 100.0, 0, 'f', 2)
                   .arg(engine.xruns())
                   .arg(engine.framesProcessed());
        engine.stop();
        engine.setProcessor(nullptr);
        instance->detachEditor();
        delete editorWindow;
        instance->releaseResources();
        app.quit();
    });
    return app.exec();
}
} // namespace

int main(int argc, char* argv[])
{
    configurePlatformPlugin();

    // Standalone hosts have no session to restore; suppress the X11 session
    // manager probe (and its harmless but noisy stderr warning on XWayland).
    QCoreApplication::setAttribute(Qt::AA_DisableSessionManager);

    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("SAPLHost"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("saplhost.local"));
    QCoreApplication::setApplicationName(QStringLiteral("SAPLHost"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SAPLHOST_VERSION));

    qInfo().noquote() << "SAPLHost" << SAPLHOST_VERSION << "using Qt"
                      << QT_VERSION_STR << "platform plugin"
                      << QGuiApplication::platformName();

    const QStringList arguments = app.arguments();
    if (arguments.contains(QStringLiteral("--list-audio-devices"))) {
        return listAudioDevices();
    }
    const int vst3Index = arguments.indexOf(QStringLiteral("--vst3"));
    if (vst3Index >= 0 && vst3Index + 1 < arguments.size()) {
        int classIndex = 0;
        const int classArg = arguments.indexOf(QStringLiteral("--vst3-class"));
        if (classArg >= 0 && classArg + 1 < arguments.size()) {
            classIndex = arguments.at(classArg + 1).toInt();
        }
        if (arguments.contains(QStringLiteral("--vst3-ui"))) {
            MainWindow window(true);
            window.show();
            window.loadVst3PluginFromPath(arguments.at(vst3Index + 1), classIndex);
            QTimer::singleShot(5000, &window, [&window] { window.close(); });
            return app.exec();
        }
        return runVst3SmokeTest(app, arguments.at(vst3Index + 1), classIndex);
    }
    if (arguments.contains(QStringLiteral("--audio-smoke-test"))
        || arguments.contains(QStringLiteral("--audio-smoke-test-null"))) {
        int sampleRate = 48000;
        int blockFrames = 512;
        for (int i = 1; i + 1 < arguments.size(); ++i) {
            if (arguments.at(i) == QStringLiteral("--audio-smoke-test-rate")) {
                const int value = arguments.at(i + 1).toInt();
                if (value > 0) {
                    sampleRate = value;
                }
            } else if (arguments.at(i) == QStringLiteral("--audio-smoke-test-block")) {
                const int value = arguments.at(i + 1).toInt();
                if (value > 0) {
                    blockFrames = value;
                }
            }
        }
        return runAudioSmokeTest(
            app, arguments.contains(QStringLiteral("--audio-smoke-test-null")),
            arguments.contains(QStringLiteral("--audio-smoke-test-input")),
            sampleRate, blockFrames);
    }

    const bool smokeTest = arguments.contains(QStringLiteral("--smoke-test"));
    const bool startAudio = !smokeTest && !arguments.contains(QStringLiteral("--no-audio"));

    MainWindow window(startAudio);
    window.show();

    if (smokeTest) {
        QTimer::singleShot(750, &app, &QCoreApplication::quit);
    }

    return app.exec();
}
