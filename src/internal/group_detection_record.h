#ifndef DEATHBOOBS_INTERNAL_GROUP_DETECTION_RECORD_H
#define DEATHBOOBS_INTERNAL_GROUP_DETECTION_RECORD_H

#include <deathboobs/record_codec.h>
#include "bytes.h"
#include "versioned_record.h"

#define DB_RECORD_KIND_GROUP_DETECTION ((u16)6)
#define DB_GROUP_DETECTION_RECORD_VERSION ((u16)1)
#define DB_GROUP_DETECTION_MEASUREMENT_OFFSET 70

_Static_assert(DB_GROUP_DETECTION_MEASUREMENT_OFFSET + DEATHBOOBS_DETECTION_ENCODED_MAX_SIZE
               <= DEATHBOOBS_PAGE_PAYLOAD_SIZE, "Group detection and point must fit in one page");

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
    point->x = measurement->x;
    point->y = measurement->y;
    point->has_frame_reference = measurement->has_frame_reference;
    point->frame_reference_size = measurement->frame_reference_size;
    deathboobs_bytes_copy(point->frame_reference, measurement->frame_reference,
                          sizeof(point->frame_reference));
}

static inline bool group_detection_fields_valid(const DeathboobsGroupDetectionResult *record) {
    const DeathboobsGroupDetection *detection = &record->detection;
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
    put_u16_le(out + 2, DB_GROUP_DETECTION_RECORD_VERSION);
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
    if (get_u16_le(in) != DB_RECORD_KIND_GROUP_DETECTION ||
        get_u16_le(in + 2) != DB_GROUP_DETECTION_RECORD_VERSION) {
        return CORE_UNSUPPORTED;
    }
    if (size < DB_GROUP_DETECTION_MEASUREMENT_OFFSET ||
        in[68] != DEATHBOOBS_MAP_POINT_TYPE_DETECTION || in[69] > 1) {
        return CORE_INVALID_ARGUMENT;
    }

    deathboobs_bytes_zero(record, sizeof(*record));
    DeathboobsGroupDetection *detection = &record->detection;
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
