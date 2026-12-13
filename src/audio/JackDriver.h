// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "IAudioDriver.h"

#include <atomic>

#if defined(SAPLHOST_HAVE_JACK)
#include <jack/jack.h>
#endif

class JackDriver final : public IAudioDriver {
public:
    JackDriver() = default;
    ~JackDriver() override;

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
    int actualSampleRate() const override;
    int actualBlockFrames() const override;
    bool takeConfigChange(int* sampleRate, int* blockFrames) override;
    double streamTimeSeconds() const override;
    double inputLatencyMs() const override;
    double outputLatencyMs() const override;
    uint64_t xruns() const override;

private:
#if defined(SAPLHOST_HAVE_JACK)
    static int processCallback(jack_nframes_t frames, void* arg);
    static int xrunCallback(void* arg);
    static int sampleRateCallback(jack_nframes_t frames, void* arg);
    static int bufferSizeCallback(jack_nframes_t frames, void* arg);

    int process(jack_nframes_t frames);
    void autoConnect();
    void unregisterPorts();

    jack_client_t* m_client = nullptr;
    jack_port_t* m_inputLeft = nullptr;
    jack_port_t* m_inputRight = nullptr;
    jack_port_t* m_outputLeft = nullptr;
    jack_port_t* m_outputRight = nullptr;
    jack_port_t* m_midiInput = nullptr;
#endif

    AudioConfig m_config;
    AudioProcessCallback m_callback;
    bool m_open = false;
    bool m_running = false;
    int m_sampleRate = 48000;
    int m_blockFrames = 512;
    std::atomic<uint64_t> m_framesProcessed{0};
    std::atomic<uint64_t> m_xruns{0};
    std::atomic<int> m_pendingRate{0};
    std::atomic<int> m_pendingBlock{0};
    std::atomic<bool> m_configChanged{false};
};
