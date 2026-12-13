// SPDX-License-Identifier: GPL-3.0-only

#include "Lv2Instance.h"

#include <lilv/lilv.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/buf-size/buf-size.h>
#include <lv2/midi/midi.h>
#include <lv2/options/options.h>
#include <lv2/port-props/port-props.h>
#include <lv2/urid/urid.h>
#include <lv2/worker/worker.h>

#include <QDataStream>
#include <QDebug>
#include <QIODevice>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

struct UridMap {
    std::mutex mutex;
    std::unordered_map<std::string, LV2_URID> uris;
    std::vector<std::string> reverse;
    LV2_URID_Map mapFeature{nullptr, &UridMap::mapCallback};
    LV2_URID_Unmap unmapFeature{nullptr, &UridMap::unmapCallback};

    static LV2_URID mapCallback(LV2_URID_Map_Handle handle, const char* uri)
    {
        auto* self = static_cast<UridMap*>(handle);
        if (self == nullptr || uri == nullptr) {
            return 0;
        }
        std::lock_guard<std::mutex> lock(self->mutex);
        const auto found = self->uris.find(uri);
        if (found != self->uris.end()) {
            return found->second;
        }
        const LV2_URID id = static_cast<LV2_URID>(self->reverse.size() + 1);
        self->uris.emplace(uri, id);
        self->reverse.emplace_back(uri);
        return id;
    }

    static const char* unmapCallback(LV2_URID_Unmap_Handle handle, LV2_URID urid)
    {
        auto* self = static_cast<UridMap*>(handle);
        if (self == nullptr || urid == 0 || urid > self->reverse.size()) {
            return nullptr;
        }
        return self->reverse[urid - 1].c_str();
    }
};

QString nodeString(const LilvNode* node)
{
    return node != nullptr ? QString::fromUtf8(lilv_node_as_string(node)) : QString();
}

void ensureLv2Path()
{
    QByteArray path = qgetenv("LV2_PATH");
    const QByteArray home = qgetenv("HOME");
    const QByteArray defaults = home + "/.lv2:/usr/local/lib/lv2:/usr/lib64/lv2:/usr/lib/lv2";
    if (path.isEmpty()) {
        path = defaults;
    } else {
        path += ":" + defaults;
    }
    qputenv("LV2_PATH", path);
}

} // namespace

class Lv2Worker {
public:
    ~Lv2Worker() { stop(); }

    void start(const LV2_Worker_Interface* iface, LV2_Handle instance)
    {
        m_iface = iface;
        m_instance = instance;
        if (m_iface == nullptr || m_iface->work == nullptr) {
            return;
        }
        m_stop = false;
        m_thread = std::thread([this] { runLoop(); });
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_condition.notify_all();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    static LV2_Worker_Status scheduleCallback(LV2_Worker_Schedule_Handle handle,
                                              uint32_t size, const void* data)
    {
        auto* self = static_cast<Lv2Worker*>(handle);
        if (self == nullptr || self->m_iface == nullptr) {
            return LV2_WORKER_ERR_UNKNOWN;
        }
        Request request;
        request.data.resize(size);
        if (size > 0 && data != nullptr) {
            std::memcpy(request.data.data(), data, size);
        }
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            self->m_requests.push_back(std::move(request));
        }
        self->m_condition.notify_one();
        return LV2_WORKER_SUCCESS;
    }

    void deliverResponses()
    {
        if (m_iface == nullptr || m_iface->work_response == nullptr) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_responses.clear();
            return;
        }
        std::deque<Request> responses;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            responses.swap(m_responses);
        }
        for (const Request& response : responses) {
            m_iface->work_response(m_instance, static_cast<uint32_t>(response.data.size()),
                                   response.data.empty() ? nullptr : response.data.data());
        }
    }

    void endRun()
    {
        if (m_iface != nullptr && m_iface->end_run != nullptr) {
            m_iface->end_run(m_instance);
        }
    }

