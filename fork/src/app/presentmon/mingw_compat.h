// LT MangoHud Windows: definitions the Windows SDK has and MinGW-w64 lacks.
// Force-included (-include) when building the PresentMon sources.
#pragma once
#include <windows.h>
#include <tdh.h>
#ifdef __cplusplus
#include <condition_variable>
#include <mutex>
#include <thread>
#include <format>
#endif

#ifndef TDH_INTYPE_INT8
enum _TDH_IN_TYPE {
    TDH_INTYPE_NULL = 0, TDH_INTYPE_UNICODESTRING = 1, TDH_INTYPE_ANSISTRING = 2,
    TDH_INTYPE_INT8 = 3, TDH_INTYPE_UINT8 = 4, TDH_INTYPE_INT16 = 5, TDH_INTYPE_UINT16 = 6,
    TDH_INTYPE_INT32 = 7, TDH_INTYPE_UINT32 = 8, TDH_INTYPE_INT64 = 9, TDH_INTYPE_UINT64 = 10,
    TDH_INTYPE_FLOAT = 11, TDH_INTYPE_DOUBLE = 12, TDH_INTYPE_BOOLEAN = 13, TDH_INTYPE_BINARY = 14,
    TDH_INTYPE_GUID = 15, TDH_INTYPE_POINTER = 16, TDH_INTYPE_FILETIME = 17,
    TDH_INTYPE_SYSTEMTIME = 18, TDH_INTYPE_SID = 19, TDH_INTYPE_HEXINT32 = 20,
    TDH_INTYPE_HEXINT64 = 21, TDH_INTYPE_MANIFEST_COUNTEDSTRING = 22,
    TDH_INTYPE_MANIFEST_COUNTEDANSISTRING = 23, TDH_INTYPE_RESERVED24 = 24,
    TDH_INTYPE_MANIFEST_COUNTEDBINARY = 25,
    TDH_INTYPE_COUNTEDSTRING = 300, TDH_INTYPE_COUNTEDANSISTRING = 301,
    TDH_INTYPE_REVERSEDCOUNTEDSTRING = 302, TDH_INTYPE_REVERSEDCOUNTEDANSISTRING = 303,
    TDH_INTYPE_NONNULLTERMINATEDSTRING = 304, TDH_INTYPE_NONNULLTERMINATEDANSISTRING = 305,
    TDH_INTYPE_UNICODECHAR = 306, TDH_INTYPE_ANSICHAR = 307, TDH_INTYPE_SIZET = 308,
    TDH_INTYPE_HEXDUMP = 309, TDH_INTYPE_WBEMSID = 310
};
#endif

// TRACE_EVENT_INFO: the SDK names this field EventNameOffset (a union with
// ActivityIDNameOffset); MinGW-w64 only has the older name.
#define EventNameOffset ActivityIDNameOffset

#ifndef DecodingSourceTlg
#define DecodingSourceTlg ((DECODING_SOURCE)3)
#endif

#ifndef TEI_PROPERTY_NAME
#define TEI_PROPERTY_NAME(EventInfo, Property) \
    ((PWCHAR)((PBYTE)(EventInfo) + (Property)->NameOffset))
#endif

#ifndef EVENT_FILTER_TYPE_EVENT_ID
#define EVENT_FILTER_TYPE_EVENT_ID (0x80000200)
#endif
#ifndef MAX_EVENT_FILTER_EVENT_ID_COUNT
#define MAX_EVENT_FILTER_EVENT_ID_COUNT (64)
#endif
#ifndef EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0
#define EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0 0x00000010
#endif
typedef struct _EVENT_FILTER_EVENT_ID {
    BOOLEAN FilterIn;
    UCHAR   Reserved;
    USHORT  Count;
    USHORT  Events[ANYSIZE_ARRAY];
} EVENT_FILTER_EVENT_ID, *PEVENT_FILTER_EVENT_ID;

// d3d9.h present flags (PresentData decodes the D3D9 Present_Start flags).
// Constants, not macros: ETW/Microsoft_Windows_D3D9.h uses the same names
// inside its own enum.
constexpr unsigned long D3DPRESENT_DONOTFLIP      = 0x00000004UL;
constexpr unsigned long D3DPRESENT_FLIPRESTART    = 0x00000008UL;
constexpr unsigned long D3DPRESENT_FORCEIMMEDIATE = 0x00000100UL;
