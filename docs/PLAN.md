# SAPLHost — Stand-Alone Plug-in Host: Implementation Plan

**Status:** draft, 2026-12-10
**Scope:** Linux/X11 first, with Windows as a first-class follow-up; one instrument or effect plug-in at a time.

---

## 1. Objective

SAPLHost is a GPLv3 desktop application that loads a single VST3, CLAP, or LV2 instrument/effect, streams audio and MIDI through JACK or a normal audio device, embeds the plug-in's native editor in a Qt window, and provides host-owned chrome: menu bar, parameter fallback UI, on-screen MIDI keyboard, CPU/DSP meters, buffer status, and settings.

### v1 goals

- VST3, CLAP, and LV2 plug-in loading and processing (VST3 first).
- Audio I/O through PortAudio (ALSA, PulseAudio, JACK host API) and a first-class native JACK driver for audio + JACK MIDI.
- MIDI input from JACK MIDI, a hardware controller (PortMidi), and the built-in virtual keyboard; MIDI output optional.
- Embed plug-in GUIs into a Qt `QWidget` container by passing `winId()` to the plug-in.
- Generic parameter UI for plug-ins without a usable GUI and for LV2 (native LV2 UIs deferred).
- Force Qt onto the `xcb` platform on Linux before `QApplication` is constructed.
- Persist application settings with `QSettings` and per-plug-in state in a small project file.
- Static Qt 6.12 build on Linux and Windows (MinGW) using only Qt Core/Gui/Widgets plus the vendored libraries.
- Complete GPLv3 and third-party licensing, including Qt's static-link obligations.

### Explicit non-goals for v1

- Plug-in chains, parallel routing, side-chains, and per-plug-in latency compensation.
- Out-of-process plug-in hosting (crash isolation). This is the right long-term answer for hostile plug-ins, but it is a separate project.
- Native LV2 UIs (requires `suil` and toolkit-specific UI hosts) and VST3/CLAP floating-window editors.
- Recording, transport, timeline, automation lanes, preset browsers, and macOS.

### Facts already verified in this checkout

| Item | Observed |
|---|---|
| VST3 SDK | user fork at `v3.7.3_build_20-20-g3967f98`, MIT; cross-build notes in `reference/vst3sdk-notes.md` |
| CLAP | `1.2.11`, commit `e065777`, MIT, header-only |
| lv2kit | commit `a99b4f4`; bundles lv2 1.18.10+, lilv 0.26.4+, serd 0.32.8+, sord 0.16.22+, sratom 0.6.22+, zix 0.8.0+, pugl, suil, lv2-examples |
| PortAudio | commit `628552c` (2026-12-09), MIT |
| PortMidi | commit `6b51c25`, MIT |
| Qt | 6.12.1 static, `x86_64-linux-clang` and `x86_64-w64-mingw32` prefixes, static `libqxcb.a` present |
| Layout | `third-party/{clap,clap-helpers,lv2kit,portaudio,portmidi,vst3sdk}`; `qt/` is an untracked symlink |

---

## 2. Decisions at a glance

| Area | Decision |
|---|---|
| Build | CMake 3.25+, C++20, Ninja, CMake presets |
| Toolkit | Qt 6.12 Widgets only (no QML, no Qt3D) |
| Platform plugin | `QT_QPA_PLATFORM=xcb` on Linux, set before `QApplication`; overridable for diagnostics |
| Audio | `IAudioDriver` abstraction; PortAudio is the default; native JACK driver for JACK users |
| MIDI | PortMidi for non-JACK hardware; JACK MIDI inside the JACK driver; virtual keyboard in-process |
| Plug-in slot | One slot in v1, but the engine/API is written for N slots |
| Format abstraction | One `IPluginInstance` interface, format backends in separate translation units/PIMPL |
| VST3 | Official SDK hosting classes; implement host objects + Linux `IRunLoop` ourselves |
| CLAP | Header-only CLAP + `clap-helpers`; load with `QLibrary` |
| LV2 | `lv2kit` subprojects (lilv, lv2 headers, serd/sord/sratom/zix), built with a thin CMake wrapper for v1 |
| Licensing | App `GPL-3.0-only`; deps are MIT/ISC/0BSD; Qt used under GPLv3; `LICENSES/` + `THIRD-PARTY-NOTICES.md` |

### Critical correction to the brief

PortAudio has **no MIDI API**, and its JACK host API exposes **audio only**. PortMidi is the cross-platform MIDI library, but its Linux backend is ALSA, which is invisible to a JACK graph unless bridged with `a2jmidid`. Therefore:

1. Use PortAudio for audio on ALSA/PulseAudio/WASAPI/CoreAudio.
2. Use a **native JACK driver** (one Jack client owning audio ports *and* MIDI ports) when JACK is selected/running.
3. Use PortMidi for hardware MIDI when not on JACK.

Trying to pair PortAudio's JACK audio with a second JACK client for MIDI works but couples two clients' process callbacks; sample offsets and one-cycle ordering are not guaranteed. One JACK client is the correct design.

---

## 3. Proposed repository layout

~~~
SAPLHost/
├── CMakeLists.txt
├── CMakePresets.json
├── LICENSE                      # GPL-3.0-only
├── LICENSES/                    # canonical SPDX texts (GPL, MIT, ISC, 0BSD, ...)
├── THIRD-PARTY-NOTICES.md       # human-readable index of every dependency
├── cmake/
│   ├── SAPLHostOptions.cmake
│   ├── SAPLHostLicenses.cmake   # install/collect license files
│   └── toolchains/mingw-qt.cmake
├── docs/
│   └── PLAN.md                  # this file
├── src/
│   ├── main.cpp
│   ├── app/                     # Application, MainWindow, Settings, menus, about
│   ├── audio/                   # AudioEngine, drivers, ring buffers, MIDI hub
│   │   ├── IAudioDriver.h
│   │   ├── PortAudioDriver.cpp
│   │   └── JackDriver.cpp
│   ├── host/                    # PluginSlot, descriptor, scanner, format registry
│   │   ├── vst3/                # module, instance, editor, host objects, run loop
│   │   ├── clap/                # library, instance, host extensions, GUI
│   │   └── lv2/                 # world, instance, ports/atoms, worker
│   ├── ui/                      # PluginContainer, ParameterPanel, MidiKeyboard, meters
│   └── util/                    # logging, SPSC queue, json, scope guards
├── third-party/                 # submodules (see §4)
│   ├── vst3sdk/  clap/  clap-helpers/
│   ├── lv2kit/                  # lv2, lilv, serd, sord, sratom, zix, pugl, suil, examples
│   └── portaudio/  portmidi/
├── resources/                   # icons, desktop file, appdata
├── tests/
└── reference/                   # local only, gitignored (Carla, clap-host, Lv2Host)
~~~

The submodules now live under `third-party/`; `qt/` remains an untracked symlink to the local Qt installation. The M0 skeleton already builds against both prefixes.

---

## 4. Dependencies and vendoring

### 4.1 What must be vendored to host CLAP

CLAP itself is **header-only**; there is no CLAP runtime library to ship.

