#include <deathboobs/database.h>
#include <deathboobs/record_codec.h>
#include <deathboobs/transaction.h>
#include <sys/memory.h>
#include "../internal/bytes.h"
#include "../internal/database_write.h"
#include "../internal/group_detection_record.h"
#include "../internal/group_record.h"
#include "../internal/invitation_record.h"
#include "../internal/membership_record.h"
#include "../internal/operation_fingerprint.h"
#include "../internal/operation_record.h"
#include "../internal/participant_record.h"

typedef struct SessionEntry {
    DeathboobsGameSession record;
    DeathboobsPageId page_id;
    DeathboobsGroupId group_id;
    bool has_detections;
    DeathboobsTimestamp latest_detection;
} SessionEntry;

typedef struct DetectionEntry {
    DeathboobsDetectionId id;
    DeathboobsSessionId session_id;
    DeathboobsTimestamp timestamp;
    DeathboobsPageId page_id;
} DetectionEntry;

typedef struct OperationEntry {
    DeathboobsOperationKey key;
    DeathboobsPageId page_id;
} OperationEntry;

typedef struct ParticipantEntry {
    DeathboobsParticipantId id;
    DeathboobsPageId page_id;
} ParticipantEntry;

typedef struct ParticipantIdentityEntry {
    ParticipantEntry reference;
    u16 size;
    char data[DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES];
} ParticipantIdentityEntry;

typedef struct GroupEntry {
    DeathboobsGroupId id;
    DeathboobsPageId page_id;
    u64 state_version;
    u64 map_state_version;
} GroupEntry;

typedef struct GroupPointEntry {
    DeathboobsGroupId group_id;
    DeathboobsDetectionId detection_id;
    DeathboobsMapPointId point_id;
    DeathboobsPageId page_id;
} GroupPointEntry;

typedef struct InvitationEntry {
    DeathboobsInvitation invitation;
    DeathboobsInvitationVerifier verifier;
} InvitationEntry;

typedef struct InvitationVerifierEntry {
    DeathboobsInvitationVerifier verifier;
    DeathboobsInvitationId id;
} InvitationVerifierEntry;

typedef struct Index {
    MemoryBlock memory;
    usize capacity;
} Index;

typedef enum DetectionOrder {
    ORDER_ID,
    ORDER_SESSION_TIME,
    ORDER_TIME
} DetectionOrder;

typedef enum GroupPointOrder {
    GROUP_POINT_BY_DETECTION,
    GROUP_POINT_BY_ID,
    GROUP_POINT_BY_GROUP
} GroupPointOrder;

struct DeathboobsDatabase {
    MemoryBlock owned;
    DeathboobsStorage *storage;
    DeathboobsTransaction *pending;
    Index sessions;
    Index detections;
    Index session_history;
    Index time_history;
    Index operations;
    Index participants;
    Index participant_identities;
    Index groups;
    Index memberships;
    Index invitations;
    Index invitation_verifiers;
    Index group_detections;
    Index map_points;
    Index group_points;
    usize session_count;
    usize detection_count;
    usize operation_count;
    usize participant_count;
    usize group_count;
    usize membership_count;
    usize invitation_count;
    usize group_point_count;
    u64 page_count;
    u64 max_session_id;
    u64 max_detection_id;
    DeathboobsParticipantId max_participant_id;
    DeathboobsGroupId max_group_id;
    DeathboobsInvitationId max_invitation_id;
    DeathboobsMapPointId max_point_id;
    bool visiting;
    bool poisoned;
    bool closing;
};

static SessionEntry *sessions(DeathboobsDatabase *database) {
    return (SessionEntry *)database->sessions.memory.data;
}

static DetectionEntry *detections(Index *index) {
    return (DetectionEntry *)index->memory.data;
}

