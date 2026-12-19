# AUDIT

## 1. YOU DIDN'T COPY A DESIGN. YOU COPIED A LAYOUT DIAGRAM.

The Jupiter-8 has **massive, chunky, tactile, physical knobs** that are roughly **40-50px in diameter** in a UI this size. Your knobs are **12-15px pixel circles**. They look like checkboxes that gave up on life. You shrank every single control to the point where it's not just ugly it's **functionally unusable**. No human hand (or mouse) is going to comfortably grab those. You've essentially built a plugin that **looks like a spreadsheet** with a skin condition.

## 2. THE KNOBS A DISGRACE

Look at the top image. The VCO knobs have **dimensional shading, indicator lines, tick marks around the circumference**, and they read as **physical objects**. Your knobs are **flat grey circles with a tiny line**. They have no depth, no shadow, no tick marks, no material quality. They look like something from a 2003 free VST made in Java. If someone glanced at your plugin for 0.5 seconds, they would think it's a **stock DAW plugin from 2009**, not a Jupiter-8 homage.

## 3. THE BUTTONS NOT "SMALL." NON-EXISTENT.

You have **four tiny colored squares** at the top that are supposed to replace what are **prominent, chunky, lit function buttons** on the real Jupiter-8. Those buttons on the original are **major visual landmarks** they're square, they have visible text, they have LED indicators, and they are **the first thing your eye lands on**. Yours look like a **Minecraft pixel** got lost on the panel. This is the single most embarrassing part of the whole UI.

## 4. TYPOGRAPHY YOU'RE TYPING IN WHISPERS

The Jupiter-8 uses a **bold, condensed, industrial sans-serif** with **generous sizing** and **high contrast** white or light text on dark backgrounds, small caps for section labels. Your text is **tiny, thin, inconsistently sized**, and in some places **nearly illegible at 100% zoom**. The labels under the faders are barely readable. You have **no typographic hierarchy** everything shouts at the same volume, which is to say, nothing is heard. Section titles like "VCO MODULATOR" on the original are **clearly delineated with bold orange headers and thick borders**. Yours are orange bars that look like a UI theme from Windows XP.

## 5. THE FADERS WRONG SHAPE, WRONG PROPORTIONS

The Jupiter-8 faders are **long travel paths with visible tick marks, arrow indicators, and fader caps that have realistic shadow and grip texture**. Your faders are **thin grey lines with tiny rectangles** they look like placeholder graphics you forgot to replace. The fader travel distance on the original gives you **fine control and visual clarity**. Yours are cramped and give you **no sense of value position at a glance**.

## 6. THE KEYBOARD FLAT, WRONG PROPORTIONS, NO DEPTH

The Jupiter-8 keyboard has **visible 3D key edges, black key depth, subtle shadows between keys, and realistic white key shading**. Your keyboard is **dead flat with wrong key widths** your black keys are too thin and your white keys have no 3D edge. It looks like **a piano roll in a DAW**, not a synth's keybed. The original keyboard has **4 octaves visible with correct proportions to the rest of the panel**. Your keyboard is **oversized relative to the tiny controls above it** the proportions of the whole instrument are **wrong**. On the real Jupiter-8, the control panel and keyboard feel like they belong to the same object. On yours, the keyboard looks like it was **pasted on from a different project**.

## 7. COLOR PALETTE WRONG SHADING, WRONG MATERIAL

The Jupiter-8 has a **warm dark grey-brown metallic panel** with **cream/off-white accents on the lower chassis** and **saturated colored buttons**. Your grey is **too blue, too flat, too digital**. There is no sense of **metal, paint, or physical material**. The top image reads as a **physical instrument photographed in 3D**. Yours reads as a **colored div in HTML**.

## 8. MISSING CRITICAL DETAILS

The original has:
- **Tick marks around every knob** yours has none
- **Arrow indicators above fader slots** (small triangles) yours has none
- **LED indicators** for active states yours has almost none
- **Section borders and dividers** yours has very weak separation
- **VCF slope selector** is a distinctive physical toggle yours is a tiny knob
- **The "32 16 8 4" range selector** is a prominent rotary switch on the original yours is a tiny knob
- **The colored assign mode buttons (MONO/UNI/POLY)** are iconic on the Jupiter-8 yours are **two tiny orange squares** that look like decorative dots

## 9. YOUR MIDI IS BROKEN AND YOUR SOUND IS CLIPPING

**fixing a broken MIDI implementation and an audio path that clips at obscene levels is not a design problem it's a "you haven't finished the product" problem.** If your synth blasts past 0dB out of the gate, you don't have gain staging. You don't have a proper VCA model. Your oscillator summing has no headroom management. And if MIDI doesn't work right, you don't have a synth you have a **GUI with a noise generator**. **This is the foundation.** You're obsessing over pixel-shading a panel when your engine is on fire. Stop. Fix the sound engine and MIDI FIRST.

## 10. THE MASTER BOTTOM SECTION WHY DOES IT EXIST LIKE THIS?

Your bottom row (PORTAMENTO, BEND, ASSIGN, ARPEGGIO, CHORUS, MASTER, MODULATION) is a row of **label text with one or two tiny knobs underneath each**. It looks like a **wireframe someone forgot to mock up**. On the Jupiter-8, the arpeggio section is **a major feature with dedicated buttons, range selectors, and mode switches**. Yours has a single knob and some tiny labels. This section is an **afterthought** and it looks like one.

---

## THE HARD TRUTH

You looked at a Jupiter-8 and reduced it to its **topology** (signal flow layout) but captured **none of its design language**. The Jupiter-8's UI is iconic because of:
1. **Generous, chunky, physical control sizing**
2. **Rich material and depth rendering**
3. **Bold, legible, industrial typography**
4. **Strong visual hierarchy via color, size, and spacing**
5. **Signature colored button groups**

You have **zero** of these five things.



You are not close. But now you know exactly how far. **Go build it.**

---

## Implementation follow-up

The current Jupiter-8 implementation addresses the ten findings above:

1. **Control scale:** the fixed panel is now 1960 × 620, with ~40 px knob faces and longer fader paths.
2. **Knob material:** rotary controls use shaded, fluted metal/resin faces, cast shadows, indicator lines, and perimeter ticks.
3. **Function buttons:** Assign, Arpeggio Range, and Arpeggio Mode are working, host-automatable latch banks with state LEDs; they are not decorative paint.
4. **Typography:** section tabs and names use larger, bold, high-contrast type with horizontal fitting for narrow controls.
5. **Faders:** travel is longer, slots are recessed, caps are bevelled and shadowed, with tick marks and value-position arrows.
6. **Keyboard:** the keybed shows four octaves (C2–C6), shaded key lips, wider/deeper black keys, and supports mouse note input.
7. **Palette/material:** the panel uses a warm charcoal-brown brushed-metal texture, gradients, seams, and chassis framing.
8. **Hardware detail:** rotary range controls and the VCF slope lever are distinct; feedback-dependent DSP is saturated in-loop and output is sanitized/clamped at ±2.0.
9. **MIDI/headroom:** MIDI velocity now affects amplitude, note-off/arp transitions release voices, the clickable keyboard uses a bounded lock-free event queue, the default patch is tested below full scale, and every output path has the required hard guard.
10. **Lower controls:** Portamento, Bend, Assign, Arpeggio, Chorus, Master, Modulation, and the separate Bender/FX bays now have functional, parameter-bound controls.

Manual ASan/UBSan coverage lives in `tools/headless-test/plugins/Jupiter8/tests.cpp`. The GUI files also pass JUCE-header syntax checks; full VST3/pluginval validation remains a CI task.
