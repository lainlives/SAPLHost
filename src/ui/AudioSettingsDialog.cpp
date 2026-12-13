// SPDX-License-Identifier: GPL-3.0-only

#include "AudioSettingsDialog.h"

#include "audio/NullDriver.h"
#include "audio/PortAudioDriver.h"
#include "audio/JackDriver.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

constexpr int kDefaultSampleRate = 48000;
constexpr int kDefaultBlockFrames = 512;

void selectValue(QComboBox* combo, int value)
{
    int index = combo->findData(value);
    if (index < 0) {
        combo->addItem(QString::number(value), value);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(index);
}

} // namespace

AudioSettingsDialog::AudioSettingsDialog(const AudioConfig& config, QWidget* parent)
    : QDialog(parent)
    , m_driverCombo(new QComboBox(this))
    , m_deviceCombo(new QComboBox(this))
    , m_deviceInfoLabel(new QLabel(this))
    , m_inputCheck(new QCheckBox(tr("Use the device's audio input"), this))
    , m_jackAutoConnectCheck(new QCheckBox(tr("Auto-connect JACK ports"), this))
    , m_rateCombo(new QComboBox(this))
    , m_blockCombo(new QComboBox(this))
    , m_config(config)
{
    setWindowTitle(tr("Audio Settings"));
    setModal(true);

    m_driverCombo->addItem(tr("PortAudio"), static_cast<int>(AudioDriverType::PortAudio));
#if defined(SAPLHOST_HAVE_JACK)
    m_driverCombo->addItem(tr("JACK (native)"), static_cast<int>(AudioDriverType::Jack));
#endif
    m_driverCombo->addItem(tr("Null (silent test driver)"),
                           static_cast<int>(AudioDriverType::Null));
    m_driverCombo->setCurrentIndex(m_driverCombo->findData(static_cast<int>(m_config.driver)));

    for (const int rate : {44100, 48000, 88200, 96000, 192000}) {
        m_rateCombo->addItem(QStringLiteral("%1 Hz").arg(rate), rate);
    }
    selectValue(m_rateCombo, m_config.sampleRate > 0 ? m_config.sampleRate : kDefaultSampleRate);

    for (const int frames : {64, 128, 256, 512, 1024, 2048}) {
        m_blockCombo->addItem(QStringLiteral("%1 frames").arg(frames), frames);
    }
    selectValue(m_blockCombo, m_config.blockFrames > 0 ? m_config.blockFrames : kDefaultBlockFrames);

    m_deviceInfoLabel->setWordWrap(true);
    m_deviceInfoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_inputCheck->setChecked(m_config.enableInput);
    m_jackAutoConnectCheck->setChecked(m_config.jackAutoConnect);

    auto* form = new QFormLayout;
    form->addRow(tr("Driver"), m_driverCombo);
    form->addRow(tr("Device"), m_deviceCombo);
    form->addRow(QString(), m_deviceInfoLabel);
    form->addRow(QString(), m_inputCheck);
    form->addRow(QString(), m_jackAutoConnectCheck);
    form->addRow(tr("Sample rate"), m_rateCombo);
    form->addRow(tr("Buffer size"), m_blockCombo);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &AudioSettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);

    connect(m_driverCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        reloadDevices();
    });
    connect(m_deviceCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        updateDeviceDetails();
    });

    reloadDevices();
    resize(520, sizeHint().height());
}

AudioDriverType AudioSettingsDialog::selectedDriver() const
{
    return audioDriverFromInt(m_driverCombo->currentData().toInt());
}

void AudioSettingsDialog::reloadDevices()
{
    const AudioDriverType driver = selectedDriver();
    const QString previousId = m_deviceCombo->currentData().toString();
    const QString wantedId = previousId.isEmpty() ? m_config.deviceId : previousId;

    m_deviceCombo->blockSignals(true);
    m_deviceCombo->clear();
    m_devices.clear();

    QString error;
    if (driver == AudioDriverType::PortAudio) {
        PortAudioDriver portAudio;
        m_devices = portAudio.devices(&error);
    } else if (driver == AudioDriverType::Jack) {
        JackDriver jack;
        m_devices = jack.devices(&error);
    } else {
        NullDriver null;
        m_devices = null.devices(&error);
    }

    for (const AudioDeviceInfo& device : m_devices) {
        const QString label = QStringLiteral("%1  \u2014  %2  (%3 in / %4 out)")
                                  .arg(device.name, device.hostApi)
                                  .arg(device.maxInputChannels)
                                  .arg(device.maxOutputChannels);
        m_deviceCombo->addItem(label, device.id);
    }

    int index = m_deviceCombo->findData(wantedId);
    if (index < 0) {
        for (int i = 0; i < static_cast<int>(m_devices.size()); ++i) {
            if (m_devices.at(i).isDefault) {
                index = i;
                break;
            }
        }
    }
    if (index < 0 && m_deviceCombo->count() > 0) {
        index = 0;
    }
    m_deviceCombo->setCurrentIndex(index);
    m_deviceCombo->blockSignals(false);

    const bool hasDevice = index >= 0;
    m_deviceCombo->setEnabled(hasDevice);
    m_jackAutoConnectCheck->setEnabled(driver == AudioDriverType::Jack);
    if (!hasDevice) {
        m_deviceInfoLabel->setText(error.isEmpty() ? tr("No audio devices found") : error);
        m_inputCheck->setEnabled(false);
        m_inputCheck->setChecked(false);
        return;
    }

    updateDeviceDetails();
}

void AudioSettingsDialog::updateDeviceDetails()
{
    const int index = m_deviceCombo->currentIndex();
    if (index < 0 || index >= static_cast<int>(m_devices.size())) {
        m_deviceInfoLabel->clear();
        m_inputCheck->setEnabled(false);
        return;
    }

    const AudioDeviceInfo& device = m_devices.at(index);
    QString details = tr("%1  \u00b7  %2  \u00b7  default %3 Hz");
    details = details.arg(device.hostApi, device.name)
                     .arg(static_cast<int>(device.defaultSampleRate));
    if (device.isDefault) {
        details += tr("  \u00b7  system default");
    }
    if (selectedDriver() == AudioDriverType::Jack) {
        details += tr("  \u00b7  server-controlled rate and buffer size");
    }
    m_deviceInfoLabel->setText(details);

    const bool hasInput = device.maxInputChannels > 0;
    m_inputCheck->setEnabled(hasInput);
    if (!hasInput) {
        m_inputCheck->setChecked(false);
    }
}

AudioConfig AudioSettingsDialog::config() const
{
    AudioConfig result;
    result.driver = selectedDriver();
    result.deviceId = m_deviceCombo->currentData().toString();
    result.enableInput = m_inputCheck->isEnabled() && m_inputCheck->isChecked();
    result.sampleRate = m_rateCombo->currentData().toInt();
    result.blockFrames = m_blockCombo->currentData().toInt();
    result.inputChannels = result.enableInput ? 2 : 0;
    result.outputChannels = 2;
    result.jackAutoConnect = m_jackAutoConnectCheck->isChecked();
    return result;
}

void AudioSettingsDialog::accept()
{
    if (selectedDriver() == AudioDriverType::PortAudio && m_deviceCombo->count() == 0) {
        QMessageBox::warning(this, tr("Audio Settings"),
                             tr("No PortAudio output device is available."));
        return;
    }
    if (m_rateCombo->currentData().toInt() <= 0 || m_blockCombo->currentData().toInt() <= 0) {
        QMessageBox::warning(this, tr("Audio Settings"),
                             tr("The sample rate and buffer size must be positive."));
        return;
    }

    m_config = config();
    QDialog::accept();
}