static ErrorCode ready(const DeathboobsDatabase *database, bool writing) {
    if (database == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    if (database->poisoned || database->closing ||
        (writing && database->visiting)) {
        return CORE_INVALID_STATE;
    }
    return CORE_OK;
}

/* Capacity may grow on a failed write, but logical index contents never do. */
static ErrorCode reserve(Index *index, usize needed, usize item_size) {
    if (needed <= index->capacity) {
        return CORE_OK;
    }
    usize capacity = index->capacity == 0 ? 8 : index->capacity;
    while (capacity < needed) {
        if (capacity > USIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    if (capacity > USIZE_MAX / item_size) {
        return CORE_OVERFLOW;
    }
    ErrorCode error = memory_reallocate(&index->memory, capacity * item_size);
    if (error == CORE_OK) {
        index->capacity = capacity;
    }
    return error;
}

static usize session_position(DeathboobsDatabase *database, u64 id) {
    usize low = 0;
    usize high = database->session_count;
    SessionEntry *entries = sessions(database);
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (entries[middle].record.id < id) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

static bool find_session(DeathboobsDatabase *database, u64 id,
                         usize *out_position) {
    usize position = session_position(database, id);
    *out_position = position;
    return position < database->session_count &&
           sessions(database)[position].record.id == id;
}

static bool entry_less(const DetectionEntry *left, const DetectionEntry *right,
                       DetectionOrder order) {
    if (order == ORDER_ID) {
        return left->id < right->id;
    }
    if (order == ORDER_SESSION_TIME && left->session_id != right->session_id) {
        return left->session_id < right->session_id;
    }
    if (left->timestamp != right->timestamp) {
        return left->timestamp < right->timestamp;
    }
    return left->id < right->id;
}

static usize detection_position(Index *index, usize count,
    const DetectionEntry *key, DetectionOrder order) {
    DetectionEntry *entries = detections(index);
    usize low = 0;
    usize high = count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (entry_less(&entries[middle], key, order)) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

static bool find_detection(DeathboobsDatabase *database, u64 id,
                           usize *out_position) {
    DetectionEntry key;
    deathboobs_bytes_zero(&key, sizeof(key));
    key.id = id;
    usize position = detection_position(&database->detections,
        database->detection_count, &key, ORDER_ID);
    *out_position = position;
    return position < database->detection_count &&
           detections(&database->detections)[position].id == id;
}

static bool group_point_less(const GroupPointEntry *left, const GroupPointEntry *right,
                             GroupPointOrder order) {
    if (order == GROUP_POINT_BY_DETECTION) {
        return left->detection_id < right->detection_id;
    }
    if (order == GROUP_POINT_BY_GROUP && left->group_id != right->group_id) {
        return left->group_id < right->group_id;
    }
    return left->point_id < right->point_id;
}

static usize group_point_position(const Index *index, usize count,
    const GroupPointEntry *key, GroupPointOrder order) {
    const GroupPointEntry *entries = (const GroupPointEntry *)index->memory.data;
    usize low = 0;
    usize high = count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (group_point_less(&entries[middle], key, order)) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

static const GroupPointEntry *find_group_point(const DeathboobsDatabase *database,
    const Index *index, const GroupPointEntry *key, GroupPointOrder order) {
    usize position = group_point_position(index, database->group_point_count, key, order);
    const GroupPointEntry *entries = (const GroupPointEntry *)index->memory.data;
    if (position == database->group_point_count || group_point_less(key, &entries[position], order)) {
        return NULL;
    }
    return &entries[position];
}

static ErrorCode reserve_group_point(DeathboobsDatabase *database) {
    if (database->group_point_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    Index *indexes[] = {&database->group_detections, &database->map_points, &database->group_points};
    for (usize i = 0; i < sizeof(indexes) / sizeof(indexes[0]); ++i) {
        ErrorCode error = reserve(indexes[i], database->group_point_count + 1,
                                  sizeof(GroupPointEntry));
        if (error != CORE_OK) {
            return error;
        }
    }
    return CORE_OK;
}

static ErrorCode reserve_session(DeathboobsDatabase *database) {
    if (database->session_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    return reserve(&database->sessions, database->session_count + 1,
                   sizeof(SessionEntry));
}

static ErrorCode reserve_detection(DeathboobsDatabase *database) {
    if (database->detection_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    usize needed = database->detection_count + 1;
    ErrorCode error = reserve(&database->detections, needed,
                              sizeof(DetectionEntry));
    if (error != CORE_OK) {
        return error;
    }
    error = reserve(&database->session_history, needed, sizeof(DetectionEntry));
    if (error != CORE_OK) {
        return error;
    }
    return reserve(&database->time_history, needed, sizeof(DetectionEntry));
}

/* Publication helpers are infallible; all memory has already been reserved. */
static void insert_session(DeathboobsDatabase *database,
    const DeathboobsGameSession *record, DeathboobsPageId page_id) {
    usize position = session_position(database, record->id);
    SessionEntry *entries = sessions(database);
    for (usize i = database->session_count; i > position; --i) {
        deathboobs_bytes_copy(&entries[i], &entries[i - 1], sizeof(entries[i]));
    }
    SessionEntry entry;
    deathboobs_bytes_zero(&entry, sizeof(entry));
    deathboobs_bytes_copy(&entry.record, record, sizeof(entry.record));
    entry.page_id = page_id;
    deathboobs_bytes_copy(&entries[position], &entry, sizeof(entry));
    ++database->session_count;
    if (record->id > database->max_session_id) {
        database->max_session_id = record->id;
    }
}

static void insert_reference(Index *index, usize count,
    const DetectionEntry *entry, DetectionOrder order) {
    usize position = detection_position(index, count, entry, order);
    DetectionEntry *entries = detections(index);
    for (usize i = count; i > position; --i) {
        deathboobs_bytes_copy(&entries[i], &entries[i - 1], sizeof(entries[i]));
    }
    deathboobs_bytes_copy(&entries[position], entry, sizeof(*entry));
}

static void track_session_detection(DeathboobsDatabase *database,
    const DeathboobsDetection *record, usize session_index) {
    if (record->id > database->max_detection_id) {
        database->max_detection_id = record->id;
    }
    SessionEntry *session = &sessions(database)[session_index];
    if (!session->has_detections || record->timestamp > session->latest_detection) {
        session->latest_detection = record->timestamp;
    }
    session->has_detections = true;
}

static void insert_detection(DeathboobsDatabase *database,
    const DeathboobsDetection *record, DeathboobsPageId page_id,
    usize session_index) {
    DetectionEntry entry;
    deathboobs_bytes_zero(&entry, sizeof(entry));
    entry.id = record->id;
    entry.session_id = record->session_id;
    entry.timestamp = record->timestamp;
    entry.page_id = page_id;
    usize count = database->detection_count;
    insert_reference(&database->detections, count, &entry, ORDER_ID);
    insert_reference(&database->session_history, count, &entry,
                     ORDER_SESSION_TIME);
    insert_reference(&database->time_history, count, &entry, ORDER_TIME);
    ++database->detection_count;
    track_session_detection(database, record, session_index);
}

static ErrorCode page_shape(const DeathboobsPage *page, u64 expected_id) {
    if (page->id != expected_id || page->flags != 0 || page->generation != 0 ||
        page->payload_size > DEATHBOOBS_PAGE_PAYLOAD_SIZE) {
        return CORE_INVALID_ARGUMENT;
    }
    return CORE_OK;
}

static ErrorCode load_session(DeathboobsDatabase *database, u64 page_id,
                              DeathboobsGameSession *out_record) {
    DeathboobsPage page;
    ErrorCode error = deathboobs_storage_page_read(database->storage,
                                                  page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    error = page_shape(&page, page_id);
    if (error != CORE_OK || page.type != DEATHBOOBS_PAGE_TYPE_SESSIONS) {
        return CORE_INVALID_ARGUMENT;
    }
    return deathboobs_game_session_decode(page.payload, page.payload_size,
                                          out_record);
}

static ErrorCode load_detection(DeathboobsDatabase *database,
    const DetectionEntry *reference, DeathboobsDetection *out_record) {
    DeathboobsPage page;
    ErrorCode error = deathboobs_storage_page_read(database->storage,
                                                  reference->page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    error = page_shape(&page, reference->page_id);
    if (error != CORE_OK || page.type != DEATHBOOBS_PAGE_TYPE_DETECTIONS) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsDetection record;
    error = deathboobs_detection_decode(page.payload, page.payload_size, &record);
    if (error != CORE_OK) {
        return error;
    }
    if (record.id != reference->id || record.session_id != reference->session_id ||
        record.timestamp != reference->timestamp) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_record, &record, sizeof(record));
    return CORE_OK;
}

static ErrorCode replay_session(DeathboobsDatabase *database,
    const DeathboobsGameSession *record, u64 page_id) {
    usize position;
    if (!find_session(database, record->id, &position)) {
        if (record->status != DEATHBOOBS_SESSION_STATUS_ACTIVE) {
            return CORE_INVALID_ARGUMENT;
        }
        ErrorCode error = reserve_session(database);
        if (error != CORE_OK) {
            return error;
        }
        insert_session(database, record, page_id);
        return CORE_OK;
    }
    SessionEntry *existing = &sessions(database)[position];
    if (existing->group_id != 0 ||
        existing->record.status != DEATHBOOBS_SESSION_STATUS_ACTIVE ||
        record->status != DEATHBOOBS_SESSION_STATUS_FINISHED ||
        existing->record.started_at != record->started_at ||
        (existing->has_detections &&
         record->finished_at < existing->latest_detection)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(&existing->record, record, sizeof(existing->record));
    existing->page_id = page_id;
    return CORE_OK;
}

static ErrorCode replay_detection(DeathboobsDatabase *database,
    const DeathboobsDetection *record, u64 page_id) {
    usize session_index;
    usize detection_index;
    GroupPointEntry key = {.detection_id = record->id};
    if (!find_session(database, record->session_id, &session_index) ||
        sessions(database)[session_index].group_id != 0 ||
        sessions(database)[session_index].record.status !=
            DEATHBOOBS_SESSION_STATUS_ACTIVE ||
        record->timestamp < sessions(database)[session_index].record.started_at ||
        find_detection(database, record->id, &detection_index) ||
        find_group_point(database, &database->group_detections, &key, GROUP_POINT_BY_DETECTION)) {
        return CORE_INVALID_ARGUMENT;
    }
    ErrorCode error = reserve_detection(database);
    if (error != CORE_OK) {
        return error;
    }
    insert_detection(database, record, page_id, session_index);
    return CORE_OK;
}

static int compare_operation_keys(const DeathboobsOperationKey *left,
                                  const DeathboobsOperationKey *right) {
    if (left->author_id != right->author_id) {
        return left->author_id < right->author_id ? -1 : 1;
    }
    if (left->group_id != right->group_id) {
        return left->group_id < right->group_id ? -1 : 1;
    }
    if (left->operation_id != right->operation_id) {
        return left->operation_id < right->operation_id ? -1 : 1;
    }
    return 0;
}

static bool find_operation(const DeathboobsDatabase *database,
    const DeathboobsOperationKey *key, usize *position) {
    const OperationEntry *entries = (const OperationEntry *)database->operations.memory.data;
    usize low = 0;
    usize high = database->operation_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (compare_operation_keys(&entries[middle].key, key) < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->operation_count &&
           compare_operation_keys(&entries[low].key, key) == 0;
}

static ErrorCode reserve_operation(DeathboobsDatabase *database) {
    if (database->operation_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    return reserve(&database->operations, database->operation_count + 1,
                   sizeof(OperationEntry));
}

static void insert_operation(DeathboobsDatabase *database, usize position,
    const DeathboobsOperationKey *key, DeathboobsPageId page_id) {
    OperationEntry *entries = (OperationEntry *)database->operations.memory.data;
    for (usize i = database->operation_count; i > position; --i) {
        entries[i] = entries[i - 1];
    }
    entries[position].key = *key;
    entries[position].page_id = page_id;
    ++database->operation_count;
}

static ErrorCode replay_operation_result(DeathboobsDatabase *database,
                                         const DeathboobsPage *page) {
    DeathboobsOperationResult operation;
    ErrorCode error = decode_operation_record(page, &operation);
    if (error != CORE_OK) {
        return error;
    }
    usize position;
    if (find_operation(database, &operation.request.key, &position)) {
        return CORE_INVALID_ARGUMENT;
    }
    error = reserve_operation(database);
    if (error == CORE_OK) {
        insert_operation(database, position, &operation.request.key, page->id);
    }
    return error;
}

static bool find_participant_id(const DeathboobsDatabase *database,
    DeathboobsParticipantId id, usize *position) {
    const ParticipantEntry *entries =
        (const ParticipantEntry *)database->participants.memory.data;
    usize low = 0;
    usize high = database->participant_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (entries[middle].id < id) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->participant_count && entries[low].id == id;
}

static int compare_participant_identity(const ParticipantIdentityEntry *entry,
    const char *data, usize size) {
    usize shared_size = entry->size < size ? entry->size : size;
    for (usize i = 0; i < shared_size; ++i) {
        int difference = (u8)entry->data[i] - (u8)data[i];
        if (difference != 0) {
            return difference;
        }
    }
    if (entry->size == size) {
        return 0;
    }
    return entry->size < size ? -1 : 1;
}

static bool find_participant_identity(const DeathboobsDatabase *database,
    const char *data, usize size, usize *position) {
    const ParticipantIdentityEntry *entries =
        (const ParticipantIdentityEntry *)database->participant_identities.memory.data;
    usize low = 0;
    usize high = database->participant_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (compare_participant_identity(&entries[middle], data, size) < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->participant_count &&
           compare_participant_identity(&entries[low], data, size) == 0;
}

static ErrorCode reserve_participant(DeathboobsDatabase *database) {
    if (database->participant_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    usize needed = database->participant_count + 1;
    ErrorCode error = reserve(&database->participants, needed, sizeof(ParticipantEntry));
    if (error != CORE_OK) {
        return error;
    }
    return reserve(&database->participant_identities, needed, sizeof(ParticipantIdentityEntry));
}

static void insert_participant(DeathboobsDatabase *database, usize id_position,
    usize identity_position, const DeathboobsParticipant *participant, DeathboobsPageId page_id) {
    ParticipantEntry *by_id = (ParticipantEntry *)database->participants.memory.data;
    ParticipantIdentityEntry *by_identity =
        (ParticipantIdentityEntry *)database->participant_identities.memory.data;
    for (usize i = database->participant_count; i > id_position; --i) {
        by_id[i] = by_id[i - 1];
    }
    for (usize i = database->participant_count; i > identity_position; --i) {
        deathboobs_bytes_copy(&by_identity[i], &by_identity[i - 1], sizeof(*by_identity));
    }
    by_id[id_position] = (ParticipantEntry){participant->id, page_id};
    ParticipantIdentityEntry *identity = &by_identity[identity_position];
    identity->reference = by_id[id_position];
    identity->size = participant->stable_id_size;
    deathboobs_bytes_copy(identity->data, participant->stable_id, identity->size);
    ++database->participant_count;
    if (participant->id > database->max_participant_id) {
        database->max_participant_id = participant->id;
    }
}

static ErrorCode replay_participant(DeathboobsDatabase *database,
                                    const DeathboobsPage *page) {
    DeathboobsParticipant participant;
    ErrorCode error = decode_participant_record(page, &participant);
    if (error != CORE_OK) {
        return error;
    }
    usize id_position, identity_position;
    if (find_participant_id(database, participant.id, &id_position) ||
        find_participant_identity(database, participant.stable_id,
                                  participant.stable_id_size, &identity_position)) {
        return CORE_INVALID_ARGUMENT;
    }
    error = reserve_participant(database);
    if (error == CORE_OK) {
        insert_participant(database, id_position, identity_position, &participant, page->id);
    }
    return error;
}

static GroupEntry *groups(DeathboobsDatabase *database) {
    return (GroupEntry *)database->groups.memory.data;
}

static bool find_group(DeathboobsDatabase *database, DeathboobsGroupId id, usize *position) {
    const GroupEntry *entries = groups(database);
    usize low = 0;
    usize high = database->group_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (entries[middle].id < id) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->group_count && entries[low].id == id;
}

static ErrorCode load_group(DeathboobsDatabase *database, const GroupEntry *entry,
                            DeathboobsGroup *group) {
    DeathboobsPage page;
    ErrorCode error = deathboobs_storage_page_read(database->storage, entry->page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    if (page_shape(&page, entry->page_id) != CORE_OK ||
        page.type != DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD) {
        return CORE_INVALID_ARGUMENT;
    }
    error = decode_group_record(page.payload, page.payload_size, group);
    if (error != CORE_OK) {
        return error;
    }
    if (group->id != entry->id || group->state_version > entry->state_version ||
        group->map_state_version > entry->map_state_version) {
        return CORE_INVALID_ARGUMENT;
    }
    /* Changes on other pages can advance versions without a new group snapshot. */
    group->state_version = entry->state_version;
    group->map_state_version = entry->map_state_version;
    return CORE_OK;
}

static DeathboobsGroupMembership *memberships(DeathboobsDatabase *database) {
    return (DeathboobsGroupMembership *)database->memberships.memory.data;
}

static bool find_membership(DeathboobsDatabase *database, DeathboobsGroupId group_id,
    DeathboobsParticipantId participant_id, usize *position) {
    const DeathboobsGroupMembership *entries = memberships(database);
    usize low = 0;
    usize high = database->membership_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        const DeathboobsGroupMembership *entry = &entries[middle];
        if (entry->group_id < group_id ||
            (entry->group_id == group_id && entry->participant_id < participant_id)) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->membership_count && entries[low].group_id == group_id &&
           entries[low].participant_id == participant_id;
}

static ErrorCode reserve_membership(DeathboobsDatabase *database) {
    if (database->membership_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    return reserve(&database->memberships, database->membership_count + 1,
                   sizeof(DeathboobsGroupMembership));
}

static void publish_membership(DeathboobsDatabase *database, usize position, bool creating,
                               const DeathboobsGroupMembership *membership) {
    DeathboobsGroupMembership *entries = memberships(database);
    if (creating) {
        for (usize i = database->membership_count; i > position; --i) {
            deathboobs_bytes_copy(&entries[i], &entries[i - 1], sizeof(*entries));
        }
        ++database->membership_count;
    }
    deathboobs_bytes_copy(&entries[position], membership, sizeof(*membership));
}

static ErrorCode reserve_group(DeathboobsDatabase *database) {
    if (database->group_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    ErrorCode error = reserve_session(database);
    if (error != CORE_OK) {
        return error;
    }
    error = reserve(&database->groups, database->group_count + 1, sizeof(GroupEntry));
    return error == CORE_OK ? reserve_membership(database) : error;
}

static void publish_group(DeathboobsDatabase *database, const DeathboobsGroup *group,
    usize group_position, usize session_position, bool creating, DeathboobsPageId page_id) {
    GroupEntry *entries = groups(database);
    if (creating) {
        for (usize i = database->group_count; i > group_position; --i) {
            entries[i] = entries[i - 1];
        }
        ++database->group_count;
        if (group->id > database->max_group_id) {
            database->max_group_id = group->id;
        }
        insert_session(database, &group->session, page_id);
        DeathboobsGroupMembership owner;
        deathboobs_bytes_zero(&owner, sizeof(owner));
        owner.group_id = group->id;
        owner.participant_id = group->owner_id;
        owner.role = DEATHBOOBS_GROUP_ROLE_OWNER;
        owner.active = true;
        owner.joined_at = group->owner_joined_at;
        usize owner_position;
        find_membership(database, group->id, group->owner_id, &owner_position);
        publish_membership(database, owner_position, true, &owner);
    }
    entries[group_position] = (GroupEntry){group->id, page_id, group->state_version,
                                          group->map_state_version};
    SessionEntry *session = &sessions(database)[session_position];
    session->group_id = group->id;
    session->page_id = page_id;
    deathboobs_bytes_copy(&session->record, &group->session, sizeof(session->record));
}

static bool same_group_name(const DeathboobsGroup *group, const char *name, usize size) {
    if (group->name_size != size) {
        return false;
    }
    for (usize i = 0; i < size; ++i) {
        if (group->name[i] != name[i]) {
            return false;
        }
    }
    return true;
}

static ErrorCode replay_group(DeathboobsDatabase *database, const DeathboobsPage *page) {
    DeathboobsGroup group;
    ErrorCode error = decode_group_record(page->payload, page->payload_size, &group);
    if (error != CORE_OK) {
        return error;
    }
    usize group_position, session_position, owner_position;
    bool creating = !find_group(database, group.id, &group_position);
    bool session_exists = find_session(database, group.session.id, &session_position);
    if (creating) {
        if (session_exists || group.closed || group.state_version != 1 ||
            group.map_state_version != 1 ||
            !find_participant_id(database, group.owner_id, &owner_position)) {
            return CORE_INVALID_ARGUMENT;
        }
        error = reserve_group(database);
        if (error != CORE_OK) {
            return error;
        }
    } else {
        DeathboobsGroup previous;
        error = load_group(database, &groups(database)[group_position], &previous);
        if (error != CORE_OK) {
            return error;
        }
        if (!session_exists || sessions(database)[session_position].group_id != group.id ||
            previous.closed || previous.owner_id != group.owner_id ||
            previous.created_at != group.created_at ||
            !same_physical_frame(&previous.map, &group.map) ||
            group.state_version - 1 != previous.state_version ||
            (group.closed && sessions(database)[session_position].has_detections &&
             group.closed_at < sessions(database)[session_position].latest_detection)) {
            return CORE_INVALID_ARGUMENT;
        }
        bool map_changed = !same_group_map(&previous.map, &group.map);
        bool name_changed = !same_group_name(&previous, group.name, group.name_size);
        if (group.map_state_version - map_changed != previous.map_state_version ||
            (group.closed ? map_changed || name_changed : !map_changed && !name_changed)) {
            return CORE_INVALID_ARGUMENT;
        }
    }
    publish_group(database, &group, group_position, session_position, creating, page->id);
    return CORE_OK;
}

static bool membership_transition_valid(const DeathboobsGroup *group,
    const DeathboobsGroupMembership *previous, const DeathboobsGroupMembership *next) {
    if (group->closed || next->role != DEATHBOOBS_GROUP_ROLE_MEMBER ||
        next->participant_id == group->owner_id || next->joined_at < group->created_at) {
        return false;
    }
    if (previous == NULL) {
        return next->active;
    }
    if (next->active) {
        return !previous->active && next->joined_at >= previous->left_at;
    }
    return previous->active && next->joined_at == previous->joined_at &&
           next->left_at >= previous->joined_at;
}

static ErrorCode replay_membership(DeathboobsDatabase *database, const DeathboobsPage *page) {
    DeathboobsGroupMembership next;
    u64 state_version;
    ErrorCode error = decode_membership_record(page->payload, page->payload_size, &next, &state_version);
    if (error != CORE_OK) {
        return error;
    }
    usize group_position, participant_position, position;
    if (!find_group(database, next.group_id, &group_position) ||
        !find_participant_id(database, next.participant_id, &participant_position)) {
        return CORE_INVALID_ARGUMENT;
    }
    GroupEntry *entry = &groups(database)[group_position];
    DeathboobsGroup group;
    error = load_group(database, entry, &group);
    if (error != CORE_OK) {
        return error;
    }
    bool exists = find_membership(database, next.group_id, next.participant_id, &position);
    const DeathboobsGroupMembership *previous = exists ? &memberships(database)[position] : NULL;
    if (state_version - 1 != group.state_version ||
        !membership_transition_valid(&group, previous, &next)) {
        return CORE_INVALID_ARGUMENT;
    }
    if (!exists) {
        error = reserve_membership(database);
        if (error != CORE_OK) {
            return error;
        }
    }
    publish_membership(database, position, !exists, &next);
    entry->state_version = state_version;
    return CORE_OK;
}

static InvitationEntry *invitations(DeathboobsDatabase *database) {
    return (InvitationEntry *)database->invitations.memory.data;
}

static bool find_invitation_id(DeathboobsDatabase *database, DeathboobsInvitationId id,
                               usize *position) {
    const InvitationEntry *entries = invitations(database);
    usize low = 0;
    usize high = database->invitation_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (entries[middle].invitation.id < id) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->invitation_count && entries[low].invitation.id == id;
}

static int compare_invitation_verifiers(const DeathboobsInvitationVerifier *left,
                                        const DeathboobsInvitationVerifier *right) {
    for (usize i = 0; i < DEATHBOOBS_INVITATION_VERIFIER_SIZE; ++i) {
        int difference = left->bytes[i] - right->bytes[i];
        if (difference != 0) {
            return difference;
        }
    }
    return 0;
}

static bool find_invitation_verifier(const DeathboobsDatabase *database,
    const DeathboobsInvitationVerifier *verifier, usize *position) {
    const InvitationVerifierEntry *entries =
        (const InvitationVerifierEntry *)database->invitation_verifiers.memory.data;
    usize low = 0;
    usize high = database->invitation_count;
    while (low < high) {
        usize middle = low + (high - low) / 2;
        if (compare_invitation_verifiers(&entries[middle].verifier, verifier) < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    *position = low;
    return low < database->invitation_count &&
           compare_invitation_verifiers(&entries[low].verifier, verifier) == 0;
}

static ErrorCode reserve_invitation(DeathboobsDatabase *database) {
    if (database->invitation_count == USIZE_MAX) {
        return CORE_OVERFLOW;
    }
    usize needed = database->invitation_count + 1;
    ErrorCode error = reserve(&database->invitations, needed, sizeof(InvitationEntry));
    if (error != CORE_OK) {
        return error;
    }
    return reserve(&database->invitation_verifiers, needed, sizeof(InvitationVerifierEntry));
}

static void insert_invitation(DeathboobsDatabase *database, usize id_position, usize verifier_position,
    const DeathboobsInvitation *invitation, const DeathboobsInvitationVerifier *verifier) {
    InvitationEntry *by_id = invitations(database);
    InvitationVerifierEntry *by_verifier =
        (InvitationVerifierEntry *)database->invitation_verifiers.memory.data;
    for (usize i = database->invitation_count; i > id_position; --i) {
        deathboobs_bytes_copy(&by_id[i], &by_id[i - 1], sizeof(*by_id));
    }
    for (usize i = database->invitation_count; i > verifier_position; --i) {
        deathboobs_bytes_copy(&by_verifier[i], &by_verifier[i - 1], sizeof(*by_verifier));
    }
    deathboobs_bytes_copy(&by_id[id_position].invitation, invitation, sizeof(*invitation));
    deathboobs_bytes_copy(&by_id[id_position].verifier, verifier, sizeof(*verifier));
    deathboobs_bytes_copy(&by_verifier[verifier_position].verifier, verifier, sizeof(*verifier));
    by_verifier[verifier_position].id = invitation->id;
    ++database->invitation_count;
    if (invitation->id > database->max_invitation_id) {
        database->max_invitation_id = invitation->id;
    }
}

static ErrorCode replay_invitation(DeathboobsDatabase *database, const DeathboobsPage *page) {
    DeathboobsInvitation next;
    DeathboobsInvitationVerifier verifier;
    u64 state_version;
    ErrorCode error = decode_invitation_record(page, &next, &verifier, &state_version);
    if (error != CORE_OK) {
        return error;
    }
    usize group_position;
    if (!find_group(database, next.group_id, &group_position)) {
        return CORE_INVALID_ARGUMENT;
    }
    GroupEntry *entry = &groups(database)[group_position];
    DeathboobsGroup group;
    error = load_group(database, entry, &group);
    if (error != CORE_OK) {
        return error;
    }
    if (next.created_at < group.created_at || state_version - 1 != group.state_version) {
        return CORE_INVALID_ARGUMENT;
    }

    usize position;
    if (find_invitation_id(database, next.id, &position)) {
        InvitationEntry *previous = &invitations(database)[position];
        if (previous->invitation.revoked || !next.revoked ||
            previous->invitation.group_id != next.group_id ||
            previous->invitation.created_at != next.created_at ||
            compare_invitation_verifiers(&previous->verifier, &verifier) != 0) {
            return CORE_INVALID_ARGUMENT;
        }
        deathboobs_bytes_copy(&previous->invitation, &next, sizeof(next));
    } else {
        usize verifier_position;
        if (group.closed || next.revoked ||
            find_invitation_verifier(database, &verifier, &verifier_position)) {
            return CORE_INVALID_ARGUMENT;
        }
        error = reserve_invitation(database);
        if (error != CORE_OK) {
            return error;
        }
        insert_invitation(database, position, verifier_position, &next, &verifier);
    }
    entry->state_version = state_version;
    return CORE_OK;
}

static ErrorCode validate_group_detection_context(DeathboobsDatabase *database,
    const DeathboobsGroupDetection *detection, DeathboobsGroup *group,
    usize *group_position, usize *session_position) {
    if (!find_group(database, detection->group_id, group_position)) {
        return CORE_NOT_FOUND;
    }
    ErrorCode error = load_group(database, &groups(database)[*group_position], group);
    if (error != CORE_OK) {
        return error;
    }
    if (group->closed || group->session.status != DEATHBOOBS_SESSION_STATUS_ACTIVE) {
        return CORE_INVALID_STATE;
    }
    if (detection->measurement.session_id != group->session.id ||
        detection->measurement.timestamp < group->session.started_at ||
        detection->coordinate_system_id != group->map.coordinate_system_id) {
        return CORE_INVALID_ARGUMENT;
    }
    if (!find_session(database, group->session.id, session_position) ||
        sessions(database)[*session_position].group_id != group->id) {
        return CORE_INVALID_ARGUMENT;
    }
    usize member_position;
    if (!find_membership(database, group->id, detection->author_id, &member_position) ||
        !memberships(database)[member_position].active) {
        return CORE_PERMISSION_DENIED;
    }
    return CORE_OK;
}

static void insert_group_point_reference(Index *index, usize count,
    const GroupPointEntry *entry, GroupPointOrder order) {
    usize position = group_point_position(index, count, entry, order);
    GroupPointEntry *entries = (GroupPointEntry *)index->memory.data;
    for (usize i = count; i > position; --i) {
        deathboobs_bytes_copy(&entries[i], &entries[i - 1], sizeof(*entries));
    }
    deathboobs_bytes_copy(&entries[position], entry, sizeof(*entry));
}

static void publish_group_detection(DeathboobsDatabase *database,
    const DeathboobsGroupDetectionResult *record, usize group_position,
    usize session_position, DeathboobsPageId page_id) {
    GroupPointEntry entry = {
        .group_id = record->detection.group_id, .detection_id = record->detection.measurement.id,
        .point_id = record->point.id, .page_id = page_id
    };
    usize count = database->group_point_count;
    insert_group_point_reference(&database->group_detections, count, &entry,
                                 GROUP_POINT_BY_DETECTION);
    insert_group_point_reference(&database->map_points, count, &entry, GROUP_POINT_BY_ID);
    insert_group_point_reference(&database->group_points, count, &entry, GROUP_POINT_BY_GROUP);
    ++database->group_point_count;
    if (entry.point_id > database->max_point_id) {
        database->max_point_id = entry.point_id;
    }
    GroupEntry *group = &groups(database)[group_position];
    group->state_version = record->state_version;
    group->map_state_version = record->map_state_version;
    track_session_detection(database, &record->detection.measurement, session_position);
}

static ErrorCode replay_group_detection(DeathboobsDatabase *database, const DeathboobsPage *page) {
    DeathboobsGroupDetectionResult record;
    ErrorCode error = decode_group_detection_record(page->payload, page->payload_size, &record);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsGroup group;
    usize group_position, session_position;
    error = validate_group_detection_context(database, &record.detection, &group,
                                             &group_position, &session_position);
    if (error == CORE_NOT_FOUND || error == CORE_INVALID_STATE || error == CORE_PERMISSION_DENIED) {
        return CORE_INVALID_ARGUMENT;
    }
    if (error != CORE_OK) {
        return error;
    }
    GroupPointEntry key = {.detection_id = record.detection.measurement.id, .point_id = record.point.id};
    usize detection_position;
    if (record.state_version - 1 != group.state_version ||
        record.map_state_version - 1 != group.map_state_version ||
        find_detection(database, key.detection_id, &detection_position) ||
        find_group_point(database, &database->group_detections, &key, GROUP_POINT_BY_DETECTION) ||
        find_group_point(database, &database->map_points, &key, GROUP_POINT_BY_ID)) {
        return CORE_INVALID_ARGUMENT;
    }
    error = reserve_group_point(database);
    if (error == CORE_OK) {
        publish_group_detection(database, &record, group_position, session_position, page->id);
    }
    return error;
}

static ErrorCode replay_versioned_record(DeathboobsDatabase *database,
                                         const DeathboobsPage *page) {
    u16 kind, version;
    ErrorCode error = decode_versioned_record_header(page, &kind, &version);
    if (error != CORE_OK) {
        return error;
    }
    switch (kind) {
    case DB_RECORD_KIND_OPERATION_RESULT:
        return replay_operation_result(database, page);
    case DB_RECORD_KIND_PARTICIPANT:
        return replay_participant(database, page);
    case DB_RECORD_KIND_GROUP:
        return replay_group(database, page);
    case DB_RECORD_KIND_MEMBERSHIP:
        return replay_membership(database, page);
    case DB_RECORD_KIND_INVITATION:
        return replay_invitation(database, page);
    case DB_RECORD_KIND_GROUP_DETECTION:
        return replay_group_detection(database, page);
    default:
        return CORE_UNSUPPORTED;
    }
}

static ErrorCode rebuild(DeathboobsDatabase *database) {
    u64 count;
    ErrorCode error = deathboobs_storage_page_count(database->storage, &count);
    if (error != CORE_OK) {
        return error;
    }
    for (u64 index = 0; index < count; ++index) {
        u64 page_id = index + 1; /* index < count: no wrap, even for UINT64_MAX. */
        DeathboobsPage page;
        error = deathboobs_storage_page_read(database->storage, page_id, &page);
        if (error != CORE_OK) {
            return error;
        }
        error = page_shape(&page, page_id);
        if (error != CORE_OK) {
            return error;
        }
        if (page.type == DEATHBOOBS_PAGE_TYPE_SESSIONS) {
            DeathboobsGameSession record;
            error = deathboobs_game_session_decode(page.payload,
                                                    page.payload_size, &record);
            if (error == CORE_OK) {
                error = replay_session(database, &record, page_id);
            }
        } else if (page.type == DEATHBOOBS_PAGE_TYPE_DETECTIONS) {
            DeathboobsDetection record;
            error = deathboobs_detection_decode(page.payload,
                                                 page.payload_size, &record);
            if (error == CORE_OK) {
                error = replay_detection(database, &record, page_id);
            }
        } else if (page.type == DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD) {
            error = replay_versioned_record(database, &page);
        } else {
            error = page.type == DEATHBOOBS_PAGE_TYPE_INVALID ?
                    CORE_INVALID_ARGUMENT : CORE_UNSUPPORTED;
        }
        if (error != CORE_OK) {
            return error;
        }
    }
    database->page_count = count;
    return CORE_OK;
}

ErrorCode deathboobs_database_open(const String *path,
                                 DeathboobsDatabase **out_database) {
    if (path == NULL || out_database == NULL || path->data == NULL ||
        path->length == 0 || path->length > STRING_MAX_LENGTH) {
        return CORE_INVALID_ARGUMENT;
    }
    MemoryBlock memory;
    deathboobs_bytes_zero(&memory, sizeof(memory));
    ErrorCode error = memory_allocate(sizeof(DeathboobsDatabase), &memory);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsDatabase *database = (DeathboobsDatabase *)memory.data;
    deathboobs_bytes_zero(database, sizeof(*database));
    database->owned.data = memory.data;
    database->owned.size = memory.size;
    error = deathboobs_transaction_open(path, NULL, &database->storage);
    if (error == CORE_OK) {
        error = rebuild(database);
    }
    if (error != CORE_OK) {
        /* Storage close consumes its handle even when reporting a flush error. */
        ErrorCode cleanup_error = deathboobs_database_close(&database);
        if (database != NULL) {
            /* Retain explicit ownership of a block whose release failed. */
            database->closing = true;
            *out_database = database;
            return cleanup_error;
        }
        return error;
    }
    *out_database = database;
    return CORE_OK;
}

ErrorCode deathboobs_database_close(DeathboobsDatabase **out_database) {
    if (out_database == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsDatabase *database = *out_database;
    if (database == NULL) {
        return CORE_OK;
    }
    if (database->visiting) {
        return CORE_INVALID_STATE;
    }
    if (database->pending != NULL) {
        bool can_rollback = false;
        ErrorCode error = deathboobs_transaction_can_rollback(
            database->pending, &can_rollback);
        if (error == CORE_OK) {
            error = can_rollback
                        ? deathboobs_transaction_rollback(&database->pending)
                        : deathboobs_transaction_commit(&database->pending);
        }
        if (error != CORE_OK) {
            database->poisoned = true;
            return error;
        }
    }
    database->closing = true;
    ErrorCode close_error = CORE_OK;
    if (database->storage != NULL) {
        close_error = deathboobs_storage_close(&database->storage);
        if (close_error != CORE_OK && database->storage != NULL) {
            return close_error;
        }
    }
    Index *indexes[14];
    indexes[0] = &database->sessions;
    indexes[1] = &database->detections;
    indexes[2] = &database->session_history;
    indexes[3] = &database->time_history;
    indexes[4] = &database->operations;
    indexes[5] = &database->participants;
    indexes[6] = &database->participant_identities;
    indexes[7] = &database->groups;
    indexes[8] = &database->memberships;
    indexes[9] = &database->invitations;
    indexes[10] = &database->invitation_verifiers;
    indexes[11] = &database->group_detections;
    indexes[12] = &database->map_points;
    indexes[13] = &database->group_points;
    for (usize i = 0; i < sizeof(indexes) / sizeof(indexes[0]); ++i) {
        ErrorCode error = memory_free(&indexes[i]->memory);
        if (error != CORE_OK) {
            return error;
        }
    }
    MemoryBlock owned;
    owned.data = database->owned.data;
    owned.size = database->owned.size;
    ErrorCode error = memory_free(&owned);
    if (error != CORE_OK) {
        return error;
    }
    *out_database = NULL;
    return close_error;
}

static ErrorCode finish_failed_write(DeathboobsDatabase *database,
    ErrorCode original, DeathboobsWriteResult *result) {
    bool can_rollback = false;
    ErrorCode error = deathboobs_transaction_can_rollback(
        database->pending, &can_rollback);
    if (error == CORE_OK && can_rollback) {
        error = deathboobs_transaction_rollback(&database->pending);
        if (error == CORE_OK) {
            return original;
        }
    }

    database->poisoned = true;
    result->database_usable = false;
    switch (deathboobs_transaction_outcome(database->pending)) {
    case DEATHBOOBS_TRANSACTION_COMMITTED:
        result->outcome = DEATHBOOBS_WRITE_SAVED;
        break;
    case DEATHBOOBS_TRANSACTION_NOT_COMMITTED:
        result->outcome = DEATHBOOBS_WRITE_NOT_SAVED;
        break;
    case DEATHBOOBS_TRANSACTION_UNKNOWN:
        result->outcome = DEATHBOOBS_WRITE_UNKNOWN;
        break;
    }
    return error == CORE_OK ? original : error;
}

static ErrorCode prepare_write(DeathboobsDatabase *database, DeathboobsWriteResult *result) {
    if (result == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    result->outcome = DEATHBOOBS_WRITE_NOT_SAVED;
    result->database_usable = database && !database->closing && !database->poisoned;
    return ready(database, true);
}

static ErrorCode append_pages(DeathboobsDatabase *database,
    const DeathboobsPage *pages, usize count, const DeathboobsPage *operation_page,
    DeathboobsPageId *out_first_page_id, DeathboobsWriteResult *result) {
    if ((count != 0 && pages == NULL) || (count == 0 && operation_page == NULL) ||
        out_first_page_id == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    u64 available = (u64)0xffffffffffffffffULL - database->page_count;
    if (count > available || (operation_page != NULL && count == available)) {
        return CORE_OVERFLOW;
    }
    u64 total = (u64)count + (operation_page != NULL);
    ErrorCode error = deathboobs_transaction_begin(database->storage, NULL,
                                                  &database->pending);
    if (error != CORE_OK) {
        return error;
    }

    DeathboobsPageId first_page_id = database->page_count + 1;
    for (u64 index = 0; index < total; ++index) {
        const DeathboobsPage *page = index < count ? &pages[index] : operation_page;
        DeathboobsPageId page_id;
        error = deathboobs_transaction_page_append(database->pending,
                                                    page, &page_id);
        if (error != CORE_OK) {
            return finish_failed_write(database, error, result);
        }
        if (page_id != first_page_id + index) {
            return finish_failed_write(database, CORE_INVALID_ARGUMENT, result);
        }
    }
    error = deathboobs_transaction_commit(&database->pending);
    if (error != CORE_OK) {
        return finish_failed_write(database, error, result);
    }
    database->page_count += total;
    *out_first_page_id = first_page_id;
    result->outcome = DEATHBOOBS_WRITE_SAVED;
    return CORE_OK;
}

ErrorCode deathboobs_database_append_pages(DeathboobsDatabase *database,
    const DeathboobsPage *pages, usize count, DeathboobsPageId *out_first_page_id,
    DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    return append_pages(database, pages, count, NULL, out_first_page_id, result);
}

ErrorCode deathboobs_database_append_operation(DeathboobsDatabase *database,
    const DeathboobsPage *pages, usize count, const DeathboobsOperationResult *operation,
    DeathboobsPageId *out_first_page_id, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (operation == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsPage page;
    error = encode_operation_record(operation, &page);
    if (error != CORE_OK) {
        return error;
    }
    usize position;
    if (find_operation(database, &operation->request.key, &position)) {
        return CORE_ALREADY_EXISTS;
    }
    error = reserve_operation(database);
    if (error != CORE_OK) {
        return error;
    }
    error = append_pages(database, pages, count, &page, out_first_page_id, result);
    if (error == CORE_OK) {
        insert_operation(database, position, &operation->request.key,
                         *out_first_page_id + count);
    }
    return error;
}

static ErrorCode load_operation(DeathboobsDatabase *database,
    const DeathboobsOperationKey *key, DeathboobsOperationResult *operation) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (key == NULL || !operation_key_valid(key)) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_operation(database, key, &position)) {
        return CORE_NOT_FOUND;
    }
    const OperationEntry *entries = (const OperationEntry *)database->operations.memory.data;
    DeathboobsPageId page_id = entries[position].page_id;
    DeathboobsPage page;
    error = deathboobs_storage_page_read(database->storage, page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    if (page_shape(&page, page_id) != CORE_OK ||
        page.type != DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD) {
        return CORE_INVALID_ARGUMENT;
    }
    error = decode_operation_record(&page, operation);
    if (error != CORE_OK) {
        return error;
    }
    return compare_operation_keys(&operation->request.key, key) == 0
        ? CORE_OK : CORE_INVALID_ARGUMENT;
}

ErrorCode deathboobs_database_get_operation_result(DeathboobsDatabase *database,
    const DeathboobsOperationKey *key, DeathboobsOperationResult *out_result) {
    if (out_result == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationResult operation;
    ErrorCode error = load_operation(database, key, &operation);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(out_result, &operation, sizeof(operation));
    }
    return error;
}

ErrorCode deathboobs_database_replay_operation(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsOperationResult *out_result) {
    if (request == NULL || request->kind == 0 || out_result == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationResult operation;
    ErrorCode error = load_operation(database, &request->key, &operation);
    if (error != CORE_OK) {
        return error;
    }
    if (operation.request.kind != request->kind) {
        return CORE_ALREADY_EXISTS;
    }
    for (usize i = 0; i < DEATHBOOBS_OPERATION_FINGERPRINT_SIZE; ++i) {
        if (operation.request.fingerprint[i] != request->fingerprint[i]) {
            return CORE_ALREADY_EXISTS;
        }
    }
    deathboobs_bytes_copy(out_result, &operation, sizeof(operation));
    return CORE_OK;
}

static ErrorCode load_participant(DeathboobsDatabase *database,
    const ParticipantEntry *entry, const ParticipantIdentityEntry *identity,
    DeathboobsParticipant *out_participant) {
    DeathboobsPage page;
    ErrorCode error = deathboobs_storage_page_read(database->storage, entry->page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    if (page_shape(&page, entry->page_id) != CORE_OK ||
        page.type != DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsParticipant participant;
    error = decode_participant_record(&page, &participant);
    if (error != CORE_OK) {
        return error;
    }
    if (participant.id != entry->id ||
        (identity != NULL && compare_participant_identity(
            identity, participant.stable_id, participant.stable_id_size) != 0)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_participant, &participant, sizeof(participant));
    return CORE_OK;
}

ErrorCode deathboobs_database_get_participant(DeathboobsDatabase *database,
    DeathboobsParticipantId id, DeathboobsParticipant *out_participant) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (id == 0 || out_participant == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_participant_id(database, id, &position)) {
        return CORE_NOT_FOUND;
    }
    const ParticipantEntry *entries =
        (const ParticipantEntry *)database->participants.memory.data;
    return load_participant(database, &entries[position], NULL, out_participant);
}

ErrorCode deathboobs_database_find_participant(DeathboobsDatabase *database,
    const String *stable_id, DeathboobsParticipant *out_participant) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (stable_id == NULL || out_participant == NULL ||
        !record_text_valid(stable_id->data, stable_id->length,
                                DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES)) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_participant_identity(database, stable_id->data, stable_id->length, &position)) {
        return CORE_NOT_FOUND;
    }
    const ParticipantIdentityEntry *entries =
        (const ParticipantIdentityEntry *)database->participant_identities.memory.data;
    return load_participant(database, &entries[position].reference, &entries[position],
                            out_participant);
}

ErrorCode deathboobs_database_visit_participants(DeathboobsDatabase *database,
    DeathboobsParticipantVisitor visitor, void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (visitor == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    const ParticipantEntry *entries =
        (const ParticipantEntry *)database->participants.memory.data;
    database->visiting = true;
    for (usize i = 0; i < database->participant_count; ++i) {
        DeathboobsParticipant participant;
        error = load_participant(database, &entries[i], NULL, &participant);
        if (error != CORE_OK) {
            break;
        }
        error = visitor(&participant, context);
        if (error != CORE_OK) {
            break;
        }
    }
    database->visiting = false;
    return error;
}

static void initialize_participant(DeathboobsParticipant *participant, DeathboobsParticipantId id,
    const String *stable_id, const String *display_name) {
    deathboobs_bytes_zero(participant, sizeof(*participant));
    participant->id = id;
    participant->stable_id_size = (u16)stable_id->length;
    participant->display_name_size = (u16)display_name->length;
    deathboobs_bytes_copy(participant->stable_id, stable_id->data, stable_id->length);
    deathboobs_bytes_copy(participant->display_name, display_name->data, display_name->length);
}

ErrorCode deathboobs_database_register_participant(DeathboobsDatabase *database,
    const String *stable_id, const String *display_name,
    DeathboobsParticipant *out_participant, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (stable_id == NULL || display_name == NULL || out_participant == NULL ||
        !record_text_valid(stable_id->data, stable_id->length,
                                DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES) ||
        !record_text_valid(display_name->data, display_name->length,
                                DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES)) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (find_participant_identity(database, stable_id->data, stable_id->length, &position)) {
        const ParticipantIdentityEntry *entries =
            (const ParticipantIdentityEntry *)database->participant_identities.memory.data;
        error = load_participant(database, &entries[position].reference, &entries[position],
                                 out_participant);
        result->outcome = DEATHBOOBS_WRITE_SAVED;
        return error;
    }
    if (database->max_participant_id == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }

    DeathboobsParticipant participant;
    initialize_participant(&participant, database->max_participant_id + 1, stable_id, display_name);
    DeathboobsPage page;
    error = encode_participant_record(&participant, &page);
    if (error != CORE_OK) {
        return error;
    }
    error = reserve_participant(database);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsPageId page_id;
    error = append_pages(database, &page, 1, NULL, &page_id, result);
    if (error == CORE_OK) {
        insert_participant(database, database->participant_count,
                           position, &participant, page_id);
        deathboobs_bytes_copy(out_participant, &participant, sizeof(participant));
    }
    return error;
}

static ErrorCode append_record(DeathboobsDatabase *database,
    const DeathboobsPage *page, DeathboobsPageId *out_page_id) {
    DeathboobsWriteResult result;
    return deathboobs_database_append_pages(database, page, 1, out_page_id, &result);
}

static ErrorCode init_group_request(DeathboobsGroupId group_id,
    DeathboobsParticipantId author_id, const DeathboobsGroupCommand *command, u16 kind,
    DeathboobsOperationRequest *request, OperationFingerprint *fingerprint) {
    if (author_id == 0 || command == NULL || command->operation_id == 0) {
        return CORE_INVALID_ARGUMENT;
    }
    request->key = (DeathboobsOperationKey){author_id, group_id, command->operation_id};
    request->kind = kind;
    u8 prefix[4];
    put_u16_le(prefix, 1); /* Canonical argument layout version. */
    put_u16_le(prefix + 2, kind);
    operation_fingerprint_init(fingerprint);
    operation_fingerprint_bytes(fingerprint, prefix, sizeof(prefix));
    return CORE_OK;
}

static void fingerprint_group_map(OperationFingerprint *fingerprint, const DeathboobsMapSettings *map) {
    u8 bytes[DB_GROUP_MAP_SIZE];
    encode_group_map(bytes, map);
    operation_fingerprint_bytes(fingerprint, bytes, sizeof(bytes));
}

static void fingerprint_string(OperationFingerprint *fingerprint, const String *value) {
    operation_fingerprint_blob(fingerprint, value->data, (u32)value->length);
}

static ErrorCode replay_group_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsGroup *out_group, DeathboobsWriteResult *result) {
    DeathboobsOperationResult saved;
    ErrorCode error = deathboobs_database_replay_operation(database, request, &saved);
    if (error != CORE_OK) {
        return error;
    }
    result->outcome = DEATHBOOBS_WRITE_SAVED;
    DeathboobsGroup group;
    error = decode_group_record(saved.response, saved.response_size, &group);
    if (error != CORE_OK) {
        return error;
    }
    if (group.owner_id != request->key.author_id ||
        (request->key.group_id != 0 && group.id != request->key.group_id) ||
        group.state_version != saved.state_version || group.map_state_version != saved.map_version) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_group, &group, sizeof(group));
    return CORE_OK;
}

static void set_group_name(DeathboobsGroup *group, const String *name) {
    group->name_size = (u16)name->length;
    deathboobs_bytes_zero(group->name, sizeof(group->name));
    deathboobs_bytes_copy(group->name, name->data, name->length);
}

/* pages has room for the group snapshot after the optional participant page. */
static ErrorCode save_group_command(DeathboobsDatabase *database, DeathboobsPage *pages,
    usize preceding, bool changed, const DeathboobsGroup *group,
    const DeathboobsOperationRequest *request, DeathboobsPageId *first,
    DeathboobsWriteResult *result) {
    DeathboobsPage *snapshot = &pages[preceding];
    ErrorCode error = encode_group_record(group, snapshot);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsOperationResult operation;
    deathboobs_bytes_copy(&operation.request, request, sizeof(*request));
    operation.state_version = group->state_version;
    operation.map_version = group->map_state_version;
    operation.response_size = (u16)snapshot->payload_size;
    deathboobs_bytes_copy(operation.response, snapshot->payload, operation.response_size);
    return deathboobs_database_append_operation(database, pages, preceding + changed,
                                                &operation, first, result);
}

ErrorCode deathboobs_database_create_group(DeathboobsDatabase *database,
    const DeathboobsGroupCreateInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroup *out_group, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (input == NULL || out_group == NULL || !record_text_valid(input->owner_stable_id.data,
        input->owner_stable_id.length, DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES) ||
        !record_text_valid(input->name.data, input->name.length, DEATHBOOBS_GROUP_NAME_MAX_BYTES) ||
        !map_settings_valid(&input->map) ||
        (input->owner_display_name.length != 0 && !record_text_valid(input->owner_display_name.data,
            input->owner_display_name.length, DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES))) {
        return CORE_INVALID_ARGUMENT;
    }
    usize owner_position;
    bool owner_exists = find_participant_identity(database, input->owner_stable_id.data,
                                                  input->owner_stable_id.length, &owner_position);
    const ParticipantIdentityEntry *owners =
        (const ParticipantIdentityEntry *)database->participant_identities.memory.data;
    if (!owner_exists && database->max_participant_id == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    DeathboobsParticipantId owner_id = owner_exists ? owners[owner_position].reference.id
                                                   : database->max_participant_id + 1;
    DeathboobsOperationRequest request;
    OperationFingerprint fingerprint;
    error = init_group_request(0, owner_id, command, DEATHBOOBS_OPERATION_CREATE_GROUP,
                               &request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    fingerprint_string(&fingerprint, &input->owner_stable_id);
    fingerprint_string(&fingerprint, &input->owner_display_name);
    fingerprint_string(&fingerprint, &input->name);
    operation_fingerprint_u64(&fingerprint, input->created_at);
    fingerprint_group_map(&fingerprint, &input->map);
    operation_fingerprint_finish(&fingerprint, request.fingerprint);
    error = replay_group_command(database, &request, out_group, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    if (!owner_exists && input->owner_display_name.length == 0) {
        return CORE_INVALID_ARGUMENT;
    }
    if (database->max_group_id == DEATHBOOBS_ID_MAX || database->max_session_id == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    error = reserve_group(database);
    if (error != CORE_OK) {
        return error;
    }

    DeathboobsPage pages[2];
    DeathboobsParticipant owner;
    if (!owner_exists) {
        initialize_participant(&owner, owner_id, &input->owner_stable_id, &input->owner_display_name);
        error = encode_participant_record(&owner, &pages[0]);
        if (error != CORE_OK) {
            return error;
        }
        error = reserve_participant(database);
        if (error != CORE_OK) {
            return error;
        }
    }
    DeathboobsGroup group;
    deathboobs_bytes_zero(&group, sizeof(group));
    group.id = database->max_group_id + 1;
    group.owner_id = owner_id;
    group.owner_joined_at = input->created_at;
    group.created_at = input->created_at;
    group.state_version = 1;
    group.map_state_version = 1;
    group.session.id = database->max_session_id + 1;
    group.session.started_at = input->created_at;
    group.session.status = DEATHBOOBS_SESSION_STATUS_ACTIVE;
    deathboobs_bytes_copy(&group.map, &input->map, sizeof(group.map));
    set_group_name(&group, &input->name);

    DeathboobsPageId first;
    error = save_group_command(database, pages, !owner_exists, true, &group, &request, &first, result);
    if (error == CORE_OK) {
        if (!owner_exists) {
            insert_participant(database, database->participant_count, owner_position, &owner, first);
        }
        publish_group(database, &group, database->group_count, database->session_count,
                      true, first + !owner_exists);
        deathboobs_bytes_copy(out_group, &group, sizeof(group));
    }
    return error;
}

static ErrorCode load_owned_group(DeathboobsDatabase *database, DeathboobsGroupId group_id,
    DeathboobsParticipantId author_id, DeathboobsGroup *group, usize *position,
    usize *session_position) {
    if (!find_group(database, group_id, position)) {
        return CORE_NOT_FOUND;
    }
    ErrorCode error = load_group(database, &groups(database)[*position], group);
    if (error != CORE_OK) {
        return error;
    }
    if (group->owner_id != author_id) {
        return CORE_PERMISSION_DENIED;
    }
    if (group->closed || !find_session(database, group->session.id, session_position) ||
        sessions(database)[*session_position].group_id != group_id) {
        return CORE_INVALID_STATE;
    }
    return CORE_OK;
}

static ErrorCode save_group_change(DeathboobsDatabase *database, const DeathboobsGroup *group,
    const DeathboobsOperationRequest *request, usize position, usize session_position,
    bool changed, DeathboobsGroup *out_group, DeathboobsWriteResult *result) {
    DeathboobsPage page;
    DeathboobsPageId first;
    ErrorCode error = save_group_command(database, &page, 0, changed, group, request, &first, result);
    if (error == CORE_OK) {
        if (changed) {
            publish_group(database, group, position, session_position, false, first);
        }
        deathboobs_bytes_copy(out_group, group, sizeof(*group));
    }
    return error;
}

ErrorCode deathboobs_database_update_group(DeathboobsDatabase *database,
    const DeathboobsGroupUpdateInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroup *out_group, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (input == NULL || input->group_id == 0 || out_group == NULL ||
        (input->name && !record_text_valid(input->name->data, input->name->length,
                                          DEATHBOOBS_GROUP_NAME_MAX_BYTES)) ||
        (input->map && !map_settings_valid(input->map))) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationRequest request;
    OperationFingerprint fingerprint;
    error = init_group_request(input->group_id, input->author_id, command,
        DEATHBOOBS_OPERATION_UPDATE_GROUP, &request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    operation_fingerprint_u64(&fingerprint, input->expected_state_version);
    u8 has_name = input->name != NULL;
    operation_fingerprint_bytes(&fingerprint, &has_name, 1);
    if (has_name) {
        fingerprint_string(&fingerprint, input->name);
    }
    u8 has_map = input->map != NULL;
    operation_fingerprint_bytes(&fingerprint, &has_map, 1);
    if (has_map) {
        fingerprint_group_map(&fingerprint, input->map);
    }
    operation_fingerprint_finish(&fingerprint, request.fingerprint);
    error = replay_group_command(database, &request, out_group, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    DeathboobsGroup group;
    usize position, session_position;
    error = load_owned_group(database, input->group_id, input->author_id, &group, &position,
                            &session_position);
    if (error != CORE_OK) {
        return error;
    }
    if (input->expected_state_version != group.state_version) {
        return CORE_ALREADY_EXISTS;
    }
    if (input->map && !same_physical_frame(input->map, &group.map)) {
        return CORE_INVALID_ARGUMENT;
    }
    bool name_changed = input->name && !same_group_name(&group, input->name->data, input->name->length);
    bool map_changed = input->map && !same_group_map(&group.map, input->map);
    bool changed = name_changed || map_changed;
    if (changed && group.state_version == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    if (name_changed) {
        set_group_name(&group, input->name);
    }
    if (map_changed) {
        deathboobs_bytes_copy(&group.map, input->map, sizeof(group.map));
        ++group.map_state_version;
    }
    group.state_version += changed;
    return save_group_change(database, &group, &request, position, session_position,
                             changed, out_group, result);
}

ErrorCode deathboobs_database_close_group(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id, DeathboobsTimestamp closed_at,
    const DeathboobsGroupCommand *command, DeathboobsGroup *out_group, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (group_id == 0 || out_group == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationRequest request;
    OperationFingerprint fingerprint;
    error = init_group_request(group_id, author_id, command, DEATHBOOBS_OPERATION_CLOSE_GROUP,
                               &request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    operation_fingerprint_u64(&fingerprint, closed_at);
    operation_fingerprint_finish(&fingerprint, request.fingerprint);
    error = replay_group_command(database, &request, out_group, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    DeathboobsGroup group;
    usize position, session_position;
    error = load_owned_group(database, group_id, author_id, &group, &position, &session_position);
    if (error != CORE_OK) {
        return error;
    }
    const SessionEntry *session = &sessions(database)[session_position];
    if (closed_at < session->record.started_at ||
        (session->has_detections && closed_at < session->latest_detection)) {
        return CORE_INVALID_ARGUMENT;
    }
    if (group.state_version == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    group.closed = true;
    group.closed_at = closed_at;
    group.session.has_finished_at = true;
    group.session.finished_at = closed_at;
    group.session.status = DEATHBOOBS_SESSION_STATUS_FINISHED;
    ++group.state_version;
    return save_group_change(database, &group, &request, position, session_position,
                             true, out_group, result);
}

ErrorCode deathboobs_database_get_group(DeathboobsDatabase *database,
    DeathboobsGroupId id, DeathboobsGroup *out_group) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (id == 0 || out_group == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_group(database, id, &position)) {
        return CORE_NOT_FOUND;
    }
    DeathboobsGroup group;
    error = load_group(database, &groups(database)[position], &group);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(out_group, &group, sizeof(group));
    }
    return error;
}

ErrorCode deathboobs_database_get_map_settings(DeathboobsDatabase *database,
    DeathboobsGroupId id, DeathboobsMapSettings *out_map,
    u64 *out_state_version, u64 *out_map_state_version) {
    if (out_map == NULL || out_state_version == NULL || out_map_state_version == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsGroup group;
    ErrorCode error = deathboobs_database_get_group(database, id, &group);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(out_map, &group.map, sizeof(group.map));
        *out_state_version = group.state_version;
        *out_map_state_version = group.map_state_version;
    }
    return error;
}

ErrorCode deathboobs_database_visit_groups(DeathboobsDatabase *database,
    DeathboobsGroupVisitor visitor, void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (visitor == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    database->visiting = true;
    for (usize i = 0; i < database->group_count; ++i) {
        DeathboobsGroup group;
        error = load_group(database, &groups(database)[i], &group);
        if (error != CORE_OK) {
            break;
        }
        error = visitor(&group, context);
        if (error != CORE_OK) {
            break;
        }
    }
    database->visiting = false;
    return error;
}

ErrorCode deathboobs_database_get_invitation(DeathboobsDatabase *database,
    DeathboobsInvitationId id, DeathboobsInvitation *out_invitation) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (id == 0 || out_invitation == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_invitation_id(database, id, &position)) {
        return CORE_NOT_FOUND;
    }
    deathboobs_bytes_copy(out_invitation, &invitations(database)[position].invitation,
                         sizeof(*out_invitation));
    return CORE_OK;
}

ErrorCode deathboobs_database_find_invitation(DeathboobsDatabase *database,
    const DeathboobsInvitationVerifier *verifier, DeathboobsInvitation *out_invitation) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (verifier == NULL || out_invitation == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_invitation_verifier(database, verifier, &position)) {
        return CORE_NOT_FOUND;
    }
    const InvitationVerifierEntry *entries =
        (const InvitationVerifierEntry *)database->invitation_verifiers.memory.data;
    return deathboobs_database_get_invitation(database, entries[position].id, out_invitation);
}

static ErrorCode replay_invitation_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsInvitationId id,
    DeathboobsInvitation *out_invitation, DeathboobsWriteResult *result) {
    DeathboobsOperationResult saved;
    ErrorCode error = deathboobs_database_replay_operation(database, request, &saved);
    if (error != CORE_OK) {
        return error;
    }
    result->outcome = DEATHBOOBS_WRITE_SAVED;
    DeathboobsInvitation invitation;
    u64 state_version;
    error = decode_invitation_response(saved.response, saved.response_size, &invitation, &state_version);
    if (error != CORE_OK) {
        return error;
    }
    if (invitation.group_id != request->key.group_id || state_version != saved.state_version ||
        (id == 0 ? invitation.revoked : !invitation.revoked || invitation.id != id)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_invitation, &invitation, sizeof(invitation));
    return CORE_OK;
}

static ErrorCode save_invitation_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, const DeathboobsInvitation *invitation,
    const DeathboobsInvitationVerifier *verifier, const DeathboobsGroup *group,
    bool changed, DeathboobsWriteResult *result) {
    DeathboobsOperationResult operation;
    deathboobs_bytes_copy(&operation.request, request, sizeof(*request));
    operation.state_version = group->state_version + changed;
    operation.map_version = group->map_state_version;
    operation.response_size = DB_INVITATION_RESPONSE_SIZE;
    encode_invitation_response(operation.response, invitation, operation.state_version);
    DeathboobsPage page;
    if (changed) {
        deathboobs_bytes_zero(&page, sizeof(page));
        page.type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
        page.payload_size = DB_INVITATION_RECORD_SIZE;
        deathboobs_bytes_copy(page.payload, operation.response, operation.response_size);
        deathboobs_bytes_copy(page.payload + DB_INVITATION_RESPONSE_SIZE, verifier->bytes,
                             sizeof(verifier->bytes));
    }
    DeathboobsPageId first;
    return deathboobs_database_append_operation(database, changed ? &page : NULL, changed,
                                                 &operation, &first, result);
}

static ErrorCode change_invitation(DeathboobsDatabase *database, DeathboobsGroupId group_id,
    DeathboobsParticipantId author_id, DeathboobsInvitationId id,
    const DeathboobsInvitationVerifier *verifier, DeathboobsTimestamp at, u16 kind,
    const DeathboobsGroupCommand *command, DeathboobsInvitation *out_invitation,
    DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    bool creating = kind == DEATHBOOBS_OPERATION_CREATE_INVITATION;
    if (group_id == 0 || out_invitation == NULL || (creating ? verifier == NULL : id == 0)) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationRequest request;
    OperationFingerprint fingerprint;
    error = init_group_request(group_id, author_id, command, kind, &request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    if (creating) {
        operation_fingerprint_bytes(&fingerprint, verifier->bytes, sizeof(verifier->bytes));
    } else {
        operation_fingerprint_u64(&fingerprint, id);
    }
    operation_fingerprint_u64(&fingerprint, at);
    operation_fingerprint_finish(&fingerprint, request.fingerprint);
    error = replay_invitation_command(database, &request, id, out_invitation, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    usize group_position;
    if (!find_group(database, group_id, &group_position)) {
        return CORE_NOT_FOUND;
    }
    GroupEntry *entry = &groups(database)[group_position];
    DeathboobsGroup group;
    error = load_group(database, entry, &group);
    if (error != CORE_OK) {
        return error;
    }
    if (group.owner_id != author_id) {
        return CORE_PERMISSION_DENIED;
    }

    usize position, verifier_position = 0;
    DeathboobsInvitation next;
    bool changed = true;
    if (creating) {
        if (group.closed) {
            return CORE_INVALID_STATE;
        }
        if (at < group.created_at) {
            return CORE_INVALID_ARGUMENT;
        }
        if (find_invitation_verifier(database, verifier, &verifier_position)) {
            return CORE_ALREADY_EXISTS;
        }
        if (database->max_invitation_id == DEATHBOOBS_ID_MAX) {
            return CORE_OVERFLOW;
        }
        position = database->invitation_count;
        deathboobs_bytes_zero(&next, sizeof(next));
        next.id = database->max_invitation_id + 1;
        next.group_id = group_id;
        next.created_at = at;
        error = reserve_invitation(database);
        if (error != CORE_OK) {
            return error;
        }
    } else {
        if (!find_invitation_id(database, id, &position) ||
            invitations(database)[position].invitation.group_id != group_id) {
            return CORE_NOT_FOUND;
        }
        const InvitationEntry *previous = &invitations(database)[position];
        deathboobs_bytes_copy(&next, &previous->invitation, sizeof(next));
        verifier = &previous->verifier;
        changed = !next.revoked;
        if (changed) {
            if (at < next.created_at) {
                return CORE_INVALID_ARGUMENT;
            }
            next.revoked = true;
            next.revoked_at = at;
        }
    }
    if (changed && group.state_version == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    error = save_invitation_command(database, &request, &next, verifier, &group, changed, result);
    if (error == CORE_OK) {
        if (creating) {
            insert_invitation(database, position, verifier_position, &next, verifier);
        } else if (changed) {
            deathboobs_bytes_copy(&invitations(database)[position].invitation, &next, sizeof(next));
        }
        entry->state_version += changed;
        deathboobs_bytes_copy(out_invitation, &next, sizeof(next));
    }
    return error;
}

ErrorCode deathboobs_database_create_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    const DeathboobsInvitationVerifier *verifier, DeathboobsTimestamp created_at,
    const DeathboobsGroupCommand *command, DeathboobsInvitation *out_invitation,
    DeathboobsWriteResult *result) {
    return change_invitation(database, group_id, author_id, 0, verifier, created_at,
        DEATHBOOBS_OPERATION_CREATE_INVITATION, command, out_invitation, result);
}

ErrorCode deathboobs_database_revoke_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsInvitationId invitation_id, DeathboobsTimestamp revoked_at,
    const DeathboobsGroupCommand *command, DeathboobsInvitation *out_invitation,
    DeathboobsWriteResult *result) {
    return change_invitation(database, group_id, author_id, invitation_id, NULL, revoked_at,
        DEATHBOOBS_OPERATION_REVOKE_INVITATION, command, out_invitation, result);
}

static ErrorCode replay_membership_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsParticipantId participant_id,
    bool adding, DeathboobsGroupMembership *out_membership, DeathboobsWriteResult *result) {
    DeathboobsOperationResult saved;
    ErrorCode error = deathboobs_database_replay_operation(database, request, &saved);
    if (error != CORE_OK) {
        return error;
    }
    result->outcome = DEATHBOOBS_WRITE_SAVED;
    DeathboobsGroupMembership membership;
    u64 state_version;
    error = decode_membership_record(saved.response, saved.response_size, &membership, &state_version);
    if (error != CORE_OK) {
        return error;
    }
    if (membership.group_id != request->key.group_id || membership.participant_id != participant_id ||
        membership.active != adding || state_version != saved.state_version) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_membership, &membership, sizeof(membership));
    return CORE_OK;
}

static ErrorCode save_membership_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, const DeathboobsGroupMembership *membership,
    const DeathboobsGroup *group, bool changed, DeathboobsWriteResult *result) {
    DeathboobsOperationResult operation;
    deathboobs_bytes_copy(&operation.request, request, sizeof(*request));
    operation.state_version = group->state_version + changed;
    operation.map_version = group->map_state_version;
    operation.response_size = DB_MEMBERSHIP_RECORD_SIZE;
    encode_membership_record(operation.response, membership, operation.state_version);
    DeathboobsPage page;
    if (changed) {
        deathboobs_bytes_zero(&page, sizeof(page));
        page.type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
        page.payload_size = DB_MEMBERSHIP_RECORD_SIZE;
        deathboobs_bytes_copy(page.payload, operation.response, operation.response_size);
    }
    DeathboobsPageId first;
    return deathboobs_database_append_operation(database, changed ? &page : NULL, changed,
                                                 &operation, &first, result);
}

static ErrorCode change_group_membership(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsParticipantId participant_id, DeathboobsTimestamp at, u16 kind,
    const DeathboobsInvitationVerifier *verifier,
    const DeathboobsGroupCommand *command, DeathboobsGroupMembership *out_membership,
    DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    bool invited = kind == DEATHBOOBS_OPERATION_JOIN_BY_INVITATION;
    bool adding = kind != DEATHBOOBS_OPERATION_LEAVE_GROUP;
    if (group_id == 0 || participant_id == 0 || out_membership == NULL ||
        (invited && verifier == NULL)) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsOperationRequest request;
    OperationFingerprint fingerprint;
    error = init_group_request(group_id, author_id, command, kind, &request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    operation_fingerprint_u64(&fingerprint, participant_id);
    operation_fingerprint_u64(&fingerprint, at);
    if (invited) {
        operation_fingerprint_bytes(&fingerprint, verifier->bytes, sizeof(verifier->bytes));
    }
    operation_fingerprint_finish(&fingerprint, request.fingerprint);
    error = replay_membership_command(database, &request, participant_id, adding,
                                      out_membership, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    usize group_position;
    if (!find_group(database, group_id, &group_position)) {
        return CORE_NOT_FOUND;
    }
    GroupEntry *entry = &groups(database)[group_position];
    DeathboobsGroup group;
    error = load_group(database, entry, &group);
    if (error != CORE_OK) {
        return error;
    }
    if ((adding && !invited && author_id != group.owner_id) ||
        (!adding && participant_id == group.owner_id)) {
        return CORE_PERMISSION_DENIED;
    }
    if (group.closed) {
        return CORE_INVALID_STATE;
    }
    if (invited) {
        DeathboobsInvitation invitation;
        error = deathboobs_database_find_invitation(database, verifier, &invitation);
        if (error != CORE_OK) {
            return error;
        }
        if (invitation.group_id != group_id) {
            return CORE_NOT_FOUND;
        }
        if (invitation.revoked) {
            return CORE_INVALID_STATE;
        }
        if (at < invitation.created_at) {
            return CORE_INVALID_ARGUMENT;
        }
    }
    usize position, participant_position;
    bool exists = find_membership(database, group_id, participant_id, &position);
    if (!exists && (!adding || !find_participant_id(database, participant_id, &participant_position))) {
        return CORE_NOT_FOUND;
    }

    const DeathboobsGroupMembership *previous = exists ? &memberships(database)[position] : NULL;
    DeathboobsGroupMembership next;
    bool changed = previous == NULL || previous->active != adding;
    if (changed) {
        if (group.state_version == DEATHBOOBS_ID_MAX) {
            return CORE_OVERFLOW;
        }
        deathboobs_bytes_zero(&next, sizeof(next));
        next.group_id = group_id;
        next.participant_id = participant_id;
        next.role = DEATHBOOBS_GROUP_ROLE_MEMBER;
        next.active = adding;
        next.joined_at = adding ? at : previous->joined_at;
        next.left_at = adding ? 0 : at;
        if (!membership_transition_valid(&group, previous, &next)) {
            return CORE_INVALID_ARGUMENT;
        }
        if (!exists) {
            error = reserve_membership(database);
            if (error != CORE_OK) {
                return error;
            }
        }
    } else {
        deathboobs_bytes_copy(&next, previous, sizeof(next));
    }
    error = save_membership_command(database, &request, &next, &group, changed, result);
    if (error == CORE_OK) {
        if (changed) {
            publish_membership(database, position, !exists, &next);
            ++entry->state_version;
        }
        deathboobs_bytes_copy(out_membership, &next, sizeof(next));
    }
    return error;
}

ErrorCode deathboobs_database_add_group_member(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId author_id,
    DeathboobsParticipantId participant_id, DeathboobsTimestamp joined_at,
    const DeathboobsGroupCommand *command, DeathboobsGroupMembership *out_membership,
    DeathboobsWriteResult *result) {
    return change_group_membership(database, group_id, author_id, participant_id, joined_at,
        DEATHBOOBS_OPERATION_ADD_GROUP_MEMBER, NULL, command, out_membership, result);
}

ErrorCode deathboobs_database_leave_group(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    DeathboobsTimestamp left_at, const DeathboobsGroupCommand *command,
    DeathboobsGroupMembership *out_membership, DeathboobsWriteResult *result) {
    return change_group_membership(database, group_id, participant_id, participant_id, left_at,
        DEATHBOOBS_OPERATION_LEAVE_GROUP, NULL, command, out_membership, result);
}

ErrorCode deathboobs_database_join_group_by_invitation(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    const DeathboobsInvitationVerifier *verifier, DeathboobsTimestamp joined_at,
    const DeathboobsGroupCommand *command, DeathboobsGroupMembership *out_membership,
    DeathboobsWriteResult *result) {
    return change_group_membership(database, group_id, participant_id, participant_id, joined_at,
        DEATHBOOBS_OPERATION_JOIN_BY_INVITATION, verifier, command, out_membership, result);
}

ErrorCode deathboobs_database_get_group_membership(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsParticipantId participant_id,
    DeathboobsGroupMembership *out_membership) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (group_id == 0 || participant_id == 0 || out_membership == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_membership(database, group_id, participant_id, &position)) {
        return CORE_NOT_FOUND;
    }
    deathboobs_bytes_copy(out_membership, &memberships(database)[position], sizeof(*out_membership));
    return CORE_OK;
}

ErrorCode deathboobs_database_visit_group_members(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsMembershipVisitor visitor, void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (group_id == 0 || visitor == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_group(database, group_id, &position)) {
        return CORE_NOT_FOUND;
    }
    find_membership(database, group_id, 0, &position);
    database->visiting = true;
    for (usize i = position; i < database->membership_count; ++i) {
        const DeathboobsGroupMembership *entry = &memberships(database)[i];
        if (entry->group_id != group_id) {
            break;
        }
        DeathboobsGroupMembership snapshot;
        deathboobs_bytes_copy(&snapshot, entry, sizeof(snapshot));
        error = visitor(&snapshot, context);
        if (error != CORE_OK) {
            break;
        }
    }
    database->visiting = false;
    return error;
}

ErrorCode deathboobs_database_start_session(DeathboobsDatabase *database,
    DeathboobsTimestamp started_at, DeathboobsGameSession *out_session) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (out_session == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    if (database->max_session_id == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    DeathboobsGameSession record;
    deathboobs_bytes_zero(&record, sizeof(record));
    record.id = database->max_session_id + 1;
    record.started_at = started_at;
    record.status = DEATHBOOBS_SESSION_STATUS_ACTIVE;
    DeathboobsPage page;
    deathboobs_bytes_zero(&page, sizeof(page));
    page.type = DEATHBOOBS_PAGE_TYPE_SESSIONS;
    usize size;
    error = deathboobs_game_session_encode(&record, page.payload,
                                           sizeof(page.payload), &size);
    if (error != CORE_OK) {
        return error;
    }
    page.payload_size = (u32)size;
    error = reserve_session(database);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsPageId page_id;
    error = append_record(database, &page, &page_id);
    if (error != CORE_OK) {
        return error;
    }
    insert_session(database, &record, page_id);
    deathboobs_bytes_copy(out_session, &record, sizeof(record));
    return CORE_OK;
}

ErrorCode deathboobs_database_finish_session(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsTimestamp finished_at) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (session_id < DEATHBOOBS_ID_MIN) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_session(database, session_id, &position)) {
        return CORE_NOT_FOUND;
    }
    SessionEntry *entry = &sessions(database)[position];
    if (entry->group_id != 0 || entry->record.status != DEATHBOOBS_SESSION_STATUS_ACTIVE) {
        return CORE_INVALID_STATE;
    }
    if (finished_at < entry->record.started_at ||
        (entry->has_detections && finished_at < entry->latest_detection)) {
        return CORE_INVALID_ARGUMENT;
    }
    DeathboobsGameSession record;
    deathboobs_bytes_copy(&record, &entry->record, sizeof(record));
    record.status = DEATHBOOBS_SESSION_STATUS_FINISHED;
    record.has_finished_at = true;
    record.finished_at = finished_at;
    DeathboobsPage page;
    deathboobs_bytes_zero(&page, sizeof(page));
    page.type = DEATHBOOBS_PAGE_TYPE_SESSIONS;
    usize size;
    error = deathboobs_game_session_encode(&record, page.payload,
                                           sizeof(page.payload), &size);
    if (error != CORE_OK) {
        return error;
    }
    page.payload_size = (u32)size;
    DeathboobsPageId page_id;
    error = append_record(database, &page, &page_id);
    if (error != CORE_OK) {
        return error;
    }
    deathboobs_bytes_copy(&entry->record, &record, sizeof(record));
    entry->page_id = page_id;
    return CORE_OK;
}

static void initialize_detection(DeathboobsDetection *record, DeathboobsDetectionId id,
                                 const DeathboobsDetectionInput *input) {
    deathboobs_bytes_zero(record, sizeof(*record));
    record->id = id;
    record->session_id = input->session_id;
    record->timestamp = input->timestamp;
    record->has_target_id = input->has_target_id;
    record->target_id = input->target_id;
    record->x = input->x;
    record->y = input->y;
    record->azimuth = input->azimuth;
    record->distance = input->distance;
    record->confidence = input->confidence;
    record->has_frame_reference = input->has_frame_reference;
    record->frame_reference_size = input->frame_reference_size;
    /* Copy the full buffer so the codec can reject a dirty tail. */
    deathboobs_bytes_copy(record->frame_reference, input->frame_reference,
                         sizeof(record->frame_reference));
}

ErrorCode deathboobs_database_save_detection(DeathboobsDatabase *database,
    const DeathboobsDetectionInput *input, DeathboobsDetection *out_detection) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (input == NULL || out_detection == NULL ||
        input->session_id < DEATHBOOBS_ID_MIN) {
        return CORE_INVALID_ARGUMENT;
    }
    usize session_index;
    if (!find_session(database, input->session_id, &session_index)) {
        return CORE_NOT_FOUND;
    }
    SessionEntry *session = &sessions(database)[session_index];
    if (session->group_id != 0 || session->record.status != DEATHBOOBS_SESSION_STATUS_ACTIVE) {
        return CORE_INVALID_STATE;
    }
    if (input->timestamp < session->record.started_at) {
        return CORE_INVALID_ARGUMENT;
    }
    if (database->max_detection_id == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    DeathboobsDetection record;
    initialize_detection(&record, database->max_detection_id + 1, input);
    DeathboobsPage page;
    deathboobs_bytes_zero(&page, sizeof(page));
    page.type = DEATHBOOBS_PAGE_TYPE_DETECTIONS;
    usize size;
    error = deathboobs_detection_encode(&record, page.payload,
                                        sizeof(page.payload), &size);
    if (error != CORE_OK) {
        return error;
    }
    page.payload_size = (u32)size;
    error = reserve_detection(database);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsPageId page_id;
    error = append_record(database, &page, &page_id);
    if (error != CORE_OK) {
        return error;
    }
    insert_detection(database, &record, page_id, session_index);
    deathboobs_bytes_copy(out_detection, &record, sizeof(record));
    return CORE_OK;
}

static ErrorCode replay_group_detection_command(DeathboobsDatabase *database,
    const DeathboobsOperationRequest *request, DeathboobsGroupDetectionResult *out_detection,
    DeathboobsWriteResult *result) {
    DeathboobsOperationResult saved;
    ErrorCode error = deathboobs_database_replay_operation(database, request, &saved);
    if (error != CORE_OK) {
        return error;
    }
    result->outcome = DEATHBOOBS_WRITE_SAVED;
    DeathboobsGroupDetectionResult response;
    error = decode_group_detection_record(saved.response, saved.response_size, &response);
    if (error != CORE_OK) {
        return error;
    }
    if (response.detection.group_id != request->key.group_id ||
        response.detection.author_id != request->key.author_id ||
        response.state_version != saved.state_version || response.map_state_version != saved.map_version) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_detection, &response, sizeof(response));
    return CORE_OK;
}

static ErrorCode prepare_detection_request(const DeathboobsGroupDetectionInput *input,
    const DeathboobsGroupCommand *command, DeathboobsOperationRequest *request,
    DeathboobsGroupDetection *detection) {
    if (input == NULL || input->group_id == 0) {
        return CORE_INVALID_ARGUMENT;
    }
    OperationFingerprint fingerprint;
    ErrorCode error = init_group_request(input->group_id, input->author_id, command,
                               DEATHBOOBS_OPERATION_SAVE_GROUP_DETECTION, request, &fingerprint);
    if (error != CORE_OK) {
        return error;
    }
    deathboobs_bytes_zero(detection, sizeof(*detection));
    detection->group_id = input->group_id;
    detection->author_id = input->author_id;
    detection->coordinate_system_id = input->coordinate_system_id;
    detection->has_confidence = input->has_confidence;
    if (!input->has_confidence && input->measurement.confidence != 0) {
        return CORE_INVALID_ARGUMENT;
    }
    /* A fixed placeholder lets the measurement codec validate and normalize
     * the input before a detection ID is allocated.
     */
    initialize_detection(&detection->measurement, DEATHBOOBS_ID_MIN, &input->measurement);
    if (input->has_geo) {
        if (!geo_valid(input->geo)) return CORE_INVALID_ARGUMENT;
        detection->has_geo = true;
        detection->geo = input->geo;
        detection->measurement.x = 0;
        detection->measurement.y = 0;
    }
    u8 measurement[DEATHBOOBS_DETECTION_ENCODED_MAX_SIZE];
    usize measurement_size;
    error = deathboobs_detection_encode(&detection->measurement, measurement,
                                        sizeof(measurement), &measurement_size);
    if (error != CORE_OK) {
        return error;
    }
    operation_fingerprint_u64(&fingerprint, input->coordinate_system_id);
    u8 has_confidence = input->has_confidence;
    operation_fingerprint_bytes(&fingerprint, &has_confidence, 1);
    operation_fingerprint_blob(&fingerprint, measurement, (u32)measurement_size);
    if (input->has_geo) {
        u8 suffix[1 + DB_GEO_SIZE] = {DB_GROUP_DETECTION_GEO_VERSION};
        encode_geo(suffix + 1, input->geo);
        operation_fingerprint_bytes(&fingerprint, suffix, sizeof(suffix));
    }
    operation_fingerprint_finish(&fingerprint, request->fingerprint);
    return CORE_OK;
}

ErrorCode deathboobs_database_replay_legacy_group_detection(DeathboobsDatabase *database,
    const DeathboobsGroupDetectionInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroupDetectionResult *out_detection) {
    if (!input || input->has_geo || !out_detection) return CORE_INVALID_ARGUMENT;
    DeathboobsOperationRequest request;
    DeathboobsGroupDetection detection;
    ErrorCode error = prepare_detection_request(input, command, &request, &detection);
    if (error != CORE_OK) return error;
    DeathboobsWriteResult result;
    return replay_group_detection_command(database, &request, out_detection, &result);
}

ErrorCode deathboobs_database_save_group_detection(DeathboobsDatabase *database,
    const DeathboobsGroupDetectionInput *input, const DeathboobsGroupCommand *command,
    DeathboobsGroupDetectionResult *out_detection, DeathboobsWriteResult *result) {
    ErrorCode error = prepare_write(database, result);
    if (error != CORE_OK) {
        return error;
    }
    if (!out_detection) return CORE_INVALID_ARGUMENT;
    DeathboobsOperationRequest request;
    DeathboobsGroupDetectionResult record = {0};
    DeathboobsGroupDetection *detection = &record.detection;
    error = prepare_detection_request(input, command, &request, detection);
    if (error != CORE_OK) return error;
    error = replay_group_detection_command(database, &request, out_detection, result);
    if (error != CORE_NOT_FOUND) {
        return error;
    }
    DeathboobsGroup group;
    usize group_position, session_position;
    error = validate_group_detection_context(database, detection, &group,
                                             &group_position, &session_position);
    if (error != CORE_OK) {
        return error;
    }
    if (!detection->has_geo &&
        (detection->measurement.x < group.map.min_x || detection->measurement.x > group.map.max_x ||
         detection->measurement.y < group.map.min_y || detection->measurement.y > group.map.max_y)) {
        return CORE_INVALID_ARGUMENT;
    }
    if (database->max_detection_id == DEATHBOOBS_ID_MAX || database->max_point_id == DEATHBOOBS_ID_MAX ||
        group.state_version == DEATHBOOBS_ID_MAX) {
        return CORE_OVERFLOW;
    }
    detection->measurement.id = database->max_detection_id + 1;
    detection->point_id = database->max_point_id + 1;
    populate_map_point(detection, &record.point);
    record.state_version = group.state_version + 1;
    record.map_state_version = group.map_state_version + 1;

    DeathboobsPage page;
    error = encode_group_detection_record(&record, &page);
    if (error != CORE_OK) {
        return error;
    }
    error = reserve_group_point(database);
    if (error != CORE_OK) {
        return error;
    }
    DeathboobsOperationResult operation;
    deathboobs_bytes_copy(&operation.request, &request, sizeof(request));
    operation.state_version = record.state_version;
    operation.map_version = record.map_state_version;
    operation.response_size = (u16)page.payload_size;
    deathboobs_bytes_copy(operation.response, page.payload, page.payload_size);
    DeathboobsPageId page_id;
    error = deathboobs_database_append_operation(database, &page, 1, &operation, &page_id, result);
    if (error == CORE_OK) {
        publish_group_detection(database, &record, group_position, session_position, page_id);
        deathboobs_bytes_copy(out_detection, &record, sizeof(record));
    }
    return error;
}

static ErrorCode load_group_detection(DeathboobsDatabase *database, const GroupPointEntry *entry,
                                      DeathboobsGroupDetectionResult *record) {
    DeathboobsPage page;
    ErrorCode error = deathboobs_storage_page_read(database->storage, entry->page_id, &page);
    if (error != CORE_OK) {
        return error;
    }
    if (page_shape(&page, entry->page_id) != CORE_OK ||
        page.type != DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD) {
        return CORE_INVALID_ARGUMENT;
    }
    error = decode_group_detection_record(page.payload, page.payload_size, record);
    if (error != CORE_OK) {
        return error;
    }
    if (record->detection.group_id != entry->group_id ||
        record->detection.measurement.id != entry->detection_id || record->point.id != entry->point_id) {
        return CORE_INVALID_ARGUMENT;
    }
    return CORE_OK;
}

ErrorCode deathboobs_database_get_group_detection(DeathboobsDatabase *database,
    DeathboobsDetectionId id, DeathboobsGroupDetection *out_detection) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (id == 0 || out_detection == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    GroupPointEntry key = {.detection_id = id};
    const GroupPointEntry *entry = find_group_point(database, &database->group_detections,
                                                   &key, GROUP_POINT_BY_DETECTION);
    if (entry == NULL) {
        return CORE_NOT_FOUND;
    }
    DeathboobsGroupDetectionResult record;
    error = load_group_detection(database, entry, &record);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(out_detection, &record.detection, sizeof(record.detection));
    }
    return error;
}

ErrorCode deathboobs_database_get_map_point(DeathboobsDatabase *database,
    DeathboobsMapPointId id, DeathboobsMapPoint *out_point) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (id == 0 || out_point == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    GroupPointEntry key = {.point_id = id};
    const GroupPointEntry *entry = find_group_point(database, &database->map_points,
                                                   &key, GROUP_POINT_BY_ID);
    if (entry == NULL) {
        return CORE_NOT_FOUND;
    }
    DeathboobsGroupDetectionResult record;
    error = load_group_detection(database, entry, &record);
    if (error == CORE_OK) {
        deathboobs_bytes_copy(out_point, &record.point, sizeof(record.point));
    }
    return error;
}

ErrorCode deathboobs_database_visit_group_points(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, DeathboobsMapPointVisitor visitor, void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (group_id == 0 || visitor == NULL) {
        return CORE_INVALID_ARGUMENT;
    }
    usize group_position;
    if (!find_group(database, group_id, &group_position)) {
        return CORE_NOT_FOUND;
    }
    GroupPointEntry key = {.group_id = group_id};
    usize position = group_point_position(&database->group_points, database->group_point_count,
                                        &key, GROUP_POINT_BY_GROUP);
    const GroupPointEntry *entries = (const GroupPointEntry *)database->group_points.memory.data;
    database->visiting = true;
    for (usize i = position; i < database->group_point_count; ++i) {
        if (entries[i].group_id != group_id) {
            break;
        }
        DeathboobsGroupDetectionResult record;
        error = load_group_detection(database, &entries[i], &record);
        if (error != CORE_OK) {
            break;
        }
        error = visitor(&record.point, context);
        if (error != CORE_OK) {
            break;
        }
    }
    database->visiting = false;
    return error;
}

ErrorCode deathboobs_database_read_map_snapshot(DeathboobsDatabase *database,
    DeathboobsGroupId group_id, const DeathboobsMapSnapshotCursor *cursor,
    DeathboobsMapSnapshotPoint *points, usize point_capacity, DeathboobsMapSnapshotPage *out_page) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (group_id == 0 || points == NULL || point_capacity == 0 || out_page == NULL ||
        (cursor != NULL && (cursor->group_id != group_id || cursor->map_state_version == 0 ||
                            cursor->state_version < cursor->map_state_version ||
                            cursor->last_point_id == 0))) {
        return CORE_INVALID_ARGUMENT;
    }
    usize group_position;
    if (!find_group(database, group_id, &group_position)) {
        return CORE_NOT_FOUND;
    }
    DeathboobsGroup group;
    error = load_group(database, &groups(database)[group_position], &group);
    if (error != CORE_OK) {
        return error == CORE_NOT_FOUND ? CORE_IO_ERROR : error;
    }

    DeathboobsMapSnapshotPage page;
    deathboobs_bytes_zero(&page, sizeof(page));
    page.group_id = group_id;
    deathboobs_bytes_copy(&page.settings, &group.map, sizeof(page.settings));
    page.state_version = group.state_version;
    page.map_state_version = group.map_state_version;
    if (cursor != NULL && cursor->map_state_version != group.map_state_version) {
        page.status = DEATHBOOBS_MAP_SNAPSHOT_RESTART;
        deathboobs_bytes_copy(out_page, &page, sizeof(page));
        return CORE_OK;
    }

    GroupPointEntry key = {.group_id = group_id, .point_id = cursor ? cursor->last_point_id : 0};
    usize position = group_point_position(&database->group_points, database->group_point_count,
                                        &key, GROUP_POINT_BY_GROUP);
    const GroupPointEntry *entries = (const GroupPointEntry *)database->group_points.memory.data;
    if (cursor != NULL) {
        if (cursor->state_version > group.state_version || position == database->group_point_count ||
            entries[position].group_id != group_id || entries[position].point_id != cursor->last_point_id) {
            return CORE_INVALID_ARGUMENT;
        }
        ++position;
        page.state_version = cursor->state_version;
        deathboobs_bytes_copy(&page.cursor, cursor, sizeof(page.cursor));
    }

    while (page.point_count < point_capacity && position < database->group_point_count &&
           entries[position].group_id == group_id) {
        DeathboobsGroupDetectionResult record;
        error = load_group_detection(database, &entries[position], &record);
        if (error != CORE_OK) {
            return error == CORE_NOT_FOUND ? CORE_IO_ERROR : error;
        }
        const DeathboobsMapPoint *point = &record.point;
        DeathboobsMapSnapshotPoint *out_point = &points[page.point_count];
        deathboobs_bytes_zero(out_point, sizeof(*out_point));
        out_point->id = point->id;
        out_point->detection_id = point->detection_id;
        out_point->type = point->type;
        out_point->has_geo = point->has_geo;
        out_point->geo = point->geo;
        out_point->x = point->x;
        out_point->y = point->y;
        ++page.point_count;
        ++position;
    }
    if (page.point_count != 0) {
        page.cursor = (DeathboobsMapSnapshotCursor){
            group_id, page.state_version, page.map_state_version, entries[position - 1].point_id
        };
    }
    if (position < database->group_point_count && entries[position].group_id == group_id) {
        page.status = DEATHBOOBS_MAP_SNAPSHOT_MORE;
    } else {
        page.status = cursor == NULL && page.point_count == 0
            ? DEATHBOOBS_MAP_SNAPSHOT_EMPTY : DEATHBOOBS_MAP_SNAPSHOT_END;
    }
    deathboobs_bytes_copy(out_page, &page, sizeof(page));
    return CORE_OK;
}

static bool same_session(const DeathboobsGameSession *left,
                          const DeathboobsGameSession *right) {
    return left->id == right->id && left->started_at == right->started_at &&
           left->has_finished_at == right->has_finished_at &&
           left->finished_at == right->finished_at && left->status == right->status;
}

ErrorCode deathboobs_database_get_session(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsGameSession *out_session) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (out_session == NULL || session_id < DEATHBOOBS_ID_MIN) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_session(database, session_id, &position)) {
        return CORE_NOT_FOUND;
    }
    SessionEntry *entry = &sessions(database)[position];
    DeathboobsGameSession record;
    if (entry->group_id != 0) {
        DeathboobsGroup group;
        usize group_position;
        if (!find_group(database, entry->group_id, &group_position) ||
            groups(database)[group_position].page_id != entry->page_id) {
            return CORE_INVALID_ARGUMENT;
        }
        error = load_group(database, &groups(database)[group_position], &group);
        if (error == CORE_OK) {
            deathboobs_bytes_copy(&record, &group.session, sizeof(record));
        }
    } else {
        error = load_session(database, entry->page_id, &record);
    }
    if (error != CORE_OK) {
        return error;
    }
    if (!same_session(&record, &entry->record)) {
        return CORE_INVALID_ARGUMENT;
    }
    deathboobs_bytes_copy(out_session, &record, sizeof(record));
    return CORE_OK;
}

ErrorCode deathboobs_database_get_detection(DeathboobsDatabase *database,
    DeathboobsDetectionId detection_id, DeathboobsDetection *out_detection) {
    ErrorCode error = ready(database, false);
    if (error != CORE_OK) {
        return error;
    }
    if (out_detection == NULL || detection_id < DEATHBOOBS_ID_MIN) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_detection(database, detection_id, &position)) {
        return CORE_NOT_FOUND;
    }
    return load_detection(database,
        &detections(&database->detections)[position], out_detection);
}

static ErrorCode visit(DeathboobsDatabase *database, Index *index, usize start,
    bool by_session, u64 session_id, u64 to,
    DeathboobsDetectionVisitor visitor, void *context) {
    database->visiting = true;
    ErrorCode error = CORE_OK;
    for (usize i = start; i < database->detection_count; ++i) {
        DetectionEntry reference;
        deathboobs_bytes_copy(&reference, &detections(index)[i], sizeof(reference));
        if ((by_session && reference.session_id != session_id) ||
            (!by_session && reference.timestamp > to)) {
            break;
        }
        DeathboobsDetection record;
        error = load_detection(database, &reference, &record);
        if (error != CORE_OK) {
            break;
        }
        error = visitor(&record, context);
        if (error != CORE_OK) {
            break;
        }
    }
    database->visiting = false;
    return error;
}

ErrorCode deathboobs_database_visit_session_history(DeathboobsDatabase *database,
    DeathboobsSessionId session_id, DeathboobsDetectionVisitor visitor,
    void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (visitor == NULL || session_id < DEATHBOOBS_ID_MIN) {
        return CORE_INVALID_ARGUMENT;
    }
    usize position;
    if (!find_session(database, session_id, &position)) {
        return CORE_NOT_FOUND;
    }
    DetectionEntry key;
    deathboobs_bytes_zero(&key, sizeof(key));
    key.session_id = session_id;
    usize start = detection_position(&database->session_history,
        database->detection_count, &key, ORDER_SESSION_TIME);
    return visit(database, &database->session_history, start, true, session_id,
                  0, visitor, context);
}

ErrorCode deathboobs_database_visit_detections_between(DeathboobsDatabase *database,
    DeathboobsTimestamp from, DeathboobsTimestamp to,
    DeathboobsDetectionVisitor visitor, void *context) {
    ErrorCode error = ready(database, true);
    if (error != CORE_OK) {
        return error;
    }
    if (visitor == NULL || from > to) {
        return CORE_INVALID_ARGUMENT;
    }
    DetectionEntry key;
    deathboobs_bytes_zero(&key, sizeof(key));
    key.timestamp = from;
    usize start = detection_position(&database->time_history,
        database->detection_count, &key, ORDER_TIME);
    return visit(database, &database->time_history, start, false, 0, to,
                  visitor, context);
}
