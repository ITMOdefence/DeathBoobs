#ifndef DEATHBOOBS_INTERNAL_PARTICIPANT_RECORD_H
#define DEATHBOOBS_INTERNAL_PARTICIPANT_RECORD_H

#include <deathboobs/records.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_PARTICIPANT ((u16)2)
#define DB_PARTICIPANT_RECORD_VERSION ((u16)1)
#define DB_PARTICIPANT_TEXT_OFFSET 16

_Static_assert(DB_PARTICIPANT_TEXT_OFFSET + DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES +
                   DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES <= DEATHBOOBS_PAGE_PAYLOAD_SIZE,
               "Participant record must fit in one page");

static inline bool participant_text_valid(const char *text, usize size, usize max) {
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

static inline ErrorCode encode_participant_record(const DeathboobsParticipant *participant,
    DeathboobsPage *page) {
    if (participant->id == 0 ||
        !participant_text_valid(participant->stable_id, participant->stable_id_size,
                                DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES) ||
        !participant_text_valid(participant->display_name, participant->display_name_size,
                                DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(page, sizeof(*page));
    page->type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
    page->payload_size = DB_PARTICIPANT_TEXT_OFFSET + (u32)participant->stable_id_size +
                         participant->display_name_size;
    u8 *payload = page->payload;
    put_u16_le(payload, DB_RECORD_KIND_PARTICIPANT);
    put_u16_le(payload + 2, DB_PARTICIPANT_RECORD_VERSION);
    put_u64_le(payload + 4, participant->id);
    put_u16_le(payload + 12, participant->stable_id_size);
    put_u16_le(payload + 14, participant->display_name_size);
    deathboobs_bytes_copy(payload + DB_PARTICIPANT_TEXT_OFFSET,
                          participant->stable_id, participant->stable_id_size);
    deathboobs_bytes_copy(payload + DB_PARTICIPANT_TEXT_OFFSET + participant->stable_id_size,
                          participant->display_name, participant->display_name_size);
    return CORE_OK;
}

static inline ErrorCode decode_participant_record(const DeathboobsPage *page,
    DeathboobsParticipant *participant) {
    u16 kind, version;
    ErrorCode error = decode_versioned_record_header(page, &kind, &version);
    if (error != CORE_OK) {
        return error;
    }
    if (kind != DB_RECORD_KIND_PARTICIPANT || version != DB_PARTICIPANT_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (page->payload_size < DB_PARTICIPANT_TEXT_OFFSET) {
        return CORE_INVALID_ARGUMENT;
    }
    const u8 *payload = page->payload;
    u64 id = get_u64_le(payload + 4);
    u16 stable_id_size = get_u16_le(payload + 12);
    u16 display_name_size = get_u16_le(payload + 14);
    if (id == 0 || stable_id_size > DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES ||
        display_name_size > DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES ||
        page->payload_size != DB_PARTICIPANT_TEXT_OFFSET + (u32)stable_id_size +
                              display_name_size) {
        return CORE_INVALID_ARGUMENT;
    }
    const char *stable_id = (const char *)payload + DB_PARTICIPANT_TEXT_OFFSET;
    const char *display_name = stable_id + stable_id_size;
    if (!participant_text_valid(stable_id, stable_id_size,
                                DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES) ||
        !participant_text_valid(display_name, display_name_size,
                                DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(participant, sizeof(*participant));
    participant->id = id;
    participant->stable_id_size = stable_id_size;
    participant->display_name_size = display_name_size;
    deathboobs_bytes_copy(participant->stable_id, stable_id, stable_id_size);
    deathboobs_bytes_copy(participant->display_name, display_name, display_name_size);
    return CORE_OK;
}

#endif
