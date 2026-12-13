# SAPLHost

Stand-alone VST3 / CLAP / LV2 instrument and effect host.

**Status:** M4/M5 format core. Static Qt 6 window with the `xcb` platform
plugin forced, PortAudio/null/JACK audio, VST3/CLAP/LV2 loading and audio/MIDI
processing, native VST3/CLAP editor embedding, a generic parameter panel, an
on-screen MIDI keyboard, and format-aware `.sapl` projects.

License: GPL-3.0-only (see `LICENSE`). The architecture and dependency plan is
in [`docs/PLAN.md`](docs/PLAN.md); current limitations are tracked in
[`docs/KNOWN-ISSUES.md`](docs/KNOWN-ISSUES.md).

## Requirements

- CMake 3.25+ and Ninja
- A static Qt 6 build. This checkout expects it at `qt/x86_64-linux-clang`
  (Linux) or `qt/x86_64-w64-mingw32` (Windows); `qt/` is a local symlink
  and is not tracked.
- Linux: a C++20 compiler (the presets use clang), X11/XWayland, and an
  ALSA, PulseAudio, PipeWire, or JACK audio device. The native JACK driver
  needs `pkg-config` and libjack development headers. The LV2 stack is built
  statically from `third-party/lv2kit`; CLAP headers come from
  `third-party/clap`.
- Windows cross-build: `x86_64-w64-mingw32-g++`

## Build and run (Linux)

~~~bash
cmake --preset linux-clang
cmake --build build/linux-clang
./build/linux-clang/SAPLHost
~~~

The app starts audio on launch using the saved settings (or the system default
output at 48 kHz / 512 frames). `--no-audio` starts with the engine stopped.

## Plug-in formats

- **VST3**: scan/load, editor embedding, parameters, state, `.sapl` projects.
- **CLAP**: `QLibrary` entry/factory loading, host extensions, parameters,
  state, embedded X11/Win32 GUI, `.sapl` projects. The GUI path is verified with
  an X11 test plug-in.
- **LV2**: lilv world/scan, control/audio/atom ports, MIDI via an atom
  sequence, lilv `StateInterface` save/restore, worker scheduling, generic
  parameter UI. Native LV2 UIs remain deferred.

`File -> Load ...` has entries for VST3, CLAP, and LV2. The loaded format is
stored in `.sapl`, so `Save Project`/`Open Project` restore the same module.

## VST3 hosting

`File -> Load VST3 Plug-in...` asks for a `.vst3` bundle directory. If the
module exposes several audio classes, a class picker appears. The editor is
embedded into the central native container; `Plug-in -> Parameters` opens the
generic slider panel, and `Plug-in -> Unload Plug-in` closes the module.

`File -> Save Project...` writes a `.sapl` JSON file containing the bundle
path, class index, and the plug-in's VST3 component/controller state.
`File -> Open Project...` reloads that module and restores its state.

Audio input is opened when the device supports it, so effects process incoming
audio; instruments receive MIDI from the on-screen keyboard, a PortMidi input,
or the host event queue. The keyboard supports mouse clicks, drag glissando,
and the usual `Z S X D C ...` computer-key layout. `Audio -> MIDI Input` lists
PortMidi devices and remembers the selection. `Plug-in -> Panic` releases held
notes.

### VST3 command-line checks

~~~bash
# load, process for 1.5 s, print class/parameter/latency/DSP info
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3

# create a bare editor window and attach the plug-in GUI
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3 --vst3-editor

# open the full SAPLHost window with the plug-in loaded
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3 --vst3-ui

# save a project after loading, and reopen it
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3 --vst3-ui \
  --save-project build/monksynth.sapl
./build/linux-clang/SAPLHost --open-project build/monksynth.sapl

# CLAP / LV2 headless checks
./build/linux-clang/SAPLHost --clap path/to/plugin.clap [--clap-id ID]
./build/linux-clang/SAPLHost --clap-ui path/to/plugin.clap
./build/linux-clang/SAPLHost --lv2-scan
./build/linux-clang/SAPLHost --lv2 'http://example.org/lv2/plugin'
./build/linux-clang/SAPLHost --lv2-ui 'http://example.org/lv2/plugin'
~~~

`--vst3-class N` selects a class index when a module exposes several. Useful
test bundles live under `reference/test_plugins/` (Surge XT and Surge XT
Effects); Surge audio processing is verified, though its editor currently
renders black when embedded in this environment. MonkSynth's editor embeds
and responds to mouse input.

