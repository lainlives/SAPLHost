// SPDX-License-Identifier: GPL-3.0-only

#include "MainWindow.h"

#include "audio/AudioEngine.h"
#include "host/vst3/Vst3Host.h"
#include "host/vst3/Vst3Instance.h"
#include "host/clap/ClapInstance.h"
#if defined(SAPLHOST_HAVE_LV2)
#include "host/lv2/Lv2Instance.h"
#endif
#include "midi/MidiInput.h"
#include "ui/AudioSettingsDialog.h"
#include "ui/MidiKeyboardWidget.h"
#include "ui/ParameterPanel.h"
#include "ui/PluginContainer.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFile>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

namespace {

QSettings makeSettings()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope,
                     QCoreApplication::organizationName(),
                     QCoreApplication::applicationName());
}

AudioConfig loadAudioConfig()
{
    QSettings settings = makeSettings();
    AudioConfig config;
    config.driver = audioDriverFromInt(
        settings.value(QStringLiteral("audio/driver"),
                       static_cast<int>(AudioDriverType::PortAudio))
            .toInt());
    config.deviceId = settings.value(QStringLiteral("audio/deviceId")).toString();
    config.enableInput = settings.value(QStringLiteral("audio/enableInput"), false).toBool();
    config.sampleRate = settings.value(QStringLiteral("audio/sampleRate"), 48000).toInt();
    config.blockFrames = settings.value(QStringLiteral("audio/blockFrames"), 512).toInt();
    config.jackAutoConnect = settings.value(QStringLiteral("audio/jackAutoConnect"), true).toBool();
    if (config.sampleRate <= 0) {
        config.sampleRate = 48000;
    }
    if (config.blockFrames <= 0) {
        config.blockFrames = 512;
    }
    config.inputChannels = config.enableInput ? 2 : 0;
    config.outputChannels = 2;
    return config;
}

void saveAudioConfig(const AudioConfig& config)
{
    QSettings settings = makeSettings();
    settings.setValue(QStringLiteral("audio/driver"), static_cast<int>(config.driver));
    settings.setValue(QStringLiteral("audio/deviceId"), config.deviceId);
    settings.setValue(QStringLiteral("audio/enableInput"), config.enableInput);
    settings.setValue(QStringLiteral("audio/sampleRate"), config.sampleRate);
    settings.setValue(QStringLiteral("audio/blockFrames"), config.blockFrames);
    settings.setValue(QStringLiteral("audio/jackAutoConnect"), config.jackAutoConnect);
    settings.sync();
}

} // namespace

MainWindow::MainWindow(bool startAudio, QWidget* parent)
    : QMainWindow(parent)
    , m_engine(new AudioEngine)
{
    setWindowTitle(QStringLiteral("SAPLHost"));
    resize(1100, 720);
    setMinimumSize(820, 540);

    buildMenus();
    buildCentralWidget();
    buildStatusBar();

    m_midiInput = new MidiInput(this);
    m_midiInput->eventSink = [this](const HostMidiEvent& event) {
        if (m_plugin) {
            m_engine->enqueueMidi(event);
        }
    };
    refreshMidiInputMenu();

    const int savedMidiInput = makeSettings().value(QStringLiteral("midi/inputDevice"), -1).toInt();
    if (savedMidiInput >= 0) {
        QString midiError;
        if (!m_midiInput->open(savedMidiInput, &midiError)) {
            statusBar()->showMessage(tr("MIDI input: %1").arg(midiError), 5000);
        }
        refreshMidiInputMenu();
    }

    m_parameterDock = new QDockWidget(tr("Parameters"), this);
    m_parameterPanel = new ParameterPanel(m_parameterDock);
    m_parameterDock->setWidget(m_parameterPanel);
    m_parameterDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_parameterDock->setMinimumWidth(460);
    addDockWidget(Qt::RightDockWidgetArea, m_parameterDock);
    m_parameterDock->hide();
    connect(m_parameterDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        const QSignalBlocker blocker(m_parametersAction);
        m_parametersAction->setChecked(visible);
    });

    m_audioConfig = loadAudioConfig();
    if (startAudio) {
        startAudioEngine(m_audioConfig);
    } else {
        m_audioError = tr("Audio disabled by command line");
        updateAudioStatus();
    }

    m_statusTimer = new QTimer(this);
    m_statusTimer->setInterval(100);
    connect(m_statusTimer, &QTimer::timeout, this, &MainWindow::updateAudioStatus);
    m_statusTimer->start();

    updatePluginUi();
}

