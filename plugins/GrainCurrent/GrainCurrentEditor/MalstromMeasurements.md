# Malström front-panel measurements

## Reference and measurements

- [Reason Studios Malström front panel](https://www.reasonstudios.com/devices/malstrom) — front-on product image, measured on a **500 × 182 px** search thumbnail. These are approximate image coordinates, not measurements of Reason's window, hitboxes, or DPI.
- [Reason 13 Malström manual](https://docs.reasonstudios.com/reason13/malstrom-synthesizer) — used for control roles and signal flow. No Reason panel artwork, samples, wavetables, or patches are distributed with this plugin.

| What was measured on the reference | Approximate image measurement | Design decision in Grain Current |
| --- | --- | --- |
| Entire rack face | 500 × 182; 2.75:1 | Use a taller **1220 × 755** default editor. Editable text readouts, full ADSR faders, and a playable keyboard take priority over rack proportions. |
| Paired oscillator strips | x≈153–326, y≈55–173; each strip ≈173 × 58 | Keep two matching strips stacked, with **42%** of working width given to the source column. The table and Index sit left of the faders on both lanes. |
| Index track and amp envelope separation | Index ≈38 px wide; ADSR covers ≈75 px of the source strip | Use one wide horizontal Index per source, separate from four vertical ADSR faders. Motion and Shift stay together below Index. |
| Both modulation sections | x≈153–394, y≈4–52; offset side by side | Stack both modulators in the center column, in the same A/B order as the sources, with curve, target, clock and run mode above their related depth knobs. |
| Waveshaper/filter + common envelope region | Roughly x≈330–484 with triangular routing around the modules | Give filters, common envelope, routing and output their own right-hand column. Text selectors describe direct signal paths; no imitation of Reason's patch arrows or faceplate. |

Coordinates are measured from the upper-left of the thumbnail. Module boundaries are approximate; the source does not establish control hit targets or physical dimensions. The layout decisions are proposals for Grain Current, not claims of pixel parity with Reason.
