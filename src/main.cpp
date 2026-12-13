// SPDX-License-Identifier: GPL-3.0-only

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <cmath>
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
#include "host/clap/ClapInstance.h"
#if defined(SAPLHOST_HAVE_LV2)
#include "host/lv2/Lv2Instance.h"
#endif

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

int runAudioSmokeTest(QApplication& app, bool useNullDriver, bool useJack, bool useInput,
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
    } else if (useJack) {
        config.driver = AudioDriverType::Jack;
        config.deviceId = QStringLiteral("jack");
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

    const QByteArray savedState = instance->saveState();
    const bool stateRoundTrip = !savedState.isEmpty() && instance->loadState(savedState);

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
                       [&app, &engine, &instance, &classes, editorWindow, savedState,
                        stateRoundTrip] {
        qInfo().noquote()
            << QStringLiteral("VST3 smoke: %1 | parameters %2 | latency %3 samples | "
                             "DSP %4% | xruns %5 | frames %6 | state %7 bytes %8")
                   .arg(classes.empty() ? QString() : classes.front().name)
                   .arg(instance->parameterCount())
                   .arg(instance->latencySamples())
                   .arg(engine.dspLoad() * 100.0, 0, 'f', 2)
                   .arg(engine.xruns())
                   .arg(engine.framesProcessed())
                   .arg(savedState.size())
                   .arg(stateRoundTrip ? QStringLiteral("ok") : QStringLiteral("FAILED"));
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

int runClapSmokeTest(QApplication& app, const QString& path, const QString& requestedId)
{
    (void)app;
    QString error;
    const std::vector<ClapPluginInfo> plugins = ClapHost::scan(path, &error);
    if (plugins.empty()) {
        qCritical().noquote() << "CLAP scan failed:" << error;
        return 2;
    }
    for (const ClapPluginInfo& info : plugins) {
        qInfo().noquote() << QStringLiteral("  %1 — %2 (%3)")
                                 .arg(info.name, info.vendor, info.category);
    }
    const ClapPluginInfo* selected = &plugins.front();
    if (!requestedId.isEmpty()) {
        selected = nullptr;
        for (const ClapPluginInfo& info : plugins) {
            if (info.id == requestedId) {
                selected = &info;
                break;
            }
        }
    }
    if (selected == nullptr) {
        qCritical().noquote() << "CLAP plugin id not found:" << requestedId;
        return 2;
    }

    auto instance = ClapHost::instantiate(selected->binaryPath, selected->id, &error);
    if (!instance) {
        qCritical().noquote() << "CLAP instantiate failed:" << error;
        return 2;
    }
    instance->prepare(48000.0, 512);
    const QByteArray state = instance->saveState();
    const bool stateOk = state.isEmpty() || instance->loadState(state);

    std::vector<float> left(512, 0.0f);
    std::vector<float> right(512, 0.0f);
    float* outputs[2] = {left.data(), right.data()};
    HostMidiEvent noteOn;
    noteOn.status = 0x90;
    noteOn.data1 = 60;
    noteOn.data2 = 100;
    instance->process(nullptr, 0, outputs, 2, 512, &noteOn, 1);
    double peak = 0.0;
    for (int block = 0; block < 80; ++block) {
        instance->process(nullptr, 0, outputs, 2, 512, nullptr, 0);
        for (float sample : left) {
            peak = std::max(peak, static_cast<double>(std::abs(sample)));
        }
    }
    HostMidiEvent noteOff;
    noteOff.status = 0x80;
    noteOff.data1 = 60;
    instance->process(nullptr, 0, outputs, 2, 512, &noteOff, 1);

    qInfo().noquote() << QStringLiteral("CLAP smoke: %1 | parameters %2 | latency %3 | state %4 bytes %5 | peak %6")
                             .arg(selected->name)
                             .arg(instance->parameterCount())
                             .arg(instance->latencySamples())
                             .arg(state.size())
                             .arg(stateOk ? QStringLiteral("ok") : QStringLiteral("FAILED"))
                             .arg(peak, 0, 'f', 3);
    instance->releaseResources();
    return stateOk && (peak > 0.0 || instance->parameterCount() > 0) ? 0 : 3;
}
#if defined(SAPLHOST_HAVE_LV2)
int runLv2SmokeTest(QApplication& app, const QString& requestedUri, bool scanOnly)
{
    (void)app;
    QString error;
    const std::vector<Lv2PluginInfo> plugins = Lv2Host::scan({}, &error);
    if (plugins.empty()) {
        qCritical().noquote() << "LV2 scan failed:" << error;
        return 2;
    }
    for (const Lv2PluginInfo& info : plugins) {
        qInfo().noquote() << QStringLiteral("  %1 — %2 (%3)%4")
                                 .arg(info.name)
                                 .arg(info.vendor)
                                 .arg(info.category)
                                 .arg(info.isInstrument ? QStringLiteral(" [instrument]")
                                                        : QString())
                                 .arg(info.uri);
    }
    if (scanOnly) {
        return 0;
    }

    const Lv2PluginInfo* selected = nullptr;
    if (!requestedUri.isEmpty()) {
        for (const Lv2PluginInfo& info : plugins) {
            if (info.uri == requestedUri) {
                selected = &info;
                break;
            }
        }
    } else {
        for (const Lv2PluginInfo& info : plugins) {
            if (info.isInstrument) {
                selected = &info;
                break;
            }
        }
        if (selected == nullptr) {
            selected = &plugins.front();
        }
    }
    if (selected == nullptr) {
        qCritical().noquote() << "LV2 plug-in URI not found:" << requestedUri;
        return 2;
    }

    auto instance = Lv2Host::instantiate(selected->uri, &error);
    if (!instance) {
        qCritical().noquote() << "LV2 instantiate failed:" << error;
        return 2;
    }
    instance->prepare(48000.0, 512);
    const QByteArray state = instance->saveState();
    const bool stateOk = state.isEmpty() || instance->loadState(state);

    std::vector<float> left(512, 0.0f);
    std::vector<float> right(512, 0.0f);
    float* outputs[2] = {left.data(), right.data()};
    HostMidiEvent noteOn;
    noteOn.status = 0x90;
    noteOn.data1 = 60;
    noteOn.data2 = 100;
    instance->process(nullptr, 0, outputs, 2, 512, &noteOn, 1);
    double peak = 0.0;
    for (int block = 0; block < 80; ++block) {
        instance->process(nullptr, 0, outputs, 2, 512, nullptr, 0);
        for (float sample : left) {
            peak = std::max(peak, static_cast<double>(std::abs(sample)));
        }
    }
    HostMidiEvent noteOff;
    noteOff.status = 0x80;
    noteOff.data1 = 60;
    instance->process(nullptr, 0, outputs, 2, 512, &noteOff, 1);

    qInfo().noquote() << QStringLiteral("LV2 smoke: %1 | parameters %2 | latency %3 | state %4 bytes %5 | peak %6")
                             .arg(selected->name)
                             .arg(instance->parameterCount())
                             .arg(instance->latencySamples())
                             .arg(state.size())
                             .arg(stateOk ? QStringLiteral("ok") : QStringLiteral("FAILED"))
                             .arg(peak, 0, 'f', 3);
    instance->releaseResources();
    return stateOk ? 0 : 3;
}
#endif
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
    const int openProjectIndex = arguments.indexOf(QStringLiteral("--open-project"));
    if (openProjectIndex >= 0 && openProjectIndex + 1 < arguments.size()) {
        MainWindow window(true);
        window.show();
        QString projectError;
        if (!window.openProjectFromFile(arguments.at(openProjectIndex + 1), &projectError)) {
            qCritical().noquote() << "project open failed:" << projectError;
            return 2;
        }
        QTimer::singleShot(5000, &window, [&window] { window.close(); });
        return app.exec();
    }
    const int clapIndex = arguments.indexOf(QStringLiteral("--clap"));
    if (clapIndex >= 0 && clapIndex + 1 < arguments.size()) {
        QString requestedId;
        const int idIndex = arguments.indexOf(QStringLiteral("--clap-id"));
        if (idIndex >= 0 && idIndex + 1 < arguments.size()) {
            requestedId = arguments.at(idIndex + 1);
        }
        return runClapSmokeTest(app, arguments.at(clapIndex + 1), requestedId);
    }
    if (arguments.contains(QStringLiteral("--clap-ui"))) {
        const int uiIndex = arguments.indexOf(QStringLiteral("--clap-ui"));
        if (uiIndex + 1 >= arguments.size()) { return 2; }
        QString id;
        const int idIndex = arguments.indexOf(QStringLiteral("--clap-id"));
        if (idIndex >= 0 && idIndex + 1 < arguments.size()) { id = arguments.at(idIndex + 1); }
        MainWindow window(true);
        window.show();
        window.loadClapPlugin(arguments.at(uiIndex + 1), id);
        const int saveProjectIndex = arguments.indexOf(QStringLiteral("--save-project"));
        if (saveProjectIndex >= 0 && saveProjectIndex + 1 < arguments.size()) {
            QString projectError;
            if (!window.saveProjectToFile(arguments.at(saveProjectIndex + 1), &projectError)) {
                qCritical().noquote() << "project save failed:" << projectError;
            }
        }
        QTimer::singleShot(5000, &window, [&window] { window.close(); });
        return app.exec();
    }
#if defined(SAPLHOST_HAVE_LV2)
    if (arguments.contains(QStringLiteral("--lv2-scan"))) {
        return runLv2SmokeTest(app, {}, true);
    }
    const int lv2Index = arguments.indexOf(QStringLiteral("--lv2"));
    if (lv2Index >= 0) {
        const QString uri = lv2Index + 1 < arguments.size() ? arguments.at(lv2Index + 1) : QString();
        return runLv2SmokeTest(app, uri, false);
    }
    if (arguments.contains(QStringLiteral("--lv2-ui"))) {
        const int uiIndex = arguments.indexOf(QStringLiteral("--lv2-ui"));
        if (uiIndex + 1 >= arguments.size()) { return 2; }
        MainWindow window(true);
        window.show();
        window.loadLv2Plugin(arguments.at(uiIndex + 1));
        const int saveProjectIndex = arguments.indexOf(QStringLiteral("--save-project"));
        if (saveProjectIndex >= 0 && saveProjectIndex + 1 < arguments.size()) {
            QString projectError;
            if (!window.saveProjectToFile(arguments.at(saveProjectIndex + 1), &projectError)) {
                qCritical().noquote() << "project save failed:" << projectError;
            }
        }
        QTimer::singleShot(5000, &window, [&window] { window.close(); });
        return app.exec();
    }
#endif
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
            const int saveProjectIndex = arguments.indexOf(QStringLiteral("--save-project"));
            if (saveProjectIndex >= 0 && saveProjectIndex + 1 < arguments.size()) {
                QString projectError;
                if (!window.saveProjectToFile(arguments.at(saveProjectIndex + 1), &projectError)) {
                    qCritical().noquote() << "project save failed:" << projectError;
                } else {
                    qInfo().noquote() << "project saved:" << arguments.at(saveProjectIndex + 1);
                }
            }
            QTimer::singleShot(5000, &window, [&window] { window.close(); });
            return app.exec();
        }
        return runVst3SmokeTest(app, arguments.at(vst3Index + 1), classIndex);
    }
    if (arguments.contains(QStringLiteral("--audio-smoke-test"))
        || arguments.contains(QStringLiteral("--audio-smoke-test-null"))
        || arguments.contains(QStringLiteral("--audio-smoke-test-jack"))) {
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
            arguments.contains(QStringLiteral("--audio-smoke-test-jack")),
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
