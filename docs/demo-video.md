# Demo video (2:34)

Rules: YouTube, public, under 3:00, shows the project working, no
third-party trademarks, logos or web pages, no copyrighted music. Every
number said or shown is in the README, [docs/evaluation.md](evaluation.md)
or [results/target-facts.md](../results/target-facts.md).

How it was made: every dashboard and terminal shot comes from the QNX 8.0
target in QEMU. For the dashboard, the bridge's telemetry was captured from
the running target while the planned buttons were pressed through the
bridge, at the planned times, every response kept. The unchanged dashboard
page was then fed that capture and rendered frame by frame at 1080p, 30
fps, with a drawn pointer showing each press: the host's pauses (below)
cannot freeze the video, and nothing on screen is invented. Lines the
host's network held back are placed at the time QNX stamped them. The terminal shots replay real output captured from the
target over ssh, at the times it arrived; only the typing is animated. The
boot is the VM's serial console, timestamped as it booted (about 3.5 s from
the BIOS banner to "Startup complete"). Narration is a synthetic voice
(Kokoro TTS, an Apache-2.0 model), with burned-in captions. No music.

| time | on screen | said |
|---|---|---|
| 0:00 | dashboard, live: the ordinary spoon spilling, Steady level; title card | "Millions of people live with a hand tremor. For many, a spoonful of soup ends up on the table. This is Steady: the control system for a tremor-cancelling spoon, running on QNX 8.0. An AI predicts the tremor. The real-time OS makes sure a wrong, late or dead AI never gets to move the spoon." |
| 0:20 | serial console: QNX booting in real time; then `uname -a` and `pidin` priorities | "Here is QNX 8.0 booting in a virtual machine. The sensor, the control loop and the servo run at priority 100 and above. The AI runs at 20, as its own user, with every ability dropped." |
| 0:35 | dashboard: look-ahead, "tremor removed", spills per minute | "A cheap servo is always 18 to 36 milliseconds behind the hand, so the spoon must predict the tremor that far ahead. On this synthetic test tremor, the AI removes over 90 percent, and the soup stays in the bowl." |
| 0:49 | extra-delay slider to 20 ms, then 40 ms, then back to 0 | "Add 20 milliseconds of delay the loop doesn't know about, and much of that is gone. Add 40, and nothing is left. Timing is the whole game." |
| 1:03 | terminal: `steady-ai -t`, four refusals | "Can the AI cheat? It cannot open the servo, resize its slot, raise itself to priority 64, or change the settings. The kernel refuses all four." |
| 1:15 | AI fault "wild" (WFLC takes over: out of range), "normal", "invert" (AI disagrees with WFLC), "normal" | "If the AI's answer is out of range, late or missing, the loop drops it in the same 2 millisecond cycle, and a classic filter keeps cancelling. The hard case is an AI that looks plausible but is wrong. The loop checks it against the classic filter every cycle, and in our tests drops it within 14 milliseconds." |
| 1:35 | "kill -9 AI": the events show the kernel's notice and the new AI | "Kill the AI outright. The kernel tells the supervisor at once, without waiting for a missed heartbeat. The classic filter keeps cancelling, and the AI is back within a second." |
| 1:47 | "CPU hog 15 s", then loop priority 30 (watchdog centres the spoon, Steady spills), then 100 | "Now a runaway process fills the loop's own CPU. At priority 100, the loop keeps cancelling. Drop it to 30, below the runaway, and it stops. The servo's watchdog levels the spoon, and the soup spills like an ordinary spoon. Priority, not spare CPU, keeps it on time." |
| 2:06 | results card (PADS, simulation), then the closing card; on screen: "Real-data results: PADS dataset (Varghese et al., 2024), CC BY-NC-SA 4.0. Simulation only." | "Then real data: 240 wrist recordings from a public Parkinson's study. With our idealised servo model, Steady never added more than three hundredths of a degree to any of them. On the strongest tremors it removed 39 percent; on people held out from tuning, 6. It is not a medical device, and not tested on people. The code, a codelab and every measurement are open source." |

## Before recording (or re-recording) live shots

- **Laptop on mains power**, games and video calls closed. On battery the
  CPU clocks down and the VM misses deadlines it does not miss on mains.
- Restart the demo: `ssh root@$IP sh /data/steady/stop-demo.sh`, then
  `ssh root@$IP sh /data/steady/run-demo.sh`, so the dashboard's totals
  start from zero. Wait 30 s and check `/data/steady/bin/steady-tap -s`.
- Check that `/data/steady/clips` holds only the three `synth-*` clips: no
  real recording may appear on screen.
- On this laptop the VM's network pauses for about 3 s every 35 s (see
  target-facts, "Host pauses"); the dashboard freezes with it. The capture
  starts each shot just after such a pause.
- Run no browser or encoder while capturing: on this laptop either one
  makes the VM miss deadlines it does not miss otherwise.
- Do not rehearse "kill -9 loop" in the 10 s before a take: the supervisor
  gives up after 5 restarts in 10 s, by design.
- After the hog shot, press loop priority "100" before anything else.
- Say "control chain", not "safety chain", and do not name the code host
  or show its pages.