private:
    struct Request {
        std::vector<uint8_t> data;
    };

    static LV2_Worker_Status respondCallback(LV2_Worker_Respond_Handle handle,
                                             uint32_t size, const void* data)
    {
        auto* self = static_cast<Lv2Worker*>(handle);
        if (self == nullptr) {
            return LV2_WORKER_ERR_UNKNOWN;
        }
        Request response;
        response.data.resize(size);
        if (size > 0 && data != nullptr) {
            std::memcpy(response.data.data(), data, size);
        }
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            self->m_responses.push_back(std::move(response));
        }
        return LV2_WORKER_SUCCESS;
    }

    void runLoop()
    {
        for (;;) {
            Request request;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_condition.wait(lock, [this] { return m_stop || !m_requests.empty(); });
                if (m_stop && m_requests.empty()) {
                    return;
                }
                request = std::move(m_requests.front());
                m_requests.pop_front();
            }
            m_iface->work(m_instance, &Lv2Worker::respondCallback, this,
                          static_cast<uint32_t>(request.data.size()),
                          request.data.empty() ? nullptr : request.data.data());
        }
    }

    const LV2_Worker_Interface* m_iface = nullptr;
    LV2_Handle m_instance = nullptr;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_condition;
    std::deque<Request> m_requests;
    std::deque<Request> m_responses;
    bool m_stop = false;
};
struct Lv2Port {
    uint32_t index = 0;
    bool audioInput = false;
    bool audioOutput = false;
    bool controlPort = false;
    bool controlInput = false;
    bool atomInput = false;
    float value = 0.0f;
    float minimum = 0.0f;
    float maximum = 1.0f;
    float defaultValue = 0.0f;
    QString name;
    QString symbol;
    bool stepped = false;
    bool hidden = false;
    std::vector<float> audioScratch;
};

struct Lv2InstancePrivate {
    LilvWorld* world = nullptr;
    const LilvPlugin* plugin = nullptr;
    LilvInstance* instance = nullptr;
    UridMap urids;
    LV2_URID midiUrid = 0;
    LV2_URID atomSequenceUrid = 0;
    LV2_URID floatUrid = 0;

    double sampleRate = 48000.0;
    uint32_t maxBlockFrames = 512;
    std::vector<Lv2Port> ports;
    std::vector<uint8_t> atomBuffer;
    std::unique_ptr<Lv2Worker> worker;
    LV2_Worker_Schedule workerSchedule{};
    uint32_t audioInputCount = 0;
    uint32_t audioOutputCount = 0;
    std::vector<uint32_t> audioInputPorts;
    std::vector<uint32_t> audioOutputPorts;
    uint32_t atomInputPort = UINT32_MAX;
    uint32_t latencyPort = UINT32_MAX;
    int latencySamples = 0;
    bool active = false;
};

namespace {

void freePortNodes(LilvNode* input, LilvNode* output, LilvNode* audio,
                   LilvNode* control, LilvNode* atomSequence)
{
    lilv_node_free(input);
    lilv_node_free(output);
    lilv_node_free(audio);
    lilv_node_free(control);
    lilv_node_free(atomSequence);
}

} // namespace

namespace {

const void* getPortValue(const char* symbol, void* userData, uint32_t* size, uint32_t* type)
{
    auto* d = static_cast<Lv2InstancePrivate*>(userData);
    if (d == nullptr || symbol == nullptr || size == nullptr || type == nullptr) {
        return nullptr;
    }
    for (const Lv2Port& port : d->ports) {
        if (port.controlInput && port.symbol == QString::fromUtf8(symbol)) {
            *size = sizeof(float);
            *type = d->floatUrid;
            return &port.value;
        }
    }
    return nullptr;
}

void setPortValue(const char* symbol, void* userData, const void* value,
                 uint32_t size, uint32_t type)
{
    auto* d = static_cast<Lv2InstancePrivate*>(userData);
    if (d == nullptr || symbol == nullptr || value == nullptr
        || size != sizeof(float) || type != d->floatUrid) {
        return;
    }
    for (Lv2Port& port : d->ports) {
        if (port.controlInput && port.symbol == QString::fromUtf8(symbol)) {
            port.value = *static_cast<const float*>(value);
            return;
        }
    }
}

} // namespace
Lv2Instance::Lv2Instance(std::unique_ptr<Lv2InstancePrivate> privateData)
    : d(std::move(privateData))
{
}

Lv2Instance::~Lv2Instance()
{
    releaseResources();
    if (d->world != nullptr) {
        lilv_world_free(d->world);
        d->world = nullptr;
    }
}

