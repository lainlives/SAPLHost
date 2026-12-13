// SPDX-License-Identifier: GPL-3.0-only

#include "JackDriver.h"

#include <QStringList>

#include <array>

#if defined(SAPLHOST_HAVE_JACK)
#include <jack/midiport.h>

namespace {

constexpr uint32_t kMaxMidiEvents = 256;

QString jackStatusText(jack_status_t status)
{
    QStringList parts;
    if ((status & JackFailure) != 0) { parts.append(QStringLiteral("failure")); }
    if ((status & JackServerFailed) != 0) { parts.append(QStringLiteral("server failed")); }
    if ((status & JackServerError) != 0) { parts.append(QStringLiteral("server error")); }
    if ((status & JackInitFailure) != 0) { parts.append(QStringLiteral("init failure")); }
    if ((status & JackShmFailure) != 0) { parts.append(QStringLiteral("shared memory failure")); }
    if ((status & JackVersionError) != 0) { parts.append(QStringLiteral("version mismatch")); }
    return parts.isEmpty() ? QStringLiteral("unknown JACK error") : parts.join(QStringLiteral(", "));
}

} // namespace
#endif

JackDriver::~JackDriver()
{
    close();
}

QString JackDriver::name() const
{
    return QStringLiteral("JACK");
}

std::vector<AudioDeviceInfo> JackDriver::devices(QString* error)
{
    if (error) { error->clear(); }
#if defined(SAPLHOST_HAVE_JACK)
    AudioDeviceInfo info;
    info.id = QStringLiteral("jack");
    info.name = QStringLiteral("JACK server");
    info.hostApi = QStringLiteral("JACK");
    info.maxInputChannels = 2;
    info.maxOutputChannels = 2;
    info.defaultSampleRate = 48000.0;
    info.isDefault = true;
    return {info};
#else
    if (error) { *error = QStringLiteral("JACK support was not built on this platform"); }
    return {};
#endif
}

bool JackDriver::open(const AudioConfig& config,
                      const AudioProcessCallback& callback,
                      QString* error)
{
    if (error) { error->clear(); }
    close();
    m_config = config;
    m_callback = callback;

#if defined(SAPLHOST_HAVE_JACK)
    jack_status_t status = JackFailure;
    m_client = jack_client_open("SAPLHost", JackNoStartServer, &status);
    if (m_client == nullptr) {
        if (error) {
            *error = QStringLiteral("Could not connect to JACK: %1").arg(jackStatusText(status));
        }
        return false;
    }

    m_sampleRate = static_cast<int>(jack_get_sample_rate(m_client));
    m_blockFrames = static_cast<int>(jack_get_buffer_size(m_client));
    if (m_sampleRate <= 0) { m_sampleRate = config.sampleRate; }
    if (m_blockFrames <= 0) { m_blockFrames = config.blockFrames; }
    if (config.sampleRate != m_sampleRate) {
        if (error) {
            *error = QStringLiteral("JACK server is running at %1 Hz; choose that sample rate.")
                         .arg(m_sampleRate);
        }
        close();
        return false;
    }
    if (config.blockFrames < m_blockFrames) {
        if (error) {
            *error = QStringLiteral("JACK buffer is %1 frames; choose at least that size.")
                         .arg(m_blockFrames);
        }
        close();
        return false;
    }
    m_xruns.store(0, std::memory_order_relaxed);
    m_framesProcessed.store(0, std::memory_order_relaxed);

    m_outputLeft = jack_port_register(m_client, "output_L", JACK_DEFAULT_AUDIO_TYPE,
                                      JackPortIsOutput, 0);
    m_outputRight = jack_port_register(m_client, "output_R", JACK_DEFAULT_AUDIO_TYPE,
                                       JackPortIsOutput, 0);
    if (config.enableInput) {
        m_inputLeft = jack_port_register(m_client, "input_L", JACK_DEFAULT_AUDIO_TYPE,
                                         JackPortIsInput, 0);
        m_inputRight = jack_port_register(m_client, "input_R", JACK_DEFAULT_AUDIO_TYPE,
                                          JackPortIsInput, 0);
    }
    m_midiInput = jack_port_register(m_client, "midi_in", JACK_DEFAULT_MIDI_TYPE,
                                     JackPortIsInput, 0);

    if (m_outputLeft == nullptr || m_outputRight == nullptr || m_midiInput == nullptr
        || (config.enableInput && (m_inputLeft == nullptr || m_inputRight == nullptr))) {
        if (error) { *error = QStringLiteral("Could not register JACK ports"); }
        close();
        return false;
    }

    if (jack_set_process_callback(m_client, &JackDriver::processCallback, this) != 0
        || jack_set_xrun_callback(m_client, &JackDriver::xrunCallback, this) != 0
        || jack_set_sample_rate_callback(m_client, &JackDriver::sampleRateCallback, this) != 0
        || jack_set_buffer_size_callback(m_client, &JackDriver::bufferSizeCallback, this) != 0) {
        if (error) { *error = QStringLiteral("Could not install JACK callbacks"); }
        close();
        return false;
    }

    m_open = true;
    return true;
#else
    if (error) { *error = QStringLiteral("JACK support was not built on this platform"); }
    return false;
#endif
}

