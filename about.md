# Predictive Input Buffer

Predictive input buffer for **every vehicle** (cube, ship, ball, UFO, wave, robot, spider, swing).

When you press or release, the mod simulates the next few frames on a hidden "shadow" player.
If applying your input right now would crash but applying it a little later would not,
the input is held back (up to the configured window, 1 to 16 frames) and applied at the first safe moment.
If no delay helps, your input goes through unchanged.

## Settings
- **Buffer window**: 1 to 16 frames.
- **Prediction lookahead**: how many frames each simulation checks.
- **Buffer presses / releases**: choose which inputs can be buffered.

## Notes
- Only affects the real player in normal levels (not the editor).
- Triggers and mode/dual/mirror/teleport portals are not simulated: the prediction stops there and your input passes through unchanged.
- In dual mode each player is evaluated on its own.
