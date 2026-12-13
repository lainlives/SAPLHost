// SPDX-License-Identifier: GPL-3.0-only

#include "ClapInstance.h"

#include <clap/clap.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QDebug>
#include <QDirIterator>
#include <QFileInfo>
#include <QLibrary>
#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstring>
#include <functional>
#include <QStringList>
#include <memory>
#include <thread>
#include <vector>

namespace {

QString featureCategory(const clap_plugin_descriptor_t* descriptor, bool* isInstrument)
{
    QStringList features;
    if (descriptor != nullptr && descriptor->features != nullptr) {
        for (const char* const* feature = descriptor->features; *feature != nullptr; ++feature) {
            const QString value = QString::fromUtf8(*feature);
            features.append(value);
            if (value == QStringLiteral("instrument")) {
                *isInstrument = true;
            }
        }
    }
    return features.join(QStringLiteral(", "));
}

QStringList findClapBinaries(const QString& path)
{
    QStringList result;
    const QFileInfo info(path);
    if (info.isFile()) {
        result.append(info.absoluteFilePath());
        return result;
    }
    if (!info.isDir()) {
        return result;
    }
    QDirIterator it(info.absoluteFilePath(), {QStringLiteral("*.clap")},
                    QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        result.append(it.next());
    }
    return result;
}

QString pluginId(const clap_plugin_descriptor_t* descriptor)
{
    return descriptor != nullptr && descriptor->id != nullptr
               ? QString::fromUtf8(descriptor->id) : QString();
}

QString pluginName(const clap_plugin_descriptor_t* descriptor)
{
    return descriptor != nullptr && descriptor->name != nullptr
               ? QString::fromUtf8(descriptor->name) : QString();
}

QString pluginVendor(const clap_plugin_descriptor_t* descriptor)
{
    return descriptor != nullptr && descriptor->vendor != nullptr
               ? QString::fromUtf8(descriptor->vendor) : QString();
}

QString pluginVersion(const clap_plugin_descriptor_t* descriptor)
{
    return descriptor != nullptr && descriptor->version != nullptr
               ? QString::fromUtf8(descriptor->version) : QString();
}

} // namespace

struct ClapInstancePrivate {
    std::unique_ptr<QLibrary> library;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_factory_t* factory = nullptr;
    const clap_plugin_t* plugin = nullptr;

    const clap_plugin_audio_ports_t* audioPorts = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_gui_t* gui = nullptr;
    const clap_plugin_latency_t* latency = nullptr;

    clap_host_t host{};
    clap_host_log_t hostLog{};
    clap_host_thread_check_t hostThreadCheck{};
    clap_host_latency_t hostLatency{};
    clap_host_gui_t hostGui{};
    clap_host_params_t hostParams{};

    std::vector<clap_param_info_t> parameters;
    std::vector<double> parameterMins;
    std::vector<double> parameterMaxes;

    bool active = false;
    bool processing = false;
    int latencySamples = 0;
    uint64_t frameCounter = 0;
    std::atomic<uint64_t> audioThreadHash{0};

    uint32_t inputPortCount = 0;
    uint32_t outputPortCount = 0;
    std::vector<uint32_t> inputChannelCounts;
    std::vector<uint32_t> outputChannelCounts;
    std::vector<clap_audio_buffer_t> inputBuffers;
    std::vector<clap_audio_buffer_t> outputBuffers;
    std::vector<std::vector<float>> inputScratch;
    std::vector<std::vector<float>> outputScratch;
    std::vector<std::vector<float*>> inputChannels;
    std::vector<std::vector<float*>> outputChannels;
    std::vector<clap_event_note_t> noteEvents;
    std::vector<clap_event_param_value_t> paramEvents;
    std::vector<clap_event_param_value_t> pendingParams;
    mutable std::mutex pendingMutex;

    std::function<void(int, int)> resizeCallback;
    double editorScale = 1.0;
    bool guiCreated = false;
};

