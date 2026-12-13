// SPDX-License-Identifier: GPL-3.0-only

#include "PortAudioDriver.h"

#include <QStringList>

#include <algorithm>

namespace {

QString errorText(PaError error)
{
    return QString::fromUtf8(Pa_GetErrorText(error));
}

} // namespace

PortAudioDriver::PortAudioDriver()
{
    const PaError error = Pa_Initialize();
    m_paInitialized = (error == paNoError);
    if (!m_paInitialized) {
        m_initError = errorText(error);
    }
}

PortAudioDriver::~PortAudioDriver()
{
    close();
    if (m_paInitialized) {
        Pa_Terminate();
    }
}

QString PortAudioDriver::name() const
{
    return QStringLiteral("PortAudio");
}

std::vector<AudioDeviceInfo> PortAudioDriver::devices(QString* error)
{
    if (error) {
        error->clear();
    }
    if (!m_paInitialized) {
        if (error) {
            *error = m_initError;
        }
        return {};
    }

    const PaDeviceIndex count = Pa_GetDeviceCount();
    if (count < 0) {
        if (error) {
            *error = errorText(count);
        }
        return {};
    }

    const PaDeviceIndex defaultOutput = Pa_GetDefaultOutputDevice();
    std::vector<AudioDeviceInfo> result;
    result.reserve(static_cast<size_t>(count));

    for (PaDeviceIndex index = 0; index < count; ++index) {
        const PaDeviceInfo* info = Pa_GetDeviceInfo(index);
        if (info == nullptr || info->maxOutputChannels <= 0) {
            continue;
        }

        const PaHostApiInfo* hostApi = Pa_GetHostApiInfo(info->hostApi);
        AudioDeviceInfo device;
        device.id = QStringLiteral("%1:%2").arg(info->hostApi).arg(index);
        device.name = QString::fromUtf8(info->name);
        device.hostApi = hostApi ? QString::fromUtf8(hostApi->name)
                                 : QStringLiteral("Unknown");
        device.maxInputChannels = info->maxInputChannels;
        device.maxOutputChannels = info->maxOutputChannels;
        device.defaultSampleRate = info->defaultSampleRate;
        device.isDefault = (index == defaultOutput);
        result.push_back(std::move(device));
    }

    return result;
}

PaDeviceIndex PortAudioDriver::resolveDevice(const QString& deviceId, QString* error) const
{
    if (deviceId.isEmpty()) {
        const PaDeviceIndex index = Pa_GetDefaultOutputDevice();
        if (index == paNoDevice) {
            if (error) {
                *error = QStringLiteral("No default audio output device");
            }
        }
        return index;
    }

    const QStringList parts = deviceId.split(QLatin1Char(':'));
    bool ok = false;
    if (parts.size() == 2) {
        const int hostApiIndex = parts.at(0).toInt(&ok);
        if (ok) {
            const int deviceIndex = parts.at(1).toInt(&ok);
            if (ok && deviceIndex >= 0 && deviceIndex < Pa_GetDeviceCount()) {
                const PaDeviceInfo* info = Pa_GetDeviceInfo(deviceIndex);
                if (info != nullptr && info->hostApi == hostApiIndex
                    && info->maxOutputChannels > 0) {
                    return static_cast<PaDeviceIndex>(deviceIndex);
                }
            }
        }
    }

    // A saved device may have disappeared (USB unplugged, host API changed).
    // Falling back to the default keeps startup usable.
    const PaDeviceIndex fallback = Pa_GetDefaultOutputDevice();
    if (fallback == paNoDevice && error) {
        *error = QStringLiteral("No default audio output device");
    }
    return fallback;
}

