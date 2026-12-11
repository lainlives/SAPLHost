// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "IAudioDriver.h"

#include <portaudio.h>

#include <atomic>

class PortAudioDriver final : public IAudioDriver {
public:
    PortAudioDriver();
    ~PortAudioDriver() override;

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
    static int streamCallback(const void* input,
                              void* output,
                              unsigned long frameCount,
                              const PaStreamCallbackTimeInfo* timeInfo,
                              PaStreamCallbackFlags statusFlags,
                              void* userData);

    PaDeviceIndex resolveDevice(const QString& deviceId, QString* error) const;

    PaStream* m_stream = nullptr;
    bool m_paInitialized = false;
    bool m_running = false;
    AudioProcessCallback m_callback;
    AudioConfig m_config;
    QString m_initError;
    std::atomic<uint64_t> m_xruns{0};
    std::atomic<uint64_t> m_framesProcessed{0};
};
