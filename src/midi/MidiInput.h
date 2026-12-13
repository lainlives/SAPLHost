// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/IPluginProcessor.h"

#include <QObject>
#include <QString>

#include <functional>

typedef void PortMidiStream;

class QTimer;

class MidiInput final : public QObject {
    Q_OBJECT

public:
    struct Device {
        int id = -1;
        QString name;
    };

    explicit MidiInput(QObject* parent = nullptr);
    ~MidiInput() override;

    QList<Device> devices() const;
    bool open(int deviceId, QString* error = nullptr);
    void close();
    int currentDevice() const { return m_deviceId; }

    std::function<void(const HostMidiEvent&)> eventSink;

private:
    void poll();

    PortMidiStream* m_stream = nullptr;
    QTimer* m_timer = nullptr;
    int m_deviceId = -1;
    bool m_initialized = false;
};