MainWindow::~MainWindow()
{
    if (m_midiInput != nullptr) {
        m_midiInput->close();
    }
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    if (m_parameterPanel != nullptr) {
        m_parameterPanel->setInstance(nullptr);
    }
    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }
    delete m_engine;
}

void MainWindow::loadVst3PluginFromPath(const QString& bundlePath, int classIndex)
{
    loadVst3Plugin(bundlePath, classIndex);
}

void MainWindow::saveProject()
{
    if (!m_plugin) {
        QMessageBox::information(this, tr("Project"), tr("Load a plug-in first."));
        return;
    }

    const QString filePath = QFileDialog::getSaveFileName(
        this, tr("Save Project"), QDir::homePath() + QStringLiteral("/untitled.sapl"),
        tr("SAPLHost project (*.sapl)"));
    if (filePath.isEmpty()) {
        return;
    }

    QString error;
    if (!saveProjectToFile(filePath, &error)) {
        QMessageBox::critical(this, tr("Project"),
                              tr("Could not save project:\n%1").arg(error));
    }
}

bool MainWindow::saveProjectToFile(const QString& filePath, QString* error)
{
    if (error) { *error = QString(); }
    if (!m_plugin) {
        if (error) { *error = tr("No plug-in is loaded"); }
        return false;
    }

    const QByteArray state = m_plugin->saveState();
    if (state.isEmpty()) {
        if (error) { *error = tr("The plug-in did not return any state"); }
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    const QString format = m_pluginFormat == PluginFormat::Clap
                               ? QStringLiteral("clap")
                               : (m_pluginFormat == PluginFormat::Lv2
                                      ? QStringLiteral("lv2")
                                      : QStringLiteral("vst3"));
    root.insert(QStringLiteral("format"), format);
    root.insert(QStringLiteral("path"), m_pluginPath);
    root.insert(QStringLiteral("classIndex"), m_pluginClassIndex);
    root.insert(QStringLiteral("uniqueId"), m_pluginUniqueId);
    root.insert(QStringLiteral("name"), m_pluginName);
    root.insert(QStringLiteral("state"), QString::fromLatin1(state.toBase64()));

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) { *error = file.errorString(); }
        return false;
    }
    if (file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0) {
        if (error) { *error = file.errorString(); }
        return false;
    }
    return true;
}

void MainWindow::openProject()
{
    const QString filePath = QFileDialog::getOpenFileName(
        this, tr("Open Project"), QDir::homePath(), tr("SAPLHost project (*.sapl)"));
    if (filePath.isEmpty()) {
        return;
    }

    QString error;
    if (!openProjectFromFile(filePath, &error)) {
        QMessageBox::critical(this, tr("Project"),
                              tr("Could not open project:\n%1").arg(error));
    }
}

