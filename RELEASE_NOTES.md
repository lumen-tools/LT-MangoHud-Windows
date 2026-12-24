## What's new in 2.0.9

- **Games are recognized by the rules of RTSS.** A program counts as a game from its first frame drawn with Direct3D, OpenGL or Vulkan, unless RTSS leaves it out too: the 309 programs of its own list, and programs with a WPF or WinUI interface. The additions of our own are gone: the longer list, the minimum frame rate and window size, the waiting time, and the rules for launchers, browsers and store folders.
- As in RTSS, a program that is not on its list and draws in 3D now shows the overlay as well, for example the Brave browser. "Bypass…" in the settings leaves out any program.
- Two things stay different, because LT MangoHud measures through Windows and loads nothing into the game: Windows' own programs and the helpers of LT MangoHud and Sidebar are left out.

## Also new since 2.0.7

- **Older games from the Microsoft Store are recognized.** Windows shows Store apps (UWP) in a frame of its own, so the overlay did not see the game inside. Now it looks at the program in the frame.
