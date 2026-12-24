## What's new in 2.0.8

- **Older games from the Microsoft Store are recognized.** Windows shows Store apps (UWP) in a frame of its own, so the overlay did not see the game inside. Now it looks at the program in the frame.

## Also new since 2.0.6

- **Better game detection.** A program counts as a game when it draws frames continuously and is neither a known desktop program (the list grew from about 80 to more than 450 browsers, launchers, video players, tools and Store apps) nor an ordinary Windows interface. A short burst of frames, such as scrolling in a window, is no longer enough. The rules follow RTSS's, but nothing is loaded into the game and RTSS is not needed.
- **Games from the folders of Steam, Epic, GOG and other stores** are recognized even while they draw only a few frames, for example on a loading screen.
