// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "plugin/PluginInstance.h"

#include <memory>
#include <vector>

struct ClapInstancePrivate;

struct ClapPluginInfo {
    QString binaryPath;
    QString id;
    QString name;
    QString vendor;
    QString version;
    QString category;
    bool isInstrument = false;
};

class ClapInstance final : public IPluginInstance {
public:
    ~ClapInstance() override;

    PluginFormat format() const override { return PluginFormat::Clap; }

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

    bool attachEditor(std::uintptr_t parentWindow,
                      std::function<void(int, int)> resizeCallback,
                      QString* error = nullptr) override;
    void detachEditor() override;
    bool hasEditor() const override;
    void setEditorScaleFactor(double factor) override;

    QByteArray saveState() const override;
    bool loadState(const QByteArray& state, QString* error = nullptr) override;

private:
    explicit ClapInstance(std::unique_ptr<ClapInstancePrivate> d);
    std::unique_ptr<ClapInstancePrivate> d;

    friend class ClapHost;
};

class ClapHost {
public:
    static std::vector<ClapPluginInfo> scan(const QString& path, QString* error = nullptr);
    static std::unique_ptr<ClapInstance> instantiate(const QString& binaryPath,
                                                     const QString& pluginId,
                                                     QString* error = nullptr);
};