void Lv2Instance::prepare(double sampleRate, uint32_t maxBlockFrames)
{
    releaseResources();
    if (d->world == nullptr || d->plugin == nullptr) {
        return;
    }

    d->sampleRate = sampleRate;
    d->maxBlockFrames = std::max<uint32_t>(1, maxBlockFrames);
    d->midiUrid = d->urids.mapCallback(&d->urids, LV2_MIDI__MidiEvent);
    d->atomSequenceUrid = d->urids.mapCallback(&d->urids, LV2_ATOM__Sequence);
    d->floatUrid = d->urids.mapCallback(&d->urids, LV2_ATOM__Float);

    LilvNode* input = lilv_new_uri(d->world, LILV_URI_INPUT_PORT);
    LilvNode* output = lilv_new_uri(d->world, LILV_URI_OUTPUT_PORT);
    LilvNode* audio = lilv_new_uri(d->world, LILV_URI_AUDIO_PORT);
    LilvNode* control = lilv_new_uri(d->world, LILV_URI_CONTROL_PORT);
    LilvNode* atomPort = lilv_new_uri(d->world, LV2_ATOM__AtomPort);
    LilvNode* hidden = lilv_new_uri(d->world, LV2_PORT_PROPS__notOnGUI);

    const uint32_t count = lilv_plugin_get_num_ports(d->plugin);
    d->ports.clear();
    d->ports.reserve(count);
    d->audioInputPorts.clear();
    d->audioOutputPorts.clear();
    d->atomInputPort = UINT32_MAX;

    for (uint32_t index = 0; index < count; ++index) {
        const LilvPort* port = lilv_plugin_get_port_by_index(d->plugin, index);
        if (port == nullptr) {
            continue;
        }
        Lv2Port item;
        item.index = index;
        const LilvNode* name = lilv_port_get_name(d->plugin, port);
        item.name = nodeString(name);
        lilv_node_free(const_cast<LilvNode*>(name));
        const LilvNode* symbol = lilv_port_get_symbol(d->plugin, port);
        item.symbol = nodeString(symbol);
        item.audioInput = lilv_port_is_a(d->plugin, port, input)
                          && lilv_port_is_a(d->plugin, port, audio);
        item.audioOutput = lilv_port_is_a(d->plugin, port, output)
                           && lilv_port_is_a(d->plugin, port, audio);
        item.controlInput = lilv_port_is_a(d->plugin, port, input)
                            && lilv_port_is_a(d->plugin, port, control);
        item.controlPort = lilv_port_is_a(d->plugin, port, control);
        item.atomInput = lilv_port_is_a(d->plugin, port, input)
                         && lilv_port_is_a(d->plugin, port, atomPort);
        if (item.controlInput) {
            LilvNode* def = nullptr;
            LilvNode* min = nullptr;
            LilvNode* max = nullptr;
            lilv_port_get_range(d->plugin, port, &def, &min, &max);
            item.minimum = min != nullptr ? lilv_node_as_float(min) : 0.0f;
            item.maximum = max != nullptr ? lilv_node_as_float(max) : 1.0f;
            item.defaultValue = def != nullptr ? lilv_node_as_float(def) : item.minimum;
            item.value = item.defaultValue;
            lilv_node_free(def);
            lilv_node_free(min);
            lilv_node_free(max);
            item.stepped = false;
            item.hidden = lilv_port_has_property(d->plugin, port, hidden);
        }
        if (item.audioInput) {
            item.audioScratch.assign(d->maxBlockFrames, 0.0f);
            d->audioInputPorts.push_back(index);
        }
        if (item.audioOutput) {
            item.audioScratch.assign(d->maxBlockFrames, 0.0f);
            d->audioOutputPorts.push_back(index);
        }
        if (item.atomInput && d->atomInputPort == UINT32_MAX) {
            d->atomInputPort = index;
        }
        d->ports.push_back(std::move(item));
    }

    freePortNodes(input, output, audio, control, atomPort);
    lilv_node_free(hidden);

    d->atomBuffer.assign(65536, 0);
    if (d->atomInputPort != UINT32_MAX) {
        auto* sequence = reinterpret_cast<LV2_Atom_Sequence*>(d->atomBuffer.data());
        sequence->atom.type = d->atomSequenceUrid;
        sequence->atom.size = sizeof(LV2_Atom_Sequence_Body);
        sequence->body.unit = 0;
        sequence->body.pad = 0;
    }

    int32_t minBlockValue = 1;
    int32_t maxBlockValue = static_cast<int32_t>(d->maxBlockFrames);
    const LV2_URID minBlockKey = d->urids.mapCallback(&d->urids, LV2_BUF_SIZE__minBlockLength);
    const LV2_URID maxBlockKey = d->urids.mapCallback(&d->urids, LV2_BUF_SIZE__maxBlockLength);
    const LV2_URID intType = d->urids.mapCallback(&d->urids, LV2_ATOM__Int);

    LV2_Options_Option options[] = {
        {LV2_OPTIONS_INSTANCE, 0, minBlockKey, sizeof(int32_t), intType, &minBlockValue},
        {LV2_OPTIONS_INSTANCE, 0, maxBlockKey, sizeof(int32_t), intType, &maxBlockValue},
        {LV2_OPTIONS_INSTANCE, 0, 0, 0, 0, nullptr},
    };

    d->worker = std::make_unique<Lv2Worker>();
    d->workerSchedule.handle = d->worker.get();
    d->workerSchedule.schedule_work = &Lv2Worker::scheduleCallback;
    LV2_Feature mapFeature{LV2_URID__map, &d->urids.mapFeature};
    LV2_Feature unmapFeature{LV2_URID__unmap, &d->urids.unmapFeature};
    LV2_Feature optionsFeature{LV2_OPTIONS__options, options};
    LV2_Feature boundedFeature{LV2_BUF_SIZE__boundedBlockLength, nullptr};
    LV2_Feature workerFeature{LV2_WORKER__schedule, &d->workerSchedule};
    const LV2_Feature* features[] = {
        &mapFeature, &unmapFeature, &optionsFeature, &boundedFeature, &workerFeature, nullptr
    };

    d->instance = lilv_plugin_instantiate(d->plugin, sampleRate, features);
    if (d->instance == nullptr) {
        qWarning() << "LV2: instantiate failed for" << nodeString(lilv_plugin_get_uri(d->plugin));
        return;
    }

    for (Lv2Port& port : d->ports) {
        if (port.controlPort) {
            lilv_instance_connect_port(d->instance, port.index, &port.value);
        } else if (port.audioInput || port.audioOutput) {
            lilv_instance_connect_port(d->instance, port.index, port.audioScratch.data());
        } else if (port.atomInput) {
            lilv_instance_connect_port(d->instance, port.index, d->atomBuffer.data());
        }
    }
    if (lilv_plugin_has_latency(d->plugin)) {
        d->latencyPort = lilv_plugin_get_latency_port_index(d->plugin);
    }
    d->audioInputCount = static_cast<uint32_t>(d->audioInputPorts.size());
    d->audioOutputCount = static_cast<uint32_t>(d->audioOutputPorts.size());
    if (const auto* workerInterface = static_cast<const LV2_Worker_Interface*>(
            lilv_instance_get_extension_data(d->instance, LV2_WORKER__interface))) {
        d->worker->start(workerInterface, lilv_instance_get_handle(d->instance));
    }
    lilv_instance_activate(d->instance);
    d->active = true;
}