namespace {

uint64_t threadHash()
{
    return static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

void CLAP_ABI hostLogCallback(const clap_host_t* host, clap_log_severity severity, const char* message);
const void* CLAP_ABI hostGetExtension(const clap_host_t* host, const char* extensionId);
void CLAP_ABI hostRequestRestart(const clap_host_t*) {}
void CLAP_ABI hostRequestProcess(const clap_host_t*) {}
void CLAP_ABI hostRequestCallback(const clap_host_t*) {}
bool CLAP_ABI threadIsMain(const clap_host_t*)
{
    return QCoreApplication::instance() != nullptr
           && QThread::currentThread() == QCoreApplication::instance()->thread();
}
bool CLAP_ABI threadIsAudio(const clap_host_t* host)
{
    const auto* d = static_cast<const ClapInstancePrivate*>(host->host_data);
    return d != nullptr && d->audioThreadHash.load(std::memory_order_relaxed) == threadHash();
}
void CLAP_ABI latencyChanged(const clap_host_t*) {}
bool CLAP_ABI guiRequestResize(const clap_host_t* host, uint32_t width, uint32_t height)
{
    auto* d = static_cast<ClapInstancePrivate*>(host->host_data);
    if (d == nullptr) {
        return false;
    }
    QMetaObject::invokeMethod(QCoreApplication::instance(), [d, width, height] {
        if (d->resizeCallback) {
            d->resizeCallback(static_cast<int>(width), static_cast<int>(height));
        }
    }, Qt::QueuedConnection);
    return true;
}
bool CLAP_ABI guiRequestShow(const clap_host_t*) { return true; }
bool CLAP_ABI guiRequestHide(const clap_host_t*) { return true; }
void CLAP_ABI guiClosed(const clap_host_t*, bool) {}
void CLAP_ABI paramsRescan(const clap_host_t*, clap_param_rescan_flags) {}
void CLAP_ABI paramsClear(const clap_host_t*, clap_id, clap_param_clear_flags) {}
void CLAP_ABI paramsRequestFlush(const clap_host_t*) {}

void CLAP_ABI hostLogCallback(const clap_host_t*, clap_log_severity severity, const char* message)
{
    if (message == nullptr) {
        return;
    }
    if (severity >= CLAP_LOG_WARNING) {
        qWarning().noquote() << "CLAP:" << message;
    } else {
        qInfo().noquote() << "CLAP:" << message;
    }
}

const void* CLAP_ABI hostGetExtension(const clap_host_t* host, const char* extensionId)
{
    auto* d = static_cast<ClapInstancePrivate*>(host->host_data);
    if (d == nullptr || extensionId == nullptr) {
        return nullptr;
    }
    if (std::strcmp(extensionId, CLAP_EXT_LOG) == 0) { return &d->hostLog; }
    if (std::strcmp(extensionId, CLAP_EXT_THREAD_CHECK) == 0) { return &d->hostThreadCheck; }
    if (std::strcmp(extensionId, CLAP_EXT_LATENCY) == 0) { return &d->hostLatency; }
    if (std::strcmp(extensionId, CLAP_EXT_GUI) == 0) { return &d->hostGui; }
    if (std::strcmp(extensionId, CLAP_EXT_PARAMS) == 0) { return &d->hostParams; }
    return nullptr;
}

void setupHost(ClapInstancePrivate* d)
{
    d->host.clap_version = CLAP_VERSION;
    d->host.host_data = d;
    d->host.name = "SAPLHost";
    d->host.vendor = "SAPLHost";
    d->host.url = "https://github.com/lainlives/SAPLHost";
    d->host.version = "0.1.0";
    d->host.get_extension = &hostGetExtension;
    d->host.request_restart = &hostRequestRestart;
    d->host.request_process = &hostRequestProcess;
    d->host.request_callback = &hostRequestCallback;

    d->hostLog.log = &hostLogCallback;
    d->hostThreadCheck.is_main_thread = &threadIsMain;
    d->hostThreadCheck.is_audio_thread = &threadIsAudio;
    d->hostLatency.changed = &latencyChanged;
    d->hostGui.resize_hints_changed = [](const clap_host_t*) {};
    d->hostGui.request_resize = &guiRequestResize;
    d->hostGui.request_show = &guiRequestShow;
    d->hostGui.request_hide = &guiRequestHide;
    d->hostGui.closed = &guiClosed;
    d->hostParams.rescan = &paramsRescan;
    d->hostParams.clear = &paramsClear;
    d->hostParams.request_flush = &paramsRequestFlush;
}

} // namespace

ClapInstance::ClapInstance(std::unique_ptr<ClapInstancePrivate> privateData)
    : d(std::move(privateData))
{
}

ClapInstance::~ClapInstance()
{
    detachEditor();
    releaseResources();
    if (d->plugin != nullptr) {
        d->plugin->destroy(d->plugin);
        d->plugin = nullptr;
    }
    if (d->entry != nullptr) {
        d->entry->deinit();
    }
    if (d->library) {
        d->library->unload();
    }
}

namespace {

uint32_t CLAP_ABI inputEventSize(const clap_input_events_t* list)
{
    const auto* data = static_cast<const ClapInstancePrivate*>(list->ctx);
    return data != nullptr
               ? static_cast<uint32_t>(data->noteEvents.size() + data->paramEvents.size())
               : 0;
}

const clap_event_header_t* CLAP_ABI inputEventGet(const clap_input_events_t* list, uint32_t index)
{
    const auto* data = static_cast<const ClapInstancePrivate*>(list->ctx);
    if (data == nullptr) {
        return nullptr;
    }
    if (index < data->noteEvents.size()) {
        return &data->noteEvents[index].header;
    }
    index -= static_cast<uint32_t>(data->noteEvents.size());
    if (index < data->paramEvents.size()) {
        return &data->paramEvents[index].header;
    }
    return nullptr;
}

bool CLAP_ABI outputEventPush(const clap_output_events_t*, const clap_event_header_t*)
{
    return true;
}

int64_t CLAP_ABI streamWrite(const clap_ostream_t* stream, const void* buffer, uint64_t size)
{
    auto* output = static_cast<QBuffer*>(stream->ctx);
    return output != nullptr ? output->write(static_cast<const char*>(buffer),
                                             static_cast<qint64>(size))
                             : -1;
}

int64_t CLAP_ABI streamRead(const clap_istream_t* stream, void* buffer, uint64_t size)
{
    auto* input = static_cast<QBuffer*>(stream->ctx);
    return input != nullptr ? input->read(static_cast<char*>(buffer),
                                          static_cast<qint64>(size))
                            : -1;
}

} // namespace

void ClapInstance::prepare(double sampleRate, uint32_t maxBlockFrames)
{
    releaseResources();
    if (d->plugin == nullptr) {
        return;
    }

    d->inputPortCount = d->audioPorts != nullptr
                            ? d->audioPorts->count(d->plugin, true) : 0;
    d->outputPortCount = d->audioPorts != nullptr
                             ? d->audioPorts->count(d->plugin, false) : 0;
    d->inputChannelCounts.assign(d->inputPortCount, 0);
    d->outputChannelCounts.assign(d->outputPortCount, 0);
    d->inputBuffers.assign(d->inputPortCount, {});
    d->outputBuffers.assign(d->outputPortCount, {});
    d->inputScratch.assign(d->inputPortCount, {});
    d->outputScratch.assign(d->outputPortCount, {});
    d->inputChannels.assign(d->inputPortCount, {});
    d->outputChannels.assign(d->outputPortCount, {});

    for (uint32_t port = 0; port < d->inputPortCount; ++port) {
        clap_audio_port_info_t info{};
        if (d->audioPorts->get(d->plugin, port, true, &info)) {
            d->inputChannelCounts[port] = std::max<uint32_t>(1, info.channel_count);
        } else {
            d->inputChannelCounts[port] = 1;
        }
        d->inputScratch[port].assign(d->inputChannelCounts[port] * maxBlockFrames, 0.0f);
        d->inputChannels[port].assign(d->inputChannelCounts[port], nullptr);
    }
    for (uint32_t port = 0; port < d->outputPortCount; ++port) {
        clap_audio_port_info_t info{};
        if (d->audioPorts->get(d->plugin, port, false, &info)) {
            d->outputChannelCounts[port] = std::max<uint32_t>(1, info.channel_count);
        } else {
            d->outputChannelCounts[port] = 1;
        }
        d->outputScratch[port].assign(d->outputChannelCounts[port] * maxBlockFrames, 0.0f);
        d->outputChannels[port].assign(d->outputChannelCounts[port], nullptr);
    }

    if (!d->plugin->activate(d->plugin, sampleRate, 1, maxBlockFrames)) {
        qWarning() << "CLAP: activate failed";
        return;
    }
    d->active = true;
    if (!d->plugin->start_processing(d->plugin)) {
        qWarning() << "CLAP: start_processing failed";
        d->plugin->deactivate(d->plugin);
        d->active = false;
        return;
    }
    d->processing = true;
    d->frameCounter = 0;
    if (d->latency != nullptr) {
        d->latencySamples = static_cast<int>(d->latency->get(d->plugin));
    }
}

void ClapInstance::releaseResources()
{
    if (d->plugin == nullptr) {
        return;
    }
    if (d->processing) {
        d->plugin->stop_processing(d->plugin);
        d->processing = false;
    }
    if (d->active) {
        d->plugin->deactivate(d->plugin);
        d->active = false;
    }
}

void ClapInstance::process(const float* const* input,
                           int inputChannels,
                           float* const* output,
                           int outputChannels,
                           uint32_t frames,
                           const HostMidiEvent* events,
                           uint32_t eventCount)
{
    if (d->plugin == nullptr || !d->active || !d->processing || frames == 0) {
        return;
    }

    d->audioThreadHash.store(threadHash(), std::memory_order_relaxed);

    for (uint32_t port = 0; port < d->inputPortCount; ++port) {
        const uint32_t channels = d->inputChannelCounts[port];
        for (uint32_t ch = 0; ch < channels; ++ch) {
            float* target = d->inputScratch[port].data() + ch * frames;
            if (port == 0 && input != nullptr && inputChannels > 0) {
                const int source = std::min<int>(ch, inputChannels - 1);
                std::copy_n(input[source], frames, target);
            } else {
                std::fill_n(target, frames, 0.0f);
            }
            d->inputChannels[port][ch] = target;
        }
    }

    d->outputBuffers.assign(d->outputPortCount, {});
    for (uint32_t port = 0; port < d->outputPortCount; ++port) {
        const uint32_t channels = d->outputChannelCounts[port];
        for (uint32_t ch = 0; ch < channels; ++ch) {
            if (port == 0 && output != nullptr && outputChannels > 0
                && static_cast<int>(ch) < outputChannels) {
                d->outputChannels[port][ch] = output[ch];
            } else {
                d->outputChannels[port][ch] = d->outputScratch[port].data() + ch * frames;
            }
        }
        d->outputBuffers[port].data32 = d->outputChannels[port].data();
        d->outputBuffers[port].channel_count = channels;
    }

    d->noteEvents.clear();
    d->paramEvents.clear();
    {
        std::lock_guard<std::mutex> lock(d->pendingMutex);
        d->paramEvents.swap(d->pendingParams);
    }
    if (events != nullptr) {
        d->noteEvents.reserve(eventCount);
        for (uint32_t i = 0; i < eventCount; ++i) {
            const HostMidiEvent& midi = events[i];
            const uint8_t type = static_cast<uint8_t>(midi.status & 0xF0);
            if (type != 0x90 && type != 0x80) {
                continue;
            }
            clap_event_note_t event{};
            event.header.size = sizeof(clap_event_note_t);
            event.header.time = std::min<uint32_t>(midi.frameOffset, frames - 1);
            event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            event.header.type = (type == 0x90 && midi.data2 != 0)
                                    ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
            event.header.flags = CLAP_EVENT_IS_LIVE;
            event.note_id = -1;
            event.port_index = -1;
            event.channel = static_cast<int16_t>(midi.status & 0x0F);
            event.key = midi.data1;
            event.velocity = static_cast<double>(midi.data2) / 127.0;
            d->noteEvents.push_back(event);
        }
    }

    clap_input_events_t inputList{};
    inputList.ctx = d.get();
    inputList.size = &inputEventSize;
    inputList.get = &inputEventGet;
    clap_output_events_t outputList{};
    outputList.ctx = nullptr;
    outputList.try_push = &outputEventPush;

    for (uint32_t port = 0; port < d->inputPortCount; ++port) {
        d->inputBuffers[port].data32 = d->inputChannels[port].data();
        d->inputBuffers[port].channel_count = d->inputChannelCounts[port];
    }

    clap_process_t process{};
    process.steady_time = static_cast<int64_t>(d->frameCounter);
    process.frames_count = frames;
    process.transport = nullptr;
    process.audio_inputs = d->inputBuffers.data();
    process.audio_inputs_count = d->inputPortCount;
    process.audio_outputs = d->outputBuffers.data();
    process.audio_outputs_count = d->outputPortCount;
    process.in_events = &inputList;
    process.out_events = &outputList;

    d->plugin->process(d->plugin, &process);
    d->frameCounter += frames;

    for (uint32_t port = 0; port < d->outputPortCount; ++port) {
        if (port != 0 || output == nullptr || outputChannels <= 0) {
            continue;
        }
        for (uint32_t ch = 0; ch < d->outputChannelCounts[port]; ++ch) {
            if (static_cast<int>(ch) < outputChannels) {
                const float* source = d->outputChannels[port][ch];
                if (source != output[ch]) {
                    std::copy_n(source, frames, output[ch]);
                }
            }
        }
    }
}

int ClapInstance::latencySamples() const
{
    return d->latencySamples;
}

std::size_t ClapInstance::parameterCount() const
{
    return d->parameters.size();
}

PluginParameterInfo ClapInstance::parameterInfo(std::size_t index) const
{
    PluginParameterInfo info;
    if (index >= d->parameters.size()) {
        return info;
    }
    const clap_param_info_t& source = d->parameters[index];
    info.name = QString::fromUtf8(source.name);
    info.isStepped = (source.flags & CLAP_PARAM_IS_STEPPED) != 0;
    info.isReadOnly = (source.flags & CLAP_PARAM_IS_READONLY) != 0;
    info.isHidden = (source.flags & CLAP_PARAM_IS_HIDDEN) != 0;
    const double range = d->parameterMaxes[index] - d->parameterMins[index];
    info.defaultValue = range > 0.0
                            ? (source.default_value - d->parameterMins[index]) / range
                            : 0.0;
    return info;
}

double ClapInstance::parameterValue(std::size_t index) const
{
    if (index >= d->parameters.size() || d->params == nullptr) {
        return 0.0;
    }
    double plain = 0.0;
    if (!d->params->get_value(d->plugin, d->parameters[index].id, &plain)) {
        return 0.0;
    }
    const double range = d->parameterMaxes[index] - d->parameterMins[index];
    return range > 0.0 ? std::clamp((plain - d->parameterMins[index]) / range, 0.0, 1.0) : 0.0;
}

void ClapInstance::setParameter(std::size_t index, double normalizedValue)
{
    if (index >= d->parameters.size() || d->params == nullptr) {
        return;
    }
    const double range = d->parameterMaxes[index] - d->parameterMins[index];
    const double plain = d->parameterMins[index] + std::clamp(normalizedValue, 0.0, 1.0) * range;

    clap_event_param_value_t event{};
    event.header.size = sizeof(clap_event_param_value_t);
    event.header.time = 0;
    event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    event.header.type = CLAP_EVENT_PARAM_VALUE;
    event.header.flags = CLAP_EVENT_IS_LIVE;
    event.param_id = d->parameters[index].id;
    event.cookie = d->parameters[index].cookie;
    event.note_id = -1;
    event.port_index = -1;
    event.channel = -1;
    event.key = -1;
    event.value = plain;
    {
        std::lock_guard<std::mutex> lock(d->pendingMutex);
        if (d->pendingParams.size() >= 256) {
            d->pendingParams.erase(d->pendingParams.begin());
        }
        d->pendingParams.push_back(event);
    }
}

QString ClapInstance::parameterText(std::size_t index) const
{
    if (index >= d->parameters.size() || d->params == nullptr) {
        return {};
    }
    double plain = 0.0;
    if (!d->params->get_value(d->plugin, d->parameters[index].id, &plain)) {
        return {};
    }
    char text[256] = {};
    if (d->params->value_to_text(d->plugin, d->parameters[index].id, plain,
                                 text, sizeof(text))) {
        return QString::fromUtf8(text);
    }
    return QString::number(plain, 'f', 3);
}

bool ClapInstance::attachEditor(std::uintptr_t parentWindow,
                                std::function<void(int, int)> resizeCallback,
                                QString* error)
{
    if (error) { error->clear(); }
    if (d->gui == nullptr) {
        if (error) { *error = QStringLiteral("Plug-in has no CLAP GUI extension"); }
        return false;
    }
#if defined(Q_OS_WIN)
    const char* api = CLAP_WINDOW_API_WIN32;
#else
    const char* api = CLAP_WINDOW_API_X11;
#endif
    if (!d->gui->is_api_supported(d->plugin, api, false)) {
        if (error) { *error = QStringLiteral("Plug-in does not support embedded %1 UI")
                                               .arg(QString::fromUtf8(api)); }
        return false;
    }
    if (d->guiCreated) {
        return true;
    }
    if (!d->gui->create(d->plugin, api, false)) {
        if (error) { *error = QStringLiteral("CLAP GUI create failed"); }
        return false;
    }
    d->resizeCallback = std::move(resizeCallback);
    if (d->editorScale > 0.0) {
        d->gui->set_scale(d->plugin, d->editorScale);
    }
    clap_window_t window{};
    window.api = api;
#if defined(Q_OS_WIN)
    window.win32 = reinterpret_cast<void*>(parentWindow);
#else
    window.x11 = static_cast<clap_xwnd>(parentWindow);
#endif
    if (!d->gui->set_parent(d->plugin, &window)) {
        d->gui->destroy(d->plugin);
        d->resizeCallback = {};
        if (error) { *error = QStringLiteral("CLAP GUI set_parent failed"); }
        return false;
    }
    if (!d->gui->show(d->plugin)) {
        d->gui->destroy(d->plugin);
        d->resizeCallback = {};
        if (error) { *error = QStringLiteral("CLAP GUI show failed"); }
        return false;
    }
    d->guiCreated = true;
    return true;
}

void ClapInstance::detachEditor()
{
    if (d->plugin != nullptr && d->gui != nullptr && d->guiCreated) {
        d->gui->hide(d->plugin);
        d->gui->destroy(d->plugin);
    }
    d->guiCreated = false;
    d->resizeCallback = {};
}

bool ClapInstance::hasEditor() const
{
    return d->gui != nullptr;
}

void ClapInstance::setEditorScaleFactor(double factor)
{
    d->editorScale = factor > 0.0 ? factor : 1.0;
    if (d->plugin != nullptr && d->gui != nullptr && d->guiCreated) {
        d->gui->set_scale(d->plugin, d->editorScale);
    }
}

QByteArray ClapInstance::saveState() const
{
    if (d->state == nullptr) {
        return {};
    }
    QByteArray data;
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return {};
    }
    clap_ostream_t stream{};
    stream.ctx = &buffer;
    stream.write = &streamWrite;
    if (!d->state->save(d->plugin, &stream)) {
        return {};
    }
    return data;
}

