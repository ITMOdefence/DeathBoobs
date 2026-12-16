#ifndef DEATHBOOBS_RECORDS_H
#define DEATHBOOBS_RECORDS_H

#include <sys/core.h>

/*
 * Application records, not on-disk structures. Never persist sizeof(record)
 * bytes or depend on C member offsets, padding, enum size or bool encoding.
 * The versioned, little-endian wire contract is documented in docs/records.md.
 */
typedef u64 DeathboobsSessionId;
typedef u64 DeathboobsDetectionId;
typedef u64 DeathboobsTargetId;
typedef u64 DeathboobsParticipantId;
typedef u64 DeathboobsGroupId;
typedef u64 DeathboobsInvitationId;
typedef u64 DeathboobsMapPointId;
typedef u64 DeathboobsTimestamp;

/* IDs use this range. Zero is invalid, not an absence marker. */
#define DEATHBOOBS_ID_MIN ((u64)1)
#define DEATHBOOBS_ID_MAX ((u64)0xffffffffffffffffULL)

/* Unsigned milliseconds since 1970-01-01 00:00:00 UTC; zero is valid. */
#define DEATHBOOBS_TIME_UNITS_PER_SECOND ((u64)1000)
#define DEATHBOOBS_TIMESTAMP_MIN ((DeathboobsTimestamp)0)
#define DEATHBOOBS_TIMESTAMP_MAX \
    ((DeathboobsTimestamp)0xffffffffffffffffULL)

/*
 * Local Cartesian target coordinates in millimetres: x east, y north.
 * The application chooses one origin per session and keeps it unchanged.
 * Each axis is limited to [-1000, 1000] metres.
 */
#define DEATHBOOBS_COORDINATE_UNITS_PER_METRE ((i32)1000)
#define DEATHBOOBS_COORDINATE_MIN ((i32)-1000000)
#define DEATHBOOBS_COORDINATE_MAX ((i32)1000000)

/* Clockwise bearing from north in hundredths of a degree: [0, 360). */
#define DEATHBOOBS_AZIMUTH_UNITS_PER_DEGREE ((u32)100)
#define DEATHBOOBS_AZIMUTH_MIN ((u32)0)
#define DEATHBOOBS_AZIMUTH_MAX ((u32)35999)

/* Non-negative target distance in millimetres, at most 1000 metres. */
#define DEATHBOOBS_DISTANCE_UNITS_PER_METRE ((u32)1000)
#define DEATHBOOBS_DISTANCE_MIN ((u32)0)
#define DEATHBOOBS_DISTANCE_MAX ((u32)1000000)

/* Probability = confidence / scale; 10000 represents 100 percent. */
#define DEATHBOOBS_CONFIDENCE_SCALE ((u16)10000)
#define DEATHBOOBS_CONFIDENCE_MIN ((u16)0)
#define DEATHBOOBS_CONFIDENCE_MAX DEATHBOOBS_CONFIDENCE_SCALE

/* Owned, opaque bytes referencing an external frame; no NUL terminator. */
#define DEATHBOOBS_FRAME_REFERENCE_MIN_BYTES ((u16)1)
#define DEATHBOOBS_FRAME_REFERENCE_MAX_BYTES ((u16)256)

#define DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES ((u16)256)
#define DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES ((u16)128)

/* Nonempty byte strings without embedded NUL. Each buffer ends in NUL. */
typedef struct DeathboobsParticipant {
    DeathboobsParticipantId id;
    u16 stable_id_size;
    u16 display_name_size;
    char stable_id[DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES + 1];
    char display_name[DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES + 1];
} DeathboobsParticipant;

/* The codec writes the documented one-byte value, never a native C enum. */
typedef enum DeathboobsSessionStatus {
    DEATHBOOBS_SESSION_STATUS_ACTIVE = 1,
    DEATHBOOBS_SESSION_STATUS_FINISHED = 2
} DeathboobsSessionStatus;

/*
 * A session snapshot. ID and started_at are immutable after creation.
 * ACTIVE requires has_finished_at == false; FINISHED requires it to be true
 * and finished_at >= started_at. An absent finished_at is canonically zero.
 * The presence flag alone determines whether the value exists.
 */
typedef struct DeathboobsGameSession {
    DeathboobsSessionId id;
    DeathboobsTimestamp started_at;
    bool has_finished_at;
    DeathboobsTimestamp finished_at;
    DeathboobsSessionStatus status;
} DeathboobsGameSession;

#define DEATHBOOBS_GROUP_NAME_MAX_BYTES ((u16)128)
#define DEATHBOOBS_MAP_SCALE_ONE ((u32)1000000)

