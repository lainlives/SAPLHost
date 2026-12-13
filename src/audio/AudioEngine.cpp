// SPDX-License-Identifier: GPL-3.0-only

#include "AudioEngine.h"

#include "JackDriver.h"
#include "NullDriver.h"
#include "PortAudioDriver.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

constexpr double kToneFrequency = 440.0;
constexpr double kToneAmplitude = 0.1;
constexpr double kToneGainCoefficient = 0.001;

} // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine()
{
    stop();
}

std::unique_ptr<IAudioDriver> AudioEngine::createDriver(AudioDriverType type)
{
    switch (type) {
    case AudioDriverType::Null:
        return std::make_unique<NullDriver>();
    case AudioDriverType::Jack:
        return std::make_unique<JackDriver>();
    case AudioDriverType::PortAudio:
    default:
        return std::make_unique<PortAudioDriver>();
    }
}

bool AudioEngine::start(const AudioConfig& config, QString* error)
{
    stop();

    if (error) {
        error->clear();
    }
    if (config.sampleRate <= 0 || config.blockFrames <= 0 || config.outputChannels <= 0) {
        if (error) {
            *error = QStringLiteral("Invalid audio configuration");
        }
        return false;
    }

    auto driver = createDriver(config.driver);
    QString driverError;
    const AudioProcessCallback callback = [this](const float* const* input,
                                                 float* const* output,
                                                 uint32_t frames,
                                                 const HostMidiEvent* midiEvents,
                                                 uint32_t midiEventCount) {
        processAudio(input, output, frames, midiEvents, midiEventCount);
    };

    if (!driver->open(config, callback, &driverError)) {
        if (error) {
            *error = driverError;
        }
        return false;
    }
    m_config = config;
    m_config.inputChannels = config.enableInput ? config.inputChannels : 0;
    if (const int actualRate = driver->actualSampleRate(); actualRate > 0) {
        m_config.sampleRate = actualRate;
    }
    if (const int actualBlock = driver->actualBlockFrames(); actualBlock > 0) {
        m_config.blockFrames = actualBlock;
    }
    m_sampleRate = static_cast<double>(m_config.sampleRate);
    m_tonePhase = 0.0;
    m_toneGain = 0.0;
    m_dspLoad.store(0.0, std::memory_order_relaxed);
    m_framesProcessed.store(0, std::memory_order_relaxed);
    m_midiRead.store(0, std::memory_order_relaxed);
    m_midiWrite.store(0, std::memory_order_relaxed);

    // Publish the configuration before the driver can invoke the callback;
    // the audio thread reads m_config/m_sampleRate without locking.
    if (!driver->start(&driverError)) {
        driver->close();
        if (error) {
            *error = driverError;
        }
        return false;
    }

    m_driver = std::move(driver);
    m_running = true;
    return true;
}

void AudioEngine::stop()
{
    if (m_driver) {
        m_driver->stop();
        m_driver->close();
        m_driver.reset();
    }
    m_running = false;
}

bool AudioEngine::isRunning() const
{
    return m_running;
}

AudioConfig AudioEngine::config() const
{
    return m_config;
}

QString AudioEngine::driverName() const
{
    return m_driver ? m_driver->name() : QStringLiteral("none");
}

double AudioEngine::dspLoad() const
{
    return m_dspLoad.load(std::memory_order_relaxed);
}

uint64_t AudioEngine::xruns() const
{
    return m_driver ? m_driver->xruns() : 0;
}

bool AudioEngine::takeConfigChange(int* sampleRate, int* blockFrames)
{
    return m_driver != nullptr && m_driver->takeConfigChange(sampleRate, blockFrames);
}

double AudioEngine::latencyMs() const
{
    double milliseconds = m_driver ? m_driver->outputLatencyMs() : 0.0;
    if (IPluginProcessor* plugin = m_processor.load(std::memory_order_relaxed)) {
        if (m_sampleRate > 0.0) {
            milliseconds += 1000.0 * static_cast<double>(plugin->latencySamples()) / m_sampleRate;
        }
    }
    return milliseconds;
}

double AudioEngine::streamTimeSeconds() const
{
    // Do not use Pa_GetStreamTime(): its epoch differs between host APIs and
    // can report the process uptime instead of the stream's own time. Frames
    // processed over the configured sample rate is portable and exact enough
    // for status displays.
    const uint64_t frames = m_framesProcessed.load(std::memory_order_relaxed);
    return m_sampleRate > 0.0 ? static_cast<double>(frames) / m_sampleRate : 0.0;
}

