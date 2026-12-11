// SPDX-License-Identifier: GPL-3.0-only

#include "MainWindow.h"

#include "audio/AudioEngine.h"
#include "host/vst3/Vst3Host.h"
#include "host/vst3/Vst3Instance.h"
#include "ui/AudioSettingsDialog.h"
#include "ui/ParameterPanel.h"
#include "ui/PluginContainer.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QGuiApplication>
#include <QInputDialog>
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

void MainWindow::buildMenus()
{
    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    auto* loadAction = fileMenu->addAction(tr("&Load VST3 Plug-in..."));
    loadAction->setShortcut(QKeySequence::Open);
    connect(loadAction, &QAction::triggered, this, [this] { loadVst3Plugin(); });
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

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    auto* aboutQtAction = helpMenu->addAction(tr("About &Qt"));
    connect(aboutQtAction, &QAction::triggered, qApp, &QApplication::aboutQt);
}

void MainWindow::buildCentralWidget()
{
    m_centralStack = new QStackedWidget(this);

    m_placeholder = new QLabel(tr("No plug-in loaded yet.\n\n"
                                  "Use File -> Load VST3 Plug-in."),
                               this);
    m_placeholder->setAlignment(Qt::AlignCenter);

    m_pluginContainer = new PluginContainer(this);

    m_centralStack->addWidget(m_placeholder);
    m_centralStack->addWidget(m_pluginContainer);
    setCentralWidget(m_centralStack);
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

    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);
    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }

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

    m_plugin = std::move(plugin);
    m_pluginName = info.name;
    m_plugin->prepare(m_audioConfig.sampleRate,
                      static_cast<uint32_t>(m_audioConfig.blockFrames));

    m_parameterPanel->setInstance(m_plugin.get());
    m_pluginLabel->setText(QStringLiteral("VST3: %1").arg(m_pluginName));
    m_placeholder->setText(tr("This plug-in has no editor.\n\n"
                              "Use Plug-in -> Parameters for its controls."));

    startAudioEngine(m_audioConfig);
    attachPluginEditor();
    updatePluginUi();
}

void MainWindow::attachPluginEditor()
{
    if (!m_plugin) {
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
        QMessageBox::warning(this, tr("VST3 editor"),
                             tr("The plug-in editor could not be embedded:\n%1").arg(error));
    }
}

void MainWindow::unloadPlugin()
{
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);

    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }

    m_pluginName.clear();
    m_placeholder->setText(tr("No plug-in loaded yet.\n\n"
                              "Use File -> Load VST3 Plug-in."));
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
    if (m_testToneAction != nullptr) {
        m_testToneAction->setEnabled(!loaded);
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
    m_engine->stop();
    m_engine->setProcessor(nullptr);
    m_parameterPanel->setInstance(nullptr);
    if (m_plugin) {
        m_plugin->detachEditor();
        m_plugin.reset();
    }
    QMainWindow::closeEvent(event);
}
