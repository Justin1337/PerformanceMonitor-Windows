#pragma once

// Shared version for the UI, PE resources and release packages.
#define LM_MAJOR 1
#define LM_MINOR 3
#define LM_PATCH 10
#define LM_STRING_INNER(n) #n
#define LM_STRING(n) LM_STRING_INNER(n)
#define LM_WIDE_INNER(n) L##n
#define LM_WIDE(n) LM_WIDE_INNER(n)
#define LM_VERSION LM_STRING(LM_MAJOR.LM_MINOR.LM_PATCH)
#define LM_VERSION_W LM_WIDE(LM_STRING(LM_MAJOR)) L"." LM_WIDE(LM_STRING(LM_MINOR)) L"." LM_WIDE(LM_STRING(LM_PATCH))
#define LM_VERSION_NUM LM_MAJOR, LM_MINOR, LM_PATCH, 0