bool JackDriver::start(QString* error)
{
    if (error) { error->clear(); }
#if defined(SAPLHOST_HAVE_JACK)
    if (m_client == nullptr) {
        if (error) { *error = QStringLiteral("JACK client is not open"); }
        return false;
    }
    if (m_running) {
        return true;
    }
    if (jack_activate(m_client) != 0) {
        if (error) { *error = QStringLiteral("Could not activate the JACK client"); }
        return false;
    }
    m_running = true;
    autoConnect();
    return true;
#else
    if (error) { *error = QStringLiteral("JACK support was not built on this platform"); }
    return false;
#endif
}

void JackDriver::stop()
{
#if defined(SAPLHOST_HAVE_JACK)
    if (m_client != nullptr && m_running) {
        jack_deactivate(m_client);
    }
#endif
    m_running = false;
}

void JackDriver::close()
{
    stop();
#if defined(SAPLHOST_HAVE_JACK)
    unregisterPorts();
    if (m_client != nullptr) {
        jack_client_close(m_client);
        m_client = nullptr;
    }
#endif
    m_open = false;
    m_callback = {};
}

bool JackDriver::isOpen() const
{
    return m_open;
}

bool JackDriver::isRunning() const
{
    return m_running;
}

int JackDriver::actualSampleRate() const
{
    return m_sampleRate;
}

int JackDriver::actualBlockFrames() const
{
    return m_blockFrames;
}

bool JackDriver::takeConfigChange(int* sampleRate, int* blockFrames)
{
    if (!m_configChanged.exchange(false, std::memory_order_acq_rel)) {
        return false;
    }
    if (sampleRate != nullptr) {
        *sampleRate = m_pendingRate.load(std::memory_order_relaxed);
    }
    if (blockFrames != nullptr) {
        *blockFrames = m_pendingBlock.load(std::memory_order_relaxed);
    }
    return true;
}

double JackDriver::streamTimeSeconds() const
{
    const double rate = static_cast<double>(m_sampleRate);
    return rate > 0.0
               ? static_cast<double>(m_framesProcessed.load(std::memory_order_relaxed)) / rate
               : 0.0;
}

double JackDriver::inputLatencyMs() const
{
#if defined(SAPLHOST_HAVE_JACK)
    if (m_inputLeft != nullptr && m_sampleRate > 0) {
        jack_latency_range_t range{};
        jack_port_get_latency_range(m_inputLeft, JackCaptureLatency, &range);
        return 1000.0 * static_cast<double>(range.max) / static_cast<double>(m_sampleRate);
    }
#endif
    return 0.0;
}

double JackDriver::outputLatencyMs() const
{
#if defined(SAPLHOST_HAVE_JACK)
    if (m_outputLeft != nullptr && m_sampleRate > 0) {
        jack_latency_range_t range{};
        jack_port_get_latency_range(m_outputLeft, JackPlaybackLatency, &range);
        return 1000.0 * static_cast<double>(range.max) / static_cast<double>(m_sampleRate);
    }
#endif
    return 0.0;
}

uint64_t JackDriver::xruns() const
{
    return m_xruns.load(std::memory_order_relaxed);
}

#if defined(SAPLHOST_HAVE_JACK)
int JackDriver::processCallback(jack_nframes_t frames, void* arg)
{
    return static_cast<JackDriver*>(arg)->process(frames);
}

