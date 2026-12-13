// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "plugin/PluginInstance.h"

#include <memory>
#include <vector>

struct Lv2InstancePrivate;

struct Lv2PluginInfo {
    QString uri;
    QString name;
    QString vendor;
    QString category;
    bool isInstrument = false;
};

class Lv2Instance final : public IPluginInstance {
public:
    ~Lv2Instance() override;

    PluginFormat format() const override { return PluginFormat::Lv2; }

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

    std::size_t parameterCount() const override;
    PluginParameterInfo parameterInfo(std::size_t index) const override;
    double parameterValue(std::size_t index) const override;
    void setParameter(std::size_t index, double normalizedValue) override;
    QString parameterText(std::size_t index) const override;

    bool attachEditor(std::uintptr_t,
                      std::function<void(int, int)>,
                      QString* error = nullptr) override;
    void detachEditor() override;
    bool hasEditor() const override { return false; }

    QByteArray saveState() const override;
    bool loadState(const QByteArray& state, QString* error = nullptr) override;

private:
    explicit Lv2Instance(std::unique_ptr<Lv2InstancePrivate> privateData);
    std::unique_ptr<Lv2InstancePrivate> d;

    friend class Lv2Host;
};

class Lv2Host {
public:
    static std::vector<Lv2PluginInfo> scan(const QString& path = {}, QString* error = nullptr);
    static std::unique_ptr<Lv2Instance> instantiate(const QString& uri,
                                                    QString* error = nullptr);
};