void Lv2Instance::releaseResources()
{
    if (d->worker) {
        d->worker->stop();
    }
    if (d->instance != nullptr) {
        lilv_instance_deactivate(d->instance);
        lilv_instance_free(d->instance);
        d->instance = nullptr;
    }
    d->active = false;
}

void Lv2Instance::process(const float* const* input,
                          int inputChannels,
                          float* const* output,
                          int outputChannels,
                          uint32_t frames,
                          const HostMidiEvent* events,
                          uint32_t eventCount)
{
    if (d->instance == nullptr || frames == 0) {
        return;
    }
    if (d->worker) {
        d->worker->deliverResponses();
    }

    if (d->atomInputPort != UINT32_MAX) {
        auto* sequence = reinterpret_cast<LV2_Atom_Sequence*>(d->atomBuffer.data());
        sequence->atom.type = d->atomSequenceUrid;
        lv2_atom_sequence_clear(sequence);
        const uint32_t capacity = static_cast<uint32_t>(d->atomBuffer.size());
        if (events != nullptr) {
            for (uint32_t i = 0; i < eventCount; ++i) {
                const HostMidiEvent& midi = events[i];
                const uint8_t type = static_cast<uint8_t>(midi.status & 0xF0);
                if (type != 0x90 && type != 0x80) {
                    continue;
                }
                const uint8_t bytes[3] = {midi.status, midi.data1, midi.data2};
                std::vector<uint8_t> storage(sizeof(LV2_Atom_Event) + sizeof(bytes), 0);
                auto* event = reinterpret_cast<LV2_Atom_Event*>(storage.data());
                event->time.frames = std::min<uint32_t>(midi.frameOffset, frames - 1);
                event->body.size = sizeof(bytes);
                event->body.type = d->midiUrid;
                std::memcpy(reinterpret_cast<uint8_t*>(event) + sizeof(LV2_Atom_Event),
                            bytes, sizeof(bytes));
                lv2_atom_sequence_append_event(sequence, capacity, event);
            }
        }
    }

    for (Lv2Port& port : d->ports) {
        if (port.audioInput) {
            const auto ordinal = static_cast<int>(
                std::find(d->audioInputPorts.begin(), d->audioInputPorts.end(),
                          port.index) - d->audioInputPorts.begin());
            if (ordinal >= 0 && input != nullptr && ordinal < inputChannels) {
                lilv_instance_connect_port(d->instance, port.index,
                                           const_cast<float*>(input[ordinal]));
            } else {
                std::fill(port.audioScratch.begin(), port.audioScratch.end(), 0.0f);
                lilv_instance_connect_port(d->instance, port.index, port.audioScratch.data());
            }
        } else if (port.audioOutput) {
            const auto ordinal = static_cast<int>(
                std::find(d->audioOutputPorts.begin(), d->audioOutputPorts.end(),
                          port.index) - d->audioOutputPorts.begin());
            if (ordinal >= 0 && output != nullptr && ordinal < outputChannels) {
                lilv_instance_connect_port(d->instance, port.index, output[ordinal]);
            } else {
                lilv_instance_connect_port(d->instance, port.index, port.audioScratch.data());
            }
        }
    }

    lilv_instance_run(d->instance, frames);
    if (d->worker) {
        d->worker->endRun();
    }

    if (d->latencyPort != UINT32_MAX) {
        for (const Lv2Port& port : d->ports) {
            if (port.index == d->latencyPort) {
                d->latencySamples = static_cast<int>(port.value);
                break;
            }
        }
    }
}

