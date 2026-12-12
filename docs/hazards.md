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
| 1 | the spoon tilts the wrong way or too far | the AI's prediction is wrong, frozen, late, NaN or out of range | spilled food; food or a hot liquid on the user | invalid, stale and frozen outputs rejected in the same 2 ms cycle; the referee scores the AI where it acts and demotes it within about 0.5 s if it is worse than the classic filter; the do-no-harm gate stops cancelling when it would not clearly help; command clamped to ±15° and 600°/s (`core/ctl.c`, `core/trust.c`) | the envelope is chosen from the evaluation data (the largest tremor peaks at 13.9°), not from a clinical requirement |
| 2 | the spoon holds a stale tilt | the control loop crashes or hangs | as 1 | the servo's 50 ms watchdog centres the spoon; the supervisor hears of the death from the kernel and restarts the loop (`qnx/servo-sim`, `qnx/steady-guard`) | the watchdog runs on the same CPU and OS as the loop; a real device needs an independent hardware watchdog in the servo or a separate microcontroller |
| 3 | the spoon stops cancelling abruptly | the gate closes or the AI is withdrawn | a jolt that spills | when it stops cancelling, the loop ramps the command back to zero at 60°/s | the watchdog's centring (hazard 2) is still a step, limited only by the servo's own speed |
| 4 | the loop is late | CPU load, a misbehaving process | worse cancellation (2·sin(π·f·δ) of the tremor remains) | the loop, sensor, servo and supervisor run above priority 63, where no unprivileged process can reach; the loop has its own CPU; every cycle's timing is measured against the instant the sample was due (`common/steady_config.h`, `results/target-facts.md`) | measured in a VM, not on target hardware |
| 5 | the AI drives the servo directly | a bug or compromise in the AI process | as 1 | `/dev/servo0` is root-only (0600); the AI runs as its own uid with every ability denied and locked; its slot is sealed; shared memory not owned by root is refused (`qnx/steady-ai`, `qnx/lib/steady_qnx.c`, `tests/isolation-test.sh`) | — |
| 6 | the sensor reports wrong motion | a stuck, noisy or biased gyro | wrong cancellation | NaN and range checks; bias is removed by the front end's high-pass; a silent sensor is reported after 100 ms and the watchdog centres the spoon | no plausibility check against a second sensor; a sensor stuck at a plausible value is caught only indirectly (the gate closes as prediction error rises) |
| 7 | someone changes the settings | access to the operator tool | any of the above | `/steady_cmd` is writable by root only (`tests/isolation-test.sh`) | the demo controls (fault injection, lowering the loop's priority) must not exist on a device |
| 8 | someone reaches the device over the network | the telemetry port (TCP 7400) | data exposure, denial of service | the port is read-only; the host bridge accepts only an allow-list of commands | no authentication or encryption; a real device should have no open port, or an authenticated one |

## Hazards this prototype does not address

| hazard | what a real device needs |
|---|---|
| the spoon moves while it is in the user's mouth | detect "in the mouth" (or a deliberate slow approach) and lock the bowl; limit force |
| deliberate tilting (pouring, scraping a plate) | the front end passes slow voluntary motion (below about 2 Hz) through, but this needs validation with users |
| hot food | spills of hot liquid can scald; spill reduction must be validated with real liquids, not a tilt model |
| reaction torque and mechanics | the servo pushes back on the hand; backlash, resonance and the load of the food are not modelled; pinch points |
| battery | IEC 62133-2 (lithium cells), charging, thermal runaway |
| cleaning | the bowl must detach and survive washing; the electronics must be sealed |
| materials in the mouth | biocompatibility, ISO 10993-1 |
| electrical safety and EMC | IEC 60601-1, IEC 60601-1-2; home use: IEC 60601-1-11 |
| usability | IEC 62366-1 (for example, users with cognitive impairment, low vision) |
| software lifecycle | IEC 62304 (see below) |

## Regulatory context

A real tremor-stabilising utensil would be a medical device. In the US,
assistive eating utensils are Class I and generally exempt from premarket
notification (21 CFR 890.5050); in the EU it would likely be Class I. Its
software would still be expected to follow IEC 62304, probably as safety
class A or B. QNX offers safety-certified variants (QNX OS for Safety, IEC
62304 Class C); this prototype runs standard QNX SDP 8.0, and a certified OS
does not make the device's own software compliant.

What Steady's design contributes is the split: the safety-critical software
item (the loop, the servo interface, the watchdog and the supervisor) is
small, has no heap and no file or console I/O, and does not depend on the
AI being right. The AI stays outside that boundary as an unprivileged
process the loop can ignore at any time.
