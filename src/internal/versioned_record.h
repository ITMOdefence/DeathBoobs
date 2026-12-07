#ifndef DEATHBOOBS_INTERNAL_VERSIONED_RECORD_H
#define DEATHBOOBS_INTERNAL_VERSIONED_RECORD_H

#include "page_codec.h"

static inline ErrorCode decode_versioned_record_header(const DeathboobsPage *page,
    u16 *kind, u16 *version) {
    if (page->payload_size < 4) {
        return CORE_INVALID_ARGUMENT;
    }
    *kind = get_u16_le(page->payload);
    *version = get_u16_le(page->payload + 2);
    return *kind != 0 && *version != 0 ? CORE_OK : CORE_INVALID_ARGUMENT;
}

static inline bool record_text_valid(const char *text, usize size, usize max) {
    if (text == NULL || size == 0 || size > max) {
        return false;
    }
    for (usize i = 0; i < size; ++i) {
        if (text[i] == '\0') {
            return false;
        }
    }
    return true;
}

#endif
