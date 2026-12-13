// SPDX-License-Identifier: GPL-3.0-only

#include "Vst3Instance.h"
#include "Vst3Host.h"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/vst/utility/stringconvert.h"

#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/base/smartpointer.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <QDebug>
#include <QDataStream>
#include <QHash>
#include <QIODevice>
#include <QSocketNotifier>
#include <QTimer>
#include <QGuiApplication>
#include <QtGui/qguiapplication_platform.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#if SMTG_OS_LINUX
#include <X11/Xlib.h>
#endif

namespace {

using namespace Steinberg;
using namespace Steinberg::Vst;

QString fromTChar(const TChar* text)
{
    if (text == nullptr) {
        return {};
    }
    return QString::fromStdString(StringConvert::convert(text));
}

#if SMTG_OS_LINUX
void mapEmbeddedX11Children(std::uintptr_t parentWindow)
{
    auto* x11 = qApp->nativeInterface<QNativeInterface::QX11Application>();
    Display* display = x11 != nullptr ? x11->display() : nullptr;
    if (display == nullptr || parentWindow == 0) {
        return;
    }

    ::Window root = 0;
    ::Window parent = 0;
    ::Window* children = nullptr;
    unsigned int childCount = 0;
    if (XQueryTree(display, static_cast<::Window>(parentWindow), &root, &parent,
                   &children, &childCount) == 0) {
        return;
    }
    const Atom xEmbedAtom = XInternAtom(display, "_XEMBED", False);
    for (unsigned int i = 0; i < childCount; ++i) {
        XClientMessageEvent embedEvent{};
        embedEvent.type = ClientMessage;
        embedEvent.display = display;
        embedEvent.window = children[i];
        embedEvent.message_type = xEmbedAtom;
        embedEvent.format = 32;
        // JUCE's XEmbed handler puts the opcode in l[1] and the parent in l[3].
        embedEvent.data.l[0] = CurrentTime;
        embedEvent.data.l[1] = 0; // XEMBED_EMBEDDED_NOTIFY
        embedEvent.data.l[2] = 0;
        embedEvent.data.l[3] = static_cast<long>(parentWindow);
        embedEvent.data.l[4] = 0; // XEMBED_VERSION
        XSendEvent(display, children[i], False, NoEventMask,
                   reinterpret_cast<XEvent*>(&embedEvent));
        XMapRaised(display, children[i]);
    }
    if (children != nullptr) {
        XFree(children);
    }
    XSync(display, False);
}
#endif

struct ParamInfo {
    ParamID id = 0;
    QString name;
    QString unit;
    double defaultValue = 0.0;
    int32 stepCount = 0;
    int32 flags = 0;
};

class ComponentHandler final
    : public U::Implements<U::Directly<IComponentHandler, IComponentHandler2>> {
public:
    std::function<void(ParamID, ParamValue)> onEdit;
    std::function<void(int32)> onRestart;

    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }

    tresult PLUGIN_API performEdit(ParamID id, ParamValue value) override
    {
        if (onEdit) {
            onEdit(id, value);
        }
        return kResultOk;
    }

    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }

    tresult PLUGIN_API restartComponent(int32 flags) override
    {
        if (onRestart) {
            onRestart(flags);
        }
        return kResultOk;
    }

    tresult PLUGIN_API setDirty(TBool) override { return kResultOk; }
    tresult PLUGIN_API requestOpenEditor(FIDString) override { return kResultOk; }
    tresult PLUGIN_API startGroupEdit() override { return kResultOk; }
    tresult PLUGIN_API finishGroupEdit() override { return kResultOk; }
};