bool MainWindow::openProjectFromFile(const QString& filePath, QString* error)
{
    if (error) { *error = QString(); }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) { *error = file.errorString(); }
        return false;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) { *error = tr("Invalid project file"); }
        return false;
    }
    const QJsonObject root = document.object();
    const QString format = root.value(QStringLiteral("format")).toString(QStringLiteral("vst3"));
    const QString bundlePath = root.value(QStringLiteral("path")).toString();
    const QString uniqueId = root.value(QStringLiteral("uniqueId")).toString();
    const int classIndex = root.value(QStringLiteral("classIndex")).toInt(0);
    if (format == QStringLiteral("clap")) {
        if (bundlePath.isEmpty() || uniqueId.isEmpty()) {
            if (error) { *error = tr("Project has no CLAP plug-in identity"); }
            return false;
        }
        loadClapPlugin(bundlePath, uniqueId);
    } else if (format == QStringLiteral("lv2")) {
        if (uniqueId.isEmpty()) {
            if (error) { *error = tr("Project has no LV2 plug-in URI"); }
            return false;
        }
        loadLv2Plugin(uniqueId);
    } else if (format == QStringLiteral("vst3")) {
        if (bundlePath.isEmpty()) {
            if (error) { *error = tr("Project has no plug-in path"); }
            return false;
        }
        loadVst3Plugin(bundlePath, classIndex);
    } else {
        if (error) { *error = tr("Unsupported project format"); }
        return false;
    }
    if (!m_plugin) {
        if (error) { *error = tr("Could not load the project's plug-in"); }
        return false;
    }

    const QByteArray state =
        QByteArray::fromBase64(root.value(QStringLiteral("state")).toString().toLatin1());
    if (!state.isEmpty()) {
        QString stateError;
        if (!m_plugin->loadState(state, &stateError)) {
            if (error) { *error = stateError; }
            return false;
        }
        m_parameterPanel->setInstance(m_plugin.get());
    }
    return true;
}

void MainWindow::refreshMidiInputMenu()
{
    if (m_midiInputMenu == nullptr || m_midiInput == nullptr) {
        return;
    }
    m_midiInputMenu->clear();
    delete m_midiInputGroup;
    m_midiInputGroup = new QActionGroup(this);
    m_midiInputGroup->setExclusive(true);

    const auto addDevice = [this](int id, const QString& label) {
        QAction* action = m_midiInputMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(m_midiInput->currentDevice() == id);
        m_midiInputGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, id] {
            selectMidiInput(id);
        });
    };

    addDevice(-1, tr("None"));
    const QList<MidiInput::Device> devices = m_midiInput->devices();
    if (devices.isEmpty()) {
        QAction* empty = m_midiInputMenu->addAction(tr("No MIDI inputs found"));
        empty->setEnabled(false);
    } else {
        m_midiInputMenu->addSeparator();
        for (const MidiInput::Device& device : devices) {
            addDevice(device.id, device.name);
        }
    }
}

void MainWindow::selectMidiInput(int deviceId)
{
    if (m_midiInput == nullptr) {
        return;
    }

    QString error;
    if (!m_midiInput->open(deviceId, &error)) {
        statusBar()->showMessage(tr("MIDI input: %1").arg(error), 5000);
    } else {
        QSettings settings = makeSettings();
        settings.setValue(QStringLiteral("midi/inputDevice"), deviceId);
        if (deviceId < 0) {
            statusBar()->showMessage(tr("MIDI input disabled"), 3000);
        } else {
            QString name = tr("MIDI input");
            for (const MidiInput::Device& device : m_midiInput->devices()) {
                if (device.id == deviceId) {
                    name = device.name;
                    break;
                }
            }
            statusBar()->showMessage(tr("MIDI input: %1").arg(name), 3000);
        }
    }
    QTimer::singleShot(0, this, [this] { refreshMidiInputMenu(); });
}

