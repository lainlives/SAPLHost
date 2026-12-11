// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>

#include <memory>
#include <vector>

struct Vst3PluginInfo {
    QString name;
    QString vendor;
    QString version;
    QString category;
    QString subCategories;
    bool isInstrument = false;
    int classIndex = 0;
};

class Vst3Instance;

class Vst3Host {
public:
    static std::vector<Vst3PluginInfo> scan(const QString& bundlePath, QString* error = nullptr);

    static std::unique_ptr<Vst3Instance> instantiate(const QString& bundlePath,
                                                     int classIndex,
                                                     double sampleRate,
                                                     int maxBlockFrames,
                                                     QString* error = nullptr);
};