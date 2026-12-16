#ifndef DEATHBOOBS_INTERNAL_GROUP_DETECTION_RECORD_H
#define DEATHBOOBS_INTERNAL_GROUP_DETECTION_RECORD_H

#include <deathboobs/database.h>
#include <deathboobs/record_codec.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_GROUP_DETECTION ((u16)6)
#define DB_GROUP_DETECTION_RECORD_VERSION ((u16)1)
#define DB_GROUP_DETECTION_GEO_VERSION ((u16)2)
#define DB_GEO_SIZE 8
#define DB_GROUP_DETECTION_MEASUREMENT_OFFSET 70

_Static_assert(DB_GROUP_DETECTION_MEASUREMENT_OFFSET + DEATHBOOBS_DETECTION_ENCODED_MAX_SIZE + DB_GEO_SIZE
               <= DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES, "Group detection and point must fit in one page");

static inline void populate_map_point(const DeathboobsGroupDetection *detection,
                                      DeathboobsMapPoint *point) {
    const DeathboobsDetection *measurement = &detection->measurement;
    deathboobs_bytes_zero(point, sizeof(*point));
    point->id = detection->point_id;
    point->detection_id = measurement->id;
    point->group_id = detection->group_id;
    point->session_id = measurement->session_id;
    point->coordinate_system_id = detection->coordinate_system_id;
    point->type = DEATHBOOBS_MAP_POINT_TYPE_DETECTION;
    point->has_geo = detection->has_geo;
    point->geo = detection->geo;
    point->x = measurement->x;
    point->y = measurement->y;
    point->has_frame_reference = measurement->has_frame_reference;
    point->frame_reference_size = measurement->frame_reference_size;
    deathboobs_bytes_copy(point->frame_reference, measurement->frame_reference,
                          sizeof(point->frame_reference));
}

static inline bool geo_valid(DeathboobsGeoPoint geo) {
    return geo.latitude_e6 >= -90000000 && geo.latitude_e6 <= 90000000 &&
           geo.longitude_e6 >= -180000000 && geo.longitude_e6 <= 180000000;
}

static inline void encode_geo(u8 *out, DeathboobsGeoPoint geo) {
    put_u32_le(out, (u32)geo.latitude_e6);
    put_u32_le(out + 4, (u32)geo.longitude_e6);
}

static inline bool group_detection_fields_valid(const DeathboobsGroupDetectionResult *record) {
    const DeathboobsGroupDetection *detection = &record->detection;
    if (detection->has_geo && (!geo_valid(detection->geo) ||
        detection->measurement.x != 0 || detection->measurement.y != 0)) {
        return false;
    }
    return detection->group_id != 0 && detection->author_id != 0 &&
           detection->coordinate_system_id != 0 && detection->point_id != 0 &&
           (detection->has_confidence || detection->measurement.confidence == 0) &&
           record->state_version != 0 && record->map_state_version != 0 &&
           record->map_state_version <= record->state_version;
}

static inline ErrorCode encode_group_detection_record(const DeathboobsGroupDetectionResult *record,
                                                      DeathboobsPage *page) {
    const DeathboobsGroupDetection *detection = &record->detection;
    if (!group_detection_fields_valid(record) || record->point.id != detection->point_id ||
        record->point.detection_id != detection->measurement.id ||
        record->point.type != DEATHBOOBS_MAP_POINT_TYPE_DETECTION) {
        return CORE_INVALID_ARGUMENT;
    }

    deathboobs_bytes_zero(page, sizeof(*page));
    u8 *out = page->payload;
    usize measurement_size;
    ErrorCode error = deathboobs_detection_encode(&detection->measurement,
        out + DB_GROUP_DETECTION_MEASUREMENT_OFFSET,
        sizeof(page->payload) - DB_GROUP_DETECTION_MEASUREMENT_OFFSET, &measurement_size);
    if (error != CORE_OK) {
        return error;
    }
    page->type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
    page->payload_size = DB_GROUP_DETECTION_MEASUREMENT_OFFSET + (u32)measurement_size;
    put_u16_le(out, DB_RECORD_KIND_GROUP_DETECTION);
    if (detection->has_geo) {
        encode_geo(out + page->payload_size, detection->geo);
        page->payload_size += DB_GEO_SIZE;
    }
    put_u16_le(out + 2, detection->has_geo ? DB_GROUP_DETECTION_GEO_VERSION
                                           : DB_GROUP_DETECTION_RECORD_VERSION);
    put_u64_le(out + 4, detection->group_id);
    put_u64_le(out + 12, detection->author_id);
    put_u64_le(out + 20, detection->coordinate_system_id);
    put_u64_le(out + 28, record->state_version);
    put_u64_le(out + 36, record->map_state_version);
    put_u64_le(out + 44, record->point.id);
    put_u64_le(out + 52, detection->point_id);
    put_u64_le(out + 60, record->point.detection_id);
    out[68] = (u8)record->point.type;
    out[69] = detection->has_confidence;
    return CORE_OK;
}

static inline ErrorCode decode_group_detection_record(const u8 *in, usize size,
    DeathboobsGroupDetectionResult *record) {
    if (size < 4) {
        return CORE_INVALID_ARGUMENT;
    }
    bool geo = get_u16_le(in + 2) == DB_GROUP_DETECTION_GEO_VERSION;
    if (get_u16_le(in) != DB_RECORD_KIND_GROUP_DETECTION ||
        (!geo && get_u16_le(in + 2) != DB_GROUP_DETECTION_RECORD_VERSION)) {
        return CORE_UNSUPPORTED;
    }
    if (size < DB_GROUP_DETECTION_MEASUREMENT_OFFSET + (geo ? DB_GEO_SIZE : 0) ||
        in[68] != DEATHBOOBS_MAP_POINT_TYPE_DETECTION || in[69] > 1) {
        return CORE_INVALID_ARGUMENT;
    }

    deathboobs_bytes_zero(record, sizeof(*record));
    DeathboobsGroupDetection *detection = &record->detection;
    if (geo) {
        size -= DB_GEO_SIZE;
        detection->has_geo = true;
        detection->geo.latitude_e6 = (i32)get_u32_le(in + size);
        detection->geo.longitude_e6 = (i32)get_u32_le(in + size + 4);
    }
    ErrorCode error = deathboobs_detection_decode(in + DB_GROUP_DETECTION_MEASUREMENT_OFFSET,
        size - DB_GROUP_DETECTION_MEASUREMENT_OFFSET, &detection->measurement);
    if (error != CORE_OK) {
        return error;
    }
    detection->group_id = get_u64_le(in + 4);
    detection->author_id = get_u64_le(in + 12);
    detection->coordinate_system_id = get_u64_le(in + 20);
    record->state_version = get_u64_le(in + 28);
    record->map_state_version = get_u64_le(in + 36);
    detection->point_id = get_u64_le(in + 52);
    detection->has_confidence = in[69] != 0;
    if (!group_detection_fields_valid(record) || detection->point_id != get_u64_le(in + 44) ||
        detection->measurement.id != get_u64_le(in + 60)) {
        return CORE_INVALID_ARGUMENT;
    }
    populate_map_point(detection, &record->point);
    return CORE_OK;
}

#endif