void MainWindow::buildMenus()
{
    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    auto* loadAction = fileMenu->addAction(tr("&Load VST3 Plug-in..."));
    loadAction->setShortcut(QKeySequence::Open);
    connect(loadAction, &QAction::triggered, this, [this] { loadVst3Plugin(); });
    auto* loadClapAction = fileMenu->addAction(tr("Load &CLAP Plug-in..."));
    connect(loadClapAction, &QAction::triggered, this, [this] { loadClapPlugin(); });
#if defined(SAPLHOST_HAVE_LV2)
    auto* loadLv2Action = fileMenu->addAction(tr("Load &LV2 Plug-in..."));
    connect(loadLv2Action, &QAction::triggered, this, [this] { loadLv2Plugin(); });
#endif
    fileMenu->addSeparator();

    m_openProjectAction = fileMenu->addAction(tr("&Open Project..."));
    m_openProjectAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    connect(m_openProjectAction, &QAction::triggered, this, &MainWindow::openProject);

    m_saveProjectAction = fileMenu->addAction(tr("&Save Project..."));
    m_saveProjectAction->setShortcut(QKeySequence::Save);
    connect(m_saveProjectAction, &QAction::triggered, this, &MainWindow::saveProject);

    fileMenu->addSeparator();
    auto* quitAction = fileMenu->addAction(tr("&Quit"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &QWidget::close);

    auto* pluginMenu = menuBar()->addMenu(tr("&Plug-in"));
    m_showEditorAction = pluginMenu->addAction(tr("Show &Editor"));
    m_showEditorAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(m_showEditorAction, &QAction::triggered, this, [this] {
        if (m_plugin && m_plugin->hasEditor()) {
            m_centralStack->setCurrentWidget(m_pluginContainer);
        }
    });

    m_parametersAction = pluginMenu->addAction(tr("&Parameters"));
    m_parametersAction->setCheckable(true);
    m_parametersAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
    connect(m_parametersAction, &QAction::toggled, this, [this](bool visible) {
        m_parameterDock->setVisible(visible);
    });

    pluginMenu->addSeparator();
    m_panicAction = pluginMenu->addAction(tr("&Panic (All Notes Off)"));
    connect(m_panicAction, &QAction::triggered, this, [this] {
        if (m_midiKeyboard != nullptr) {
            m_midiKeyboard->allNotesOff();
        }
    });

    m_unloadAction = pluginMenu->addAction(tr("&Unload Plug-in"));
    connect(m_unloadAction, &QAction::triggered, this, &MainWindow::unloadPlugin);

    auto* audioMenu = menuBar()->addMenu(tr("&Audio"));
    auto* settingsAction = audioMenu->addAction(tr("&Settings..."));
    settingsAction->setShortcut(QKeySequence::Preferences);
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openAudioSettings);

    auto* restartAction = audioMenu->addAction(tr("&Restart Audio"));
    connect(restartAction, &QAction::triggered, this, [this] {
        startAudioEngine(m_audioConfig);
    });

    audioMenu->addSeparator();
    m_testToneAction = audioMenu->addAction(tr("Test &Tone"));
    m_testToneAction->setCheckable(true);
    connect(m_testToneAction, &QAction::toggled, this, [this](bool checked) {
        m_engine->setTestToneEnabled(checked);
    });

    audioMenu->addSeparator();
    m_midiInputMenu = audioMenu->addMenu(tr("MIDI &Input"));

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    auto* aboutQtAction = helpMenu->addAction(tr("About &Qt"));
    connect(aboutQtAction, &QAction::triggered, qApp, &QApplication::aboutQt);
}

void MainWindow::buildCentralWidget()
{
    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_centralStack = new QStackedWidget(central);

    m_placeholder = new QLabel(tr("No plug-in loaded yet.\n\n"
                                  "Use File -> Load VST3 Plug-in."),
                               this);
    m_placeholder->setAlignment(Qt::AlignCenter);

    m_pluginContainer = new PluginContainer(this);

    m_centralStack->addWidget(m_placeholder);
    m_centralStack->addWidget(m_pluginContainer);
    layout->addWidget(m_centralStack, 1);

    m_midiKeyboard = new MidiKeyboardWidget(central);
    layout->addWidget(m_midiKeyboard, 0);

    connect(m_midiKeyboard, &MidiKeyboardWidget::noteOn, this,
            [this](int note, int velocity) {
                if (m_plugin == nullptr) {
                    return;
                }
                HostMidiEvent event;
                event.status = 0x90;
                event.data1 = static_cast<uint8_t>(note);
                event.data2 = static_cast<uint8_t>(velocity);
                m_engine->enqueueMidi(event);
            });
    connect(m_midiKeyboard, &MidiKeyboardWidget::noteOff, this, [this](int note) {
        if (m_plugin == nullptr) {
            return;
        }
        HostMidiEvent event;
        event.status = 0x80;
        event.data1 = static_cast<uint8_t>(note);
        m_engine->enqueueMidi(event);
    });

    setCentralWidget(central);
}