typedef struct DeathboobsMapSettings {
    u64 map_id;
    u64 map_version;
    u64 coordinate_system_id;
    /* Physical origin and map anchor/bounds are in millimetres. */
    i32 origin_east;
    i32 origin_north;
    i32 anchor_x;
    i32 anchor_y;
    i32 min_x;
    i32 min_y;
    i32 max_x;
    i32 max_y;
    u32 scale_ppm;
    u32 orientation; /* Clockwise hundredths of a degree, [0, 36000). */
} DeathboobsMapSettings;

typedef struct DeathboobsGroup {
    DeathboobsGroupId id;
    DeathboobsParticipantId owner_id;
    DeathboobsTimestamp owner_joined_at;
    DeathboobsTimestamp created_at;
    DeathboobsTimestamp closed_at;
    bool closed;
    u64 state_version;
    u64 map_state_version;
    DeathboobsGameSession session;
    DeathboobsMapSettings map;
    u16 name_size;
    char name[DEATHBOOBS_GROUP_NAME_MAX_BYTES + 1];
} DeathboobsGroup;

typedef enum DeathboobsGroupRole {
    DEATHBOOBS_GROUP_ROLE_OWNER = 1,
    DEATHBOOBS_GROUP_ROLE_MEMBER = 2
} DeathboobsGroupRole;

typedef struct DeathboobsGroupMembership {
    DeathboobsGroupId group_id;
    DeathboobsParticipantId participant_id;
    DeathboobsGroupRole role;
    bool active;
    DeathboobsTimestamp joined_at;
    DeathboobsTimestamp left_at; /* Present only when active is false. */
} DeathboobsGroupMembership;

#define DEATHBOOBS_INVITATION_VERIFIER_SIZE 32

/* A backend-computed verification value. Never pass the original code here. */
typedef struct DeathboobsInvitationVerifier {
    u8 bytes[DEATHBOOBS_INVITATION_VERIFIER_SIZE];
} DeathboobsInvitationVerifier;

typedef struct DeathboobsInvitation {
    DeathboobsInvitationId id;
    DeathboobsGroupId group_id;
    DeathboobsTimestamp created_at;
    DeathboobsTimestamp revoked_at; /* Present only when revoked is true. */
    bool revoked;
} DeathboobsInvitation;

/*
 * An immutable detection in an existing active session. Database validates
 * timestamp >= session.started_at; the standalone codec validates only this
 * record's values. Detections may arrive out of timestamp order.
 *
 * Optional fields have explicit presence flags. If has_target_id is false,
 * target_id must be zero. If has_frame_reference is false, its size and all
 * bytes must be zero. Otherwise size is in [1, MAX_BYTES]; bytes at and after
 * size must be zero. The presence flags, not those zero values, mean absence.
 *
 * frame_reference owns its bytes, may contain zero bytes, and is neither a
 * C string nor an image. Its application-defined encoding is not interpreted
 * by the database. All numeric measurements are required fixed-point values.
 */
typedef struct DeathboobsDetection {
    DeathboobsDetectionId id;
    DeathboobsSessionId session_id;
    DeathboobsTimestamp timestamp;
    bool has_target_id;
    DeathboobsTargetId target_id;
    i32 x;
    i32 y;
    u32 azimuth;
    u32 distance;
    u16 confidence;
    bool has_frame_reference;
    u16 frame_reference_size;
    u8 frame_reference[DEATHBOOBS_FRAME_REFERENCE_MAX_BYTES];
} DeathboobsDetection;

/* WGS 84, signed millionths of a degree. Zero is a valid position. */
typedef struct DeathboobsGeoPoint {
    i32 latitude_e6;
    i32 longitude_e6;
} DeathboobsGeoPoint;

typedef struct DeathboobsGroupDetection {
    DeathboobsDetection measurement;
    DeathboobsGroupId group_id;
    DeathboobsParticipantId author_id;
    u64 coordinate_system_id;
    DeathboobsMapPointId point_id;
    /* A false flag means confidence is absent and its numeric field is zero. */
    bool has_confidence;
    bool has_geo;
    DeathboobsGeoPoint geo;
} DeathboobsGroupDetection;

typedef enum DeathboobsMapPointType {
    DEATHBOOBS_MAP_POINT_TYPE_DETECTION = 1
} DeathboobsMapPointType;

typedef struct DeathboobsMapPoint {
    DeathboobsMapPointId id;
    DeathboobsDetectionId detection_id;
    DeathboobsGroupId group_id;
    DeathboobsSessionId session_id;
    u64 coordinate_system_id;
    DeathboobsMapPointType type;
    i32 x;
    i32 y;
    bool has_frame_reference;
    u16 frame_reference_size;
    u8 frame_reference[DEATHBOOBS_FRAME_REFERENCE_MAX_BYTES];
    bool has_geo;
    DeathboobsGeoPoint geo;
} DeathboobsMapPoint;

typedef struct DeathboobsGroupDetectionResult {
    DeathboobsGroupDetection detection;
    DeathboobsMapPoint point;
    u64 state_version;
    u64 map_state_version;
} DeathboobsGroupDetectionResult;

#endif
