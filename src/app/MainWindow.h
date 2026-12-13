// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/AudioTypes.h"
#include "plugin/PluginInstance.h"

#include <QMainWindow>

#include <memory>

class AudioEngine;
class ParameterPanel;
class MidiKeyboardWidget;
class MidiInput;
class IPluginInstance;
class PluginContainer;
class QAction;
class QActionGroup;
class QCloseEvent;
class QDockWidget;
class QLabel;
class QMenu;
class QProgressBar;
class QStackedWidget;
class QTimer;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(bool startAudio = true, QWidget* parent = nullptr);
    ~MainWindow() override;

    void loadVst3PluginFromPath(const QString& bundlePath, int classIndex = 0);
    bool loadClapPlugin(const QString& binaryPath, const QString& pluginId);
    bool loadLv2Plugin(const QString& uri);
    bool saveProjectToFile(const QString& filePath, QString* error = nullptr);
    bool openProjectFromFile(const QString& filePath, QString* error = nullptr);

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
    void loadClapPlugin();
    void loadLv2Plugin();
    void adoptPlugin(std::unique_ptr<IPluginInstance> plugin,
                     const PluginDescriptor& descriptor);
    void unloadPlugin();
    void saveProject();
    void openProject();
    void refreshMidiInputMenu();
    void selectMidiInput(int deviceId);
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
    QAction* m_panicAction = nullptr;
    QAction* m_unloadAction = nullptr;
    QAction* m_openProjectAction = nullptr;
    QAction* m_saveProjectAction = nullptr;
    MidiKeyboardWidget* m_midiKeyboard = nullptr;
    QMenu* m_midiInputMenu = nullptr;
    QActionGroup* m_midiInputGroup = nullptr;
    MidiInput* m_midiInput = nullptr;
    AudioConfig m_audioConfig;
    QString m_audioError;
    QString m_pluginName;
    QString m_pluginPath;
    int m_pluginClassIndex = -1;
    PluginFormat m_pluginFormat = PluginFormat::Vst3;
    QString m_pluginUniqueId;
    std::unique_ptr<IPluginInstance> m_plugin;
};
