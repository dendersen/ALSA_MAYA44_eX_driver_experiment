# snd-maya44ex

ALSA driver for the ESI MAYA44 eX (PCI `19fe:7000`, ES7010L + 2x WM8776),
written to the structure in "[Writing an ALSA Driver](https://www.kernel.org/doc/html/v4.17/sound/kernel-api/writing-an-alsa-driver.html)" (chip struct in
`card->private_data`, create/free pair, PCM and mixer components, PCI
probe/remove, PM suspend/resume, `index`/`id`/`enable` module arrays).

    make
    sudo insmod snd-maya44ex.ko      # optional: unverified_rates=1 ring_periods=4
    sudo make install                # load automatically at boot (PCI alias)

Recommended: `./dkms-install.sh` installs via DKMS (rebuilds automatically on kernel updates and loads at boot).
`make install` alone is per-kernel.
The DKMS script requires matching headers for the running kernel. After a kernel
update, reboot into the new kernel and install its `linux-headers-$(uname -r)`
package if the script reports missing headers.

- `hw:eX,0` = out/in 1/2, `hw:eX,1` = out/in 3/4; stereo `S32_LE` (24-bit
  left-justified), 1024-frame periods, 2 periods. `ring_periods=4` or `8`
  enlarges the DMA ring and ALSA buffer (experimental: not yet verified on
  hardware).
- PipeWire: install `wireplumber/52-maya44ex-irq.conf` (see below), or
  playback through PipeWire pops about five times per second.
- 32, 44.1 and 48 kHz by default; clock words timed against the wall clock on
  hardware. `unverified_rates=1` adds 88.2/96 kHz (clock timed, codec side not
  proven). `tests/rate_sweep.sh` / `tests/rate_check.sh` are the timing helpers.
- Mixer: per-codec DAC volume/switch and ADC gain.
- Register map derived from traces of the vendor Windows driver, not vendor docs.
  Input mapping, input routing/phantom power and S/PDIF are not supported.
- DMA engines start and stop independently from their own frame zero. Streams
  share a sample clock and must use the same rate while running. There is no
  known atomic hardware start. For an ALSA-linked group wholly on this card,
  the driver arms all requested engines before issuing consecutive start writes.
  This reduces start skew; it does not guarantee sample alignment. Independent
  starts have independent time origins.
- Suspend stops the streams; applications must prepare and start again after
  resume. Seamless stream resume is not advertised.

### Checking synchronization on the card

Build and load the updated module first. With the card idle, run this from the
repository root (Debian prerequisites: `alsa-utils`, `build-essential`,
`pkg-config`, `libasound2-dev`, `binutils`):

```sh
bash tests/sync-check.sh eX 2>&1 | tee tests/logs/sync-check.log
```

Replace `eX` with the ALSA card ID if needed. The test does not reload drivers,
change mixer settings, stop services or suspend the machine. It opens each raw
engine alone, then repeatedly starts all four as one ALSA-linked group across
rate changes. It also stops and re-prepares linked streams around the first
period boundary. Playback is silent; capture samples are discarded. Each run has
a timeout, treats XRUNs as failures and reports frames per elapsed second.
Shared IRQ totals include other devices on that line; they are not per-engine
counts. Relative to the single-engine baseline, expect roughly one period per
1024 frames, not an interrupt storm. The 5% rate check detects gross errors,
not oscillator accuracy or analog alignment.

Optional analog check with one stereo-to-dual-mono cable: disconnect
speakers, disable direct monitoring and use line inputs (no phantom power).
The linked runs emit two low-level impulses at the same instant and report
where each arrives, in frames. Run each setup two or three times:

- **Capture skew:** stereo plug in **Out 1/2**, one mono plug in **In 1/2**
  and the other in **In 3/4**. Run
  `LOOPBACK=capture bash tests/sync-check.sh eX 2>&1 | tee tests/logs/sync-loop-capture.log`.
- **Playback skew:** stereo plug in **In 1/2**, the mono plug from its left
  (tip) leg in **Out 1/2** and the right (ring) leg in **Out 3/4**. Run
  `LOOPBACK=playback bash tests/sync-check.sh eX 2>&1 | tee tests/logs/sync-loop-playback.log`.
  Swapping the legs only flips the sign of the difference.

A mono plug in a stereo jack grounds that jack's right channel; the probe keeps
those channels silent. A stable difference (ideally 0) is a fixed skew; a
difference that changes between runs or rates means start skew remains. Noise
or incorrect routing can invalidate the peak measurement.

