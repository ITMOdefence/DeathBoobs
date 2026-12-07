#ifndef DEATHBOOBS_INTERNAL_MEMBERSHIP_RECORD_H
#define DEATHBOOBS_INTERNAL_MEMBERSHIP_RECORD_H

#include <deathboobs/records.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_MEMBERSHIP ((u16)4)
#define DB_MEMBERSHIP_RECORD_VERSION ((u16)1)
#define DB_MEMBERSHIP_RECORD_SIZE 46

static inline void encode_membership_record(u8 *out,
    const DeathboobsGroupMembership *membership, u64 state_version) {
    put_u16_le(out, DB_RECORD_KIND_MEMBERSHIP);
    put_u16_le(out + 2, DB_MEMBERSHIP_RECORD_VERSION);
    put_u64_le(out + 4, membership->group_id);
    put_u64_le(out + 12, membership->participant_id);
    put_u64_le(out + 20, membership->joined_at);
    put_u64_le(out + 28, membership->left_at);
    put_u64_le(out + 36, state_version);
    out[44] = (u8)membership->role;
    out[45] = membership->active;
}

static inline ErrorCode decode_membership_record(const u8 *in, usize size,
    DeathboobsGroupMembership *membership, u64 *state_version) {
    if (size < 4) {
        return CORE_INVALID_ARGUMENT;
    }
    if (get_u16_le(in) != DB_RECORD_KIND_MEMBERSHIP ||
        get_u16_le(in + 2) != DB_MEMBERSHIP_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (size != DB_MEMBERSHIP_RECORD_SIZE || in[45] > 1 ||
        (in[44] != DEATHBOOBS_GROUP_ROLE_OWNER && in[44] != DEATHBOOBS_GROUP_ROLE_MEMBER)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(membership, sizeof(*membership));
    membership->group_id = get_u64_le(in + 4);
    membership->participant_id = get_u64_le(in + 12);
    membership->joined_at = get_u64_le(in + 20);
    membership->left_at = get_u64_le(in + 28);
    *state_version = get_u64_le(in + 36);
    membership->role = (DeathboobsGroupRole)in[44];
    membership->active = in[45] != 0;
    if (membership->group_id == 0 || membership->participant_id == 0 || *state_version == 0 ||
        (membership->active ? membership->left_at != 0 : membership->left_at < membership->joined_at) ||
        (membership->role == DEATHBOOBS_GROUP_ROLE_OWNER && !membership->active)) {
        return CORE_INVALID_ARGUMENT;
    }
    return CORE_OK;
}

#endif