| Component | Needed for | License | Action |
|---|---|---|---|
| `free-audio/clap` (already a submodule, 1.2.11) | `clap/*.h`, `clap/ext/*.h`, `clap/entry.h`, version checks | MIT | Keep; link the `clap` INTERFACE target (`add_subdirectory(clap)`), include `clap/include` |
| `free-audio/clap-helpers` (**missing**) | Host-side `Host`/`PluginProxy`, `event-list.hh`, `reducing-param-queue.hh`; the reference `clap-host` uses these | MIT | Add as a submodule; header-only C++17; link its `clap-helpers` INTERFACE target |
| `free-audio/clap-validator` (optional) | Testing only; validates plug-ins, not hosts | MIT | Do not vendor in the app; optional developer tool |
| `free-audio/clap-wrapper` | Wrapping plugins *as* CLAP | MIT | Not needed |

`clap-helpers` is the only new CLAP dependency. The reference host at `reference/clap-host/host/plugin-host.cc` is a working example of the same host-side usage.

### 4.2 Full dependency table

| Component | Version / commit | License | Purpose | Action |
|---|---|---|---|---|
| Qt 6.12.1 static | installed under `qt/` | LGPL-3.0 / GPL-3.0 / commercial | Widgets, settings, I/O | Use under **GPL-3.0**; static link |
| VST3 SDK | 3.7.3+ (user fork) | MIT (verified) | VST3 hosting | Build `pluginterfaces`, `base`, `public.sdk`; `SMTG_ENABLE_VSTGUI_SUPPORT=OFF`; see `reference/vst3sdk-notes.md` for cross-build flags |
| CLAP | 1.2.11 | MIT | CLAP ABI | Header-only |
| clap-helpers | a380c97 | MIT | Host helpers | Submodule (present) |
| lv2kit | a99b4f4 | ISC/0BSD | LV2 headers, lilv, serd, sord, sratom, zix, pugl, suil, examples | Submodule (present); use its `subprojects/` with a CMake wrapper |
| PortAudio | 628552c | MIT | Audio devices | CMake `add_subdirectory`; static |
| PortMidi | 6b51c25 | MIT | MIDI devices | CMake `add_subdirectory`; static |
| JackBridge (Carla) or own loader | Carla copy | ISC | dlopen libjack 1/2/3 without a build dependency | Vendor `JackBridge.*` (ISC) or write a ~300-line equivalent |
| libjack, ALSA, PulseAudio, X11/xcb | system | LGPL/GPL/MIT mix | Runtime | Link normally on Linux; not bundled on Windows |

Notes:

- `vst3sdk` is a submodule of submodules; its nested submodules are initialized in this checkout. `git submodule update --init --recursive` remains the bootstrap step. `vstgui4` is not needed for hosting and stays off.
- `lv2kit` is a Meson superproject. For v1, compile the C sources of `subprojects/{zix,serd,sord,sratom,lilv}` with a small CMake wrapper and include `subprojects/lv2/include` (see §11.3). `pugl`/`suil` are only needed when native LV2 UIs become a goal.
- `JackBridge.hpp` declares its own JACK ABI when `JACKBRIDGE_DIRECT` is not defined — no JACK headers are needed at build time. That is why it is preferable to vendoring `jack/jack.h`.
- Do **not** enable PortAudio ASIO on Windows (proprietary ASIO SDK, incompatible with GPL distribution). WASAPI/WDMKS/WMME are enough.

### 4.3 Current submodule layout

Already in place:

~~~
third-party/vst3sdk         (user fork, v3.7.3+; nested submodules initialized)
third-party/clap            (1.2.11)
third-party/clap-helpers    (headers; host-side helpers)
third-party/lv2kit          (Meson superproject: lv2, lilv, serd, sord, sratom, zix, pugl, suil, lv2-examples)
third-party/portaudio       (static build planned)
third-party/portmidi        (static build planned)
~~~

`git submodule update --init --recursive` remains the bootstrap step after a fresh clone. JackBridge is not a submodule yet; vendor it (or write an equivalent loader) when the JACK driver lands.

---

## 5. Build system

### 5.1 Shape

- Single top-level `CMakeLists.txt`; `src/` is one executable plus an optional `saplhost-core` static library so tests can link the engine without `main()`.
- `CMakePresets.json`: `linux-clang`, `linux-clang-debug`, `windows-mingw`.
- `CMAKE_PREFIX_PATH` points at `qt/x86_64-linux-clang` or `qt/x86_64-w64-mingw32`; `qt/mingw.cmake` already describes the MinGW toolchain but must be combined with the Qt prefix.
- Warnings-as-errors for first-party code only; third-party targets get their own flags.
- `QT_NO_KEYWORDS` globally to avoid `signals`/`slots`/`emit` macro collisions with SDK headers, or at minimum in any TU that includes VST3 headers.

### 5.2 Qt static linking

