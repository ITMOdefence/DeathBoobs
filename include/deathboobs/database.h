#ifndef DEATHBOOBS_DATABASE_H
#define DEATHBOOBS_DATABASE_H

#include <deathboobs/records.h>
#include <sys/string.h>

typedef struct DeathboobsDatabase DeathboobsDatabase;

typedef enum DeathboobsWriteOutcome {
    DEATHBOOBS_WRITE_UNKNOWN,
    DEATHBOOBS_WRITE_NOT_SAVED,
    DEATHBOOBS_WRITE_SAVED
} DeathboobsWriteOutcome;

typedef struct DeathboobsWriteResult {
    DeathboobsWriteOutcome outcome;
    /* If false for an open handle, close it and reopen before further use. */
    bool database_usable;
} DeathboobsWriteResult;

#define DEATHBOOBS_OPERATION_FINGERPRINT_SIZE 32
#define DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES 3984

typedef struct DeathboobsOperationKey {
    u64 author_id;
    u64 group_id; /* Zero for database-scoped operations such as group creation. */
    u64 operation_id;
} DeathboobsOperationKey;

typedef struct DeathboobsOperationRequest {
    DeathboobsOperationKey key;
    u16 kind;
    /* SHA-256 of the operation's canonical arguments. */
    u8 fingerprint[DEATHBOOBS_OPERATION_FINGERPRINT_SIZE];
} DeathboobsOperationRequest;

typedef struct DeathboobsOperationResult {
    DeathboobsOperationRequest request;
    u64 state_version;
    u64 map_version;
    u16 response_size;
    /* Operation-specific response, including assigned IDs. */
    u8 response[DEATHBOOBS_OPERATION_RESPONSE_MAX_BYTES];
} DeathboobsOperationResult;

typedef enum DeathboobsGroupOperationKind {
    DEATHBOOBS_OPERATION_CREATE_GROUP = 1,
    DEATHBOOBS_OPERATION_UPDATE_GROUP = 2,
    DEATHBOOBS_OPERATION_CLOSE_GROUP = 3,
    DEATHBOOBS_OPERATION_ADD_GROUP_MEMBER = 4,
    DEATHBOOBS_OPERATION_LEAVE_GROUP = 5,
    DEATHBOOBS_OPERATION_CREATE_INVITATION = 6,
    DEATHBOOBS_OPERATION_REVOKE_INVITATION = 7,
    DEATHBOOBS_OPERATION_JOIN_BY_INVITATION = 8,
    DEATHBOOBS_OPERATION_SAVE_GROUP_DETECTION = 9
} DeathboobsGroupOperationKind;

typedef struct DeathboobsGroupCommand {
    u64 operation_id;
    /* Retained for source compatibility. Commands derive the digest from their inputs. */
    u8 fingerprint[DEATHBOOBS_OPERATION_FINGERPRINT_SIZE];
} DeathboobsGroupCommand;

typedef struct DeathboobsGroupCreateInput {
    String owner_stable_id; /* Verified by the backend. */
    String owner_display_name;
    String name;
    DeathboobsTimestamp created_at;
    DeathboobsMapSettings map;
} DeathboobsGroupCreateInput;

typedef struct DeathboobsGroupUpdateInput {
    DeathboobsGroupId group_id;
    DeathboobsParticipantId author_id;
    u64 expected_state_version;
    const String *name; /* NULL keeps the current value. */
    const DeathboobsMapSettings *map; /* NULL keeps the current value. */
} DeathboobsGroupUpdateInput;

typedef ErrorCode (*DeathboobsGroupVisitor)(const DeathboobsGroup *group, void *context);
typedef ErrorCode (*DeathboobsParticipantVisitor)(const DeathboobsParticipant *participant,
                                                  void *context);
typedef ErrorCode (*DeathboobsMembershipVisitor)(const DeathboobsGroupMembership *membership,
                                                 void *context);

/* Creation input: Database assigns id; all other rules match Detection. */
typedef struct DeathboobsDetectionInput {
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
} DeathboobsDetectionInput;

typedef struct DeathboobsGroupDetectionInput {
    DeathboobsDetectionInput measurement;
    DeathboobsGroupId group_id;
    DeathboobsParticipantId author_id;
    u64 coordinate_system_id;
    bool has_confidence;
    bool has_geo;
    DeathboobsGeoPoint geo;
} DeathboobsGroupDetectionInput;