uint64_t AudioEngine::framesProcessed() const
{
    return m_framesProcessed.load(std::memory_order_relaxed);
}

void AudioEngine::setTestToneEnabled(bool enabled)
{
    m_testTone.store(enabled, std::memory_order_relaxed);
}

bool AudioEngine::testToneEnabled() const
{
    return m_testTone.load(std::memory_order_relaxed);
}

void AudioEngine::setProcessor(IPluginProcessor* processor)
{
    m_processor.store(processor, std::memory_order_relaxed);
}

IPluginProcessor* AudioEngine::processor() const
{
    return m_processor.load(std::memory_order_relaxed);
}

void AudioEngine::enqueueMidi(const HostMidiEvent& event)
{
    const uint32_t write = m_midiWrite.load(std::memory_order_relaxed);
    const uint32_t next = (write + 1) % kMidiQueueCapacity;
    if (next == m_midiRead.load(std::memory_order_acquire)) {
        return; // queue full; drop the event
    }
    m_midiQueue[write] = event;
    m_midiWrite.store(next, std::memory_order_release);
}

void AudioEngine::processAudio(const float* const* input,
                               float* const* output,
                               uint32_t frames,
                               const HostMidiEvent* driverEvents,
                               uint32_t driverEventCount)
{
    const auto begin = std::chrono::steady_clock::now();

    if (output == nullptr || frames == 0) {
        return;
    }

    const int channels = std::max(1, m_config.outputChannels);
    for (int channel = 0; channel < channels; ++channel) {
        std::fill_n(output[channel], frames, 0.0f);
    }

    if (IPluginProcessor* plugin = m_processor.load(std::memory_order_relaxed)) {
        std::array<HostMidiEvent, 256> events{};
        uint32_t eventCount = 0;
        if (driverEvents != nullptr) {
            while (eventCount < driverEventCount && eventCount < events.size()) {
                events[eventCount] = driverEvents[eventCount];
                ++eventCount;
            }
        }
        uint32_t read = m_midiRead.load(std::memory_order_acquire);
        const uint32_t write = m_midiWrite.load(std::memory_order_acquire);
        while (read != write && eventCount < events.size()) {
            events[eventCount++] = m_midiQueue[read];
            read = (read + 1) % kMidiQueueCapacity;
        }
        m_midiRead.store(read, std::memory_order_release);
        std::stable_sort(events.begin(), events.begin() + eventCount,
                         [](const HostMidiEvent& a, const HostMidiEvent& b) {
                             return a.frameOffset < b.frameOffset;
                         });

        plugin->process(input, m_config.inputChannels, output, channels, frames,
                        events.data(), eventCount);

        const auto end = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(end - begin).count();
        const double period = static_cast<double>(frames) / m_sampleRate;
        if (period > 0.0) {
            const double blockLoad = elapsed / period;
            const double previous = m_dspLoad.load(std::memory_order_relaxed);
            m_dspLoad.store(previous * 0.9 + blockLoad * 0.1, std::memory_order_relaxed);
        }
        m_framesProcessed.fetch_add(frames, std::memory_order_relaxed);
        return;
    }

    const double targetGain = m_testTone.load(std::memory_order_relaxed) ? 1.0 : 0.0;
    const double phaseIncrement =
        2.0 * 3.14159265358979323846 * kToneFrequency / m_sampleRate;

    for (uint32_t frame = 0; frame < frames; ++frame) {
        m_toneGain += (targetGain - m_toneGain) * kToneGainCoefficient;
        const float sample =
            static_cast<float>(std::sin(m_tonePhase) * kToneAmplitude * m_toneGain);
        for (int channel = 0; channel < channels; ++channel) {
            output[channel][frame] += sample;
        }
        m_tonePhase += phaseIncrement;
        if (m_tonePhase >= 2.0 * 3.14159265358979323846) {
            m_tonePhase -= 2.0 * 3.14159265358979323846;
        }
    }

    const auto end = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(end - begin).count();
    const double period = static_cast<double>(frames) / m_sampleRate;
    if (period > 0.0) {
        const double blockLoad = elapsed / period;
        const double previous = m_dspLoad.load(std::memory_order_relaxed);
        m_dspLoad.store(previous * 0.9 + blockLoad * 0.1, std::memory_order_relaxed);
    }
    m_framesProcessed.fetch_add(frames, std::memory_order_relaxed);
}
