# Wind vane tuning sketch

A test sketch for the AS5600 wind vane on the ESP32 (I2C 0x36, SDA 21, SCL 22).
It measures how jittery the vane is and lets you change the smoothing live over
Serial, so you can find settings you like without reflashing. It does not
publish MQTT; it is for tuning on the bench or on the boat with a laptop.

## Flash it

- **Arduino IDE:** open `vane-tuning.ino`, pick an ESP32 Dev Module, upload.
- **PlatformIO:** `cd firmware/wind-vane/vane-tuning && pio run -t upload`.

Open the Serial Monitor at **115200** baud (any line ending works; Newline is best)
and type `help`. Each command you send is echoed back as `> command`.

## What the smoothing does

Each sample goes through four stages. All of them handle the ±180° wrap, so
going from 179° to -179° is a 2° step, not 358°.

| Stage | Command | What it does |
|---|---|---|
| Chip slow filter | `sf 0..3` | Inside the AS5600. 0 = 16x (smoothest, default), 3 = 2x (fastest). |
| Chip fast filter | `fth 0..7` | Lets the chip jump quickly on a big move while staying smooth on small ones. 0 = off. |
| Deadband | `d 0.5` | Changes smaller than this many degrees are ignored. Kills flicker when the vane is still. |
| EMA | `a 0.15` | Exponential smoothing. Smaller = smoother but slower. 1 = off. `show` prints the time constant. |
| Rate limit | `r 90` | The output cannot move faster than this many deg/s. 0 = off. Stops sudden spikes. |

`hyst 1..3` adds chip hysteresis, but only to the ANGLE register, so use it
with `reg angle`. The chip settings are not burned into the AS5600; the sketch
writes them again at every power-up.

## How to tune (about 5 minutes)

1. `diag`: check the magnet. If it says too weak or too strong, fix the magnet
   gap first. A bad magnet is the most common cause of jitter and no filter
   fully hides it.
2. `a 1`, `d 0`, `r 0`: smoothing off. Hold the vane still and type `test 10`.
   The **std dev** and **peak-peak** in the raw column are how noisy the
   sensor really is (1 count is 0.088°).
3. Set the deadband just above the raw peak-peak, for example `d 0.5`.
4. Lower alpha until it feels smooth enough: try `a 0.3`, `a 0.15`, `a 0.08`.
   Swing the vane by hand and watch the Serial Plotter (`plot`, then Tools >
   Serial Plotter) to see how much the smoothed line lags.
5. If gusts or a knock still make it spike, add a rate limit, for example `r 120`.
6. Run `test 10` again. The result shows the noise before and after and how
   many times smaller it is.
7. `save` keeps the settings in flash across power cycles. `show` prints them.

A good starting point for the demo: `sf 0`, `fth 0`, `d 0.5`, `a 0.15`, `hz 50`
(time constant about 0.1 s). For a calmer, slower needle, try `a 0.05`
(about 0.4 s).

## Other commands

- `zero`: point the vane at the bow and type `zero` to make that 0°.
- `text`: readable output with the raw count and rate of change in deg/s.
- `hz 50` / `p 10`: sample rate and print rate.
- `reset`: back to the defaults (including the bow offset).

## Moving the settings into the gateway

The gateway (`firmware/esp32-gateway`) reads the vane every 100 ms (10 Hz). If
you copy the EMA across, scale alpha for the slower rate to keep the same time
constant: `alpha_10Hz ≈ 1 - (1 - alpha_50Hz)^5`, so 0.15 at 50 Hz is about
0.56 at 10 Hz.
