# Harmonic Control

Harmonic Control is a Windows x64 audio effect with Harmonic and RMS Color modes. Harmonic mode offers the original routes and a ten-order engine with independent amplitudes, phases and EQ. The ten-order engine also includes selectable saturation and hysteresis, cross-band intermodulation, endogenous subharmonics, state coupling and final peak protection.

## Build

Use CMake 3.22 or newer and Visual Studio with Desktop development with C++. The default Windows build enables Visage Direct3D 11. CMake fetches JUCE 8.0.12 and the pinned Visage revision. Pass `-DJUCE_PATH=<checkout>` or `-DHC_VISAGE_SOURCE_DIR=<checkout>` to use matching local checkouts. Pass `-DHC_ENABLE_VISAGE=OFF` to build the JUCE editor alone.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Find the plug-in and standalone application under `build/HarmonicControl_artefacts/Release`. The Visage hardware test needs an interactive Windows session with a Direct3D adapter.

## Controls

In Harmonic mode, select **H1-H10** from the engine selector. The main deck exposes input and output, harmonic amount, H1–H3, Dry and Wet. **DSP Lab** opens the full signal-stage controls. Select a stage on the left or search by parameter name. The Harmonics page groups each order's amplitude, phase and EQ. The original harmonic routes and RMS Color retain their own Advanced controls.

See the [signal flow and parameter guide](docs/Signal-flow.md). The XML files in `presets/` are trial presets for the ten-order engine. Open the preset folder from the editor menu, copy the desired XML files there, then refresh the preset list.

Project sources are private. JUCE and Visage are obtained from their upstream repositories under their respective license terms. Inter font licensing is included beside the font files.
