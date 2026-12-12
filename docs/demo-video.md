# Video plan (under 3 minutes)

Rules: YouTube, public, under 3:00, no third-party trademarks or copyrighted
music. Show the QNX target, not the host simulator: the dashboard says which
one it is in its top-left badge. Every number said aloud must be in
[results/target-facts.md](../results/target-facts.md) or the README.

| time | on screen | say (roughly) |
|---|---|---|
| 0:00–0:15 | dashboard in presenter mode (P): two spoons, the ordinary one spilling, Steady level | "This is Steady: the control system for a tremor-cancelling spoon, simulated end to end on QNX 8.0. An AI predicts the tremor, and the real-time OS makes sure a wrong, late or dead AI can never move the spoon." |
| 0:15–0:35 | tilt chart; spill counters; "AI predictor ✓" | "The servo is always 18 to 36 milliseconds behind the hand, so the spoon has to predict the tremor that far ahead. On this synthetic Parkinson-like tremor, the AI removes 93 percent, and the soup stays in the bowl." |
| 0:35–0:55 | drag the extra-delay slider to 10 ms, then 20 ms: the residual grows, spills start; back to 0 | "Prediction can only cancel a delay it knows. Add ten milliseconds the predictor doesn't know about, and the shake comes back. That is why the loop runs on a real-time OS." |
| 0:55–1:20 | terminal (ssh into the VM): `uname -a` (QNX 8.0.0), `pidin -P steady-ctl` (100f), `ls -l /dev/servo0`, `steady-ai -t` (four refusals) | "This is QNX 8.0 itself. The loop runs at priority 100 on its own core. The AI runs at 20, as its own unprivileged user with every ability dropped. It cannot open the servo, resize its slot, or climb above priority 63, where the whole safety chain lives." |
| 1:20–1:40 | AI fault: wild → status flips to "WFLC fallback ↺" in one cycle; back to normal | "If the AI's output is missing, late or out of range, the loop rejects it in the same 2-millisecond cycle and a classic filter takes over. If it is merely worse, a referee demotes it within about half a second." |
| 1:40–2:00 | kill -9 AI (button): fallback, then the AI is back; the event list shows the kernel's notice | "Kill it outright. The kernel tells the supervisor at once, with no heartbeat, and the AI is back within a second. The spoon keeps cancelling." |
| 2:00–2:25 | CPU hog button: deadlines hold; then loop priority 30: the loop stops, the watchdog centres the spoon, Steady's spill count climbs | "Now a runaway process fills the loop's own core. At priority 100 the loop doesn't care. Drop it to 30, below the runaway, and it stops dead: the watchdog centres the spoon, and the soup spills like an ordinary spoon. Priority, not spare CPU, is what keeps it on time." |
| 2:25–2:50 | README results table (real recordings) | "In simulation, on 240 wrist recordings from a public Parkinson's study, including healthy volunteers, Steady never added more than a fiftieth of a degree of motion to any of them. On real tremor the gains are modest: 40 percent on the strongest. Not a medical device, not tested on people. Open source, on GitHub." |

Before recording, restart the demo (`ssh root@$IP sh /data/steady/stop-demo.sh`,
then `run-demo.sh`), wait 30 s, and press "reset counters", so the counts on
screen start at zero. Set the loop priority back to 100 after the hog shot.
Close other heavy programs on the host, and keep the laptop from sleeping:
the VM shares its CPUs, and a host pause freezes the VM.

Record with the dashboard at 1280×720 or larger, dark theme (D). Use
`steady-cmd clip 0` (synthetic, strong) for the spill shots. Narrate in your
own voice (or a synthetic voice you have the rights to), with no music.
