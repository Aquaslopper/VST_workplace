AUFGABE: Erstelle ein neues Plugin <PluginName> auf dem Niveau der
Hall-of-Fame-Plugins (archive) dieses Repos (J8X / Keks / R6Synth). Arbeite die
Schritte unten STRICT SEQUENTIELL ab. Ein Schritt gilt erst als fertig,
wenn seine Abnahmekriterien erfüllt und im Repo nachprüfbar sind.
Wenn ein Kriterium nicht erfüllt ist: STOPPEN, zum betreffenden Schritt
zurück, Ursache beheben. Niemals kaschieren — keine Wrapper um fremde
Implementierungen, keine aufgeweichten Tests, keine Erfindungen ohne
Begründungs-Tag ([DESIGN] + Record-Eintrag), keine Behauptung von
Validierung, die nicht gelaufen ist.

PFLICHTLEKTÜRE VOR JEDER CODEZEILE: AGENTS.md, docs/DSP_RULES.md,
docs/audio-safety.md, docs/parameter-rules.md, docs/realtime-safety-rules.md,
docs/juce-ui-catalog.md, docs/synth-and-osc-blueprint.md,
docs/agent-workflow.md — plus die zwei nächsten Hall-of-Fame-Plugins als
Vergleichsmaßstab. Lege eine Feature-Matrix (Plugin vs. Exemplare) an.

SCHRITT 0 — Vergleichsmaßstab
  Feature-Matrix pro Bereich (DSP-Tiefe, Parameter, UI-Flächen, Tests,
  Safety-Mechanismen) gegen die Exemplare. Was die Exemplare haben und
  <PluginName> nicht hat, ist eine explizite Design-Entscheidung im
  Design-Note — kein Versehen.

SCHRITT 1 — Design-Note VOR jedem DSP-.cpp (docs/<name>-design.md)
  Algorithmus, State, Signalfluss mit Gain-Staging, RT-Safety-Argument
  (keine Allokation/Locks/I/O in processBlock), Testplan, bekannte
  Grenzen. Kein DSP-Code, bevor das Note steht.

SCHRITT 2 — Parameter-Record (parameter-rules §7, pro Parameter)
  ID (gefroren), Name/Einheit, Typ, Range + Step, Default + Basis,
  Mapping (linear / Power-Skew mit EINEM interior Centre / symmetrisches
  Skew + Begründung), DSP-Bedeutung inkl. Neutralpunkt-Exaktheit,
  Smoothing/Crossfade, State-Impact.
  Abnahme: Skew-Centren sind strikt interior; convertFrom0to1 wird bei
  0 / 0.25 / 0.5 / 0.75 / 1 ausgedruckt und im Note abgelegt; Neutrals
  (0, Bypass, Mix-0) sind per Branch exakt, nicht per Faltung.

SCHRITT 3 — DSP-Kern mit Safety pro Loop
  JUCE-dsp-Primitive. Jede Rückkopplung in kanonischer Reihenfolge:
  Lesen -> In-Loop-DC-Blocker (10-20 Hz) -> Dämpfung -> Soft-Clamp auf
  das Feedback-PRODUKT (tanh) -> Schreiben. Pro Loop im Note belegen:
  maximaler Feedback-Faktor, effektive Loop-Gain < 1 (inkl. |tanh'|<=1),
  jeder State-Write geclampt/finite-geprüft, Zerfall (Effekt) bzw.
  begrenzte Anregung (Instrument). Filter: Cutoff nach JEDER Modulation
  auf <= 0.45 * SR_os geclampt, Poisoned-State-Reset. Oversampling +
  Bandbegrenzung (Dezimierung) dort, wo Diskontinuitäten entstehen.
  Finaler Guard: finite + Clamp [-2.0, +2.0] als letztes Netz, keine
  versteckte Limiter/Makeup-Logik.

SCHRITT 4 — Balance- & Mapping-Gesetze
  Jedes Mix-Gesetz im Note definieren (trocken/wet-Ende exakt, Pan-Regel
  benennen, Width-Anker 0/100/200 %, Drive-0 exakt linear, kein
  Pegelsprung beim Drehen). Kein Knopf darf bei 0 "ungefähr neutral"
  sein, wenn Neutral per Definition exakt ist.

SCHRITT 5 — Knopf-für-Knopf-Beweis
  Skript-Audit: erstellt == gelesen == im DSP verwendet == im Editor
  platziert (keine Duplikate, keine Toten). Headless-Sensitivitätstest:
  jeder steuerbare Pfad verändert das gerendete Signal messbar
  (Diff-RMS bzw. Goertzel/Tail-Messung), Extrema endlich+begrenzt,
  Neutrals exakt. Ein Smoother, der nie advanced wird, ist ein Fehler.

SCHRITT 6 — Eigene UI
  Eigene Datei <PluginName>LookAndFeel.{h,cpp}: Panel, Header,
  Module, Drehregler, Bank, Tastatur, Scope, ADSR, Lampen, Meter —
  ALLES selbst gezeichnet. Verboten: delegierende Wrapper um
  HardwareLookAndFeel/PianoLookAndFeel (das ist Reward-Hacking).
  Geometrie (Bank-Pads, Keyzaun) aus EINER Quelle für Zeichnung UND
  Hit-Test. Kontextmenü (Rechtsklick: Host-Items + Reset to Default)
  und Doppelklick-Reset funktionieren auf jedem Knopf; Labels passen.

SCHRITT 7 — Feindliche Tests (nie Assertions aufweichen)
  Fuzz: Parameter-Automation, MIDI inkl. Bend/Wheel/Pressure/CC123,
  State-Churn, Prepare/Reset/Layout-Churn, SR 8k-192k, Block 1-2048,
  Stealing, hostile Blocks/State-Bytes, Longrun an Extremen.
  ASan+UBSan. Fällt ein Test: DSP fixen ODER Test-Design mit DSP-
  Begründung korrigieren (z.B. falsche Erwartungsfrequenz) — Schwelle
  senken ist verboten.

SCHRITT 8 — Kompilieren & ehrliche Validierungsmatrix
  Processor+Editor gegen ECHTE JUCE-/shared-Header mit -Wall -Wextra
  (0 Warnungen) + Headless-Harness grün. Im PR exakt auflisten:
  gelaufen (Harness, Object-Compile) vs. nicht gelaufen (Windows-
  CMake-VST3-Build, pluginval, CPU, Listening, DAW-Langtests).
  Nicht gelaufen != erledigt; niemals als erledigt behaupten.
  Harness-Grün beweist weder GUI noch Sound.

SCHRITT 9 — PR & Release-Disziplin
  Ein PR = eine Sache. Design-Note + Grenzen im PR-Text. Danach:
  stundenlange DAW-Tests mit Sicherheitsprüfungen und tiefe
  Security-Modernisierungs-Prompts (docs/PluginModernizePrompt.md).
  Release erst nach diesen Tests — ein ungetestetes Plugin geht nicht
  an die Öffentlichkeit (siehe Echoecho). Hall of Fame ist ein
  Release-Status mit DAW-Nachweis, kein Code-Status.

VERBOTEN (sofortiger Neustart des Schrittes):
  - Wrapper-LookAndFeel, die an Shared-Klassen delegieren
  - "Grün" als Qualitätsbeweis ohne Vergleichsmatrix
  - Schwellen/Tests lockern, um grün zu werden
  - Parameter erfinden ohne Basis-Tag und Record-Eintrag
  - State-brechende Änderungen ohne Versionsbump + Migration + Test
  - Validierung behaupten, die nicht stattgefunden hat
