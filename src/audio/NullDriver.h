// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "IAudioDriver.h"

#include <QObject>

#include <atomic>
#include <vector>

class QTimer;

class NullDriver final : public QObject, public IAudioDriver {
    Q_OBJECT

public:
    explicit NullDriver(QObject* parent = nullptr);
    ~NullDriver() override;

    QString name() const override;
    std::vector<AudioDeviceInfo> devices(QString* error = nullptr) override;

    bool open(const AudioConfig& config,
              const AudioProcessCallback& callback,
              QString* error = nullptr) override;
    bool start(QString* error = nullptr) override;
    void stop() override;
    void close() override;

    bool isOpen() const override;
    bool isRunning() const override;
    double streamTimeSeconds() const override;
    double inputLatencyMs() const override;
    double outputLatencyMs() const override;
    uint64_t xruns() const override;

private:
    void tick();

    QTimer* m_timer = nullptr;
    AudioConfig m_config;
    AudioProcessCallback m_callback;
    std::vector<std::vector<float>> m_outputPlanes;
    std::vector<float*> m_outputPointers;
    bool m_open = false;
    bool m_running = false;
    double m_streamTime = 0.0;
    std::atomic<uint64_t> m_xruns{0};
};
