# PresentMon PresentData

PresentData library from [PresentMon](https://github.com/GameTechDev/PresentMon)
v2.6.1 (commit 95d0312), MIT license (`LICENSE.txt`). LT MangoHud Windows uses
it to measure when frames reach the screen.

Changes for MinGW-w64:

- `PresentData/`: include paths use `ETW/` with forward slashes; the
  provider GUIDs in `PresentData/ETW/*.h` are written out instead of
  `__declspec(uuid)` / `__uuidof`, which MinGW-w64 does not support. The
  `.vcxproj` files and `ConsoleAdapter.h` are left out.
- `IntelPresentMon/CommonUtilities/`: `Hash.h`, `Hash.cpp`, `Meta.h`,
  `Qpc.h` and `SampleStatistics.h` are PresentMon's own files. `log/Log.h`,
  `Exception.h`, `PrecisionWaiter.h`, `str/String.h` and `Qpc.cpp` are small
  stand-ins with only what PresentData uses (no logging).
- `mingw_compat.h` / `mingw_compat.cpp`: declarations the Windows SDK has and
  MinGW-w64 lacks. `mingw_compat.h` is force-included for these sources.
