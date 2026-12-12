# Video plan (under 3 minutes)

Rules: YouTube, under 3:00, no third-party trademarks or copyrighted music.
Show the QNX target, not the host simulator. The dashboard says which one it
is in its top-left badge.

| time | on screen | say (roughly) |
|---|---|---|
| 0:00–0:15 | dashboard in presenter mode (P): two spoons, the ordinary one spilling | "People with tremor spill. A spoon can cancel tremor, if it moves before the hand does." |
| 0:15–0:40 | tilt chart; spills/min 400 → 0; "AI predictor ✓" | "Steady runs entirely on QNX 8.0. An AI predicts the tremor 20 ms ahead, because that's how long the servo takes." |
| 0:40–1:00 | drag the extra-delay slider to 10 ms, then 20 ms: residual grows | "Prediction cancels a delay it knows about. Unknown jitter it can't. That's why the loop runs on a real-time OS." |
| 1:00–1:25 | terminal (ssh into the VM): `uname -a` (QNX 8.0.0), `pidin -p steady-ctl`, `ls -l /dev/servo0`, `steady-ai -t` (both refused) | "This is QNX 8.0 itself. The loop runs at priority 60. The AI runs at 20, as an unprivileged user with every ability dropped. It cannot open the servo, or even resize its own slot." |
| 1:25–1:50 | AI fault: wild → status flips to "WFLC fallback ↺" in one cycle; back to normal | "If the AI says something absurd, the loop rejects it in the same 2 milliseconds and a classic filter takes over." |
| 1:50–2:15 | kill -9 AI (button): fallback, then the AI is back; event list shows the kernel's notice | "Kill it outright. The kernel tells the supervisor at once, with no heartbeat. The spoon never stops cancelling." |
| 2:15–2:40 | CPU hog: timing histogram and "deadlines missed, last 10 s" stay put; then loop priority 30 → misses and spills | "Every core is 90% busy and the deadlines hold. Drop the loop below the hog, and they don't." |
| 2:40–2:55 | README results table (real patients: 0 of 68 made worse) | "On real patients' recordings, it removes a third of strong tremor and made no recording more than 5% worse. Open source, on GitHub." |

Before recording, restart the demo (`ssh root@$IP sh /data/steady/stop-demo.sh`,
then `run-demo.sh`) and press "reset counters", so the counts on screen start
at zero. Close other heavy programs on the host: the VM shares its CPUs.

Record with the dashboard at 1280×720 or larger, dark theme (D). Use
`steady-cmd clip 0` (synthetic, strong) for the spill shots. Narrate in your
own voice, with no music.