void MainWindow::buildStatusBar()
{
    statusBar()->showMessage(tr("Ready"));

    m_pluginLabel = new QLabel(tr("No plug-in"), this);
    m_pluginLabel->setContentsMargins(8, 0, 8, 0);
    statusBar()->addPermanentWidget(m_pluginLabel);

    m_dspMeter = new QProgressBar(this);
    m_dspMeter->setRange(0, 1000);
    m_dspMeter->setValue(0);
    m_dspMeter->setTextVisible(false);
    m_dspMeter->setFixedWidth(80);
    m_dspMeter->setToolTip(tr("DSP load"));
    statusBar()->addPermanentWidget(m_dspMeter);

    m_audioStatusLabel = new QLabel(this);
    m_audioStatusLabel->setContentsMargins(8, 0, 8, 0);
    statusBar()->addPermanentWidget(m_audioStatusLabel);
}

bool MainWindow::startAudioEngine(const AudioConfig& config)
{
    m_audioConfig = config;

    m_engine->stop();
    m_engine->setProcessor(m_plugin.get());
    if (m_plugin) {
        m_plugin->prepare(config.sampleRate, static_cast<uint32_t>(config.blockFrames));
    }

    QString error;
    if (!m_engine->start(config, &error)) {
        if (config.driver == AudioDriverType::Jack) {
            AudioConfig fallback = config;
            fallback.driver = AudioDriverType::PortAudio;
            fallback.deviceId.clear();
            fallback.jackAutoConnect = false;
            QString fallbackError;
            if (m_engine->start(fallback, &fallbackError)) {
                m_audioConfig = fallback;
                m_audioError.clear();
                saveAudioConfig(fallback);
                if (m_testToneAction != nullptr) {
                    m_engine->setTestToneEnabled(m_testToneAction->isChecked());
                }
                updateAudioStatus();
                statusBar()->showMessage(
                    tr("JACK unavailable: %1; using PortAudio").arg(error), 8000);
                return true;
            }
        }
        m_audioError = error;
        updateAudioStatus();
        return false;
    }

    m_audioError.clear();
    saveAudioConfig(config);
    if (m_testToneAction != nullptr) {
        m_engine->setTestToneEnabled(m_testToneAction->isChecked());
    }
    updateAudioStatus();
    return true;
}

