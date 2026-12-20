# JUCE UI & Metering Catalog

Use the native JUCE 7/8 UI and display components below—styled via
`HardwareLookAndFeel` / `BasePluginEditor`—instead of hand-coding raw keyboards,
waveform renderers, range sliders, tables, or modal dialogs from scratch.

`juce::juce_audio_utils` is linked `PUBLIC` on `PluginUI` (`shared/CMakeLists.txt`)
and on `PassThrough` (`plugins/PassThrough/CMakeLists.txt`), making
`<juce_audio_utils/juce_audio_utils.h>` (and its transitive `juce_audio_formats`
and `juce_audio_devices` modules) immediately available to plugins that link
`PluginUI`. Include `<juce_gui_basics/juce_gui_basics.h>` for standard controls,
navigation, layouts, and browsers, and `<juce_audio_processors/juce_audio_processors.h>`
for `APVTS` attachments.

## 1. Audio & MIDI Displays (`juce_audio_utils`)

- **`juce::MidiKeyboardComponent` + `juce::MidiKeyboardState`**: Built-in playable
  on-screen keyboard with mouse/computer-keyboard input, velocity zones, and
  octave scrolling.
  - **Real-time rule (mandatory):** `juce::MidiKeyboardState` uses an internal
    `CriticalSection` lock across `noteOn`, `noteOff`, `allNotesOff`, `isNoteOn`,
    and `processNextMidiBuffer()`. **Never** call `MidiKeyboardState` methods or
    acquire its locks directly from `processBlock()`. Push UI keyboard events to
    the audio thread via a lock-free SPSC queue or atomics, and run
    `MidiKeyboardState::processNextMidiBuffer()` only on the message thread or
    through a lock-free bridge.
  - For compact fixed 3-octave (`C3`–`C6`) panels, `HardwareLookAndFeel::drawMiniKeyboard()`
    provides matching chassis styling (pair with message-thread interaction only).
- **`juce::AudioVisualiserComponent`**: Real-time oscilloscope / scrolling
  waveform display driven by `pushBuffer()`.
  - **Real-time rule (mandatory):** Never touch `AudioVisualiserComponent` or
    call `pushBuffer()` directly from `processBlock()` (it is a UI `Component`
    with editor-lifetime risks). Write audio samples into a processor-owned,
    preallocated lock-free SPSC FIFO (`juce::AbstractFifo`) on the audio thread
    and drain it into `pushBuffer()` on a UI `juce::Timer` (30–60 Hz).
  - For the shared amber phosphor bezel, `HardwareLookAndFeel::drawOscilloscope()`
    renders a message-thread sample snapshot (`-1.0f..1.0f`).
- **`juce::AudioThumbnail` + `juce::AudioThumbnailCache` + `juce::AudioFormatManager`**:
  Waveform overview renderer with zoom and scroll for sample players, granular
  synths, and IR loaders. Decode audio files and populate thumbnails off the
  audio thread (e.g. background loader or message thread).

## 2. Controls & Slider Modes (`juce_gui_basics`)

- **`juce::Slider`**: Reuse native slider styles instead of writing custom drag
  logic:
  - `juce::Slider::RotaryHorizontalVerticalDrag` (and `RotaryVerticalDrag`) for knobs.
  - `juce::Slider::LinearHorizontal` / `juce::Slider::LinearVertical` for faders.
  - `juce::Slider::TwoValueHorizontal` / `juce::Slider::TwoValueVertical` for min/max range sliders.
  - `juce::Slider::ThreeValueHorizontal` / `juce::Slider::ThreeValueVertical` for range + playhead sliders.
  - `juce::Slider::IncDecButtons` for octave, semitone, or discrete steppers.
  - Bind controls via `juce::AudioProcessorValueTreeState::SliderAttachment` when
    building custom panels on top of `BasePluginEditor` / `APVTS`.
- **`juce::ComboBox`** + `juce::AudioProcessorValueTreeState::ComboBoxAttachment`
  for mode, filter type, wave, and routing selectors.
- **`juce::ToggleButton` / `juce::TextButton`** +
  `juce::AudioProcessorValueTreeState::ButtonAttachment` for switches, bypasses,
  and latched toggles.

## 3. Navigation, Popups & Browsers (`juce_gui_basics`)

- **`juce::TabbedComponent` / `juce::TabbedButtonBar`**: Multi-page plugin
  layouts (e.g., `Synth | FX | Mod Matrix`).
- **`juce::Viewport`**: Scrollable containers for large modulation matrices,
  step rows, or preset lists.
- **`juce::CallOutBox`**: Contextual popup panels anchored to a button or
  control.
- **`juce::FileChooser` (async `launchAsync`) & `juce::FileBrowserComponent`**:
  Native preset, sample, and impulse-response loading. Keep the `FileChooser`
  instance alive (e.g. `std::unique_ptr<juce::FileChooser>` member) until the
  `launchAsync` callback finishes; never use blocking modal loops.
- **`juce::TableListBox`** (with `juce::TableListBoxModel`) & **`juce::TreeView`**
  (with `juce::TreeViewItem`): Structured preset managers and step/modulation tables.

## 4. Layout & Vector Assets (`juce_gui_basics`)

- **`juce::FlexBox` & `juce::Grid`**: Responsive layout engines to avoid brittle
  hardcoded pixel math where appropriate.
- **`juce::Drawable`** (`juce::Drawable::createFromImageData`): Crisp SVG vector
  icons and logos that scale cleanly on HiDPI displays.

## 5. UI Threading & Metering Accuracy Rules (Mandatory)

- **Message-thread updates only:** All UI repaints and meter ballistics MUST run
  on the Message Thread via `juce::Timer` at **30–60 Hz**. `BasePluginEditor`
  already runs `startTimerHz(30)` and invokes the virtual `refreshMeters()` hook;
  override `refreshMeters()` when adding meters to a `BasePluginEditor` subclass.
- **No UI calls on the audio thread:** Never call `repaint()`, any `Component`
  method, or any `LookAndFeel` method from `processBlock()`.
- **Lock-free audio-to-UI transport:**
  - Transfer scalar peak, RMS, and VU levels via `std::atomic<float>` using
    `std::memory_order_relaxed`.
  - Transfer waveform, oscilloscope, and spectrum streams via a preallocated
    bounded SPSC ring buffer (`juce::AbstractFifo` + fixed storage).
- **Accurate calibration & bounds clamping:**
  - Convert linear amplitude to decibels with `juce::Decibels::gainToDecibels`
    (with an explicit floor, e.g. `-100.0f` dB, to avoid `-inf` propagation).
  - Clamp visual needle/bar values (e.g. `juce::jlimit`) so meters never freeze,
    go NaN, or draw outside their bezel.
  - Note: `HardwareLookAndFeel::drawVUMeter()` expects linear mechanical travel
    with `0.0f` = rest, `1.0f` = `+3 VU`, and `0 VU` at `10^(-3/20)` (~`0.7079f`).
    `HardwareLookAndFeel::drawLevelCell()` renders a recessed lamp + label + level bar.

See [real-time safety rules](realtime-safety-rules.md) and the
[JUCE DSP catalog](juce-dsp-catalog.md).
