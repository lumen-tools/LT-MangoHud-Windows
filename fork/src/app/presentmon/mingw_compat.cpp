// LT MangoHud Windows: data the Windows SDK libraries provide and MinGW-w64's do not.
#include <windows.h>

// EventTraceGuid from evntrace.h {68fdd900-4a3e-11d1-84f4-0000f80464e3}
extern "C" const GUID EventTraceGuid = { 0x68fdd900, 0x4a3e, 0x11d1, { 0x84, 0xf4, 0x00, 0x00, 0xf8, 0x04, 0x64, 0xe3 } };
