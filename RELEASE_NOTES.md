## What's new in 2.0.2

- **Fixed: the overlay disappeared in the middle of a game and did not come back**, for example in Red Dead Redemption 2 with Lossless Scaling. The frame counting had stopped, and without frames the game no longer counted as a game. A cause for such a hang is removed, and if the counting ever stops again, LT MangoHud starts it again by itself within seconds.
- **The overlay stays while Lossless Scaling scales the game**, also when Windows reports no frames of the game itself.

Also new since 2.0.0:

- **Remaining battery time follows what the PC really uses:** it is now the remaining capacity divided by the average of the last 25 readings of the power draw (12.5 seconds), as MangoHud calculates it on SteamOS. Before, it was Windows' own estimate, which follows a change of the load slowly, for example after starting a game. Windows' estimate is only used when the battery does not report its capacity or its power draw.

Everything else works as in 2.0.0.
