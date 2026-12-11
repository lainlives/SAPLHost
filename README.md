# SAPLHost

Stand-alone VST3 / CLAP / LV2 instrument and effect host.

**Status:** M2 VST3 hosting core. Static Qt 6 window with the `xcb` platform
plugin forced, a PortAudio (or null) audio engine, VST3 module loading and
audio/MIDI processing, native editor embedding, and a generic parameter panel.
CLAP and LV2 hosting are still pending.

License: GPL-3.0-only (see `LICENSE`). The architecture and dependency plan is
in [`docs/PLAN.md`](docs/PLAN.md).

## Requirements

- CMake 3.25+ and Ninja
- A static Qt 6 build. This checkout expects it at `qt/x86_64-linux-clang`
  (Linux) or `qt/x86_64-w64-mingw32` (Windows); `qt/` is a local symlink
  and is not tracked.
- Linux: a C++20 compiler (the presets use clang), X11/XWayland, and an
  ALSA, PulseAudio, PipeWire, or JACK audio device
- Windows cross-build: `x86_64-w64-mingw32-g++`

## Build and run (Linux)

~~~bash
cmake --preset linux-clang
cmake --build build/linux-clang
./build/linux-clang/SAPLHost
~~~

The app starts audio on launch using the saved settings (or the system default
output at 48 kHz / 512 frames). `--no-audio` starts with the engine stopped.

## VST3 hosting

`File -> Load VST3 Plug-in...` asks for a `.vst3` bundle directory. If the
module exposes several audio classes, a class picker appears. The editor is
embedded into the central native container; `Plug-in -> Parameters` opens the
generic slider panel, and `Plug-in -> Unload Plug-in` closes the module.

Audio input is opened when the device supports it, so effects process incoming
audio; instruments receive MIDI from the host event queue. The on-screen MIDI
keyboard is not wired up yet.

### VST3 command-line checks

~~~bash
# load, process for 1.5 s, print class/parameter/latency/DSP info
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3

# create a bare editor window and attach the plug-in GUI
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3 --vst3-editor

# open the full SAPLHost window with the plug-in loaded
./build/linux-clang/SAPLHost --vst3 ~/.vst3/MonkSynth.vst3 --vst3-ui
~~~

`--vst3-class N` selects a class index when a module exposes several. Useful
test bundles live under `reference/test_plugins/` (Surge XT and Surge XT
Effects); Surge audio processing is verified, though its editor currently
renders black when embedded in this environment. MonkSynth's editor embeds
and responds to mouse input.

## Audio

`Audio -> Settings...` selects the driver (PortAudio or the silent null
driver), output device, optional audio input, sample rate, and buffer size.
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
the MinGW runtime, PortAudio, and the VST3 hosting subset statically linked.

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
src/ui/           PluginContainer, ParameterPanel, AudioSettingsDialog
src/main.cpp      startup, xcb forcing, CLI smoke tests
third-party/      clap, clap-helpers, lv2kit, portaudio, portmidi, vst3sdk
docs/PLAN.md      architecture, dependencies, milestones, licensing
~~~
