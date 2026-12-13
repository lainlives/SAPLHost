// SPDX-License-Identifier: GPL-3.0-only

#include "NullDriver.h"

#include <QTimer>

#include <algorithm>
#include <cmath>

NullDriver::NullDriver(QObject* parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, [this] { tick(); });
}

NullDriver::~NullDriver()
{
    close();
}

QString NullDriver::name() const
{
    return QStringLiteral("Null");
}

std::vector<AudioDeviceInfo> NullDriver::devices(QString* error)
{
    if (error) {
        error->clear();
    }

    AudioDeviceInfo info;
    info.id = QStringLiteral("null");
    info.name = QStringLiteral("Null (silent)");
    info.hostApi = QStringLiteral("Null");
    info.maxInputChannels = 0;
    info.maxOutputChannels = 2;
    info.defaultSampleRate = 48000.0;
    info.isDefault = true;
    return {info};
}

bool NullDriver::open(const AudioConfig& config,
                      const AudioProcessCallback& callback,
                      QString* error)
{
    close();

    if (config.sampleRate <= 0 || config.blockFrames <= 0 || config.outputChannels <= 0) {
        if (error) {
            *error = QStringLiteral("Invalid null-driver audio configuration");
        }
        return false;
    }

    m_config = config;
    m_callback = callback;
    m_outputPlanes.assign(static_cast<size_t>(config.outputChannels),
                          std::vector<float>(static_cast<size_t>(config.blockFrames), 0.0f));
    m_outputPointers.clear();
    m_outputPointers.reserve(m_outputPlanes.size());
    for (auto& plane : m_outputPlanes) {
        m_outputPointers.push_back(plane.data());
    }
    m_open = true;
    m_streamTime = 0.0;
    m_xruns.store(0, std::memory_order_relaxed);
    return true;
}

bool NullDriver::start(QString* error)
{
    if (!m_open) {
        if (error) {
            *error = QStringLiteral("Null driver is not open");
        }
        return false;
    }

    const double periodMs = 1000.0 * static_cast<double>(m_config.blockFrames)
                            / static_cast<double>(m_config.sampleRate);
    m_timer->start(std::max(1, static_cast<int>(std::lround(periodMs))));
    m_running = true;
    return true;
}

void NullDriver::stop()
{
    m_timer->stop();
    m_running = false;
}

void NullDriver::close()
{
    stop();
    m_open = false;
    m_callback = {};
    m_outputPlanes.clear();
    m_outputPointers.clear();
}

bool NullDriver::isOpen() const
{
    return m_open;
}

bool NullDriver::isRunning() const
{
    return m_running;
}

double NullDriver::streamTimeSeconds() const
{
    return m_streamTime;
}

double NullDriver::inputLatencyMs() const
{
    return 0.0;
}

double NullDriver::outputLatencyMs() const
{
    if (m_config.sampleRate <= 0) {
        return 0.0;
    }
    return 1000.0 * static_cast<double>(m_config.blockFrames)
           / static_cast<double>(m_config.sampleRate);
}

uint64_t NullDriver::xruns() const
{
    return m_xruns.load(std::memory_order_relaxed);
}

void NullDriver::tick()
{
    if (!m_running || !m_callback || m_outputPointers.empty()) {
        return;
    }

    m_callback(nullptr, m_outputPointers.data(),
               static_cast<uint32_t>(m_config.blockFrames), nullptr, 0);
    m_streamTime += static_cast<double>(m_config.blockFrames) / static_cast<double>(m_config.sampleRate);
}