void MainWindow::openAudioSettings()
{
    AudioSettingsDialog dialog(m_audioConfig, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const AudioConfig config = dialog.config();
    if (!startAudioEngine(config)) {
        QMessageBox::critical(this, tr("Audio"),
                              tr("Could not start audio:\n%1").arg(m_audioError));
    }
}

void MainWindow::loadVst3Plugin()
{
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (startDir.isEmpty()) {
        startDir = QDir::homePath();
    }

    const QString path = QFileDialog::getExistingDirectory(
        this, tr("Load VST3 Plug-in"), startDir, QFileDialog::ShowDirsOnly);
    if (path.isEmpty()) {
        return;
    }

    QString error;
    const std::vector<Vst3PluginInfo> classes = Vst3Host::scan(path, &error);
    if (classes.empty()) {
        QMessageBox::critical(this, tr("VST3"),
                              tr("Could not scan plug-in:\n%1").arg(error));
        return;
    }

    int classIndex = 0;
    if (classes.size() > 1) {
        QStringList names;
        for (const Vst3PluginInfo& info : classes) {
            names.append(QStringLiteral("%1 — %2").arg(info.name, info.vendor));
        }
        bool ok = false;
        const QString chosen = QInputDialog::getItem(
            this, tr("Select Plug-in"), tr("VST3 class:"), names, 0, false, &ok);
        if (!ok) {
            return;
        }
        classIndex = names.indexOf(chosen);
    }

    loadVst3Plugin(path, classIndex);
}

void MainWindow::loadVst3Plugin(const QString& bundlePath, int classIndex)
{
    QString error;
    const std::vector<Vst3PluginInfo> classes = Vst3Host::scan(bundlePath, &error);
    if (classIndex < 0 || classIndex >= static_cast<int>(classes.size())) {
        QMessageBox::critical(this, tr("VST3"), tr("Invalid plug-in class selection."));
        return;
    }
    const Vst3PluginInfo info = classes[static_cast<size_t>(classIndex)];
    auto plugin = Vst3Host::instantiate(bundlePath, classIndex,
                                        m_audioConfig.sampleRate,
                                        m_audioConfig.blockFrames, &error);
    if (!plugin) {
        QMessageBox::critical(this, tr("VST3"),
                              tr("Could not load plug-in:\n%1").arg(error));
        updatePluginUi();
        startAudioEngine(m_audioConfig);
        return;
    }
    PluginDescriptor descriptor;
    descriptor.format = PluginFormat::Vst3;
    descriptor.bundlePath = bundlePath;
    descriptor.uniqueId = QString::number(classIndex);
    descriptor.name = info.name;
    descriptor.vendor = info.vendor;
    descriptor.category = info.subCategories;
    descriptor.classIndex = classIndex;
    adoptPlugin(std::move(plugin), descriptor);
}

void MainWindow::adoptPlugin(std::unique_ptr<IPluginInstance> plugin,
                             const PluginDescriptor& descriptor)
{
    if (!plugin) {
        return;
    }
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);
    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }
    m_plugin = std::move(plugin);
    m_pluginFormat = descriptor.format;
    m_pluginName = descriptor.name;
    m_pluginPath = descriptor.bundlePath;
    m_pluginUniqueId = descriptor.uniqueId;
    m_pluginClassIndex = descriptor.classIndex;
    m_plugin->prepare(m_audioConfig.sampleRate,
                      static_cast<uint32_t>(m_audioConfig.blockFrames));
    m_parameterPanel->setInstance(m_plugin.get());
    m_pluginLabel->setText(
        QStringLiteral("%1: %2").arg(pluginFormatName(m_pluginFormat), m_pluginName));
    m_placeholder->setText(tr("This plug-in has no editor.\n\n"
                              "Use Plug-in -> Parameters for its controls."));
    startAudioEngine(m_audioConfig);
    attachPluginEditor();
    updatePluginUi();
}

bool MainWindow::loadClapPlugin(const QString& binaryPath, const QString& pluginId)
{
    QString error;
    const std::vector<ClapPluginInfo> plugins = ClapHost::scan(binaryPath, &error);
    if (plugins.empty()) {
        QMessageBox::critical(this, tr("CLAP"),
                              tr("Could not scan plug-in:\n%1").arg(error));
        return false;
    }
    const ClapPluginInfo* info = nullptr;
    for (const ClapPluginInfo& candidate : plugins) {
        if (candidate.id == pluginId) {
            info = &candidate;
            break;
        }
    }
    if (info == nullptr) {
        info = &plugins.front();
    }
    auto plugin = ClapHost::instantiate(info->binaryPath, info->id, &error);
    if (!plugin) {
        QMessageBox::critical(this, tr("CLAP"),
                              tr("Could not load plug-in:\n%1").arg(error));
        return false;
    }
    PluginDescriptor descriptor;
    descriptor.format = PluginFormat::Clap;
    descriptor.bundlePath = info->binaryPath;
    descriptor.uniqueId = info->id;
    descriptor.name = info->name;
    descriptor.vendor = info->vendor;
    descriptor.category = info->category;
    descriptor.isInstrument = info->isInstrument;
    adoptPlugin(std::move(plugin), descriptor);
    return true;
}