bool ClapInstance::loadState(const QByteArray& state, QString* error)
{
    if (error) { error->clear(); }
    if (d->state == nullptr) {
        if (error) { *error = QStringLiteral("Plug-in has no CLAP state extension"); }
        return false;
    }
    QByteArray data = state;
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::ReadOnly)) {
        if (error) { *error = QStringLiteral("Could not open CLAP state buffer"); }
        return false;
    }
    clap_istream_t stream{};
    stream.ctx = &buffer;
    stream.read = &streamRead;
    if (!d->state->load(d->plugin, &stream)) {
        if (error) { *error = QStringLiteral("CLAP state load failed"); }
        return false;
    }
    return true;
}

std::vector<ClapPluginInfo> ClapHost::scan(const QString& path, QString* error)
{
    if (error) { error->clear(); }
    std::vector<ClapPluginInfo> result;
    const QStringList binaries = findClapBinaries(path);
    if (binaries.isEmpty()) {
        if (error) { *error = QStringLiteral("No .clap binaries found at %1").arg(path); }
        return result;
    }

    for (const QString& binary : binaries) {
        QLibrary library(binary);
        if (!library.load()) {
            if (error) { *error = library.errorString(); }
            continue;
        }
        auto* entry = reinterpret_cast<const clap_plugin_entry_t*>(
            library.resolve("clap_entry"));
        if (entry == nullptr || entry->init == nullptr || entry->get_factory == nullptr
            || !clap_version_is_compatible(entry->clap_version)) {
            library.unload();
            continue;
        }
        const QByteArray utf8 = binary.toUtf8();
        if (!entry->init(utf8.constData())) {
            library.unload();
            continue;
        }
        auto* factory = static_cast<const clap_plugin_factory_t*>(
            entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
        if (factory != nullptr && factory->get_plugin_count != nullptr) {
            const uint32_t count = factory->get_plugin_count(factory);
            for (uint32_t i = 0; i < count; ++i) {
                const clap_plugin_descriptor_t* descriptor =
                    factory->get_plugin_descriptor(factory, i);
                if (descriptor == nullptr) {
                    continue;
                }
                ClapPluginInfo info;
                info.binaryPath = binary;
                info.id = pluginId(descriptor);
                info.name = pluginName(descriptor);
                info.vendor = pluginVendor(descriptor);
                info.version = pluginVersion(descriptor);
                info.category = featureCategory(descriptor, &info.isInstrument);
                result.push_back(info);
            }
        }
        entry->deinit();
        library.unload();
    }
    return result;
}

std::unique_ptr<ClapInstance> ClapHost::instantiate(const QString& binaryPath,
                                                     const QString& pluginIdValue,
                                                     QString* error)
{
    if (error) { error->clear(); }
    QString resolved = binaryPath;
    if (QFileInfo(binaryPath).isDir()) {
        const QStringList binaries = findClapBinaries(binaryPath);
        if (binaries.isEmpty()) {
            if (error) { *error = QStringLiteral("No .clap binary in %1").arg(binaryPath); }
            return {};
        }
        resolved = binaries.front();
    }

    auto privateData = std::make_unique<ClapInstancePrivate>();
    privateData->library = std::make_unique<QLibrary>(resolved);
    if (!privateData->library->load()) {
        if (error) { *error = privateData->library->errorString(); }
        return {};
    }
    auto* entry = reinterpret_cast<const clap_plugin_entry_t*>(
        privateData->library->resolve("clap_entry"));
    if (entry == nullptr || entry->init == nullptr || entry->get_factory == nullptr
        || !clap_version_is_compatible(entry->clap_version)) {
        if (error) { *error = QStringLiteral("Invalid CLAP entry point"); }
        privateData->library->unload();
        return {};
    }
    const QByteArray utf8 = resolved.toUtf8();
    if (!entry->init(utf8.constData())) {
        if (error) { *error = QStringLiteral("CLAP entry init failed"); }
        privateData->library->unload();
        return {};
    }
    privateData->entry = entry;
    privateData->factory = static_cast<const clap_plugin_factory_t*>(
        entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (privateData->factory == nullptr || privateData->factory->create_plugin == nullptr) {
        if (error) { *error = QStringLiteral("CLAP plugin factory missing"); }
        entry->deinit();
        privateData->library->unload();
        return {};
    }

    setupHost(privateData.get());
    const QByteArray idUtf8 = pluginIdValue.toUtf8();
    privateData->plugin = privateData->factory->create_plugin(
        privateData->factory, &privateData->host, idUtf8.constData());
    if (privateData->plugin == nullptr) {
        if (error) { *error = QStringLiteral("CLAP create_plugin failed"); }
        entry->deinit();
        privateData->library->unload();
        return {};
    }
    if (!privateData->plugin->init(privateData->plugin)) {
        if (error) { *error = QStringLiteral("CLAP plugin init failed"); }
        privateData->plugin->destroy(privateData->plugin);
        privateData->plugin = nullptr;
        entry->deinit();
        privateData->library->unload();
        return {};
    }

    privateData->audioPorts = static_cast<const clap_plugin_audio_ports_t*>(
        privateData->plugin->get_extension(privateData->plugin, CLAP_EXT_AUDIO_PORTS));
    privateData->params = static_cast<const clap_plugin_params_t*>(
        privateData->plugin->get_extension(privateData->plugin, CLAP_EXT_PARAMS));
    privateData->state = static_cast<const clap_plugin_state_t*>(
        privateData->plugin->get_extension(privateData->plugin, CLAP_EXT_STATE));
    privateData->gui = static_cast<const clap_plugin_gui_t*>(
        privateData->plugin->get_extension(privateData->plugin, CLAP_EXT_GUI));
    privateData->latency = static_cast<const clap_plugin_latency_t*>(
        privateData->plugin->get_extension(privateData->plugin, CLAP_EXT_LATENCY));

    if (privateData->params != nullptr && privateData->params->count != nullptr
        && privateData->params->get_info != nullptr) {
        const uint32_t count = privateData->params->count(privateData->plugin);
        privateData->parameters.reserve(count);
        privateData->parameterMins.reserve(count);
        privateData->parameterMaxes.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            clap_param_info_t info{};
            if (!privateData->params->get_info(privateData->plugin, i, &info)) {
                continue;
            }
            privateData->parameters.push_back(info);
            privateData->parameterMins.push_back(info.min_value);
            privateData->parameterMaxes.push_back(info.max_value);
        }
    }

    return std::unique_ptr<ClapInstance>(
        new ClapInstance(std::move(privateData)));
}
