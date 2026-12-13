// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>

#include <cstdint>

struct HostMidiEvent {
    uint32_t frameOffset = 0;
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
};

enum class AudioDriverType {
    PortAudio = 0,
    Null = 1,
    Jack = 2,
};

struct AudioConfig {
    AudioDriverType driver = AudioDriverType::PortAudio;
    QString deviceId;
    bool enableInput = false;
    int sampleRate = 48000;
    int blockFrames = 512;
    int inputChannels = 0;
    int outputChannels = 2;
    bool jackAutoConnect = true;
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
    switch (value) {
    case static_cast<int>(AudioDriverType::Null):
        return AudioDriverType::Null;
    case static_cast<int>(AudioDriverType::Jack):
        return AudioDriverType::Jack;
    default:
        return AudioDriverType::PortAudio;
    }
}