#if SMTG_OS_LINUX
class QtRunLoop final : public U::Implements<U::Directly<Linux::IRunLoop>> {
public:
    ~QtRunLoop() override
    {
        qDeleteAll(m_fdNotifiers);
        qDeleteAll(m_timers);
    }

    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* handler,
                                            Linux::FileDescriptor fd) override
    {
        if (handler == nullptr || fd < 0) {
            return kInvalidArgument;
        }
        unregisterEventHandler(handler);

        auto* notifier = new QSocketNotifier(fd, QSocketNotifier::Read);
        QObject::connect(notifier, &QSocketNotifier::activated, notifier,
                         [handler, fd](QSocketDescriptor, QSocketNotifier::Type) {
                             handler->onFDIsSet(fd);
                         });
        m_fdNotifiers.insert(handler, notifier);
        return kResultOk;
    }

    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* handler) override
    {
        if (auto* notifier = m_fdNotifiers.take(handler)) {
            delete notifier;
            return kResultOk;
        }
        return kResultFalse;
    }

    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* handler,
                                     Linux::TimerInterval milliseconds) override
    {
        if (handler == nullptr) {
            return kInvalidArgument;
        }
        unregisterTimer(handler);

        auto* timer = new QTimer;
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(static_cast<int>(std::max<Linux::TimerInterval>(1, milliseconds)));
        QObject::connect(timer, &QTimer::timeout, timer, [handler] {
            handler->onTimer();
        });
        timer->start();
        m_timers.insert(handler, timer);
        return kResultOk;
    }

    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* handler) override
    {
        if (auto* timer = m_timers.take(handler)) {
            timer->stop();
            delete timer;
            return kResultOk;
        }
        return kResultFalse;
    }

private:
    QHash<Linux::IEventHandler*, QSocketNotifier*> m_fdNotifiers;
    QHash<Linux::ITimerHandler*, QTimer*> m_timers;
};
#endif

class PlugFrame final : public U::Implements<U::Directly<IPlugFrame>> {
    using Base = U::Implements<U::Directly<IPlugFrame>>;

public:
#if SMTG_OS_LINUX
    explicit PlugFrame(IPtr<Linux::IRunLoop> runLoop)
        : m_runLoop(std::move(runLoop))
    {
    }
#else
    PlugFrame() = default;
#endif

    std::function<void(int, int)> onResize;

    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* newSize) override
    {
        if (view == nullptr || newSize == nullptr) {
            return kInvalidArgument;
        }
        if (onResize) {
            onResize(newSize->getWidth(), newSize->getHeight());
        }
        return view->onSize(newSize);
    }

#if SMTG_OS_LINUX
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid) && m_runLoop) {
            m_runLoop->addRef();
            *obj = m_runLoop.get();
            return kResultOk;
        }
        return Base::queryInterface(iid, obj);
    }

private:
    IPtr<Linux::IRunLoop> m_runLoop;
#endif
};

class SaplHostApplication final : public HostApplication {
public:
#if SMTG_OS_LINUX
    explicit SaplHostApplication(IPtr<Linux::IRunLoop> runLoop)
        : m_runLoop(std::move(runLoop))
    {
    }

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid) && m_runLoop) {
            m_runLoop->addRef();
            *obj = m_runLoop.get();
            return kResultOk;
        }
        return HostApplication::queryInterface(iid, obj);
    }
#endif

    tresult PLUGIN_API getName(String128 name) override
    {
        return StringConvert::convert("SAPLHost", name) ? kResultTrue : kInternalError;
    }

#if SMTG_OS_LINUX
private:
    IPtr<Linux::IRunLoop> m_runLoop;
#endif
};

} // namespace

struct Vst3Instance::Impl {
    VST3::Hosting::Module::Ptr module;
    VST3::Hosting::ClassInfo classInfo;
    std::unique_ptr<SaplHostApplication> hostApp;
#if SMTG_OS_LINUX
    IPtr<Linux::IRunLoop> runLoop;
#endif

    IPtr<IComponent> component;
    IPtr<IEditController> controller;
    IPtr<IAudioProcessor> processor;
    IPtr<IConnectionPoint> componentCP;
    IPtr<IConnectionPoint> controllerCP;
    IPtr<IPlugViewContentScaleSupport> scaleSupport;

    IPtr<ComponentHandler> handler;
    IPtr<PlugFrame> frame;
    IPtr<IPlugView> view;

    std::vector<ParamInfo> parameters;
    Vst::HostProcessData processData;
    Vst::EventList events{256};
    Vst::ParameterChanges inputParameters{64};
    Vst::ParameterChangeTransfer parameterTransfer{256};
    Vst::ProcessContext context{};

