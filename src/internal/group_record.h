#ifndef DEATHBOOBS_INTERNAL_GROUP_RECORD_H
#define DEATHBOOBS_INTERNAL_GROUP_RECORD_H

#include <deathboobs/records.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_GROUP ((u16)3)
#define DB_GROUP_RECORD_VERSION ((u16)1)
#define DB_GROUP_MAP_SIZE 64
#define DB_GROUP_MAP_OFFSET 71
#define DB_GROUP_NAME_OFFSET (DB_GROUP_MAP_OFFSET + DB_GROUP_MAP_SIZE)

static inline bool map_settings_valid(const DeathboobsMapSettings *map) {
    return map->map_id != 0 && map->map_version != 0 && map->coordinate_system_id != 0 &&
           map->scale_ppm != 0 && map->orientation <= DEATHBOOBS_AZIMUTH_MAX &&
           map->min_x < map->max_x && map->min_y < map->max_y &&
           map->min_x <= map->anchor_x && map->anchor_x <= map->max_x &&
           map->min_y <= map->anchor_y && map->anchor_y <= map->max_y;
}

static inline bool same_physical_frame(const DeathboobsMapSettings *left,
                                       const DeathboobsMapSettings *right) {
    return left->coordinate_system_id == right->coordinate_system_id &&
           left->origin_east == right->origin_east && left->origin_north == right->origin_north;
}

static inline void encode_group_map(u8 *out, const DeathboobsMapSettings *map) {
    put_u64_le(out, map->map_id);
    put_u64_le(out + 8, map->map_version);
    put_u64_le(out + 16, map->coordinate_system_id);
    put_u32_le(out + 24, (u32)map->origin_east);
    put_u32_le(out + 28, (u32)map->origin_north);
    put_u32_le(out + 32, (u32)map->anchor_x);
    put_u32_le(out + 36, (u32)map->anchor_y);
    put_u32_le(out + 40, (u32)map->min_x);
    put_u32_le(out + 44, (u32)map->min_y);
    put_u32_le(out + 48, (u32)map->max_x);
    put_u32_le(out + 52, (u32)map->max_y);
    put_u32_le(out + 56, map->scale_ppm);
    put_u32_le(out + 60, map->orientation);
}

static inline i32 group_i32(const u8 *in) {
    u32 value = get_u32_le(in);
    return value <= 0x7fffffffU ? (i32)value : -1 - (i32)~value;
}

static inline void decode_group_map(const u8 *in, DeathboobsMapSettings *map) {
    map->map_id = get_u64_le(in);
    map->map_version = get_u64_le(in + 8);
    map->coordinate_system_id = get_u64_le(in + 16);
    map->origin_east = group_i32(in + 24);
    map->origin_north = group_i32(in + 28);
    map->anchor_x = group_i32(in + 32);
    map->anchor_y = group_i32(in + 36);
    map->min_x = group_i32(in + 40);
    map->min_y = group_i32(in + 44);
    map->max_x = group_i32(in + 48);
    map->max_y = group_i32(in + 52);
    map->scale_ppm = get_u32_le(in + 56);
    map->orientation = get_u32_le(in + 60);
}

static inline bool same_group_map(const DeathboobsMapSettings *left,
                                  const DeathboobsMapSettings *right) {
    u8 left_bytes[DB_GROUP_MAP_SIZE], right_bytes[DB_GROUP_MAP_SIZE];
    encode_group_map(left_bytes, left);
    encode_group_map(right_bytes, right);
    for (usize i = 0; i < DB_GROUP_MAP_SIZE; ++i) {
        if (left_bytes[i] != right_bytes[i]) {
            return false;
        }
    }
    return true;
}

static inline bool group_fields_valid(const DeathboobsGroup *group) {
    return group->id != 0 && group->owner_id != 0 && group->session.id != 0 &&
           group->state_version != 0 && group->map_state_version != 0 &&
           group->map_state_version <= group->state_version && group->owner_joined_at == group->created_at &&
           (group->closed ? group->closed_at >= group->created_at : group->closed_at == 0) &&
           map_settings_valid(&group->map) &&
           record_text_valid(group->name, group->name_size, DEATHBOOBS_GROUP_NAME_MAX_BYTES);
}

static inline ErrorCode encode_group_record(const DeathboobsGroup *group, DeathboobsPage *page) {
    DeathboobsSessionStatus status = group->closed ? DEATHBOOBS_SESSION_STATUS_FINISHED
                                                 : DEATHBOOBS_SESSION_STATUS_ACTIVE;
    if (!group_fields_valid(group) || group->session.status != status ||
        group->session.started_at != group->created_at ||
        group->session.has_finished_at != group->closed ||
        group->session.finished_at != group->closed_at) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(page, sizeof(*page));
    page->type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
    page->payload_size = DB_GROUP_NAME_OFFSET + (u32)group->name_size;
    u8 *out = page->payload;
    put_u16_le(out, DB_RECORD_KIND_GROUP);
    put_u16_le(out + 2, DB_GROUP_RECORD_VERSION);
    put_u64_le(out + 4, group->id);
    put_u64_le(out + 12, group->owner_id);
    put_u64_le(out + 20, group->owner_joined_at);
    put_u64_le(out + 28, group->created_at);
    put_u64_le(out + 36, group->closed_at);
    put_u64_le(out + 44, group->state_version);
    put_u64_le(out + 52, group->map_state_version);
    put_u64_le(out + 60, group->session.id);
    out[68] = group->closed;
    put_u16_le(out + 69, group->name_size);
    encode_group_map(out + DB_GROUP_MAP_OFFSET, &group->map);
    deathboobs_bytes_copy(out + DB_GROUP_NAME_OFFSET, group->name, group->name_size);
    return CORE_OK;
}

static inline ErrorCode decode_group_record(const u8 *in, usize size, DeathboobsGroup *group) {
    if (size < 4) {
        return CORE_INVALID_ARGUMENT;
    }
    if (get_u16_le(in) != DB_RECORD_KIND_GROUP || get_u16_le(in + 2) != DB_GROUP_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (size < DB_GROUP_NAME_OFFSET || in[68] > 1) {
        return CORE_INVALID_ARGUMENT;
    }
    u16 name_size = get_u16_le(in + 69);
    if (size != DB_GROUP_NAME_OFFSET + (usize)name_size ||
        name_size > DEATHBOOBS_GROUP_NAME_MAX_BYTES) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_zero(group, sizeof(*group));
    group->id = get_u64_le(in + 4);
    group->owner_id = get_u64_le(in + 12);
    group->owner_joined_at = get_u64_le(in + 20);
    group->created_at = get_u64_le(in + 28);
    group->closed_at = get_u64_le(in + 36);
    group->state_version = get_u64_le(in + 44);
    group->map_state_version = get_u64_le(in + 52);
    group->session.id = get_u64_le(in + 60);
    group->closed = in[68] != 0;
    group->session.started_at = group->created_at;
    group->session.finished_at = group->closed_at;
    group->session.has_finished_at = group->closed;
    group->session.status = group->closed ? DEATHBOOBS_SESSION_STATUS_FINISHED
                                         : DEATHBOOBS_SESSION_STATUS_ACTIVE;
    decode_group_map(in + DB_GROUP_MAP_OFFSET, &group->map);
    group->name_size = name_size;
    deathboobs_bytes_copy(group->name, in + DB_GROUP_NAME_OFFSET, name_size);
    return group_fields_valid(group) ? CORE_OK : CORE_INVALID_ARGUMENT;
}

#endif
