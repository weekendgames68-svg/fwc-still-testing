# Frame Window Counter

Load a `.gdr2` macro, press **Count**, and the mod replays your run over and over with one input moved earlier or later, until it finds how many frames each input can be shifted before the run fails.

## How to use
1. Open the level the macro was recorded on (same version, same level ID).
2. Pause and press the **Windows** button.
3. **Load .gdr2** and pick your macro, then press **Count**.
4. Wait. The top of the screen shows progress and ETA. Pausing cancels.
5. A results popup appears and a CSV is saved to the mod's save folder.

## What a "window" is
For each input: `early` = frames it can be moved earlier, `late` = frames it can be moved later, `window = early + late + 1` (the original frame counts). A shift passes if the player survives until the Nth next click (setting, default 1). A `+` in the results means the search stopped at a neighbouring input or the max-window setting, not at a death.

## Notes
- Macros must be 240 TPS `.gdr2`. Classic and platformer macros are read.
- Random triggers and anything that makes the level non-deterministic will give wrong results.
- Fast mode (checkpoints) is experimental. Every checkpoint is verified against a normal run before use. If the game crashes while counting, set the checkpoint interval to 0 in the settings.