    double sampleRate = 48000.0;
    uint32_t maxBlockFrames = 512;
    int mainInputBus = -1;
    int mainOutputBus = -1;
    int mainEventBus = -1;
    int inputBusChannels = 0;
    int outputBusChannels = 0;
    std::vector<std::vector<float>> inputScratch;
    std::vector<std::vector<float>> outputScratch;
    std::vector<float*> inputPointers;
    std::vector<float*> outputPointers;
    uint64_t samplePosition = 0;
    bool prepared = false;
    bool singleComponent = false;
    double editorScale = 1.0;
};

Vst3Instance::Vst3Instance()
    : d(std::make_unique<Impl>())
{
}

Vst3Instance::~Vst3Instance()
{
    detachEditor();
    releaseResources();

    if (d->handler) {
        d->handler->onEdit = {};
        d->handler->onRestart = {};
    }
    if (d->controller) {
        d->controller->setComponentHandler(nullptr);
    }
    if (d->componentCP && d->controllerCP) {
        d->componentCP->disconnect(d->controllerCP);
        d->controllerCP->disconnect(d->componentCP);
    }
    if (d->controller) {
        if (!d->singleComponent) {
            d->controller->terminate();
        }
    }
    if (d->component) {
        d->component->terminate();
    }
}

void Vst3Instance::prepare(double sampleRate, uint32_t maxBlockFrames)
{
    if (!d->component || !d->processor) {
        return;
    }

    releaseResources();
    d->sampleRate = sampleRate;
    d->maxBlockFrames = std::max<uint32_t>(1, maxBlockFrames);

    d->mainInputBus = -1;
    d->mainOutputBus = -1;
    d->mainEventBus = -1;
    const int inputBuses = d->component->getBusCount(kAudio, kInput);
    const int outputBuses = d->component->getBusCount(kAudio, kOutput);
    for (int i = 0; i < inputBuses; ++i) {
        BusInfo info{};
        if (d->component->getBusInfo(kAudio, kInput, i, info) == kResultOk
            && info.busType == BusTypes::kMain && info.channelCount > 0) {
            d->mainInputBus = i;
            d->inputBusChannels = info.channelCount;
            break;
        }
    }
    for (int i = 0; i < outputBuses; ++i) {
        BusInfo info{};
        if (d->component->getBusInfo(kAudio, kOutput, i, info) == kResultOk
            && info.busType == BusTypes::kMain && info.channelCount > 0) {
            d->mainOutputBus = i;
            d->outputBusChannels = info.channelCount;
            break;
        }
    }

    const int eventBuses = d->component->getBusCount(kEvent, kInput);
    if (eventBuses > 0) {
        d->mainEventBus = 0;
        d->component->activateBus(kEvent, kInput, 0, true);
    }

    if (d->mainOutputBus < 0) {
        qWarning() << "VST3: plug-in has no main audio output bus";
        return;
    }

    if (d->mainInputBus >= 0) {
        d->component->activateBus(kAudio, kInput, d->mainInputBus, true);
    }
    d->component->activateBus(kAudio, kOutput, d->mainOutputBus, true);

    d->processData.prepare(*d->component, 0, kSample32);
    d->outputScratch.assign(static_cast<size_t>(d->outputBusChannels),
                            std::vector<float>(d->maxBlockFrames, 0.0f));
    d->inputScratch.assign(static_cast<size_t>(std::max(1, d->inputBusChannels)),
                           std::vector<float>(d->maxBlockFrames, 0.0f));
    d->outputPointers.assign(static_cast<size_t>(d->outputBusChannels), nullptr);
    d->inputPointers.assign(static_cast<size_t>(std::max(1, d->inputBusChannels)), nullptr);

    ProcessSetup setup{};
    setup.processMode = kRealtime;
    setup.symbolicSampleSize = kSample32;
    setup.maxSamplesPerBlock = static_cast<int32>(d->maxBlockFrames);
    setup.sampleRate = sampleRate;
    if (d->processor->setupProcessing(setup) != kResultOk) {
        qWarning() << "VST3: setupProcessing failed";
        return;
    }
    if (d->component->setActive(true) != kResultOk) {
        qWarning() << "VST3: setActive(true) failed";
        return;
    }
    d->processor->setProcessing(true);

    d->context = {};
    d->context.state = ProcessContext::kPlaying | ProcessContext::kTempoValid
                      | ProcessContext::kTimeSigValid | ProcessContext::kContTimeValid;
    d->context.sampleRate = sampleRate;
    d->context.tempo = 120.0;
    d->context.timeSigNumerator = 4;
    d->context.timeSigDenominator = 4;
    d->samplePosition = 0;
    d->prepared = true;
}