int Lv2Instance::latencySamples() const
{
    return d->latencySamples;
}

std::size_t Lv2Instance::parameterCount() const
{
    std::size_t count = 0;
    for (const Lv2Port& port : d->ports) {
        if (port.controlInput) {
            ++count;
        }
    }
    return count;
}

PluginParameterInfo Lv2Instance::parameterInfo(std::size_t index) const
{
    PluginParameterInfo info;
    std::size_t current = 0;
    for (const Lv2Port& port : d->ports) {
        if (!port.controlInput) {
            continue;
        }
        if (current++ != index) {
            continue;
        }
        info.name = port.name;
        const float range = port.maximum - port.minimum;
        info.defaultValue = range > 0.0f
                                ? (port.defaultValue - port.minimum) / range
                                : 0.0;
        info.isStepped = port.stepped;
        info.isHidden = port.hidden;
        return info;
    }
    return info;
}

double Lv2Instance::parameterValue(std::size_t index) const
{
    std::size_t current = 0;
    for (const Lv2Port& port : d->ports) {
        if (!port.controlInput) {
            continue;
        }
        if (current++ != index) {
            continue;
        }
        const float range = port.maximum - port.minimum;
        return range > 0.0f
                   ? std::clamp(static_cast<double>((port.value - port.minimum) / range), 0.0, 1.0)
                   : 0.0;
    }
    return 0.0;
}

void Lv2Instance::setParameter(std::size_t index, double normalizedValue)
{
    std::size_t current = 0;
    for (Lv2Port& port : d->ports) {
        if (!port.controlInput) {
            continue;
        }
        if (current++ != index) {
            continue;
        }
        const float range = port.maximum - port.minimum;
        float value = port.minimum + static_cast<float>(std::clamp(normalizedValue, 0.0, 1.0)) * range;
        if (port.stepped) {
            value = std::round(value);
        }
        port.value = value;
        return;
    }
}

QString Lv2Instance::parameterText(std::size_t index) const
{
    std::size_t current = 0;
    for (const Lv2Port& port : d->ports) {
        if (!port.controlInput) {
            continue;
        }
        if (current++ != index) {
            continue;
        }
        return QString::number(port.value, 'f', 3);
    }
    return {};
}

bool Lv2Instance::attachEditor(std::uintptr_t, std::function<void(int, int)>, QString* error)
{
    if (error) {
        *error = QStringLiteral("LV2 native UIs are not supported; use the parameter panel");
    }
    return false;
}

void Lv2Instance::detachEditor() {}

