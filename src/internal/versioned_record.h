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

#endif