bool MainWindow::loadLv2Plugin(const QString& uri)
{
#if defined(SAPLHOST_HAVE_LV2)
    QString error;
    const std::vector<Lv2PluginInfo> plugins = Lv2Host::scan({}, &error);
    if (plugins.empty()) {
        QMessageBox::critical(this, tr("LV2"),
                              tr("Could not scan plug-ins:\n%1").arg(error));
        return false;
    }
    const Lv2PluginInfo* info = nullptr;
    for (const Lv2PluginInfo& candidate : plugins) {
        if (candidate.uri == uri) {
            info = &candidate;
            break;
        }
    }
    if (info == nullptr) {
        QMessageBox::critical(this, tr("LV2"), tr("Unknown LV2 plug-in: %1").arg(uri));
        return false;
    }
    auto plugin = Lv2Host::instantiate(uri, &error);
    if (!plugin) {
        QMessageBox::critical(this, tr("LV2"),
                              tr("Could not load plug-in:\n%1").arg(error));
        return false;
    }
    PluginDescriptor descriptor;
    descriptor.format = PluginFormat::Lv2;
    descriptor.bundlePath = QString();
    descriptor.uniqueId = uri;
    descriptor.name = info->name;
    descriptor.vendor = info->vendor;
    descriptor.category = info->category;
    descriptor.isInstrument = info->isInstrument;
    adoptPlugin(std::move(plugin), descriptor);
    return true;
#else
    Q_UNUSED(uri);
    QMessageBox::critical(this, tr("LV2"), tr("LV2 support is not built."));
    return false;
#endif
}

void MainWindow::loadClapPlugin()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Load CLAP Plug-in"), QDir::homePath(), tr("CLAP plug-in (*.clap)"));
    if (path.isEmpty()) {
        return;
    }
    QString error;
    const std::vector<ClapPluginInfo> plugins = ClapHost::scan(path, &error);
    if (plugins.empty()) {
        QMessageBox::critical(this, tr("CLAP"),
                              tr("Could not scan plug-in:\n%1").arg(error));
        return;
    }
    QString chosenId = plugins.front().id;
    if (plugins.size() > 1) {
        QStringList names;
        for (const ClapPluginInfo& info : plugins) {
            names.append(QStringLiteral("%1 — %2").arg(info.name, info.vendor));
        }
        bool ok = false;
        const QString chosen = QInputDialog::getItem(
            this, tr("Select Plug-in"), tr("CLAP plug-in:"), names, 0, false, &ok);
        if (!ok) {
            return;
        }
        chosenId = plugins[static_cast<size_t>(names.indexOf(chosen))].id;
    }
    loadClapPlugin(path, chosenId);
}

void MainWindow::loadLv2Plugin()
{
#if defined(SAPLHOST_HAVE_LV2)
    QString error;
    const std::vector<Lv2PluginInfo> plugins = Lv2Host::scan({}, &error);
    if (plugins.empty()) {
        QMessageBox::critical(this, tr("LV2"),
                              tr("Could not scan plug-ins:\n%1").arg(error));
        return;
    }
    QStringList names;
    for (const Lv2PluginInfo& info : plugins) {
        names.append(QStringLiteral("%1 — %2").arg(info.name, info.vendor));
    }
    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        this, tr("Select Plug-in"), tr("LV2 plug-in:"), names, 0, false, &ok);
    if (!ok) {
        return;
    }
    loadLv2Plugin(plugins[static_cast<size_t>(names.indexOf(chosen))].uri);
#else
    QMessageBox::critical(this, tr("LV2"), tr("LV2 support is not built."));
