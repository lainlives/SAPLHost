// SPDX-License-Identifier: GPL-3.0-only

#include "MidiInput.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc99-extensions"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include <portmidi.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <QTimer>

#include <algorithm>

MidiInput::MidiInput(QObject* parent)
    : QObject(parent)
{
    m_initialized = Pm_Initialize() == pmNoError;
    m_timer = new QTimer(this);
    m_timer->setTimerType(Qt::PreciseTimer);
    m_timer->setInterval(5);
    connect(m_timer, &QTimer::timeout, this, &MidiInput::poll);
}

MidiInput::~MidiInput()
{
    close();
    if (m_initialized) {
        Pm_Terminate();
    }
}

QList<MidiInput::Device> MidiInput::devices() const
{
    QList<Device> result;
    if (!m_initialized) {
        return result;
    }

    const int count = Pm_CountDevices();
    for (int id = 0; id < count; ++id) {
        const PmDeviceInfo* info = Pm_GetDeviceInfo(static_cast<PmDeviceID>(id));
        if (info == nullptr || info->input == 0) {
            continue;
        }
        Device device;
        device.id = id;
        device.name = QString::fromUtf8(info->name != nullptr ? info->name : "MIDI input");
        result.append(device);
    }
    return result;
}

bool MidiInput::open(int deviceId, QString* error)
{
    if (error) {
        error->clear();
    }
    close();

    if (deviceId < 0) {
        return true;
    }
    if (!m_initialized) {
        if (error) { *error = tr("PortMidi could not be initialized"); }
        return false;
    }

    const PmDeviceInfo* info = Pm_GetDeviceInfo(static_cast<PmDeviceID>(deviceId));
    if (info == nullptr || info->input == 0) {
        if (error) { *error = tr("Unknown MIDI input device"); }
        return false;
    }

    PortMidiStream* stream = nullptr;
    const PmError result = Pm_OpenInput(&stream, static_cast<PmDeviceID>(deviceId),
                                        nullptr, 256, nullptr, nullptr);
    if (result != pmNoError || stream == nullptr) {
        if (error) {
            const char* text = Pm_GetErrorText(result);
            *error = QString::fromUtf8(text != nullptr ? text : "MIDI input open failed");
        }
        return false;
    }

    m_stream = stream;
    m_deviceId = deviceId;
    m_timer->start();
    return true;
}

void MidiInput::close()
{
    m_timer->stop();
    if (m_stream != nullptr) {
        Pm_Close(m_stream);
        m_stream = nullptr;
    }
    m_deviceId = -1;
}

void MidiInput::poll()
{
    if (m_stream == nullptr) {
        return;
    }

    for (int i = 0; i < 64; ++i) {
        if (Pm_Poll(m_stream) <= 0) {
            break;
        }
        PmEvent event{};
        const int read = Pm_Read(m_stream, &event, 1);
        if (read <= 0) {
            break;
        }

        HostMidiEvent hostEvent;
        hostEvent.status = static_cast<uint8_t>(Pm_MessageStatus(event.message));
        hostEvent.data1 = static_cast<uint8_t>(Pm_MessageData1(event.message));
        hostEvent.data2 = static_cast<uint8_t>(Pm_MessageData2(event.message));
        if (eventSink) {
            eventSink(hostEvent);
        }
    }
}
