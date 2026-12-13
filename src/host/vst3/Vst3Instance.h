// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "plugin/PluginInstance.h"

#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

class Vst3Instance final : public IPluginInstance {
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

    PluginFormat format() const override { return PluginFormat::Vst3; }

    bool attachEditor(std::uintptr_t parentWindow,
                      std::function<void(int, int)> resizeCallback,
                      QString* error = nullptr) override;
    void detachEditor() override;
    bool hasEditor() const override;
    void setEditorScaleFactor(double factor) override;

    std::size_t parameterCount() const override;
    PluginParameterInfo parameterInfo(std::size_t index) const override;
    QString parameterName(std::size_t index) const;
    QString parameterUnit(std::size_t index) const;
    QString parameterText(std::size_t index) const override;
    double parameterValue(std::size_t index) const override;
    double parameterDefault(std::size_t index) const;
    bool parameterIsStepped(std::size_t index) const;
    void setParameter(std::size_t index, double normalizedValue) override;

    void onPluginParameterEdit(unsigned int id, double normalizedValue);

    QByteArray saveState() const override;
    bool loadState(const QByteArray& state, QString* error = nullptr) override;

private:
    Vst3Instance();
    struct Impl;
    std::unique_ptr<Impl> d;

    friend class Vst3Host;
};