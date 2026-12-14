// UI translation convenience macros for builder callbacks (requires `b` in scope).
#ifndef MTFMP_UI_TEXT_H
#define MTFMP_UI_TEXT_H

#include "mod.h"

#define T(text) mtfmp_tr(b, text)
#define SAY(tone, ...)                                                         \
    do {                                                                       \
        char said_[1024];                                                      \
        mtfmp_trf(b, said_, sizeof said_, __VA_ARGS__, NULL);                  \
        b->text(b, tone, said_);                                               \
    } while (0)

#endif
