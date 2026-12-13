// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/AudioTypes.h"

#include <QDialog>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;

class AudioSettingsDialog final : public QDialog {
    Q_OBJECT

public:
    explicit AudioSettingsDialog(const AudioConfig& config, QWidget* parent = nullptr);

    AudioConfig config() const;

protected:
    void accept() override;

private:
    void reloadDevices();
    void updateDeviceDetails();
    AudioDriverType selectedDriver() const;

    QComboBox* m_driverCombo = nullptr;
    QComboBox* m_deviceCombo = nullptr;
    QLabel* m_deviceInfoLabel = nullptr;
    QCheckBox* m_inputCheck = nullptr;
    QCheckBox* m_jackAutoConnectCheck = nullptr;
    QComboBox* m_rateCombo = nullptr;
    QComboBox* m_blockCombo = nullptr;
    std::vector<AudioDeviceInfo> m_devices;
    AudioConfig m_config;
};