typedef ErrorCode (*DeathboobsMapPointVisitor)(const DeathboobsMapPoint *point, void *context);

typedef struct DeathboobsMapSnapshotPoint {
    DeathboobsMapPointId id;
    DeathboobsDetectionId detection_id;
    DeathboobsMapPointType type;
    i32 x;
    i32 y;
    bool has_geo;
    DeathboobsGeoPoint geo;
} DeathboobsMapSnapshotPoint;

typedef struct DeathboobsMapSnapshotCursor {
    DeathboobsGroupId group_id;
    u64 state_version;
    u64 map_state_version;
    DeathboobsMapPointId last_point_id;
} DeathboobsMapSnapshotCursor;

typedef enum DeathboobsMapSnapshotStatus {
    DEATHBOOBS_MAP_SNAPSHOT_MORE = 1,
    DEATHBOOBS_MAP_SNAPSHOT_END = 2,
    DEATHBOOBS_MAP_SNAPSHOT_EMPTY = 3,
    DEATHBOOBS_MAP_SNAPSHOT_RESTART = 4
} DeathboobsMapSnapshotStatus;

typedef struct DeathboobsMapSnapshotPage {
    DeathboobsGroupId group_id;
    DeathboobsMapSettings settings;
    u64 state_version;
    u64 map_state_version;
    usize point_count;
    DeathboobsMapSnapshotStatus status;
    DeathboobsMapSnapshotCursor cursor;
} DeathboobsMapSnapshotPage;

/*
 * Called in ascending (timestamp, detection_id) order. record is a borrowed
 * snapshot valid only for this call; copy it to retain it. A non-CORE_OK return
 * stops iteration and is propagated unchanged. context may be NULL.
 * Lookup calls are allowed from a visitor; mutation, close and nested visits
 * return CORE_INVALID_STATE. Calls are synchronous, single-threaded and must
 * be serialized by the application. A failed visit may have delivered a prefix.
 */
typedef ErrorCode (*DeathboobsDetectionVisitor)(
    const DeathboobsDetection *record, void *context);

/*
 * Opens/creates through Storage and rebuilds RAM indexes in one page pass.
 * Uses PUNos libmem for memory; links to Storage and Transaction public APIs.
 * No fake backend is linked implicitly by production code.
 * Normally out_database is written only on complete success. If cleanup after
 * a failed open itself fails and retains resources, the cleanup error is
 * returned and *out_database receives a CLOSE-ONLY handle for explicit retry;
 * queries/mutations on that handle return CORE_INVALID_STATE. Initialize the
 * output pointer to NULL and close any returned handle even after an error.
 * This exception prevents losing ownership when libmem cannot free a block.
 * Malformed records/page mappings or cross-record invariants return
 * CORE_INVALID_ARGUMENT;
 * unsupported record/page kinds return CORE_UNSUPPORTED. Dependency errors
 * propagate. No usable partially initialized Database is published.
 */
ErrorCode deathboobs_database_open(const String *path,
                                 DeathboobsDatabase **out_database);

/*
 * Closes Storage and releases indexes. NULL *database is a successful no-op;
 * database itself must not be NULL. A dependency failure may leave a handle
 * for retry: always inspect *database. After close has started, only another
 * close is permitted. A pending failed rollback is retried before closing.
 */
ErrorCode deathboobs_database_close(DeathboobsDatabase **database);

/* Exact scoped lookup, including after recovery. Outputs change only on success. */
ErrorCode deathboobs_database_get_operation_result(DeathboobsDatabase *database,
    const DeathboobsOperationKey *key, DeathboobsOperationResult *out_result);

/* Looks up a stored result with a known kind and digest. Typed mutations derive
 * their own digests. CORE_ALREADY_EXISTS means a different kind or digest.
 */
ErrorCode deathboobs_database_replay_operation(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsOperationResult *out_result);

/* The backend verifies stable_id before calling. IDs compare byte-for-byte.
 * A repeated registration returns the saved participant and display name
 * with DEATHBOOBS_WRITE_SAVED. The participant output changes only on success.
 */
ErrorCode deathboobs_database_register_participant(DeathboobsDatabase *database,
    const String *stable_id, const String *display_name,
    DeathboobsParticipant *out_participant, DeathboobsWriteResult *result);
