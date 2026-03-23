# Scatter

**Vonk** · Polyphonic gate burst generator for [VCV Rack](https://vcvrack.com)

> Turns a single trigger into a randomised cluster of gates — each burst is scheduled against an external clock, giving you rhythmically coherent but unpredictable fills, rolls, and ornaments.

---

## Overview

Scatter listens to a clock and a gate input. When a trigger arrives at **IN**, it immediately fires a burst of 1–N gates spread across a window of clock ticks. The timing of each gate within that window is randomised, but always snapped to the clock grid (optionally smeared by the **CHAOS** control). Every polyphonic channel gets its own independent burst engine and random state.

---

## Panel (16 HP)

```
┌─────────────────────────────┐
│          SCATTER             │
│  ┌─────────────────────┐    │
│  │  burst display      │    │  ← up to 8 channels shown
│  └─────────────────────┘    │
│                             │
│  COUNT  (cv)  SPREAD (cv)  CHAOS │  ← row 1
│                             │
│     GATE LEN      SEED      │  ← row 2
│                             │
│  CLK   IN   RST   CNT  SPRD │  ← inputs
│                             │
│              OUT            │  ← output
│           V O N K           │
└─────────────────────────────┘
```

---

## Controls

| Control | Range | Description |
|---------|-------|-------------|
| **COUNT** | 1 – 8 | Maximum number of gates in a burst. A random number from 1 to COUNT is chosen each time. |
| **SPREAD** | 1 – 8 clk | Window width in clock ticks over which the gates are scattered. |
| **CHAOS** | 0 – 1 | Widens or narrows the random spacing between gates. At 0 the spacing is uniform; at 1 it can vary by ±100 % of the spread window. |
| **GATE LEN** | 5 – 95 % | Each gate's duration as a fraction of one clock period. |
| **SEED** | 0 – 9999 | RNG seed. Changing the seed (or sending a **RST** trigger) gives you a different but repeatable burst pattern. |
| **COUNT cv** | −1 – +1 | Attenuverter for the COUNT CV input. |
| **SPREAD cv** | −1 – +1 | Attenuverter for the SPREAD CV input. |

---

## Inputs

| Port | Description |
|------|-------------|
| **CLK** | Clock input. Scatter measures the period between rising edges to set gate duration and burst timing. Connect before sending triggers for accurate timing. |
| **IN** | Gate / trigger input (polyphonic, up to 16 channels). A rising edge starts a burst on that channel. Triggers received while a burst is in progress are ignored. |
| **RST** | Reset. A rising edge re-seeds all channels from the current **SEED** value and cancels any active burst. |
| **CNT** | CV for COUNT (±10 V, scaled by the COUNT cv attenuverter). |
| **SPRD** | CV for SPREAD (±10 V, scaled by the SPREAD cv attenuverter). |

---

## Output

| Port | Description |
|------|-------------|
| **OUT** | Polyphonic gate output. Channel count matches the channel count of **IN**. Gates fire at 10 V. |

---

## Burst Display

The display shows the burst pattern for up to 8 channels simultaneously.

- Each row represents one polyphonic channel.
- **Bars** mark the clock-tick positions where a gate will fire. Dimmer bars are upcoming; the **bright bar** is the currently active tick.
- The **red playhead** line advances left-to-right through the burst window as the clock ticks.
- A faint purple background wash fills the row while a gate is high.

When no module is loaded (browser preview) the display shows a static example pattern.

---

## Typical Patch Ideas

- **Drum fills** — send a snare trigger into **IN** with the clock running. Scatter adds a burst of extra hits around the beat.
- **Melody ornaments** — patch a melodic sequence gate into **IN** and route **OUT** to a VCA or envelope. Raises a chord or arpeggio cluster on demand.
- **Polyrhythmic layers** — use a polyphonic cable with different gate patterns per channel to get independent burst engines evolving in parallel.
- **Repeatable randomness** — dial in a **SEED** value you like; use **RST** to lock it in. The same seed always produces the same burst shape, useful for live performance.
- **CV-animated bursts** — modulate **CNT** and **SPRD** with LFOs or envelopes for bursts that grow or shrink over time.

---

## Signal Flow

```
CLK ──► period measurement ──────────────────────────────────────────────┐
                                                                          │
IN  ──► (per channel)                                                     │
         rising edge detected?                                            │
           └─► pick random gate count  (1 … COUNT + CNT cv)              │
           └─► pick random tick offsets (within SPREAD + SPRD cv, ± CHAOS)│
           └─► schedule burst                                             │
                    │                                                     │
                    ▼                                                     │
               on each CLK tick ◄────────────────────────────────────────┘
                    │
                    ▼
              fire scheduled gates for GATE LEN × clock period
                    │
                    ▼
OUT ◄──────────────── 10 V gate (polyphonic)
```

---

## Building

Requires the [VCV Rack Plugin SDK](https://vcvrack.com/manual/PluginDevelopmentTutorial).

```bash
# from the Scatter directory
make
```

---

## License & Credits

- **Author:** Grant Pieterse — [vonk.grantpieterse.com](https://vonk.grantpieterse.com)
- **Source:** [github.com/grant-pie/scatter](https://github.com/grant-pie/scatter)
- **License:** Proprietary
