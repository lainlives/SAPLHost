// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/IPluginProcessor.h"

#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

class Vst3Instance final : public IPluginProcessor {
public:
    ~Vst3Instance() override;

    void prepare(double sampleRate, uint32_t maxBlockFrames) override;
    void releaseResources() override;
    void process(const float* const* input,
                 int inputChannels,
                 float* const* output,
                 int outputChannels,
                 uint32_t frames,
                 const HostMidiEvent* events,
                 uint32_t eventCount) override;
    int latencySamples() const override;

    bool attachEditor(std::uintptr_t parentWindow,
                      std::function<void(int, int)> resizeCallback,
                      QString* error = nullptr);
    void detachEditor();
    bool hasEditor() const;
    void setEditorScaleFactor(double factor);

    std::size_t parameterCount() const;
    QString parameterName(std::size_t index) const;
    QString parameterUnit(std::size_t index) const;
    QString parameterText(std::size_t index) const;
    double parameterValue(std::size_t index) const;
    double parameterDefault(std::size_t index) const;
    bool parameterIsStepped(std::size_t index) const;
    void setParameter(std::size_t index, double normalizedValue);

    void onPluginParameterEdit(unsigned int id, double normalizedValue);

private:
    Vst3Instance();
    struct Impl;
    std::unique_ptr<Impl> d;

    friend class Vst3Host;
};