**Checking for pops at period boundaries:** use the **capture skew** wiring
and precautions above (stereo plug in Out 1/2, mono plugs in the two line
inputs). With the card idle, run:

```sh
LOOPBACK=periods bash tests/sync-check.sh eX 2>&1 | tee tests/logs/period-check.log
```

To compare Out 3/4, move only the stereo plug to **Out 3/4**, leaving the
mono plugs and capture gains unchanged:

```sh
LOOPBACK=periods34 bash tests/sync-check.sh eX 2>&1 | tee tests/logs/period-check-34.log
```

In the linked runs, the selected output plays a continuous -30 dBFS sine on both legs.
Its phase does not reset at a period or ring wrap. After startup the probe
fits the tone inside each captured period and predicts the next period,
including its first sample. For each input it reports periods exceeding 8%
of the previous fitted tone amplitude and the frame offsets of the first
and worst deviations. Weak/missing tones, deviations or XRUNs fail the run.
This is a screening threshold, not a measurement of gap duration.

Offset `+0` is the capture period edge. A playback-edge defect can appear
later in capture (the impulse tests measured about 53-54 frames of loopback
delay). Repeated offsets across periods/runs are more informative than a
single peak. Noise, gain changes or clipping can also trip the test. A clean
run only covers these short recordings; a pause common to both converters
may need an independently clocked recorder to detect.

**Pops during video playback (external stereo return):** route just one
playback pair, as stereo, to both stereo line inputs via the external setup.
Disable input monitoring/loop-through and phantom power. Leave PipeWire and
the video player running normally. With `ffmpeg`, `pactl`, and `pw-top`
installed, run `pactl list short sources` and identify the two MAYA44 stereo
input source names (second column, not `.monitor`). Then run:

```sh
bash tests/video-check.sh INPUT12_SOURCE INPUT34_SOURCE 30
```

Replace the placeholders with those names in input-pair order. Play the
problem segment through Out 3/4, then repeat through Out 1/2 at the same
level. Each run creates a new `tests/logs/video-check-*` directory
containing `in12.wav` (L/R = inputs 1/2), `in34.wav` (L/R = inputs 3/4),
the selected sources, and `pw-top.log`.
Note which output was selected and the video timestamp of the pop. The two
recordings are for comparing events, not sample-accurate phase measurements.
This script does not change routing or start playback.

To also record the digital signal before the hardware output, append that
output's `.monitor` source name as a fourth argument (after the duration).
The additional `monitor.wav` can be compared with the analog returns. A pop
already present in it points upstream of the analog output; a clean monitor
with corrupted returns narrows the search to the remaining playback,
external routing, or capture path. The monitor is not a recording of the
physical DAC and cannot rule out those paths. Recordings start separately;
align by audio content rather than comparing identical WAV timestamps.

`python3 tests/pop-analyze.py DIR/in12.wav DIR/monitor.wav` (numpy, scipy)
counts sample-level splices per channel and reports the grid they fall on.
Pops in the analog return but not in the monitor are introduced after
PipeWire's mix. Source edits (file start or end, seeks) appear in both.

For PM verification, on a machine you can safely suspend, suspend manually
during playback, resume, reopen the device and repeat the silent test. Send
the test logs, any kernel messages mentioning `maya44ex`, and whether the
symptom follows a particular pair, rate, restart or suspend.

### PipeWire pops (timer scheduling)

With the default 2 x 1024-frame buffer, PipeWire caps its quantum at 1024 and,
in its default timer mode, writes 1024 frames per wakeup. When a wakeup lands
with slightly more than 1024 frames still queued (the pointer advances in
16-frame steps), the non-blocking write only fits 1008 frames. PipeWire
discards the rest, giving a splice about five times per second with no XRUN.
Raw ALSA clients that wait for a period are not affected. The rule below
switches the MAYA44 eX nodes to period-interrupt scheduling, which removes
these pops:

```sh
cp wireplumber/52-maya44ex-irq.conf ~/.config/wireplumber/wireplumber.conf.d/
systemctl --user restart wireplumber
```

A larger ring (`ring_periods=8`, buffer 8192 frames) should also give timer
mode enough margin, if the hardware accepts it. To test that, remove the rule,
restart WirePlumber, load the module with `ring_periods=8`, and repeat the
silent and `periods34` checks, then the video check.