ErrorCode deathboobs_database_get_participant(DeathboobsDatabase *database,
    DeathboobsParticipantId id, DeathboobsParticipant *out_participant);
ErrorCode deathboobs_database_find_participant(DeathboobsDatabase *database,
    const String *stable_id, DeathboobsParticipant *out_participant);
/* Visits every registered participant in ascending ID order, including those
 * without memberships. Same callback lifetime and rules as visit_groups.
 */
ErrorCode deathboobs_database_visit_participants(DeathboobsDatabase *database,
    DeathboobsParticipantVisitor visitor, void *context);

/* Exact retries return the original snapshot. A stale version or a reused
 * operation key with another fingerprint returns CORE_ALREADY_EXISTS.
 * The owner can update or close an open group. Its physical frame is fixed.
 */
ErrorCode deathboobs_database_create_group(DeathboobsDatabase *database,
    const DeathboobsGroupCreateInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroup *out_group, DeathboobsWriteResult *result);
ErrorCode deathboobs_database_update_group(DeathboobsDatabase *database,
    const DeathboobsGroupUpdateInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroup *out_group, DeathboobsWriteResult *result);
ErrorCode deathboobs_database_close_group(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsTimestamp closed_at, const DeathboobsGroupCommand *command,
    DeathboobsGroup *out_group, DeathboobsWriteResult *result);
ErrorCode deathboobs_database_get_group(DeathboobsDatabase *database,
    DeathboobsGroupId id, DeathboobsGroup *out_group);
ErrorCode deathboobs_database_get_map_settings(DeathboobsDatabase *database,
    DeathboobsGroupId id, DeathboobsMapSettings *out_map,
    u64 *out_state_version, u64 *out_map_state_version);
/* Visits all groups in ascending ID order. The snapshot is borrowed.
 * Callbacks may look up records; mutations, close and nested visits are blocked.
 */
ErrorCode deathboobs_database_visit_groups(DeathboobsDatabase *database,
    DeathboobsGroupVisitor visitor, void *context);

/* The authenticated owner adds a registered participant to an open group.
 * The authenticated participant can leave their own membership. The owner
 * keeps their membership. Exact retries replay the saved response.
 */
ErrorCode deathboobs_database_add_group_member(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsParticipantId participant_id, DeathboobsTimestamp joined_at,
    const DeathboobsGroupCommand *command, DeathboobsGroupMembership *out_membership,
    DeathboobsWriteResult *result);
ErrorCode deathboobs_database_leave_group(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    DeathboobsTimestamp left_at, const DeathboobsGroupCommand *command,
    DeathboobsGroupMembership *out_membership, DeathboobsWriteResult *result);
ErrorCode deathboobs_database_get_group_membership(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    DeathboobsGroupMembership *out_membership);
/* Visits active and former memberships in ascending participant ID order.
 * The snapshot is borrowed. The same callback rules as visit_groups apply.
 */
ErrorCode deathboobs_database_visit_group_members(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsMembershipVisitor visitor, void *context);

/* The authenticated owner issues invitations for an open group and can revoke them.
 * Verifiers are unique across the database, including revoked invitations.
 * Read results and saved responses contain invitation metadata only.
 */
ErrorCode deathboobs_database_create_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    const DeathboobsInvitationVerifier *verifier, DeathboobsTimestamp created_at,
    const DeathboobsGroupCommand *command, DeathboobsInvitation *out_invitation,
    DeathboobsWriteResult *result);
ErrorCode deathboobs_database_revoke_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsInvitationId invitation_id, DeathboobsTimestamp revoked_at,
    const DeathboobsGroupCommand *command, DeathboobsInvitation *out_invitation,
    DeathboobsWriteResult *result);
ErrorCode deathboobs_database_get_invitation(DeathboobsDatabase *database,
    DeathboobsInvitationId id, DeathboobsInvitation *out_invitation);
ErrorCode deathboobs_database_find_invitation(DeathboobsDatabase *database,
    const DeathboobsInvitationVerifier *verifier, DeathboobsInvitation *out_invitation);
/* The authenticated participant joins the specified group. A revoked
 * invitation rejects new requests, including for an existing membership.
 * Exact retries still return the original saved response.
 */
