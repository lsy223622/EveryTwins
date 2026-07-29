// Keep the vendored voidtools source unmodified while supplying the Windows
// and CRT declarations it expects from the hosting translation unit.
#include <windows.h>
#include <stdlib.h>
#include <shellapi.h>

#include "../../third_party/everything-sdk/src/Everything.c"