void Vst3Instance::releaseResources()
{
    if (!d->component) {
        return;
    }
    if (d->prepared && d->processor) {
        d->processor->setProcessing(false);
        d->component->setActive(false);
        d->prepared = false;
    }
    d->processData.unprepare();
}

int Vst3Instance::latencySamples() const
{
    return d->processor ? d->processor->getLatencySamples() : 0;
}

void Vst3Instance::process(const float* const* input,
                           int inputChannels,
                           float* const* output,
                           int outputChannels,
                           uint32_t frames,
                           const HostMidiEvent* events,
                           uint32_t eventCount)
{
    if (!d->prepared || !d->processor || frames == 0 || output == nullptr) {
        return;
    }
    if (frames > d->maxBlockFrames) {
        frames = d->maxBlockFrames;
    }

    d->inputParameters.clearQueue();
    d->parameterTransfer.transferChangesTo(d->inputParameters);

    d->events.clear();
    if (d->mainEventBus >= 0 && events != nullptr) {
        for (uint32_t i = 0; i < eventCount; ++i) {
            const HostMidiEvent& midi = events[i];
            const uint8_t type = static_cast<uint8_t>(midi.status & 0xF0);
            Event event{};
            event.busIndex = d->mainEventBus;
            event.sampleOffset = static_cast<int32>(std::min<uint32_t>(midi.frameOffset, frames - 1));

            if (type == 0x90 && midi.data2 > 0) {
                event.type = Event::kNoteOnEvent;
                event.noteOn.channel = midi.status & 0x0F;
                event.noteOn.pitch = midi.data1;
                event.noteOn.velocity = static_cast<float>(midi.data2) / 127.0f;
                event.noteOn.noteId = -1;
            } else if (type == 0x80 || (type == 0x90 && midi.data2 == 0)) {
                event.type = Event::kNoteOffEvent;
                event.noteOff.channel = midi.status & 0x0F;
                event.noteOff.pitch = midi.data1;
                event.noteOff.velocity = static_cast<float>(midi.data2) / 127.0f;
                event.noteOff.noteId = -1;
            } else {
                continue;
            }
            d->events.addEvent(event);
        }
    }

    if (d->mainInputBus >= 0) {
        if (input != nullptr && inputChannels > 0
            && inputChannels == d->inputBusChannels) {
            for (int ch = 0; ch < d->inputBusChannels; ++ch) {
                d->inputPointers[static_cast<size_t>(ch)] = const_cast<float*>(input[ch]);
            }
        } else {
            for (int ch = 0; ch < d->inputBusChannels; ++ch) {
                d->inputPointers[static_cast<size_t>(ch)] = d->inputScratch[static_cast<size_t>(ch)].data();
                if (input != nullptr && inputChannels > 0) {
                    const int source = std::min(ch, inputChannels - 1);
                    std::copy_n(input[source], frames,
                                d->inputScratch[static_cast<size_t>(ch)].data());
                } else {
                    std::fill_n(d->inputScratch[static_cast<size_t>(ch)].data(), frames, 0.0f);
                }
            }
        }
        d->processData.setChannelBuffers(kInput, d->mainInputBus,
                                         d->inputPointers.data(), d->inputBusChannels);
    }

    const bool directOutput = (outputChannels == d->outputBusChannels);
    if (directOutput) {
        for (int ch = 0; ch < outputChannels; ++ch) {
            d->outputPointers[static_cast<size_t>(ch)] = output[ch];
        }
    } else {
        for (int ch = 0; ch < d->outputBusChannels; ++ch) {
            d->outputPointers[static_cast<size_t>(ch)] =
                d->outputScratch[static_cast<size_t>(ch)].data();
        }
    }
    d->processData.setChannelBuffers(kOutput, d->mainOutputBus,
                                     d->outputPointers.data(), d->outputBusChannels);

    d->processData.numSamples = static_cast<int32>(frames);
    d->processData.inputParameterChanges = &d->inputParameters;
    d->processData.inputEvents = d->mainEventBus >= 0 ? &d->events : nullptr;
    d->processData.processContext = &d->context;
    d->context.projectTimeSamples = static_cast<TSamples>(d->samplePosition);
    d->context.continousTimeSamples = static_cast<TSamples>(d->samplePosition);

    d->processor->process(d->processData);

    if (!directOutput) {
        for (int ch = 0; ch < outputChannels; ++ch) {
            const int source = std::min(ch, d->outputBusChannels - 1);
            std::copy_n(d->outputScratch[static_cast<size_t>(source)].data(), frames,
                        output[ch]);
        }
    }

    d->samplePosition += frames;
}