ErrorCode deathboobs_database_join_group_by_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    const DeathboobsInvitationVerifier *verifier, DeathboobsTimestamp joined_at,
    const DeathboobsGroupCommand *command, DeathboobsGroupMembership *out_membership,
    DeathboobsWriteResult *result);

/* Saves the detection and its map point together. Exact retries return the
 * original IDs and versions. An absent confidence has a zero numeric field.
 */
ErrorCode deathboobs_database_save_group_detection(DeathboobsDatabase *database,
    const DeathboobsGroupDetectionInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroupDetectionResult *out_detection, DeathboobsWriteResult *result);
/* Only look up a previously committed local-coordinate command. */
ErrorCode deathboobs_database_replay_legacy_group_detection(DeathboobsDatabase *database,
    const DeathboobsGroupDetectionInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroupDetectionResult *out_detection);
ErrorCode deathboobs_database_get_group_detection(DeathboobsDatabase *database,
    DeathboobsDetectionId id, DeathboobsGroupDetection *out_detection);
ErrorCode deathboobs_database_get_map_point(DeathboobsDatabase *database,
    DeathboobsMapPointId id, DeathboobsMapPoint *out_point);
/* Visits the group's points in ascending ID order. The same callback rules
 * as visit_groups apply.
 */
ErrorCode deathboobs_database_visit_group_points(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsMapPointVisitor visitor, void *context);

/* Pass NULL cursor to start. MORE and END return points in ascending ID order.
 * The last nonempty page returns END. Continuing from its cursor returns END
 * with zero points. EMPTY means the initial page had no points. RESTART
 * returns current settings and versions with zero points and a cleared cursor.
 * A continuation keeps the captured state version while the map version matches.
 * CORE_NOT_FOUND means the group is absent. On error out_page is unchanged and
 * the caller must discard any points written to the buffer. Cursor may point
 * to out_page->cursor. point_capacity must be positive.
 */
ErrorCode deathboobs_database_read_map_snapshot(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, const DeathboobsMapSnapshotCursor *cursor,
    DeathboobsMapSnapshotPoint *points, usize point_capacity, DeathboobsMapSnapshotPage *out_page);

/*
 * Mutations validate input, reserve index memory, then perform one append via
 * Transaction. IDs and records become visible only after successful commit.
 * On error outputs are unchanged and no ID is consumed. Failed rollback puts
 * the handle into an error state; only close is allowed. Errors from rollback
 * take precedence over the original error. Independent ID sequences exhaust
 * at DEATHBOOBS_ID_MAX and return CORE_OVERFLOW without wrapping.
 */
ErrorCode deathboobs_database_start_session(DeathboobsDatabase *database,
    DeathboobsTimestamp started_at, DeathboobsGameSession *out_session);

/* End must be >= start and >= every stored timestamp in this session. */
ErrorCode deathboobs_database_finish_session(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsTimestamp finished_at);

/* Only existing ACTIVE sessions accept detections with timestamp >= start. */
ErrorCode deathboobs_database_save_detection(DeathboobsDatabase *database,
    const DeathboobsDetectionInput *input, DeathboobsDetection *out_detection);

/* Lookups read/validate the indexed page; outputs are unchanged on error. */
ErrorCode deathboobs_database_get_session(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsGameSession *out_session);
ErrorCode deathboobs_database_get_detection(DeathboobsDatabase *database,
    DeathboobsDetectionId detection_id, DeathboobsDetection *out_detection);

/* Unknown session returns CORE_NOT_FOUND; a known empty session visits none. */
ErrorCode deathboobs_database_visit_session_history(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsDetectionVisitor visitor,
    void *context);

/* Global closed interval [from, to], both endpoints included; from <= to. */
ErrorCode deathboobs_database_visit_detections_between(DeathboobsDatabase *database,
    DeathboobsTimestamp from, DeathboobsTimestamp to,
    DeathboobsDetectionVisitor visitor, void *context);

/*
 * Unless stated otherwise: required NULL arguments or ID zero return
 * CORE_INVALID_ARGUMENT, missing IDs return CORE_NOT_FOUND, and forbidden
 * lifecycle/reentrant operations return CORE_INVALID_STATE. Input buffers and
 * output objects must be valid, aligned and disjoint from one another.
 */

#endif
