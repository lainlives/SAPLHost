// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "audio/IPluginProcessor.h"

#include <QByteArray>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>

enum class PluginFormat {
    Vst3 = 0,
    Clap = 1,
    Lv2 = 2,
};

inline QString pluginFormatName(PluginFormat format)
{
    switch (format) {
    case PluginFormat::Clap:
        return QStringLiteral("CLAP");
    case PluginFormat::Lv2:
        return QStringLiteral("LV2");
    case PluginFormat::Vst3:
    default:
        return QStringLiteral("VST3");
    }
}

struct PluginDescriptor {
    PluginFormat format = PluginFormat::Vst3;
    QString bundlePath;
    QString uniqueId;
    QString name;
    QString vendor;
    QString category;
    bool isInstrument = false;
    int classIndex = 0;
};

struct PluginParameterInfo {
    QString name;
    QString unit;
    double defaultValue = 0.0;
    bool isStepped = false;
    bool isReadOnly = false;
    bool isHidden = false;
};

class IPluginInstance : public IPluginProcessor {
public:
    ~IPluginInstance() override = default;

    virtual PluginFormat format() const = 0;

    virtual std::size_t parameterCount() const = 0;
    virtual PluginParameterInfo parameterInfo(std::size_t index) const = 0;
    virtual double parameterValue(std::size_t index) const = 0;
    virtual void setParameter(std::size_t index, double normalizedValue) = 0;
    virtual QString parameterText(std::size_t index) const = 0;

    virtual bool attachEditor(std::uintptr_t parentWindow,
                              std::function<void(int, int)> resizeCallback,
                              QString* error = nullptr) = 0;
    virtual void detachEditor() = 0;
    virtual bool hasEditor() const = 0;
    virtual void setEditorScaleFactor(double factor) { (void)factor; }

    virtual QByteArray saveState() const = 0;
    virtual bool loadState(const QByteArray& state, QString* error = nullptr) = 0;
};