bool PortAudioDriver::open(const AudioConfig& config,
                           const AudioProcessCallback& callback,
                           QString* error)
{
    close();
    if (error) {
        error->clear();
    }
    if (!m_paInitialized) {
        if (error) {
            *error = m_initError;
        }
        return false;
    }
    if (config.sampleRate <= 0 || config.blockFrames <= 0
        || config.outputChannels <= 0 || callback == nullptr) {
        if (error) {
            *error = QStringLiteral("Invalid audio configuration");
        }
        return false;
    }

    const PaDeviceIndex deviceIndex = resolveDevice(config.deviceId, error);
    if (deviceIndex == paNoDevice) {
        return false;
    }

    const PaDeviceInfo* deviceInfo = Pa_GetDeviceInfo(deviceIndex);
    if (deviceInfo == nullptr) {
        if (error) {
            *error = QStringLiteral("Audio device is not available");
        }
        return false;
    }
    if (config.outputChannels > deviceInfo->maxOutputChannels) {
        if (error) {
            *error = QStringLiteral("Device has only %1 output channel(s)")
                         .arg(deviceInfo->maxOutputChannels);
        }
        return false;
    }

    const bool useInput = config.enableInput && config.inputChannels > 0;
    if (useInput && config.inputChannels > deviceInfo->maxInputChannels) {
        if (error) {
            *error = QStringLiteral("Device has only %1 input channel(s)")
                         .arg(deviceInfo->maxInputChannels);
        }
        return false;
    }

    PaStreamParameters outputParameters{};
    outputParameters.device = deviceIndex;
    outputParameters.channelCount = config.outputChannels;
    outputParameters.sampleFormat = paFloat32 | paNonInterleaved;
    outputParameters.suggestedLatency = deviceInfo->defaultLowOutputLatency;
    outputParameters.hostApiSpecificStreamInfo = nullptr;

    PaStreamParameters inputParameters{};
    inputParameters.device = deviceIndex;
    inputParameters.channelCount = useInput ? config.inputChannels : 0;
    inputParameters.sampleFormat = paFloat32 | paNonInterleaved;
    inputParameters.suggestedLatency = deviceInfo->defaultLowInputLatency;
    inputParameters.hostApiSpecificStreamInfo = nullptr;

    const PaError openError = Pa_OpenStream(&m_stream,
                                            useInput ? &inputParameters : nullptr,
                                            &outputParameters,
                                            static_cast<double>(config.sampleRate),
                                            static_cast<unsigned long>(config.blockFrames),
                                            paNoFlag,
                                            &PortAudioDriver::streamCallback,
                                            this);
    if (openError != paNoError) {
        m_stream = nullptr;
        if (error) {
            *error = errorText(openError);
        }
        return false;
    }

    m_config = config;
    m_callback = callback;
    m_xruns.store(0, std::memory_order_relaxed);
    m_framesProcessed.store(0, std::memory_order_relaxed);
    return true;
}

bool PortAudioDriver::start(QString* error)
{
    if (m_stream == nullptr) {
        if (error) {
            *error = QStringLiteral("Audio stream is not open");
        }
        return false;
    }

    const PaError startError = Pa_StartStream(m_stream);
    if (startError != paNoError) {
        if (error) {
            *error = errorText(startError);
        }
        return false;
    }
    m_running = true;
    return true;
}

void PortAudioDriver::stop()
{
    if (m_stream != nullptr && m_running) {
        Pa_StopStream(m_stream);
    }
    m_running = false;
}

void PortAudioDriver::close()
{
    stop();
    if (m_stream != nullptr) {
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
    }
    m_callback = {};
    m_framesProcessed.store(0, std::memory_order_relaxed);
}

bool PortAudioDriver::isOpen() const
{
    return m_stream != nullptr;
}

bool PortAudioDriver::isRunning() const
{
    return m_running;
}

double PortAudioDriver::streamTimeSeconds() const
{
    if (m_stream == nullptr || m_config.sampleRate <= 0) {
        return 0.0;
    }
    const uint64_t frames = m_framesProcessed.load(std::memory_order_relaxed);
    return static_cast<double>(frames) / static_cast<double>(m_config.sampleRate);
}

double PortAudioDriver::inputLatencyMs() const
{
    if (m_stream == nullptr) {
        return 0.0;
    }
    const PaStreamInfo* info = Pa_GetStreamInfo(m_stream);
    return info ? info->inputLatency * 1000.0 : 0.0;
}

double PortAudioDriver::outputLatencyMs() const
{
    if (m_stream == nullptr) {
        return 0.0;
    }
    const PaStreamInfo* info = Pa_GetStreamInfo(m_stream);
    return info ? info->outputLatency * 1000.0 : 0.0;
}

uint64_t PortAudioDriver::xruns() const
{
    return m_xruns.load(std::memory_order_relaxed);
}

int PortAudioDriver::streamCallback(const void* input,
                                    void* output,
                                    unsigned long frameCount,
                                    const PaStreamCallbackTimeInfo*,
                                    PaStreamCallbackFlags statusFlags,
                                    void* userData)
{
    auto* self = static_cast<PortAudioDriver*>(userData);
    constexpr PaStreamCallbackFlags problemFlags =
        paInputUnderflow | paInputOverflow | paOutputUnderflow | paOutputOverflow;
    if ((statusFlags & problemFlags) != 0) {
        self->m_xruns.fetch_add(1, std::memory_order_relaxed);
    }

    if (self->m_callback) {
        self->m_callback(static_cast<const float* const*>(input),
                         static_cast<float**>(output),
                         static_cast<uint32_t>(frameCount), nullptr, 0);
    }
    self->m_framesProcessed.fetch_add(frameCount, std::memory_order_relaxed);
    return paContinue;
}
