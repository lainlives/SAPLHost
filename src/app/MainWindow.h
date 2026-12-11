// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/AudioTypes.h"

#include <QMainWindow>

#include <memory>

class AudioEngine;
class ParameterPanel;
class PluginContainer;
class QAction;
class QCloseEvent;
class QDockWidget;
class QLabel;
class QProgressBar;
class QStackedWidget;
class QTimer;
class Vst3Instance;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(bool startAudio = true, QWidget* parent = nullptr);
    ~MainWindow() override;

    void loadVst3PluginFromPath(const QString& bundlePath, int classIndex = 0);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    void buildCentralWidget();
    void buildStatusBar();
    bool startAudioEngine(const AudioConfig& config);
    void openAudioSettings();
    void updateAudioStatus();

    void loadVst3Plugin();
    void loadVst3Plugin(const QString& bundlePath, int classIndex);
    void unloadPlugin();
    void attachPluginEditor();
    void updatePluginUi();

    AudioEngine* m_engine = nullptr;
    QLabel* m_audioStatusLabel = nullptr;
    QLabel* m_pluginLabel = nullptr;
    QProgressBar* m_dspMeter = nullptr;
    QLabel* m_placeholder = nullptr;
    PluginContainer* m_pluginContainer = nullptr;
    QStackedWidget* m_centralStack = nullptr;
    ParameterPanel* m_parameterPanel = nullptr;
    QDockWidget* m_parameterDock = nullptr;
    QTimer* m_statusTimer = nullptr;
    QAction* m_testToneAction = nullptr;
    QAction* m_showEditorAction = nullptr;
    QAction* m_parametersAction = nullptr;
    QAction* m_unloadAction = nullptr;
    AudioConfig m_audioConfig;
    QString m_audioError;
    QString m_pluginName;
    std::unique_ptr<Vst3Instance> m_plugin;
};
