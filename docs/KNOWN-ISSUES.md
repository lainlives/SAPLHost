# Known issues

## JUCE-based VST3 editors can render black when embedded

**Affected plug-ins:** Surge XT and other VST3 plug-ins built with JUCE
(observed with Surge XT 1.3.x on Linux).

**Symptom:** The plug-in loads and processes audio normally, the generic
parameter panel works, and a native X11 child window is created at the
plug-in's requested size, but the embedded editor is completely black.

**Environment:** Linux, Qt 6.12 static `xcb` build, X11 and XWayland, both
Xvfb and a real XWayland display. The same build hosts MonkSynth's VSTGUI
editor correctly.

### What the host does

- Creates a native `PluginContainer` window and passes its `winId()` to
  `IPlugView::attached(..., kPlatformTypeX11EmbedWindowID)`.
- Provides `IPlugFrame` and Linux `IRunLoop` implementations.
- Maps the plug-in's X11 child window after attach and sends
  `XEMBED_EMBEDDED_NOTIFY` using JUCE's field layout.
- Calls `onSize()` after attach and maps additional X11 children.

### Observations

- `xwininfo` shows the plug-in child window as `IsViewable`, 913x569,
  depth 24, with `_XEMBED_INFO = 0x0, 0x1`.
- JUCE registers two file descriptors through the host `IRunLoop`; the
  non-display descriptor becomes readable, but the display descriptor never
  delivered a readable event during the test window.
- The child window is black both in a root screenshot and in a direct
  `import -window <child>` capture, so this is not a compositor capture
  artifact.
- Surge's audio path (2855 parameters, DSP processing, state round-trip)
  is unaffected.

### Attempts that did not fix it

- `XInitThreads()` before `QApplication`.
- Standard XEmbed `XEMBED_EMBEDDED_NOTIFY` layout and the JUCE-specific
  field layout (`l[1]` opcode, `l[3]` parent).
- Addressing the run loop through both `IPlugFrame` and `IHostApplication`.
- `IPlugView::onSize()` after `attached()`.
- Unmapping and remapping the host parent around attach (Carla-like flow).
- Forcing a resize/expose of the child after mapping.
- Running under Xvfb and under the real XWayland display.

### Workaround

Load the plug-in and use `Plug-in -> Parameters`. The generic parameter
panel is fully functional. Audio processing and `.sapl` project state work
without the editor.

### Next investigation

The likely remaining difference is in JUCE's X11 peer/event-loop startup
inside an already-mapped host window. Useful next steps are a source-level
JUCE trace of `JuceVST3Editor::attached()` and `LinuxComponentPeer::`
event dispatch, or comparing against a known-good JUCE VST3 host on the same
display. This is tracked separately from VST3 audio/state support and does
not block MIDI, JACK, or CLAP/LV2 work.