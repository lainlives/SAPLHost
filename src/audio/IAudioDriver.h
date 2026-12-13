// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "AudioTypes.h"

#include <QString>

#include <cstdint>
#include <functional>
#include <vector>

using AudioProcessCallback = std::function<void(const float* const* input,
                                                float* const* output,
                                                uint32_t frames,
                                                const HostMidiEvent* midiEvents,
                                                uint32_t midiEventCount)>;

class IAudioDriver {
public:
    virtual ~IAudioDriver() = default;

    virtual QString name() const = 0;
    virtual std::vector<AudioDeviceInfo> devices(QString* error = nullptr) = 0;

    virtual bool open(const AudioConfig& config,
                      const AudioProcessCallback& callback,
                      QString* error = nullptr) = 0;
    virtual bool start(QString* error = nullptr) = 0;
    virtual void stop() = 0;
    virtual void close() = 0;

    virtual bool isOpen() const = 0;
    virtual bool isRunning() const = 0;
    virtual int actualSampleRate() const { return 0; }
    virtual int actualBlockFrames() const { return 0; }
    virtual bool takeConfigChange(int*, int*) { return false; }
    virtual double streamTimeSeconds() const = 0;
    virtual double inputLatencyMs() const = 0;
    virtual double outputLatencyMs() const = 0;
    virtual uint64_t xruns() const = 0;
};
