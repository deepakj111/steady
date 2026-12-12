# Running Steady on QNX 8.0 in QEMU

Tested path: Ubuntu 24.04 (native or WSL2 on Windows 11), QNX SDP 8.0,
target x86_64 in QEMU, image made by `mkqnximage`. Everything below runs on
the Linux side.

## 1. Install

1. **QNX SDP 8.0.** It is not on apt. Sign in at qnx.com (myQNX account)
   and request the free non-commercial licence. Then download the **QNX
   Software Center** installer for Linux, run it, and use it to install
   "QNX Software Development Platform 8.0" (default folder `~/qnx800`). Check:
   ```bash
   source ~/qnx800/qnxsdp-env.sh && qcc -V 2>&1 | head -3
   ```
   If you installed somewhere else, use that folder's `qnxsdp-env.sh` wherever
   this guide says `~/qnx800`.
2. **QEMU and tools**, then the Python packages, **from the `steady` folder**
   (that is where `requirements.txt` is):
   ```bash
   sudo apt install qemu-system-x86 make gcc python3-pip openssh-client cpu-checker git
   git clone https://github.com/deepakj111/steady ~/steady
   cd ~/steady
   python3 -m pip install -r requirements.txt
   ```
   On Ubuntu's own Python, pip may refuse with "externally-managed-environment".
   Use a virtual environment instead: `python3 -m venv .venv && . .venv/bin/activate`,
   then the same pip line. Only the host tools need these packages, not QNX.
3. **KVM** (otherwise QEMU emulates every instruction and timing is far
   worse):
   ```bash
   kvm-ok                            # "KVM acceleration can be used"
   sudo usermod -aG kvm $USER        # then log out and in
   id -nG                            # must now list kvm
   ```
   On WSL2, run `wsl --shutdown` from Windows after the `usermod`, then
   reopen Ubuntu. If `/dev/kvm` is missing in WSL2, enable nested
   virtualisation (Windows 11, `nestedVirtualization=true` under `[wsl2]` in
   `%UserProfile%\.wslconfig`).
4. An ssh key, if you don't have one: `ssh-keygen -t ed25519`.

## 2. Build Steady for QNX

```bash
cd ~/steady                  # your clone of this repository
source ~/qnx800/qnxsdp-env.sh
make qnx                     # → build/qnx-x86_64/bin/ (8 programs)
make test                    # host tests, no QNX needed
```

## 3. Make and boot the image

QEMU's network goes through libvirt's `virbr0` bridge. One-time setup:

```bash
sudo apt install bridge-utils libvirt-daemon-system libvirt-clients net-tools
sudo ~/qnx800/host/common/mkqnximage/qemu/net.sh /usr/lib/qemu/qemu-bridge-helper /etc/qemu/bridge.conf nat
ip link show virbr0               # must exist
```

(`net.sh` is QNX's own script: it makes `qemu-bridge-helper` setuid root and
allows `virbr0` in `/etc/qemu/bridge.conf`. `net-tools` gives the `arp`
command that `mkqnximage --getip` needs.)

```bash
mkdir -p ~/steady-vm && cd ~/steady-vm
source ~/qnx800/qnxsdp-env.sh
mkqnximage --type=qemu --arch=x86_64 --cpu=4 --ram=1G --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
setsid nohup mkqnximage --run=-h > output/run.log 2>&1 < /dev/null &   # headless, survives the terminal
IP=$(mkqnximage --getip)          # or: grep ip-address /var/lib/libvirt/dnsmasq/virbr0.status
ssh root@$IP uname -a             # QNX noname 8.0.0 ... x86_64
```

`--cpu` goes up to 4 (default 2); `--ram` defaults to 1G. The console log is
`output/qemu.out`; `mkqnximage --stop` stops the VM.

The image has a read-write partition at `/data`; Steady lives in
`/data/steady`. The users are `root`, `qnxuser` (uid 1000) and `user1`…`user6`
(uid 1001…), each with its own name as password, and ssh accepts root. That
is fine for a lab VM and nowhere else. steady-ai runs as uid/gid 1101, which
has no account and no login on the image: setuid() needs no passwd entry,
and no person can ever log in as the AI.

## 4. Deploy and run

```bash
cd ~/steady                                 # your clone of this repository
TARGET=$IP sh target/deploy.sh              # tar over ssh → /data/steady
ssh root@$IP sh /data/steady/run-demo.sh
python3 host/bridge/bridge.py --target $IP  # dashboard: http://127.0.0.1:8080
```

On WSL2, open `http://localhost:8080` in a Windows browser; WSL forwards it.

Optional auto-start at boot: copy `target/snippets/post_start.custom` to
`~/steady-vm/local/snippets/`, rebuild with `mkqnximage --build`, and
`ssh root@$IP touch /data/steady/autostart`.

## 5. Measure, and keep the facts

```bash
ssh root@$IP sh /data/steady/tests/isolation-test.sh
ssh root@$IP sh /data/steady/tests/kill-test.sh 10
ssh root@$IP sh /data/steady/tests/timing-runs.sh          # about 3 minutes
scp -r root@$IP:/data/steady/rec results/rec
scp root@$IP:/data/steady/results/*.txt results/
python3 host/analysis/timing_report.py results/rec/A.csv results/rec/B.csv \
        results/rec/C.csv results/rec/D.csv --out results/timing
for r in A B C D; do gzip -9 -c results/rec/$r.csv > results/target-rec/$r.csv.gz; done
```

`results/rec/` stays local (it can hold recordings of PADS clips, which may
not be committed); the timing runs use the synthetic clip, so their
recordings are kept, compressed, in `results/target-rec/`.

Copy the numbers into `results/target-facts.md`, along with the host CPU,
whether KVM was on, and the vCPU count.

## Troubleshooting

| Symptom | Likely cause |
|---|---|
| `run-demo: already running` | `sh /data/steady/stop-demo.sh` first |
| `imu-sim: no clips` | `deploy.sh` did not copy `clips/`; run it from the repo root |
| `steady-ai: cannot drop privileges` | started by a user other than root or steady-guard |
| `MsgRegisterEvent` fails | an old SDP or a mismatched build: rebuild with SDP 8.0 |
| dashboard says *not connected* | `steady-tap` not running (`pidin -p steady-tap`) or port 7400 blocked |
| huge wake-up delays everywhere | KVM not in use: check `/dev/kvm` and the `kvm` group |
