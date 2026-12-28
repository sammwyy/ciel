#pragma once
#include <wchar.h>

/* Optional table-backed subset. Link the SDK's libunicode.a. */
#ifdef __cplusplus
extern "C" {
#endif
int iswalpha(wint_t c);
int iswalnum(wint_t c);
int iswdigit(wint_t c);
int iswlower(wint_t c);
int iswupper(wint_t c);
int iswspace(wint_t c);
int iswprint(wint_t c);
int iswcntrl(wint_t c);
int iswgraph(wint_t c);
int iswpunct(wint_t c);
int iswxdigit(wint_t c);
int iswblank(wint_t c);
wint_t towlower(wint_t c);
wint_t towupper(wint_t c);
int ciel_unicode_width(wint_t c);
#ifdef __cplusplus
}
#endif