QByteArray Lv2Instance::saveState() const
{
    if (d->instance == nullptr || d->world == nullptr) {
        return {};
    }
    LilvState* state = lilv_state_new_from_instance(
        d->plugin, d->instance, &d->urids.mapFeature,
        nullptr, nullptr, nullptr, nullptr, &getPortValue, d.get(), 0, nullptr);
    if (state == nullptr) {
        return {};
    }
    const QByteArray uri = nodeString(lilv_plugin_get_uri(d->plugin)).toUtf8();
    char* text = lilv_state_to_string(d->world, &d->urids.mapFeature,
                                      &d->urids.unmapFeature, state,
                                      uri.constData(), nullptr);
    lilv_state_free(state);
    if (text == nullptr) {
        return {};
    }
    QByteArray data("SAPLLV2", 8);
    data.append(text);
    lilv_free(text);
    return data;
}

bool Lv2Instance::loadState(const QByteArray& state, QString* error)
{
    if (error) {
        error->clear();
    }
    if (d->instance == nullptr || d->world == nullptr
        || state.size() <= 8 || !state.startsWith("SAPLLV2")) {
        if (error) { *error = QStringLiteral("Invalid LV2 state blob"); }
        return false;
    }
    QByteArray text = state.mid(8);
    LilvState* parsed = lilv_state_new_from_string(d->world, &d->urids.mapFeature,
                                                   text.constData());
    if (parsed == nullptr) {
        if (error) { *error = QStringLiteral("Could not parse LV2 state"); }
        return false;
    }
    lilv_state_restore(parsed, d->instance, &setPortValue, d.get(), 0, nullptr);
    lilv_state_free(parsed);
    return true;
}

std::vector<Lv2PluginInfo> Lv2Host::scan(const QString& path, QString* error)
{
    (void)path;
    if (error) { error->clear(); }
    std::vector<Lv2PluginInfo> result;
    ensureLv2Path();
    LilvWorld* world = lilv_world_new();
    if (world == nullptr) {
        if (error) { *error = QStringLiteral("Could not create LV2 world"); }
        return result;
    }
    lilv_world_load_all(world);
    const LilvPlugins* plugins = lilv_world_get_all_plugins(world);
    LILV_FOREACH(plugins, i, plugins) {
        const LilvPlugin* plugin = lilv_plugins_get(plugins, i);
        if (plugin == nullptr) {
            continue;
        }
        Lv2PluginInfo info;
        info.uri = nodeString(lilv_plugin_get_uri(plugin));
        info.name = nodeString(lilv_plugin_get_name(plugin));
        info.vendor = nodeString(lilv_plugin_get_author_name(plugin));
        const LilvPluginClass* pluginClass = lilv_plugin_get_class(plugin);
        if (pluginClass != nullptr) {
            info.category = nodeString(lilv_plugin_class_get_label(pluginClass));
            const char* classUri = lilv_node_as_uri(lilv_plugin_class_get_uri(pluginClass));
            info.isInstrument = classUri != nullptr
                                && std::strstr(classUri, "InstrumentPlugin") != nullptr;
        }
        result.push_back(info);
    }
    lilv_world_free(world);
    return result;
}

std::unique_ptr<Lv2Instance> Lv2Host::instantiate(const QString& uri, QString* error)
{
    if (error) { error->clear(); }
    ensureLv2Path();
    LilvWorld* world = lilv_world_new();
    if (world == nullptr) {
        if (error) { *error = QStringLiteral("Could not create LV2 world"); }
        return {};
    }
    lilv_world_load_all(world);
    const LilvPlugins* plugins = lilv_world_get_all_plugins(world);
    const LilvPlugin* plugin = nullptr;
    LILV_FOREACH(plugins, i, plugins) {
        const LilvPlugin* candidate = lilv_plugins_get(plugins, i);
        if (candidate != nullptr && nodeString(lilv_plugin_get_uri(candidate)) == uri) {
            plugin = candidate;
            break;
        }
    }
    if (plugin == nullptr) {
        if (error) { *error = QStringLiteral("LV2 plug-in not found: %1").arg(uri); }
        lilv_world_free(world);
        return {};
    }
    auto privateData = std::make_unique<Lv2InstancePrivate>();
    privateData->world = world;
    privateData->plugin = plugin;
    return std::unique_ptr<Lv2Instance>(new Lv2Instance(std::move(privateData)));
}