~~~cpp
// main.cpp
#if defined(Q_OS_LINUX)
    if (qEnvironmentVariableIsEmpty("SAPLHOST_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "xcb");
    else
        qputenv("QT_QPA_PLATFORM", qgetenv("SAPLHOST_QPA_PLATFORM"));
#endif
    QApplication app(argc, argv);
~~~

Important details the snippet in the brief misses:

- `QT_QPA_PLATFORM=xcb` must be guarded with `Q_OS_LINUX`; setting it on Windows makes Qt look for a non-existent `xcb` plug-in and abort.
- With static Qt the platform plug-in is a `.a` and must be imported at link time: `qt_import_plugins(SAPLHost INCLUDE Qt6::QXcbIntegrationPlugin)` (or `Q_IMPORT_PLUGIN(QXcbIntegrationPlugin)` in `main.cpp`). The installed prefix has `libqxcb.a`, so this is required.
- Provide an escape hatch for developers on pure Wayland (no XWayland): `SAPLHOST_QPA_PLATFORM=wayland`, with a warning that native plug-in embedding will fail or float.
- If forcing xcb fails, Qt aborts before `main` can show a friendly dialog. A tiny pre-flight check for `DISPLAY` before `QApplication` gives a better error message.

### 5.3 Third-party integration

- VST3: `cmake/SAPLHostVst3.cmake` compiles just the SDK base/pluginterfaces/hosting subset plus `module_linux.cpp`/`module_win32.cpp`; this is what the app links. The SDK's own CMake also cross-configures with MinGW and builds its `sdk_hosting` target when the example/validator/moduleinfo options are disabled (see `README.md`).
- LV2: `cmake/Lv2Kit.cmake` compiles static `zix`, `serd`, `sord`, `sratom`, and `lilv` targets from `third-party/lv2kit` with the LV2 headers, avoiding a Meson dependency. CLAP uses the vendored `third-party/clap` headers and Qt `QLibrary`.
- `add_subdirectory(third-party/clap EXCLUDE_FROM_ALL)` gives the `clap` interface target.
- `add_subdirectory(third-party/clap-helpers EXCLUDE_FROM_ALL)` gives the helper interface target.
- PortAudio: `PA_BUILD_SHARED_LIBS=OFF`, `PA_BUILD_TESTS=OFF`, `PA_BUILD_EXAMPLES=OFF`, `PA_USE_JACK=ON` on Linux. Link the static target.
- PortMidi: static, no Java bindings, no tests/docs.
- lv2kit stack: custom static libraries from `third-party/lv2kit/subprojects/{zix,serd,sord,sratom,lilv}` (`C99`), include dirs from `third-party/lv2kit/subprojects/lv2/include`; disable tools, bindings, and tests.
- JACK (M3): link the system `libjack` through `pkg-config` on Linux. Vendoring JackBridge (two source files, or all three API versions in one loader) remains the path to removing the build-time dependency and to packaging without JACK headers.

### 5.4 Install layout

~~~
bin/saplhost
share/saplhost/THIRD-PARTY-NOTICES.md
share/saplhost/LICENSES/...
share/applications/org.saplhost.SAPLHost.desktop
share/metainfo/org.saplhost.SAPLHost.appdata.xml
share/icons/hicolor/scalable/apps/org.saplhost.SAPLHost.svg
~~~

Windows: `saplhost.exe`, `licenses\`, and the Qt/third-party notices next to it. No shared Qt DLLs are needed in a static build.


---

## 6. Runtime architecture

### 6.1 Components

~~~
Application
 ├── Settings (QSettings)
 ├── PluginRegistry (descriptors + cache)
 ├── AudioEngine
 │    ├── IAudioDriver  (PortAudioDriver | JackDriver)
 │    ├── MidiHub       (PortMidi source, JACK source, virtual keyboard)
 │    └── PluginSlot    (IPluginInstance + optional editor)
 └── MainWindow
      ├── PluginContainer (native window host)
      ├── ParameterPanel  (generic fallback UI)
      ├── MidiKeyboardWidget
      └── StatusBar (CPU, buffer, latency, xruns)
~~~

The GUI never touches plug-in objects directly. It submits commands (`load`, `unload`, `showEditor`, `setParameter`) to the engine and reads atomics/snapshots. This keeps the eventual move to out-of-process hosting mechanical.

### 6.2 Threads

| Thread | Owns / runs | Hard rules |
|---|---|---|
| Qt main (UI) | `QApplication`, windows, plug-in editors, VST3/CLAP host callbacks, timers, file dialogs | Only thread that may call GUI methods on plug-ins |
| Audio (driver callback) | `AudioEngine::process`, plug-in `process`, parameter flush, MIDI event dispatch | No allocation, no locks, no logging, no Qt calls |
| MIDI input (PortMidi) | `Pm_Poll`/`Pm_Read` loop, timestamping | Push into SPSC queue only |
| Worker | LV2 `work()`, scanning, project I/O, state restore | May allocate; signals results via queued Qt signal |
| Plug-in internal | Whatever the plug-in spawns | Host must survive; never assume single-threaded plug-in |

### 6.3 Audio callback path

~~~
driver callback(frames, in[], out[])
  -> AudioEngine::process
       1. read pending parameter changes (SPSC -> fixed array)
       2. drain MidiHub queue, clamp timestamps to [0, frames) (fixed array)
       3. build format-specific event list / atom sequence
       4. plugin->process(...)
       5. publish meters/CPU/xrun atomics; push output MIDI (optional)
  -> return
~~~

If a driver hands a block larger than the configured maximum, split it into chunks at MIDI-event boundaries or fixed sub-blocks. Prefer configuring the driver for a fixed block (256/512) so splitting is only a safety net.

### 6.4 Time and MIDI timestamps

- `AudioEngine` keeps a 64-bit sample counter advanced once per callback. All event times are frame offsets inside the current block.
- JACK MIDI gives exact frame offsets; use them as-is.
- PortMidi timestamps are milliseconds; convert with the stream clock and clamp. Expect sub-buffer quantization; document it. (A future ALSA raw-MIDI backend can improve this.)
- The virtual keyboard timestamps at enqueue time and clamps to the next block.

### 6.5 Structural changes

Loading/unloading a plug-in, changing sample rate/block size, toggling the editor, and restoring state all happen with the stream **stopped** (or the plug-in deactivated) in v1. This avoids the hardest real-time reconfiguration problems at the cost of a short audio gap. Parameter edits, note events, and MIDI remain lock-free.

---

## 7. Audio and MIDI

### 7.1 Driver abstraction

~~~cpp
struct AudioConfig {
    double sampleRate = 48000.0;
    uint32_t blockFrames = 512;
    int inputChannels = 0;      // 0 = no audio input (instrument)
    int outputChannels = 2;
    QString inputDeviceId;
    QString outputDeviceId;
};

class IAudioDriver {
public:
    virtual ~IAudioDriver() = default;
    virtual bool open(const AudioConfig&, QString* error) = 0;
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void close() = 0;
    virtual double streamTimeSeconds() const = 0;
    virtual uint64_t xrunCount() const = 0;
    virtual QString name() const = 0;
};
~~~

The engine owns one duplex stream. Separate input and output devices are out of scope for v1 (PortAudio's duplex stream requires the same host API; offering `Input = None` covers the instrument case).

### 7.2 PortAudio backend

- Enable `PA_USE_JACK`, `PA_USE_ALSA`, `PA_USE_PULSEAUDIO` on Linux; `PA_USE_WASAPI`, `PA_USE_WDMKS`, `PA_USE_WMME` on Windows; no ASIO.
- Enumerate `Pa_GetDeviceCount` and group by `Pa_GetHostApiInfo`; show `host API / device / channels` in the settings dialog.
- Open with `Pa_OpenStream(&in, &out, sampleRate, framesPerBuffer, paNoFlag, callback, this)`; use `paPrimeOutputBuffersUsingStreamCallback` where supported to avoid an initial underrun.
- `PaStreamCallbackFlags` feed the xrun counter; `Pa_GetStreamInfo()->inputLatency/outputLatency` feed the status bar.
- Blocking open/close is done from the UI thread while the engine is suspended; never from the audio thread.
- If the user selects a JACK device through PortAudio, warn that JACK MIDI will be unavailable; offer the native JACK driver instead.

### 7.3 Native JACK driver

Why: one client owning both audio and MIDI ports gives sample-accurate MIDI, correct xrun reporting, and no cross-client sync problem.

- M3 links `libjack` through `pkg-config`. JackBridge (ISC) can replace this with a dynamic loader that supports JACK 1/2/3 without build-time headers; that is deferred until packaging.
- Open a client (`jack_client_open`), register `input_L/R` and `output_L/R` (`JACK_DEFAULT_AUDIO_TYPE`) plus `midi_in`/`midi_out` (`JACK_DEFAULT_MIDI_TYPE`) as needed.
- Process callback: read audio port buffers, read MIDI events with `jack_midi_event_get` (frame offset), run the engine, write output MIDI with `jack_midi_event_write`.
- Auto-connect to `system:capture_*` / `system:playback_*` by default; expose connections in settings. Names: `SAPLHost:out_L`, `SAPLHost:out_R`, `SAPLHost:midi_in`.
- Register xrun, sample-rate, and buffer-size callbacks; on rate/size change, request an engine reopen (UI message; do not reconfigure inside the JACK callback).
- Report `jack_port_get_latency_range` for input/output latency.
- If `jack_client_open` fails, silently fall back to PortAudio and show the reason in the status bar.

### 7.4 MIDI

| Source | Implementation |
|---|---|
| JACK MIDI | Inside `JackDriver` process callback; exact frame offsets |
| Hardware (non-JACK) | PortMidi input thread; `Pm_Poll` + `Pm_Read`; parse running status; SPSC queue |
| Virtual keyboard | `MidiKeyboardWidget` -> `MidiHub::enqueue`; no device needed |
| MIDI output (optional) | JACK MIDI out or PortMidi output; send plug-in output events |

`MidiHub` also tracks active notes for panic/all-notes-off and sends note-offs on plug-in unload, device change, and window close.

### 7.5 Metrics

- DSP load: time the process callback (`steady_clock`), divide by block duration, smooth with an EWMA, store in `std::atomic<double>`; the UI reads it at 30 Hz.
- Xruns: driver callback flags (PortAudio) or JACK xrun callback.
- Status bar: sample rate, buffer frames, input/output latency, plug-in latency, xruns, DSP load bar.

---

## 8. Plug-in abstraction

~~~cpp
enum class PluginFormat { VST3, CLAP, LV2 };

struct PluginDescriptor {
    PluginFormat format;
    QString bundlePath;
    QString uniqueId;
    QString name, vendor, version, category;
    bool isInstrument = false;
};

struct ParameterInfo {
    uint32_t id;
    QString name, unit;
    double min = 0.0, max = 1.0, defaultValue = 0.0;
    bool isStepped = false, isReadOnly = false, isHidden = false;
};

class IPluginEditor {
public:
    virtual ~IPluginEditor() = default;
    virtual bool attach(WId parent) = 0;
    virtual void detach() = 0;
    virtual QSize preferredSize() const = 0;
    virtual bool isResizable() const = 0;
    virtual void setScaleFactor(double) {}
};

class IPluginInstance {
public:
    virtual ~IPluginInstance() = default;
    virtual bool initialize(const AudioConfig&, QString* error) = 0;
    virtual void activate() = 0;
    virtual void deactivate() = 0;
    virtual void process(const ProcessContext&, float** in, float** out,
                         uint32_t frames, const MidiEvent* events,
                         uint32_t eventCount) = 0;
    virtual size_t parameterCount() const = 0;
    virtual ParameterInfo parameterInfo(size_t) const = 0;
    virtual double parameterValue(size_t) const = 0;
    virtual void setParameter(size_t, double plainValue) = 0;
    virtual QString parameterText(size_t, double plainValue) const = 0;
    virtual std::unique_ptr<IPluginEditor> createEditor(QWidget* parent) = 0;
    virtual QByteArray saveState() = 0;
    virtual bool loadState(const QByteArray&) = 0;
    virtual int latencySamples() const = 0;
};
~~~

- Format backends live behind PIMPL-style implementation files; do not include VST3 and Qt headers in the same header.
- Parameters are exchanged in **plain** units at the abstraction boundary; each backend converts to/from normalized values.
- `parameterValue()` is updated from the audio thread via atomics (or a snapshot with a seqlock); the UI polls.
- The editor owns the native handle only while attached; `detach()` must be called before the container or plug-in is destroyed.

---

## 9. VST3 backend

### 9.1 Loading and enumeration

- Use the SDK loader: `VST3::Hosting::Module::create(path, error)`, then `getFactory()`. The SDK resolves the platform binary inside the `.vst3` bundle (Linux `.vst3/Contents/x86_64-linux/*.so`, Windows `.vst3/Contents/x86_64-win/*.vst3`). Do not reimplement bundle resolution with `QLibrary`.
- Enumerate `factory.classInfos()`; keep `kVstAudioEffectClass`; use `PlugType::kInstrument` / `kFx` subcategories to tag instruments and effects.
- Store the factory and class ID in the descriptor; instantiate on load.

### 9.2 Instance

- `factory.createInstance(cid, IComponent::iid, ...)`; `IComponent::initialize(hostContext)`.
- If `getControllerClassId()` returns a different CID, create the `IEditController` separately and connect both through `IConnectionPoint`; otherwise query the component for `IEditController`.
- `setHandler(componentHandler)` on the controller; `setComponentHandler` on the component if supported.
- Query main buses via `getBusInfo`; call `setBusArrangements` for mono/stereo; `setupProcessing({sampleRate, maxBlock, kRealtime})`; `setActive(true)`; `startProcess()`.
- `ProcessData` with `kSample32`, `numSamples = frames`, `inputs`/`outputs` pointing at the driver buffers (or internal non-interleaved planes), `ProcessContext` (sample position, tempo 120, `kPlaying` if transport is running).

### 9.3 Host objects

| Object | Responsibility |
|---|---|
| `IHostApplication` | `getName`, `createInstance` (for plug-in-hosted objects) |
| `IPluginFactory` | handed to plug-ins that need to create other classes |
| `IComponentHandler` | `beginEdit`, `performEdit`, `endEdit`, `restartComponent` |
| `IComponentHandler2` | `setDirty`, `requestOpenEditor`, group begin/end |
| `IPlugFrame` | `resizeView`; on Linux `queryInterface` also returns `Steinberg::Linux::IRunLoop` |
| `Linux::IRunLoop` | `registerEventHandler(fd)`, `registerTimer(ms)`, unregister |

Implement `IRunLoop` with `QSocketNotifier` for file descriptors and `QTimer` for timers, both created on the Qt main thread. Most VST3 Linux editors need it for timers and async I/O; without it, editors can appear but freeze or never update. Map `IFDHandler`/`ITimerHandler` pointers to notifier objects with a `QHash`; remove notifiers in the unregister calls and on plug-in teardown.

`restartComponent` flags: at minimum handle `kParamValuesChanged` (refresh generic UI), `kLatencyChanged` (update status), `kIoChanged` (re-query buses), and `kReloadComponent` (require unload/reload). Marshal all of these to the UI thread.

### 9.4 Parameters and state

- `getParameterCount`/`getParameterInfo`; `title`, `shortTitle`, `units`, `stepCount`, `flags` (`kIsReadOnly`, `kIsHidden`), `defaultNormalized`.
- UI edits call `controller->setParamNormalized` and enqueue an `IParameterChanges` entry for the next block; wrap gestures with `beginEdit`/`endEdit` and `performEdit` from the editor.
- `getParamStringByValue` for display; `normalizedParamToPlain`/`plainParamToNormalized` when the controller supports `IParameterFunctionName`? (only if available).
- Save: `IComponent::getState` + `IEditController::getState` as two blobs. Load: component state, then controller state, then `setComponentState` where required; order matters for some plug-ins.
- Programs/presets (`IUnitInfo`) are a later iteration.

### 9.5 Editor embedding

~~~cpp
auto* view = controller->createView(VST3::ViewType::kEditor);
if (!view) return nullptr;                       // fall back to generic UI
view->setFrame(plugFrame);                        // plugFrame also exposes IRunLoop
if (view->isPlatformTypeSupported(kPlatformTypeX11EmbedWindowID) != kResultTrue)
    return nullptr;
VST3::ViewRect r{};
view->getSize(&r);
container->resize(r.getWidth(), r.getHeight());
view->attached(reinterpret_cast<void*>(static_cast<quintptr>(container->winId())),
               kPlatformTypeX11EmbedWindowID);
~~~

- Windows: `kPlatformTypeHWND` with `winId()` as `HWND`.
- macOS later: `kPlatformTypeNSView`.
- On plug-in resize (`IPlugFrame::resizeView`), optionally call `checkSizeConstraint`, resize the container, then call `view->onSize(&r)`.
- On teardown: `view->removed()`, `view->release()`, then destroy the container.
- Use a `QWidget` with `Qt::WA_NativeWindow` and no Qt painting over the plug-in area; if focus/flicker problems appear, switch the container to `QWindow` + `QWidget::createWindowContainer` (the approach used by `reference/clap-host`).

### 9.6 VST3 gotchas

- The parent passed to `attached()` is the X11 window ID cast to `void*`; the plug-in creates a child window.
- Keep all editor calls on the Qt main thread; `IPlugView` is not thread-safe.
- Some plug-ins create their own X11 connection and event loop; do not call `XInitThreads` assumptions. Test with a matrix of plug-ins.
- If the plug-in only supports Wayland, skip the editor and use the generic UI (we force xcb for exactly this reason).


---

## 10. CLAP backend

Implemented in `src/host/clap/ClapInstance.cpp` with direct CLAP C API calls (no helper dependency). GUI, params, state, and audio ports are wired through `IPluginInstance`.

### 10.1 Discovery and loading

- Search `CLAP_PATH` plus the platform defaults from `clap/entry.h`: Linux `~/.clap`, `/usr/lib/clap`; Windows `%COMMONPROGRAMFILES%\CLAP`, `%LOCALAPPDATA%\Programs\Common\CLAP`.
- A `.clap` entry may be a shared library or a bundle directory; recursively resolve to the actual binary, then load it with `QLibrary` (one API for `.so`, `.dll`, `.dylib`).
- Resolve the exported `clap_entry` symbol; check `clap_version_is_compatible(entry->clap_version)`; call `entry->init(bundlePath)` once per library load and `entry->deinit()` on unload (matched pairs).
- Get the factory with `get_factory(CLAP_PLUGIN_FACTORY_ID)`; enumerate descriptors; keep the library loaded while any instance exists.
- Use `clap-helpers`' `PluginProxy` to wrap function-pointer checks, plus `event-list.hh` and `reducing-param-queue.hh`.

### 10.2 Host implementation

Construct `clap_host_t` with `CLAP_VERSION`, name/vendor/url/version, and:

| Host function | Implementation |
|---|---|
| `get_extension` | Return host extension structs below |
| `request_restart` | Queue an engine restart (stop/activate/start) on the UI thread |
| `request_process` | Queue a process restart |
| `request_callback` | Queue `plugin->on_main_thread()` on the Qt main thread |

Host extensions to implement from day one:

- `clap_host_log`: route messages; from the audio thread, write to a lock-free ring and drain on the UI thread.
- `clap_host_thread_check`: `is_main_thread` / `is_audio_thread` using `QThread::currentThread()` and the engine thread id.
- `clap_host_params`: `rescan`, `clear`, `request_flush`.
- `clap_host_latency`: `changed`.
- `clap_host_timer_support`: `QTimer` on the main thread.
- `clap_host_posix_fd_support` (Linux): `QSocketNotifier` on the main thread.
- `clap_host_gui`: `request_resize`, `request_show`, `request_hide`, `closed` (marshal to `PluginContainer`).
- `clap_host_audio_ports`: `rescan`.
- `clap_host_note_name`: `changed`.

Return `nullptr` for extensions you do not implement; plug-ins must cope, but some features (context menus, track info) degrade.

### 10.3 Lifecycle and process

~~~cpp
plugin->init(plugin);
plugin->activate(plugin, sampleRate, 1, maxBlockFrames);
plugin->start_processing(plugin);

clap_process_t p{};
p.steady_time = frameCounter;
p.frames_count = frames;
p.audio_inputs = inBufs;  p.audio_inputs_count = nIn;
p.audio_outputs = outBufs; p.audio_outputs_count = nOut;
p.in_events = &inEvents;
p.out_events = &outEvents;
plugin->process(plugin, &p);
~~~

- `clap_plugin_params->flush(in, out)` after process to push UI edits and pull parameter feedback.
- `clap_plugin_latency->get()` for the status bar.
- Audio buffers: fill `clap_audio_buffer_t` with channel pointer arrays (`data32`), `channel_count`, `constant_mask = 0`, `latency = 0`.
- Parameter changes: build `clap_event_param_value_t` records in the input event list with `time` offsets; read the output list for automation/feedback.
- State: `clap_plugin_state->save/load` with `clap_ostream_t`/`clap_istream_t` adapters over `QBuffer`.
- Always call `stop_processing`, `deactivate`, and `destroy` in reverse order; `entry->deinit` after all instances are gone.

### 10.4 GUI

~~~cpp
clap_window_t w{};
w.api = CLAP_WINDOW_API_X11;              // CLAP_WINDOW_API_WIN32 on Windows
w.x11 = static_cast<clap_xwnd>(container->winId());
if (!gui->is_api_supported(plugin, w.api, false)) { /* generic UI */ }
gui->create(plugin, w.api, false);
gui->set_scale(plugin, dpr);
gui->set_parent(plugin, &w);
gui->show(plugin);
~~~

- `clap_xwnd` is `unsigned long`; `clap_hwnd` is `void*` (verified in `clap/ext/gui.h`).
- `request_resize` arrives on the main thread; resize the container and call `gui->set_size` only as advised by the plug-in.
- Teardown: `gui->hide`, `gui->destroy`, then drop the container.
- Floating plug-in windows are not supported in v1; if `is_api_supported(..., true)` is the only option, fall back to the generic UI.

---

## 11. LV2 backend

Implemented in `src/host/lv2/Lv2Instance.cpp` with the static lilv stack from `cmake/Lv2Kit.cmake`. Control/audio/atom ports, MIDI, worker scheduling, and lilv state save/restore are wired; native LV2 UIs remain deferred.

### 11.1 World and discovery

- `lilv_world_new()`; set `LV2_PATH` from settings plus defaults (`~/.lv2`, `/usr/local/lib/lv2`, `/usr/lib/lv2`); `lilv_world_load_all()`.
- Enumerate `lilv_world_get_all_plugins`; read name, URI, class, and features. Classify `InstrumentPlugin`, `FilterPlugin`, `AmplifierPlugin`, etc. as instrument/effect.
- Cache descriptors; rescan on demand.

### 11.2 Instance and ports

- `lilv_plugin_instantiate(plugin, sampleRate, features)` with a features array containing:
  - `LV2_URID__map` / `LV2_URID__unmap` (own thread-safe map),
  - `LV2_OPTIONS__options` (sample rate, min/max/nominal block length, sequence size),
  - `LV2_BUF_SIZE__boundedBlockLength`,
  - `LV2_LOG__log`,
  - `LV2_WORKER__schedule`.
- Ports: walk `lilv_plugin_get_num_ports`; classify audio in/out, control input/output, atom sequence in/out; connect buffers with `lilv_instance_connect_port`.
- Control inputs become the generic parameter model: name, range (`lilv_port_get_range`), default, `lv2:portProperty` (toggled/integer/logarithmic), and scale points for value text.
- MIDI: allocate one `LV2_Atom_Sequence` buffer per block (e.g. 64 KiB); append `LV2_Atom_Event` records with `time.frames` and body type `midi:MidiEvent`; connect to the atom input port.
- Read control outputs and atom outputs after `lilv_instance_run`; mirror parameter feedback to the UI.
- Latency from `lv2:latency`.

### 11.3 Worker, state, and build wrapper

- Worker: fetch `LV2_Worker_Interface` from `lv2:extensionData`; `schedule()` from the audio thread enqueues into a ring buffer; a worker thread calls `work()`; collect `LV2_Worker_Respond_Handle` responses and call `end_run()` at the start of the next block. Many modern LV2 plug-ins (samplers, convolution) require this.
- State: prefer the `LV2_State_Interface` / `lilv_state` path. `lilv_state_new_from_instance` + `lilv_state_save`/`lilv_state_restore` is the least code; keep the state directory under `QStandardPaths::AppDataLocation`.
- Build: write `cmake/Lv2Kit.cmake` (or a `third-party/CMakeLists.txt`) with static targets for `zix`, `serd`, `sord`, `sratom`, `lilv`, compiling from `third-party/lv2kit/subprojects/*` (plain C99; lilv's `lilv_config.h` is committed). Include `third-party/lv2kit/subprojects/lv2/include`. Disable tools, tests, and bindings. This avoids a Meson dependency in the main build and cross-compiles with the same toolchain as Qt.
- On Windows, lilv's `dylib.c` uses `LoadLibrary`; make sure `LV2_PATH` uses `;` separators (lilv handles this) and bundle paths are UTF-8.

### 11.4 Native LV2 UIs

Deferred. LV2 UIs are not plain native child windows; supporting them means `suil` plus toolkit host support, and the X11 UI path needs an extra event loop bridge. The generic parameter UI is the v1 contract for LV2, and it also serves VST3/CLAP plug-ins whose editors fail.

---

## 12. User interface

### 12.1 Window layout

~~~
+------------------------------------------------------------------+
| File   Plug-in   Audio   Help                                    |
+------------------------------------------------------------------+
|                                                                  |
|                  PluginContainer (native editor)                 |
|                  or empty-state / parameter fallback             |
|                                                                  |
+------------------------------------------------------------------+
| MidiKeyboardWidget (2-3 octaves, octave/velocity controls)       |
+------------------------------------------------------------------+
| 48 kHz | 512 | 10.7 ms | DSP [####----] 42% | xruns 0 | VST3     |
+------------------------------------------------------------------+
~~~

- `QMainWindow`; central widget is a vertical layout containing `PluginContainer` (stretch) and `MidiKeyboardWidget` (fixed height).
- Status bar uses permanent widgets for rate/buffer/latency/DSP/xruns/format.
- Empty state: drop target accepting `.vst3`, `.clap`, `.lv2` paths and a hint to use File -> Load Plug-in.
- Menus:
  - File: Load Plug-in, Recent, Scan Plug-ins, Quit.
  - Plug-in: Show/Hide Editor, Parameters, Bypass, Panic (All Notes Off).
  - Audio: Settings, Restart Audio, MIDI Input.
  - Help: About, Third-Party Licenses, Open Log Folder.

### 12.2 Embedding container

~~~cpp
class PluginContainer : public QWidget {
public:
    explicit PluginContainer(QWidget* parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::StrongFocus);
    }
    WId nativeHandle() const { return winId(); }
};
~~~

- `winId()` forces native window creation; call it only when an editor is actually attached.
- The plug-in owns its child window; Qt must not paint over the container. If artifacts appear, use `QWindow` + `QWidget::createWindowContainer` as in `reference/clap-host`, or set `WA_DontCreateNativeAncestors`.
- On container resize, call the backend's `onSize`/`set_size`; on plug-in resize requests, resize the container and let the layout settle.
- On editor hide/destroy, call backend detach (`removed()` for VST3, `gui->destroy` for CLAP) before deleting the container.
- DPI: pass `devicePixelRatio()` to VST3 `IPlugViewContentScaleSupport::setContentScaleFactor` and CLAP `gui->set_scale`; recreate the editor when the window moves to another screen with a different scale.

### 12.3 Generic parameter UI

- `QDockWidget` or separate window with a `QScrollArea`; a row per parameter: name, horizontal slider (integer 0..10000 mapped to plain value), value text, reset-to-default button.
- Group by VST3 unit / CLAP module / LV2 port group when available; otherwise a flat alphabetical list.
- Refresh from the engine snapshot with a 20-30 Hz timer while visible; do not rebuild widgets on every value change, only on rescan.
- Use `QSignalBlocker` while syncing so UI writes do not loop back as edits.
- Read-only and hidden parameters are filtered or disabled.
- For stepped/enumerated parameters, use the backend's text conversion; fall back to a numeric label.

### 12.4 On-screen keyboard

- Custom-painted `QWidget`: white/black keys, note names at C, active-note highlight, velocity via vertical drag or a velocity slider.
- Mouse press/release and drag glissando; computer-keyboard mapping (A/W/S/E/D... two octaves) with focus handling; octave up/down (Z/X or Ctrl+arrows).
- Sends note-on/off into `MidiHub` with the current frame timestamp; tracks active notes for panic.
- Sustain via a checkbox or MIDI CC 64 from hardware; the widget only needs to reflect held notes.

### 12.5 Feedback

- DSP meter: custom paint or `QProgressBar`; color changes above 70%/90%.
- Xrun blink in the status bar and optional log entry.
- Plug-in load/scan failures: modal dialog with the path, format, and the backend error; full detail in the log file.

---

## 13. Settings, project state, and scanning

### 13.1 QSettings

Set `QCoreApplication::setOrganizationName("SAPLHost")` and `setApplicationName("SAPLHost")`; use `QSettings::IniFormat` explicitly so the file is portable across platforms and readable during support.

~~~ini
[audio]
driver=jack
inputDevice=
outputDevice=system
sampleRate=48000
blockFrames=512
jackAutoConnect=true

[midi]
inputDevice=
channelFilter=0

[plugins]
vst3Paths=~/.vst3;/usr/lib/vst3
clapPaths=~/.clap;/usr/lib/clap
lv2Paths=~/.lv2;/usr/lib/lv2
scanCacheVersion=1

[ui]
editorScale=1.0
keyboardOctave=4
recentPlugins=...
~~~

### 13.2 Project file

`File -> Save Project` writes a `.sapl` JSON document with the plug-in identity, the state blobs (base64 for v1), audio configuration, and parameter snapshot. Binary state can be large (samples/wavetables); if it exceeds a few MB, move to a `.sapl` zip container with `state.bin` in a later iteration.

~~~json
{
  "version": 1,
  "format": "vst3",
  "path": "/home/user/.vst3/Surge XT.vst3",
  "id": "com.surge-synth-team.surge-xt",
  "state": { "component": "...", "controller": "..." },
  "audio": { "sampleRate": 48000, "blockFrames": 512 },
  "parameters": [ { "id": 0, "value": 0.5 } ]
}
~~~

### 13.3 Scanning

- Scan standard directories plus user paths; resolve and de-duplicate by canonical bundle path.
- Cache descriptors in `QStandardPaths::AppDataLocation/plugins.json` keyed by path + mtime + size + format.
- Scanning can hang or crash on broken plug-ins. Introduce a small `saplhost-scan` helper early (same core library, `QProcess` with a timeout) rather than scanning in the UI process. It emits JSON lines per plug-in; the UI merges results. This also gives the future out-of-process host a reusable boundary.
- Show progress and allow cancellation; never block the UI thread.


---

## 14. Licensing

### 14.1 Application license

`LICENSE` = **GPL-3.0-only** (SPDX: `GPL-3.0-only`). If you later want `or-later`, every dependency here remains compatible; only the SPDX identifier and notices change. Do not use GPL-2.0-only code anywhere.

### 14.2 Compatibility

| Dependency | License | GPLv3-compatible |
|---|---|---|
| Qt 6.12.1 (static) | LGPL-3.0 / GPL-3.0 / commercial | Yes, via Qt's GPLv3 option |
| VST3 SDK 3.8.1 | MIT | Yes |
| CLAP, clap-helpers | MIT | Yes |
| PortAudio, PortMidi | MIT | Yes |
| lv2kit (lilv, serd, sord, sratom, zix, LV2 headers, pugl, suil) | ISC/0BSD | Yes |
| JackBridge (if vendored) | ISC | Yes |
| libjack (system, dynamic) | LGPL/GPL mix | Yes, when dynamically linked and not bundled |
| ASIO SDK (if ever enabled) | Proprietary | **No** — keep `PA_USE_ASIO=OFF` |

### 14.3 Qt static linking

Static linking Qt under **LGPLv3** would require giving recipients a way to relink the app against a modified Qt (object files or a shared Qt). That is avoidable here:

- Select Qt's **GPLv3** option, which is compatible with a GPLv3 app and permits static linking.
- Distribute the complete corresponding source for the combined work: SAPLHost source (including `third-party` submodule commits and build scripts) **and** the Qt source that was used. The checkout already has `qt/qt-src-6.12.1.tar.xz`; ship it, or provide a written offer valid for three years (GPLv3 §6).
- Include Qt's `LICENSES/` directory (extract from the source tarball) and the per-module `sbom/*.spdx` from the Qt installation.
- Keep Qt copyright notices and the GPLv3 text in the installed `licenses` directory and in the About dialog.

This is the licensing cost of static Qt. If distribution simplicity ever outweighs the single-binary goal, a shared LGPL Qt build removes the Qt source-offer obligation (but not the LGPL notices).

### 14.4 `THIRD-PARTY-LICENSES`: file or directory?

**Recommendation: a directory plus an index file.** A single concatenated file is legally sufficient but operationally poor: MIT/ISC require retaining the copyright notice of *each* component (they differ even within one license type), Qt ships hundreds of third-party notices, and a monolithic file is easy to truncate and impossible to audit.

Use this layout:

~~~
LICENSES/
  GPL-3.0-only.txt          # app + Qt's GPL option
  MIT.txt                   # canonical text for MIT components
  ISC.txt
  0BSD.txt
  qt/                       # Qt's own LICENSES/ + SPDX SBOMs
    GPL-3.0-only.txt
    LGPL-3.0-only.txt
    ...
    qtbase-6.12.1.spdx
third-party/<component>/LICENSE*   # upstream files, untouched
THIRD-PARTY-NOTICES.md
~~~

`THIRD-PARTY-NOTICES.md` is the human-readable index; every entry lists:

| Component | Version/commit | Copyright holder(s) | License | Upstream | Full text |
|---|---|---|---|---|---|
| VST3 SDK | 3.7.3+ (user fork) | Steinberg Media Technologies GmbH | MIT | github.com/lainlives/vst3sdk | `third-party/vst3sdk/LICENSE.txt` |
| CLAP | 1.2.11 | Alexandre Bique | MIT | github.com/free-audio/clap | `third-party/clap/LICENSE` |
| ... | | | | | |

Rules:

- Never edit vendor license files. Copy or reference them; keep the upstream path in the index.
- The index must be exhaustive. Add a CI check that every `third-party/*` directory appears in it.
- Install the assembled set (`share/saplhost/licenses/`), and add **Help -> Third-Party Licenses** that opens `THIRD-PARTY-NOTICES.md` in a `QTextBrowser` with a button to open the licenses folder. Also ship the plain text next to the Windows executable.
- Add SPDX headers to first-party files (`// SPDX-License-Identifier: GPL-3.0-only`) and a `REUSE.toml`; run `reuse lint` in CI. This makes the boundary between first-party and vendored code obvious.
- Keep `reference/` out of releases (it is already gitignored). Carla is GPLv3; if you copy code from it, keep the copyright header and note the origin in the file. `JackBridge` is ISC and can be vendored with its notice.

If you specifically want a single file, generate `THIRD-PARTY-LICENSES.txt` **from** the directory + index at release time (`cmake --build . --target collect-licenses`). The directory remains the source of truth; the single file is just a build artifact.

### 14.5 Trademarks and names

- VST is a trademark of Steinberg Media Technologies GmbH; the SDK license does not grant trademark rights. Do not use the VST logo; describe compatibility in text.
- Mention CLAP and LV2 compatibility factually.
- The app name `SAPLHost` and its icon are yours; no dependency claims endorsement.

### 14.6 Release checklist

1. `git submodule status` matches the pinned commits in `THIRD-PARTY-NOTICES.md`.
2. `LICENSES/` contains the app GPL, MIT, ISC, 0BSD, and Qt's full license set.
3. `THIRD-PARTY-NOTICES.md` matches the shipped dependency set (CI check).
4. Qt source tarball (or written offer) is included for binaries.
5. GCC/MinGW runtime notices included for the Windows build.
6. About dialog shows app version, Qt version, and a working licenses link.

---

## 15. Windows and cross-platform notes

### 15.1 Toolchain

- Current prefix: `qt/x86_64-w64-mingw32` and `qt/mingw.cmake` (MinGW-w64 x86_64).
- Configure with `-DCMAKE_TOOLCHAIN_FILE=qt/mingw.cmake -DCMAKE_PREFIX_PATH=qt/x86_64-w64-mingw32`.
- Static Qt needs `qt_import_plugins(SAPLHost INCLUDE Qt6::QWindowsIntegrationPlugin)`.
- Link the MinGW runtime statically (`-static-libgcc -static-libstdc++`) for a portable zip; retain the GCC runtime exception notices.

### 15.2 Portability differences

| Area | Linux | Windows |
|---|---|---|
| Platform plugin | `xcb` (forced) | `windows` (default) |
| VST3 GUI type | `kPlatformTypeX11EmbedWindowID` | `kPlatformTypeHWND` |
| CLAP GUI API | `CLAP_WINDOW_API_X11` | `CLAP_WINDOW_API_WIN32` |
| JACK | native driver | not supported (omit; PortAudio WASAPI/WDMKS) |
| MIDI | JACK MIDI or PortMidi/ALSA | PortMidi/WinMM |
| Audio | ALSA/PulseAudio/JACK | WASAPI/WDMKS/WMME |
| Plug-in paths | `~/.vst3`, `/usr/lib/vst3`, `~/.clap`, `/usr/lib/clap`, LV2 dirs | `%COMMONPROGRAMFILES%\VST3`, `%COMMONPROGRAMFILES%\CLAP`, `%LOCALAPPDATA%\...` |
| Library loading | `QLibrary`/SDK loader | `QLibrary`/SDK loader |

### 15.3 The MinGW ABI risk

VST3 is COM-like: plug-ins and hosts exchange interface pointers with vtables. On x86-64 this generally works across MinGW and MSVC, and CLAP is a plain C ABI. Risks remain: C++ runtime/exception boundaries, `wchar_t` size, and plug-ins that use MSVC-only features. Mitigations:

- Test with both MinGW-built and MSVC-built plug-ins (Surge XT, Vital, TAL).
- If a class of plug-ins fails, add a second Windows preset using MSVC + a static MSVC Qt build. The code itself is compiler-neutral; only the Qt prefix and toolchain change.
- Do not enable `-fshort-wchar`.
- Verified in this checkout: the host and SDK `sdk_hosting` target cross-build with MinGW-w64; the produced GUI-subsystem `SAPLHost.exe` has no MinGW runtime DLL imports. Runtime testing on real Windows is still pending.

### 15.4 Packaging

- Windows: portable zip first (`saplhost.exe`, `licenses\`), then an optional NSIS/CPack installer. No registry writes; `QSettings` uses an INI file next to the app or in `%APPDATA%`.
- Linux: install to `bin/`, `share/applications`, `share/metainfo`, `share/icons`, `share/saplhost/licenses`.
- Logs: `QStandardPaths::AppDataLocation/logs/saplhost.log`; rotate at ~5 MB.

---

## 16. Testing strategy

### 16.1 Automated

- Unit tests (Qt Test): SPSC ring buffer, MIDI parser/running status, parameter conversion and text formatting, project JSON round-trip, plugin cache invalidation, path resolution.
- Engine tests: run without a device using a null driver; assert block splitting, event ordering, note-off on panic.
- LV2: build the five libraries and run `lv2lint`-style checks against a few bundles during development (not in the app).

### 16.2 Manual / integration

- Plug-in matrix: Surge XT (VST3/CLAP/LV2), Vital (VST3/CLAP), TAL-NoiseMaker (VST3), Dragonfly Reverb (VST3/LV2), LSP/Calf (LV2), a plug-in with no editor.
- JACK: `jackd -d dummy -r 48000 -p 256`; verify ports, MIDI timing, xruns, sample-rate change, auto-connect.
- PortAudio: ALSA and PulseAudio devices; hot-unplug; device busy; no input device.
- Editor tests: open/close repeatedly, resize, DPI change, plug-in that requests resize, plug-in that fails to attach.
- Stress: 32-frame buffer, 20 minutes, watch DSP meter and xruns; ASan/UBSan builds for host code.
- X11 tooling: Xvfb + screenshot comparison for editor embedding; `xdotool` for focus tests.

### 16.3 CI

- Linux: configure + build + unit tests with the static Qt prefix; `reuse lint`; notices check.
- Windows: MinGW cross-build in CI; run on a real/VM Windows runner for editor and audio smoke tests.
- Clang-format/clang-tidy and `-Wall -Wextra -Werror` for first-party targets only.

---

## 17. Milestones

| Milestone | Scope | Exit criteria | Estimate |
|---|---|---|---|
| M0 Foundations | Repo restructure, submodules, CMake presets, Qt window, forced xcb, static plugin import, LICENSE/LICENSES/NOTICES, CI skeleton | Empty SAPLHost window opens on X11; build reproducible | 1-2 d |
| M1 Audio core | `IAudioDriver`, PortAudio backend, device settings, block/rate handling, meters, xruns, null driver | Audio device opens; status bar accurate; no plug-in yet | 3-5 d |
| M2 VST3 | Module/factory/instance, host objects, `IRunLoop`, process/MIDI/params/state, editor embedding, generic UI | Instrument loads, plays from virtual keyboard, editor embedded, state reloads | 1.5-2.5 w |
| M3 JACK | JackBridge, audio+MIDI ports, auto-connect, xrun/rate callbacks, fallback to PortAudio | JACK graph shows SAPLHost ports; MIDI notes sample-accurate | 3-5 d |
| M4 CLAP | QLibrary loading, host extensions, process/params/state, GUI, clap-helpers | Surge XT CLAP loads and edits like VST3 | 1 w |
| M5 LV2 | CMake wrapper for lv2kit subprojects, world/scan, ports/atoms, worker, state, generic params | LV2 instrument plays; controls editable; state reloads | 1.5-2 w |
| M6 UI/settings/scan | Menus, parameter panel polish, keyboard, projects, QSettings, scan helper + cache | Full session: scan, load, edit, save, reopen | 1 w |
| M7 Windows | MinGW preset, static Qt plugin, paths, platform-type differences, packaging | Windows zip builds and hosts VST3/CLAP | 1 w |
| M8 Hardening | Plug-in matrix, blocklist, crash UX, logging, docs, release packaging | Release candidate passes matrix; licenses verified | 1-2 w |

Total: roughly 7-10 focused weeks for one developer, with VST3 and LV2 being the uncertainty.

---

## 18. Risks and mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| Forced xcb fails on pure Wayland | App cannot start | Check `DISPLAY` pre-flight; clear error; `SAPLHOST_QPA_PLATFORM=wayland` escape hatch; document XWayland |
| VST3 editors need `IRunLoop` and break without it | Many editors unusable | Implement run loop with `QSocketNotifier`/`QTimer` in M2, before UI polish; test matrix |
| X11 embedding/focus/DPI issues | Editor unusable or flickers | Native container + `WA_NativeWindow`; fallback to `QWindow` container; DPI hooks; per-plug-in fallback to generic UI |
| Qt and VST3 macros collide | Build failures | `QT_NO_KEYWORDS`; PIMPL; never include both in one header |
| Plug-in crashes/hangs take the host down | Poor reliability | Scan helper process with timeout; blocklist; out-of-process hosting post-v1 |
| RT-safety violations in host code | Dropouts | Preallocate all buffers; SPSC queues; no locks/alloc/log on audio thread; sanitizer/stress tests |
| JACK vs PortAudio JACK conflict | Confusing device list, no MIDI | Prefer native JACK when available; warn when PortAudio's JACK device is selected |
| LV2 stack is Meson-only | Build friction | Thin CMake wrapper; pin commits; verify on Windows early |
| MinGW VST3 ABI mismatch | Some Windows plug-ins fail | Matrix test; MSVC + static Qt fallback preset |
| Static Qt GPL obligations missed | License violation | Release checklist; source offer; CI notices check |
| `version.h` / SDK API drift | Rebuild breakage | Pin submodule commits; upgrade deliberately |

---

## 19. Assumptions and open choices

These are the defaults the plan assumes; each is cheap to change now and expensive later:

1. **GPL-3.0-only** (not `or-later`), matching Qt's GPLv3 option. If you prefer `or-later`, only notices change.
2. **One plug-in slot** in v1, but `AudioEngine` is written for a list of slots.
3. **PortAudio + native JACK**, not PortAudio-only. This is the only way to get real JACK MIDI.
4. **No ASIO**, even on Windows.
5. **Native LV2 UIs deferred**; generic parameters are the v1 LV2 UI.
6. **Static Qt under GPLv3**, with source distribution, rather than dynamic LGPL Qt.
7. **Out-of-process hosting deferred**, but the scanner helper is in from M6 (or earlier) to bound damage.

---

## Appendix A: reference material in this checkout

| File | What to learn |
|---|---|
| `reference/Carla/source/backend/plugin/CarlaPluginVST3.cpp` | Full VST3 host, host objects, epoll-based Linux run loop, X11 embedding (see `attached` calls around lines 1785 and the epoll code around 948-1077) |
| `reference/Carla/source/backend/plugin/CarlaPluginCLAP.cpp` | CLAP host lifecycle, extensions, GUI |
| `reference/Carla/source/backend/plugin/CarlaPluginLV2.cpp` | LV2 features, worker, atom ports, state |
| `reference/Carla/source/jackbridge/` | ISC-licensed dynamic JACK 1/2/3 loader with self-declared ABI |
| `reference/clap-host/host/plugin-host.cc` | Qt-based CLAP host; `set_parent`, GUI lifecycle |
| `reference/clap-host/host/main-window.cc` | `QWindow` + `QWidget::createWindowContainer` embedding; `winId()` handling |
| `reference/clap-host/host/engine.cc` | Reference audio engine (uses RtAudio/RtMidi; we use PortAudio/PortMidi) |
| `reference/Lv2Host/lvtwohost.cxx` | Minimal lilv host: world, ports, instance |

---

## Appendix B: bootstrap commands

~~~bash
git submodule update --init --recursive

# Linux (static clang Qt)
cmake -S . -B build -G Ninja \
  -DCMAKE_PREFIX_PATH="$PWD/qt/x86_64-linux-clang" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build

# Windows cross-build (MinGW + static Qt)
cmake -S . -B build-win -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/qt/mingw.cmake" \
  -DCMAKE_PREFIX_PATH="$PWD/qt/x86_64-w64-mingw32" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-win
~~~

Before the first build, initialize the nested VST3 SDK submodules; otherwise `pluginterfaces` and `public.sdk` are empty directories.