bool Vst3Instance::attachEditor(std::uintptr_t parentWindow,
                                std::function<void(int, int)> resizeCallback,
                                QString* error)
{
    if (!d->controller) {
        if (error) { *error = QStringLiteral("Plug-in has no edit controller"); }
        return false;
    }
    if (d->view) {
        return true;
    }

    IPlugView* view = d->controller->createView(ViewType::kEditor);
    if (view == nullptr) {
        if (error) { *error = QStringLiteral("Plug-in has no editor"); }
        return false;
    }
    d->view = owned(view);
#if SMTG_OS_LINUX
    d->frame = owned(new PlugFrame(d->runLoop));
#else
    d->frame = owned(new PlugFrame);
#endif
    d->frame->onResize = std::move(resizeCallback);
    d->view->setFrame(d->frame.get());

#if SMTG_OS_LINUX
    const FIDString platformType = kPlatformTypeX11EmbedWindowID;
#elif SMTG_OS_WINDOWS
    const FIDString platformType = kPlatformTypeHWND;
#else
    const FIDString platformType = nullptr;
#endif
    if (platformType == nullptr
        || d->view->isPlatformTypeSupported(platformType) != kResultTrue) {
        d->view->setFrame(nullptr);
        d->view.reset();
        d->frame.reset();
        if (error) { *error = QStringLiteral("Plug-in does not support X11/HWND embedding"); }
        return false;
    }

    IPlugViewContentScaleSupport* scaleSupport = nullptr;
    if (d->view->queryInterface(IPlugViewContentScaleSupport::iid,
                                reinterpret_cast<void**>(&scaleSupport)) == kResultTrue
        && scaleSupport != nullptr) {
        d->scaleSupport = owned(scaleSupport);
        d->scaleSupport->setContentScaleFactor(static_cast<float>(d->editorScale));
    }

    ViewRect rect{};
    if (d->view->getSize(&rect) == kResultOk && d->frame->onResize) {
        d->frame->onResize(rect.getWidth(), rect.getHeight());
    }
    if (d->view->attached(reinterpret_cast<void*>(parentWindow), platformType) != kResultOk) {
        d->view->setFrame(nullptr);
        d->view.reset();
        d->frame.reset();
        d->scaleSupport.reset();
        if (error) { *error = QStringLiteral("Plug-in editor failed to attach"); }
        return false;
    }
#if SMTG_OS_LINUX
    mapEmbeddedX11Children(parentWindow);
#endif

    ViewRect attachedRect{};
    if (d->view->getSize(&attachedRect) == kResultOk
        && attachedRect.getWidth() > 0 && attachedRect.getHeight() > 0) {
        d->view->onSize(&attachedRect);
    }
    return true;
}

void Vst3Instance::detachEditor()
{
    if (d->view) {
        d->view->removed();
        d->view->setFrame(nullptr);
    }
    d->scaleSupport.reset();
    d->view.reset();
    d->frame.reset();
}

bool Vst3Instance::hasEditor() const
{
    return d->view != nullptr;
}

void Vst3Instance::setEditorScaleFactor(double factor)
{
    d->editorScale = factor > 0.0 ? factor : 1.0;
    if (d->scaleSupport) {
        d->scaleSupport->setContentScaleFactor(static_cast<float>(d->editorScale));
    }
}

