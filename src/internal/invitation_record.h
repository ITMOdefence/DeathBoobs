#ifndef DEATHBOOBS_INTERNAL_INVITATION_RECORD_H
#define DEATHBOOBS_INTERNAL_INVITATION_RECORD_H

#include <deathboobs/records.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_INVITATION ((u16)5)
#define DB_INVITATION_RECORD_VERSION ((u16)1)
#define DB_INVITATION_RESPONSE_SIZE 45
#define DB_INVITATION_RECORD_SIZE +    (DB_INVITATION_RESPONSE_SIZE + DEATHBOOBS_INVITATION_VERIFIER_SIZE)

static inline void encode_invitation_response(u8 *out,
    const DeathboobsInvitation *invitation, u64 state_version) {
    put_u16_le(out, DB_RECORD_KIND_INVITATION);
    put_u16_le(out + 2, DB_INVITATION_RECORD_VERSION);
    put_u64_le(out + 4, invitation->id);
    put_u64_le(out + 12, invitation->group_id);
    put_u64_le(out + 20, invitation->created_at);
    put_u64_le(out + 28, invitation->revoked_at);
    put_u64_le(out + 36, state_version);
    out[44] = invitation->revoked;
}

static inline ErrorCode decode_invitation_response(const u8 *in, usize size,
    DeathboobsInvitation *invitation, u64 *state_version) {
    if (size < 4) {
        return CORE_INVALID_ARGUMENT;
    }
    if (get_u16_le(in) != DB_RECORD_KIND_INVITATION ||
        get_u16_le(in + 2) != DB_INVITATION_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (size != DB_INVITATION_RESPONSE_SIZE || in[44] > 1) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(invitation, sizeof(*invitation));
    invitation->id = get_u64_le(in + 4);
    invitation->group_id = get_u64_le(in + 12);
    invitation->created_at = get_u64_le(in + 20);
    invitation->revoked_at = get_u64_le(in + 28);
    invitation->revoked = in[44] != 0;
    *state_version = get_u64_le(in + 36);
    if (invitation->id == 0 || invitation->group_id == 0 || *state_version == 0 ||
        (invitation->revoked ? invitation->revoked_at < invitation->created_at
                             : invitation->revoked_at != 0)) {
        return CORE_INVALID_ARGUMENT;
    }
    return CORE_OK;
}

static inline ErrorCode decode_invitation_record(const DeathboobsPage *page,
    DeathboobsInvitation *invitation, DeathboobsInvitationVerifier *verifier, u64 *state_version) {
    if (page->payload_size >= 4 &&
        get_u16_le(page->payload + 2) != DB_INVITATION_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (page->payload_size != DB_INVITATION_RECORD_SIZE) {
        return CORE_INVALID_ARGUMENT;
    }
    ErrorCode error = decode_invitation_response(page->payload, DB_INVITATION_RESPONSE_SIZE,
                                                invitation, state_version);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(verifier->bytes, page->payload + DB_INVITATION_RESPONSE_SIZE,
                             sizeof(verifier->bytes));
    }
    return error;
}

#endif
