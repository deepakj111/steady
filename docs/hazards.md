# Hazards: what Steady controls, and what a real device would still need

Steady is a research prototype with simulated hardware. This page is a
starting point in the style of an ISO 14971 hazard analysis, not one. It
lists the hazards a real tremor-stabilising utensil would have, the controls
this prototype has for the software-related ones, and the gaps.

Not tested on people. Every efficacy number in this repository comes from
simulation.

## Hazards with a control in this prototype

| # | hazard | cause | possible harm | control in Steady (where) | remaining gap |
|---|---|---|---|---|---|
| 1 | the spoon tilts the wrong way or too far | the AI's prediction is wrong, frozen, late, NaN or out of range | spilled food; food or a hot liquid on the user | invalid, stale and frozen outputs rejected in the same 2 ms cycle; an AI far from a classic filter with a good record is dropped in the same cycle (an inverted AI: within 14 ms); the referee scores the AI where it acts and demotes it within about 0.5 s if it is worse than the classic filter; the do-no-harm gate stops cancelling when it would not clearly help; command clamped to ±15° and 600°/s (`core/ctl.c`, `core/trust.c`) | an in-range prediction that is only somewhat wrong, or wrong while the classic filter itself has no good record, still moves the spoon until the referee demotes it (about 0.5 s), bounded only by ±15° and 600°/s; ±15° alone is 2.6 times the 5.7° spill angle, so the envelope limits harm but cannot prevent it. A device should bound the command relative to the measured tremor and derive its limits from a task analysis; Steady's ±15° comes from the largest tremor in the evaluation data (13.9°) |
| 2 | the spoon holds a stale tilt | the control loop crashes or hangs | as 1 | the servo's 50 ms watchdog centres the spoon; the supervisor hears of the death from the kernel and restarts the loop (`qnx/servo-sim`, `qnx/steady-guard`) | the watchdog runs on the same CPU and OS as the loop; a real device needs an independent hardware watchdog. Its centring is a step at the servo's full speed near the face; a real hobby servo that loses its signal goes limp or holds instead. A device should specify its failsafe (hold, then a slow ramp to level; lock near the mouth) |
| 3 | the spoon stops cancelling abruptly | the gate closes, cancelling is switched off, or the sensor fails | a jolt that spills | whenever cancelling stops, the loop ramps the command back to level at 60°/s, at most 0.25 s from ±15° (`core/ctl.c`, tested in `tests/test_core.c`) | handing over between the AI and the classic filter is not ramped (both are cancelling); the watchdog's centring (hazard 2) is still a step |
| 4 | the command reaches the servo late | CPU load, a misbehaving process; on hardware, bus and servo latency | worse cancellation: 2·sin(π·f·δ) of the tremor remains, and beyond δ ≈ 1/(6f) (28 ms at 6 Hz) cancelling *adds* tremor | the loop, sensor, servo and supervisor run above priority 63, where no unprivileged process can reach; the loop has a CPU of its own; every cycle's timing is measured against the instant the sample was due (`common/steady_config.h`, `results/target-facts.md`) | measured in a VM, not on hardware. The gate scores the prediction, not the bowl, so it cannot see a delay it does not know about: in simulation, 40 ms of unknown delay made 15 of 68 real recordings worse. Bus and servo latency must be measured and fed to the look-ahead, and a device should measure the result (a bowl IMU or servo position feedback) and stand down on it |
| 5 | the AI drives the servo directly | a bug or compromise in the AI process | as 1 | `/dev/servo0` is root-only (0600); the AI runs as its own uid with every ability denied and locked; its slot is sealed; shared memory not owned by root is refused (`qnx/steady-ai`, `qnx/lib/steady_qnx.c`, `target/tests/isolation-test.sh`) | checked 12 ways in a VM (`results/isolation-test.txt`), not penetration-tested; the AI is also limited to 64 MB, 4 threads and 4 processes. Through its slot it still proposes in-range predictions (hazard 1), and as an unprivileged user it could open network ports (hazard 8) |
| 6 | the sensor reports wrong motion | a stuck, noisy or biased gyro | wrong cancellation | NaN and range checks; bias is removed by the front end's high-pass; a silent sensor is reported after 100 ms and the watchdog centres the spoon | no plausibility check against a second sensor; a sensor stuck at a plausible value is caught only indirectly (the gate closes as prediction error rises). If the sensor process itself restarts, the others do not resubscribe: the watchdog centres the spoon and the demo must be restarted |
| 7 | someone changes the settings | access to the operator tool | any of the above | `/steady_cmd` is writable by root only (`target/tests/isolation-test.sh`) | the demo controls (fault injection, lowering the loop's priority) must not exist on a device |
| 8 | someone reaches the device over the network | the telemetry port (TCP 7400) | data exposure, denial of service | the port is read-only; the host bridge accepts only an allow-list of commands, relays only well-formed telemetry, and the dashboard escapes every string it shows | no authentication or encryption, and any local process that binds the port first (the AI included) could feed the dashboard false telemetry; a real device should have no open port, or an authenticated one (IEC 81001-5-1; in the US, FDA section 524B for a connected device) |

## Hazards this prototype does not address

| hazard | what a real device needs |
|---|---|
| the spoon moves while it is in the user's mouth | detect "in the mouth" (or a deliberate slow approach) and lock the bowl; limit force. Intention tremor can grow near the mouth |
| swallowing difficulty | dysphagia and aspiration are common in Parkinson's: bowl size and food delivery need clinical input |
| a detachable bowl or small parts | choking hazard: retention and pull-off tests |
| deliberate tilting (pouring, scraping a plate) | the front end passes slow voluntary motion (below about 2 Hz) through, but this needs validation with users |
| the spoon is put down or dropped | detect that the hand has let go, and stop moving |
| hot food | spills of hot liquid can scald; spill reduction must be validated with real liquids, not a tilt model |
| reaction torque and mechanics | the servo pushes back on the hand, and through the handle's gyro that can feed back into an oscillation; backlash, resonance and the load of the food are not modelled; pinch points |
| surface temperature | motor and battery surfaces in the hand (IEC 60601-1, clause 11) |
| active implants | motor magnets and charging coils near deep brain stimulation systems |
| battery | IEC 62133-2 (lithium cells), charging, thermal runaway; a flat battery in the middle of a meal |
| over-reliance | a user who trusts the spoon with food it cannot keep level (use error) |
| cleaning | the bowl must detach and survive washing; the electronics must be sealed |
| materials in the mouth | biocompatibility (ISO 10993-1) and food-contact materials (21 CFR 174–186 in the US; Regulation (EC) 1935/2004 in the EU) |
| electrical safety and EMC | IEC 60601-1, IEC 60601-1-2; home use: IEC 60601-1-11 |
| usability | IEC 62366-1, with formative and summative studies (for example, users with cognitive impairment or low vision) |
| software lifecycle | IEC 62304 (see below) |

## Regulatory context

A real tremor-stabilising utensil would be a medical device. In the US,
assistive eating utensils are Class I and exempt from premarket notification
(21 CFR 890.5050), subject to the limitations in 21 CFR 890.9; in the EU it
would likely be Class I, which still needs technical documentation, a
clinical evaluation and post-market surveillance. IEC 62304 is the
FDA-recognised standard for medical device software and the usual route to
the EU's software requirements; this software would probably be safety class
B, since a wrong movement or a scald could cause a non-serious injury. A
model that adapts to each user after release would, in the US, need a
predetermined change control plan. QNX offers safety-certified variants (QNX
OS for Safety, IEC 62304 Class C); this prototype runs standard QNX SDP 8.0,
and a certified OS does not make the device's own software compliant.

What Steady's design contributes is the split: the safety-critical software
item (the loop, the servo interface, the watchdog and the supervisor) is
small, has no heap and no file or console I/O, and does not depend on the
AI being right. The AI stays outside that boundary as an unprivileged
process the loop can ignore at any time.

## Before anyone uses it

Beyond the hazards above, a path to a device runs through user research with
people with essential tremor and Parkinson's and with occupational
therapists (weight, noise, grip, how it looks at the table); bench tests
with real servos, food and hot liquids; and a clinical investigation (ISO
14155) with validated outcome measures, such as the spoon items of tremor
rating scales and accelerometry at the spoon.
