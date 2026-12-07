#ifndef DEATHBOOBS_INTERNAL_OPERATION_RECORD_H
#define DEATHBOOBS_INTERNAL_OPERATION_RECORD_H

#include <deathboobs/database.h>
#include "bytes.h"
#include "page_codec.h"

#define DB_RECORD_KIND_OPERATION_RESULT ((u16)1)
#define DB_OPERATION_RECORD_VERSION ((u16)1)
#define DB_OPERATION_RESPONSE_OFFSET 80

_Static_assert(DB_OPERATION_RESPONSE_OFFSET + DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES ==
                   DEATHBOOBS_PAGE_PAYLOAD_SIZE,
               "Operation result must fit in one page");

static inline bool operation_key_valid(const DeathboobsOperationKey *key) {
    return key->author_id != 0 && key->operation_id != 0;
}

static inline ErrorCode encode_operation_record(
    const DeathboobsOperationResult *record, DeathboobsPage *page) {
    if (!operation_key_valid(&record->request.key) || record->request.kind == 0 ||
        record->response_size > DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES) {
        return CORE_INVALID_ARGUMENT;
    }

    deathboobs_bytes_zero(page, sizeof(*page));
    page->type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
    page->payload_size = DB_OPERATION_RESPONSE_OFFSET + record->response_size;
    u8 *payload = page->payload;
    put_u16_le(payload, DB_RECORD_KIND_OPERATION_RESULT);
    put_u16_le(payload + 2, DB_OPERATION_RECORD_VERSION);
    put_u64_le(payload + 4, record->request.key.author_id);
    put_u64_le(payload + 12, record->request.key.group_id);
    put_u64_le(payload + 20, record->request.key.operation_id);
    put_u16_le(payload + 28, record->request.kind);
    deathboobs_bytes_copy(payload + 30, record->request.fingerprint,
                          DEATHBOOBS_OPERATION_FINGERPRINT_SIZE);
    put_u64_le(payload + 62, record->state_version);
    put_u64_le(payload + 70, record->map_version);
    put_u16_le(payload + 78, record->response_size);
    deathboobs_bytes_copy(payload + DB_OPERATION_RESPONSE_OFFSET,
                          record->response, record->response_size);
    return CORE_OK;
}

static inline ErrorCode decode_operation_record(const DeathboobsPage *page,
    DeathboobsOperationResult *record) {
    if (page->payload_size < 4 || get_u16_le(page->payload) == 0 ||
        get_u16_le(page->payload + 2) == 0) {
        return CORE_INVALID_ARGUMENT;
    }
    if (get_u16_le(page->payload) != DB_RECORD_KIND_OPERATION_RESULT ||
        get_u16_le(page->payload + 2) != DB_OPERATION_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (page->payload_size < DB_OPERATION_RESPONSE_OFFSET) {
        return CORE_INVALID_ARGUMENT;
    }

    const u8 *payload = page->payload;
    DeathboobsOperationKey key = {
        .author_id = get_u64_le(payload + 4),
        .group_id = get_u64_le(payload + 12),
        .operation_id = get_u64_le(payload + 20)
    };
    u16 kind = get_u16_le(payload + 28);
    u16 size = get_u16_le(payload + 78);
    if (!operation_key_valid(&key) || kind == 0 ||
        page->payload_size != DB_OPERATION_RESPONSE_OFFSET + (u32)size ||
        size > DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES) {
        return CORE_INVALID_ARGUMENT;
    }

    deathboobs_bytes_zero(record, sizeof(*record));
    record->request.key = key;
    record->request.kind = kind;
    deathboobs_bytes_copy(record->request.fingerprint, payload + 30,
                          DEATHBOOBS_OPERATION_FINGERPRINT_SIZE);
    record->state_version = get_u64_le(payload + 62);
    record->map_version = get_u64_le(payload + 70);
    record->response_size = size;
    deathboobs_bytes_copy(record->response, payload + DB_OPERATION_RESPONSE_OFFSET, size);
    return CORE_OK;
}

#endif