std::size_t Vst3Instance::parameterCount() const
{
    return d->parameters.size();
}

PluginParameterInfo Vst3Instance::parameterInfo(std::size_t index) const
{
    PluginParameterInfo info;
    if (index >= d->parameters.size()) {
        return info;
    }
    const ParamInfo& source = d->parameters[index];
    info.name = source.name;
    info.unit = source.unit;
    info.defaultValue = source.defaultValue;
    info.isStepped = source.stepCount > 0;
    return info;
}

QString Vst3Instance::parameterName(std::size_t index) const
{
    return index < d->parameters.size() ? d->parameters[index].name : QString();
}

QString Vst3Instance::parameterUnit(std::size_t index) const
{
    return index < d->parameters.size() ? d->parameters[index].unit : QString();
}

QString Vst3Instance::parameterText(std::size_t index) const
{
    if (index >= d->parameters.size() || !d->controller) {
        return {};
    }
    String128 text{};
    if (d->controller->getParamStringByValue(d->parameters[index].id,
                                             parameterValue(index), text) == kResultOk) {
        return fromTChar(text);
    }
    return QString::number(parameterValue(index), 'f', 3);
}

double Vst3Instance::parameterValue(std::size_t index) const
{
    if (index >= d->parameters.size() || !d->controller) {
        return 0.0;
    }
    return d->controller->getParamNormalized(d->parameters[index].id);
}

double Vst3Instance::parameterDefault(std::size_t index) const
{
    return index < d->parameters.size() ? d->parameters[index].defaultValue : 0.0;
}

bool Vst3Instance::parameterIsStepped(std::size_t index) const
{
    return index < d->parameters.size() && d->parameters[index].stepCount > 0;
}

void Vst3Instance::setParameter(std::size_t index, double normalizedValue)
{
    if (index >= d->parameters.size() || !d->controller) {
        return;
    }
    const double value = std::clamp(normalizedValue, 0.0, 1.0);
    const ParamID id = d->parameters[index].id;
    d->controller->setParamNormalized(id, value);
    d->parameterTransfer.addChange(id, value, 0);
}

void Vst3Instance::onPluginParameterEdit(unsigned int id, double normalizedValue)
{
    if (!d->controller) {
        return;
    }
    const double value = std::clamp(normalizedValue, 0.0, 1.0);
    d->controller->setParamNormalized(static_cast<ParamID>(id), value);
    d->parameterTransfer.addChange(static_cast<ParamID>(id), value, 0);
}