int JackDriver::xrunCallback(void* arg)
{
    static_cast<JackDriver*>(arg)->m_xruns.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

int JackDriver::sampleRateCallback(jack_nframes_t frames, void* arg)
{
    auto* self = static_cast<JackDriver*>(arg);
    const int rate = static_cast<int>(frames);
    if (rate == self->m_sampleRate) {
        return 0;
    }
    self->m_sampleRate = rate;
    self->m_pendingRate.store(rate, std::memory_order_relaxed);
    self->m_configChanged.store(true, std::memory_order_release);
    return 0;
}

int JackDriver::bufferSizeCallback(jack_nframes_t frames, void* arg)
{
    auto* self = static_cast<JackDriver*>(arg);
    const int block = static_cast<int>(frames);
    if (block == self->m_blockFrames) {
        return 0;
    }
    self->m_blockFrames = block;
    self->m_pendingBlock.store(block, std::memory_order_relaxed);
    self->m_configChanged.store(true, std::memory_order_release);
    return 0;
}

int JackDriver::process(jack_nframes_t frames)
{
    if (!m_running || !m_callback || frames == 0) {
        return 0;
    }

    std::array<float*, 2> output{};
    output[0] = static_cast<float*>(jack_port_get_buffer(m_outputLeft, frames));
    output[1] = static_cast<float*>(jack_port_get_buffer(m_outputRight, frames));

    std::array<const float*, 2> input{};
    const float* const* inputPtrs = nullptr;
    if (m_inputLeft != nullptr && m_inputRight != nullptr) {
        input[0] = static_cast<const float*>(jack_port_get_buffer(m_inputLeft, frames));
        input[1] = static_cast<const float*>(jack_port_get_buffer(m_inputRight, frames));
        inputPtrs = input.data();
    }

    std::array<HostMidiEvent, kMaxMidiEvents> events{};
    uint32_t eventCount = 0;
    if (m_midiInput != nullptr) {
        void* buffer = jack_port_get_buffer(m_midiInput, frames);
        if (buffer != nullptr) {
            const uint32_t count = jack_midi_get_event_count(buffer);
            for (uint32_t i = 0; i < count && eventCount < events.size(); ++i) {
                jack_midi_event_t event{};
                if (jack_midi_event_get(&event, buffer, i) != 0 || event.size == 0) {
                    continue;
                }
                HostMidiEvent hostEvent;
                hostEvent.frameOffset = event.time;
                hostEvent.status = event.buffer[0];
                if (hostEvent.status < 0x80) {
                    continue;
                }
                if (event.size > 1) { hostEvent.data1 = event.buffer[1]; }
                if (event.size > 2) { hostEvent.data2 = event.buffer[2]; }
                events[eventCount++] = hostEvent;
            }
        }
    }

    m_callback(inputPtrs, output.data(), static_cast<uint32_t>(frames),
               events.data(), eventCount);
    m_framesProcessed.fetch_add(frames, std::memory_order_relaxed);
    return 0;
}

void JackDriver::autoConnect()
{
    if (!m_config.jackAutoConnect || m_client == nullptr) {
        return;
    }

    const char** outputs = jack_get_ports(m_client, nullptr, JACK_DEFAULT_AUDIO_TYPE,
                                          JackPortIsPhysical | JackPortIsInput);
    if (outputs != nullptr) {
        if (outputs[0] != nullptr) {
            jack_connect(m_client, jack_port_name(m_outputLeft), outputs[0]);
        }
        if (outputs[1] != nullptr) {
            jack_connect(m_client, jack_port_name(m_outputRight), outputs[1]);
        }
        jack_free(outputs);
    }

    if (m_inputLeft != nullptr && m_inputRight != nullptr) {
        const char** inputs = jack_get_ports(m_client, nullptr, JACK_DEFAULT_AUDIO_TYPE,
                                             JackPortIsPhysical | JackPortIsOutput);
        if (inputs != nullptr) {
            if (inputs[0] != nullptr) {
                jack_connect(m_client, inputs[0], jack_port_name(m_inputLeft));
            }
            if (inputs[1] != nullptr) {
                jack_connect(m_client, inputs[1], jack_port_name(m_inputRight));
            }
            jack_free(inputs);
        }
    }

    const char** midiPorts = jack_get_ports(m_client, nullptr, JACK_DEFAULT_MIDI_TYPE,
                                            JackPortIsPhysical | JackPortIsOutput);
    if (midiPorts != nullptr) {
        if (midiPorts[0] != nullptr) {
            jack_connect(m_client, midiPorts[0], jack_port_name(m_midiInput));
        }
        jack_free(midiPorts);
    }
}

void JackDriver::unregisterPorts()
{
    if (m_client == nullptr) {
        return;
    }
    for (jack_port_t* port : {m_inputLeft, m_inputRight, m_outputLeft,
                              m_outputRight, m_midiInput}) {
        if (port != nullptr) {
            jack_port_unregister(m_client, port);
        }
    }
    m_inputLeft = nullptr;
    m_inputRight = nullptr;
    m_outputLeft = nullptr;
    m_outputRight = nullptr;
    m_midiInput = nullptr;
}
#endif