#endif
}
void MainWindow::attachPluginEditor()
{
    if (!m_plugin) {
        return;
    }
    if (!m_plugin->hasEditor()) {
        m_centralStack->setCurrentWidget(m_placeholder);
        return;
    }

    m_centralStack->setCurrentWidget(m_pluginContainer);
    m_pluginContainer->show();
    m_pluginContainer->winId();

    QString error;
    const bool attached = m_plugin->attachEditor(
        static_cast<std::uintptr_t>(m_pluginContainer->nativeHandle()),
        [this](int width, int height) { m_pluginContainer->setPreferredSize(width, height); },
        &error);

    if (!attached) {
        m_centralStack->setCurrentWidget(m_placeholder);
        m_parameterDock->show();
        m_parametersAction->setChecked(true);
        QMessageBox::warning(this, tr("Plug-in editor"),
                             tr("The plug-in editor could not be embedded:\n%1").arg(error));
    }
}

void MainWindow::unloadPlugin()
{
    if (m_midiKeyboard != nullptr) {
        m_midiKeyboard->allNotesOff();
    }
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);

    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }

    m_pluginName.clear();
    m_pluginPath.clear();
    m_pluginClassIndex = -1;
    m_pluginUniqueId.clear();
    m_placeholder->setText(tr("No plug-in loaded yet.\n\n"
                              "Use File -> Load VST3/CLAP/LV2 Plug-in."));
    m_centralStack->setCurrentWidget(m_placeholder);
    m_parameterDock->hide();
    m_parametersAction->setChecked(false);
    m_pluginLabel->setText(tr("No plug-in"));

    updatePluginUi();
    startAudioEngine(m_audioConfig);
}

void MainWindow::updatePluginUi()
{
    const bool loaded = m_plugin != nullptr;
    if (m_showEditorAction != nullptr) {
        m_showEditorAction->setEnabled(loaded && m_plugin->hasEditor());
    }
    if (m_parametersAction != nullptr) {
        m_parametersAction->setEnabled(loaded);
    }
    if (m_unloadAction != nullptr) {
        m_unloadAction->setEnabled(loaded);
    }
    if (m_saveProjectAction != nullptr) {
        m_saveProjectAction->setEnabled(loaded);
    }
    if (m_testToneAction != nullptr) {
        m_testToneAction->setEnabled(!loaded);
    }
    if (m_panicAction != nullptr) {
        m_panicAction->setEnabled(loaded);
    }
    if (m_midiKeyboard != nullptr) {
        m_midiKeyboard->setEnabled(loaded);
    }
}

void MainWindow::updateAudioStatus()
{
    if (m_audioStatusLabel == nullptr) {
        return;
    }

    if (!m_engine->isRunning()) {
        m_dspMeter->setValue(0);
        m_audioStatusLabel->setText(
            m_audioError.isEmpty() ? tr("Audio stopped")
                                   : tr("Audio stopped: %1").arg(m_audioError));
        return;
    }

    const AudioConfig config = m_engine->config();
    const double load = m_engine->dspLoad();
    m_dspMeter->setValue(std::clamp(static_cast<int>(load * 1000.0), 0, 1000));
    m_audioStatusLabel->setText(
        tr("%1 | %2 Hz | %3 frames | %4 ms | DSP %5% | xruns %6")
            .arg(m_engine->driverName())
            .arg(config.sampleRate)
            .arg(config.blockFrames)
            .arg(m_engine->latencyMs(), 0, 'f', 1)
            .arg(load * 100.0, 0, 'f', 1)
            .arg(m_engine->xruns()));
    m_audioStatusLabel->setToolTip(
        tr("Stream time: %1 s\nFrames processed: %2")
            .arg(m_engine->streamTimeSeconds(), 0, 'f', 1)
            .arg(m_engine->framesProcessed()));
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_statusTimer != nullptr) {
        m_statusTimer->stop();
    }
    if (m_midiInput != nullptr) {
        m_midiInput->close();
    }
    if (m_midiKeyboard != nullptr) {
        m_midiKeyboard->allNotesOff();
    }
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);
    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }
    QMainWindow::closeEvent(event);
}