QByteArray Vst3Instance::saveState() const
{
    if (!d->component || !d->controller) {
        return {};
    }

    MemoryStream componentState;
    const tresult componentResult = d->component->getState(&componentState);
    if (componentResult != kResultOk) {
        qWarning() << "VST3: component getState failed" << componentResult;
    }
    MemoryStream controllerState;
    const tresult controllerResult = d->controller->getState(&controllerState);
    (void)controllerResult; // controller state is optional for many plug-ins

    QByteArray result;
    QDataStream stream(&result, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.writeRawData("SAPLVST3", 8);
    stream << quint32(1);
    stream << quint32(componentState.getSize());
    stream << quint32(controllerState.getSize());
    if (componentState.getSize() > 0) {
        stream.writeRawData(componentState.getData(),
                            static_cast<int>(componentState.getSize()));
    }
    if (controllerState.getSize() > 0) {
        stream.writeRawData(controllerState.getData(),
                            static_cast<int>(controllerState.getSize()));
    }
    return result;
}

bool Vst3Instance::loadState(const QByteArray& state, QString* error)
{
    if (error) {
        error->clear();
    }
    if (!d->component || !d->controller) {
        if (error) { *error = QStringLiteral("Plug-in is not initialized"); }
        return false;
    }

    QDataStream stream(state);
    stream.setByteOrder(QDataStream::LittleEndian);
    char magic[8] = {};
    if (stream.readRawData(magic, 8) != 8 || std::memcmp(magic, "SAPLVST3", 8) != 0) {
        if (error) { *error = QStringLiteral("Not a SAPLHost VST3 state blob"); }
        return false;
    }

    quint32 version = 0;
    quint32 componentSize = 0;
    quint32 controllerSize = 0;
    stream >> version >> componentSize >> controllerSize;
    if (version != 1 || stream.status() != QDataStream::Ok
        || componentSize > 64u * 1024u * 1024u
        || controllerSize > 64u * 1024u * 1024u
        || state.size() < 20 + static_cast<int>(componentSize + controllerSize)) {
        if (error) { *error = QStringLiteral("Invalid VST3 state blob"); }
        return false;
    }

    QByteArray componentData(static_cast<int>(componentSize), Qt::Uninitialized);
    if (componentSize > 0) {
        stream.readRawData(componentData.data(), static_cast<int>(componentSize));
    }
    QByteArray controllerData(static_cast<int>(controllerSize), Qt::Uninitialized);
    if (controllerSize > 0) {
        stream.readRawData(controllerData.data(), static_cast<int>(controllerSize));
    }

    MemoryStream componentStream(componentData.data(), componentSize);
    if (d->component->setState(&componentStream) != kResultOk) {
        if (error) { *error = QStringLiteral("Component rejected its state"); }
        return false;
    }

    if (!componentData.isEmpty()) {
        MemoryStream controllerComponentStream(componentData.data(), componentSize);
        d->controller->setComponentState(&controllerComponentStream);
    }
    if (!controllerData.isEmpty()) {
        MemoryStream controllerStream(controllerData.data(), controllerSize);
        if (d->controller->setState(&controllerStream) != kResultOk) {
            if (error) { *error = QStringLiteral("Controller rejected its state"); }
            return false;
        }
    }
    return true;
}

std::vector<Vst3PluginInfo> Vst3Host::scan(const QString& bundlePath, QString* error)
{
    if (error) { error->clear(); }

    const QByteArray pathUtf8 = bundlePath.toUtf8();
    std::string moduleError;
    auto module = VST3::Hosting::Module::create(std::string(pathUtf8.constData()), moduleError);
    if (!module) {
        if (error) { *error = QString::fromStdString(moduleError); }
        return {};
    }

    std::vector<Vst3PluginInfo> result;
    const auto classes = module->getFactory().classInfos();
    for (const auto& classInfo : classes) {
        if (classInfo.category() != kVstAudioEffectClass) {
            continue;
        }
        Vst3PluginInfo info;
        info.name = QString::fromStdString(classInfo.name());
        info.vendor = QString::fromStdString(classInfo.vendor());
        info.version = QString::fromStdString(classInfo.version());
        info.category = QString::fromStdString(classInfo.category());
        info.subCategories = QString::fromStdString(classInfo.subCategoriesString());
        info.isInstrument = info.subCategories.contains(QStringLiteral("Instrument"),
                                                        Qt::CaseInsensitive);
        info.classIndex = static_cast<int>(result.size());
        result.push_back(std::move(info));
    }

    if (result.empty() && error) {
        *error = QStringLiteral("No VST3 audio module classes found");
    }
    return result;
}

std::unique_ptr<Vst3Instance> Vst3Host::instantiate(const QString& bundlePath,
                                                    int classIndex,
                                                    double sampleRate,
                                                    int maxBlockFrames,
                                                    QString* error)
{
    if (error) { error->clear(); }

    const QByteArray pathUtf8 = bundlePath.toUtf8();
    std::string moduleError;
    auto module = VST3::Hosting::Module::create(std::string(pathUtf8.constData()), moduleError);
    if (!module) {
        if (error) { *error = QString::fromStdString(moduleError); }
        return nullptr;
    }

    std::vector<VST3::Hosting::ClassInfo> classes;
    for (const auto& classInfo : module->getFactory().classInfos()) {
        if (classInfo.category() == kVstAudioEffectClass) {
            classes.push_back(classInfo);
        }
    }
    if (classIndex < 0 || classIndex >= static_cast<int>(classes.size())) {
        if (error) { *error = QStringLiteral("Invalid VST3 class index"); }
        return nullptr;
    }

    auto instance = std::unique_ptr<Vst3Instance>(new Vst3Instance);
    auto& d = *instance->d;
    d.module = module;
    d.classInfo = classes[static_cast<size_t>(classIndex)];
    d.sampleRate = sampleRate;
    d.maxBlockFrames = static_cast<uint32_t>(std::max(1, maxBlockFrames));
#if SMTG_OS_LINUX
    d.runLoop = owned(new QtRunLoop);
    d.hostApp = std::make_unique<SaplHostApplication>(d.runLoop);
#else
    d.hostApp = std::make_unique<SaplHostApplication>();
#endif

    d.component = d.module->getFactory().createInstance<IComponent>(d.classInfo.ID());
    if (!d.component) {
        if (error) { *error = QStringLiteral("Could not create VST3 component"); }
        return nullptr;
    }
    if (d.component->initialize(d.hostApp.get()) != kResultOk) {
        if (error) { *error = QStringLiteral("VST3 component initialize failed"); }
        return nullptr;
    }

    IEditController* controller = nullptr;
    if (d.component->queryInterface(IEditController::iid,
                                    reinterpret_cast<void**>(&controller)) == kResultTrue
        && controller != nullptr) {
        d.controller = owned(controller);
        d.singleComponent = true;
    } else {
        TUID controllerClassId{};
        if (d.component->getControllerClassId(controllerClassId) != kResultOk) {
            if (error) { *error = QStringLiteral("VST3 component has no controller"); }
            return nullptr;
        }
        d.controller = d.module->getFactory().createInstance<IEditController>(
            VST3::UID(controllerClassId));
        if (!d.controller) {
            if (error) { *error = QStringLiteral("Could not create VST3 controller"); }
            return nullptr;
        }
        if (d.controller->initialize(d.hostApp.get()) != kResultOk) {
            if (error) { *error = QStringLiteral("VST3 controller initialize failed"); }
            return nullptr;
        }
    }

    d.processor = U::cast<IAudioProcessor>(d.component);
    if (!d.processor) {
        IAudioProcessor* processor = nullptr;
        if (d.component->queryInterface(IAudioProcessor::iid,
                                        reinterpret_cast<void**>(&processor)) == kResultTrue)
            d.processor = owned(processor);
    }
    if (!d.processor) {
        if (error) { *error = QStringLiteral("VST3 component has no audio processor"); }
        return nullptr;
    }

    d.handler = owned(new ComponentHandler);
    d.handler->onEdit = [instance = instance.get()](ParamID id, ParamValue value) {
        instance->onPluginParameterEdit(id, value);
    };
    d.handler->onRestart = [](int32 flags) {
        if ((flags & kParamValuesChanged) != 0) {
            qDebug() << "VST3: parameter values changed";
        }
    };
    d.controller->setComponentHandler(d.handler.get());

    if (!d.singleComponent) {
        IConnectionPoint* componentCP = nullptr;
        IConnectionPoint* controllerCP = nullptr;
        if (d.component->queryInterface(IConnectionPoint::iid,
                                        reinterpret_cast<void**>(&componentCP)) == kResultTrue)
            d.componentCP = owned(componentCP);
        if (d.controller->queryInterface(IConnectionPoint::iid,
                                         reinterpret_cast<void**>(&controllerCP)) == kResultTrue)
            d.controllerCP = owned(controllerCP);
        if (d.componentCP && d.controllerCP) {
            d.componentCP->connect(d.controllerCP);
            d.controllerCP->connect(d.componentCP);
        }
    }

    const int32 parameterCount = d.controller->getParameterCount();
    d.parameters.reserve(static_cast<size_t>(std::max<int32>(0, parameterCount)));
    for (int32 i = 0; i < parameterCount; ++i) {
        ParameterInfo info{};
        if (d.controller->getParameterInfo(i, info) != kResultOk) {
            continue;
        }
        ParamInfo parameter;
        parameter.id = info.id;
        parameter.name = fromTChar(info.title).isEmpty() ? fromTChar(info.shortTitle)
                                                         : fromTChar(info.title);
        parameter.unit = fromTChar(info.units);
        parameter.defaultValue = info.defaultNormalizedValue;
        parameter.stepCount = info.stepCount;
        parameter.flags = info.flags;
        d.parameters.push_back(std::move(parameter));
    }

    return instance;
}