## Audio

`Audio -> Settings...` selects the driver (PortAudio, native JACK, or the
silent null driver), output device, optional audio input, sample rate, and
buffer size. The native JACK driver exposes `input_L/R`, `output_L/R`, and
`midi_in`; JACK controls the actual sample rate and buffer size, and
`Auto-connect JACK ports` connects to physical audio/MIDI ports when possible.
If JACK cannot be reached, the app falls back to PortAudio. Live JACK server
rate/buffer changes are reported but do not reopen the stream yet. `Audio -> MIDI
Input` opens a PortMidi input device for non-JACK MIDI; the selection is stored
in the same INI file.
`Audio -> Test Tone` toggles a 440 Hz sine; `Audio -> Restart Audio` reopens
the stream.

Settings are stored as INI via `QSettings` in the platform config location
(on Linux, `${XDG_CONFIG_HOME:-~/.config}/SAPLHost/SAPLHost.ini`).

The status bar shows the loaded plug-in, driver, sample rate, buffer size,
latency, DSP load, and xrun count. The small bar is a DSP-load meter.

### Audio command-line checks

~~~bash
# list PortAudio devices and exit
./build/linux-clang/SAPLHost --list-audio-devices

# run the default device for 1.5 s, print statistics, exit
./build/linux-clang/SAPLHost --audio-smoke-test

# same, but with audio input and a custom rate/block
./build/linux-clang/SAPLHost --audio-smoke-test --audio-smoke-test-input \
  --audio-smoke-test-rate 44100 --audio-smoke-test-block 256

# exercise the null driver
./build/linux-clang/SAPLHost --audio-smoke-test-null

# exercise the native JACK driver (requires a running JACK server)
./build/linux-clang/SAPLHost --audio-smoke-test-jack \
  --audio-smoke-test-rate 48000 --audio-smoke-test-block 256
~~~

## Headless smoke test

~~~bash
./build/linux-clang/SAPLHost --smoke-test
~~~

This opens the window and exits after 750 ms. Combine it with `xvfb-run -a`
on a machine without a display.

## Windows cross-build

~~~bash
cmake --preset windows-mingw
cmake --build build/windows-mingw
~~~

The result is `build/windows-mingw/SAPLHost.exe`, a GUI-subsystem binary with
the MinGW runtime, PortAudio, PortMidi, and the VST3 hosting subset statically
linked. JACK and LV2 are Linux-only in this milestone; CLAP uses the platform
GUI API on Windows.

The SDK's own CMake also cross-configures with MinGW and can build its
`sdk_hosting` target without touching the SDK sources:

~~~bash
cmake -S third-party/vst3sdk -B build/vst3sdk-win -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/qt/mingw.cmake \
  -DSMTG_ENABLE_VSTGUI_SUPPORT=OFF \
  -DSMTG_ENABLE_VST3_PLUGIN_EXAMPLES=OFF \
  -DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=OFF \
  -DSMTG_RUN_VST_VALIDATOR=OFF \
  -DSMTG_CREATE_MODULE_INFO=OFF \
  -DSMTG_CREATE_PLUGIN_LINK=OFF
cmake --build build/vst3sdk-win --target sdk_hosting
~~~

The validator, module-info tool, and plug-in examples are not part of the
host build.

## Platform plugin

On Linux, `main.cpp` sets `QT_QPA_PLATFORM=xcb` before constructing
`QApplication`, because VST3/CLAP editor embedding is X11-based. If you need to
diagnose another platform plugin:

~~~bash
SAPLHOST_QPA_PLATFORM=wayland ./build/linux-clang/SAPLHost
~~~

Native plug-in editors will not embed correctly under Wayland.

## Layout

~~~
src/app/          Qt application shell (MainWindow)
src/audio/        AudioEngine, driver abstraction, PortAudio and null drivers
src/host/vst3/    VST3 module scan/load, host objects, editor embedding
src/midi/         PortMidi input device wrapper
src/ui/           PluginContainer, ParameterPanel, MidiKeyboardWidget,
                  AudioSettingsDialog
src/main.cpp      startup, xcb forcing, CLI smoke tests
third-party/      clap, clap-helpers, lv2kit, portaudio, portmidi, vst3sdk
docs/PLAN.md      architecture, dependencies, milestones, licensing
~~~
