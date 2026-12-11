// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>

#include <cstdint>

enum class AudioDriverType {
    PortAudio = 0,
    Null = 1,
};

struct AudioConfig {
    AudioDriverType driver = AudioDriverType::PortAudio;
    QString deviceId;
    bool enableInput = false;
    int sampleRate = 48000;
    int blockFrames = 512;
    int inputChannels = 0;
    int outputChannels = 2;
};

struct AudioDeviceInfo {
    QString id;
    QString name;
    QString hostApi;
    int maxInputChannels = 0;
    int maxOutputChannels = 0;
    double defaultSampleRate = 48000.0;
    bool isDefault = false;
};

inline AudioDriverType audioDriverFromInt(int value)
{
    return value == static_cast<int>(AudioDriverType::Null) ? AudioDriverType::Null
                                                              : AudioDriverType::PortAudio;
}
