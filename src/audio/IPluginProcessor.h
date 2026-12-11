// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

struct HostMidiEvent {
    uint32_t frameOffset = 0;
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
};

class IPluginProcessor {
public:
    virtual ~IPluginProcessor() = default;

    virtual void prepare(double sampleRate, uint32_t maxBlockFrames) = 0;
    virtual void releaseResources() = 0;

    virtual void process(const float* const* input,
                         int inputChannels,
                         float* const* output,
                         int outputChannels,
                         uint32_t frames,
                         const HostMidiEvent* events,
                         uint32_t eventCount) = 0;

    virtual int latencySamples() const = 0;
};