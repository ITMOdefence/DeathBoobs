#define CHECK_TEST_NAME "deathboobs-database-runtime"
#include <testing/check.h>

#include <deathboobs/database.h>
#include <deathboobs/record_codec.h>
#include <deathboobs/transaction.h>
#include <sys/file.h>

#include "legacy_database_fixture.h"
#include "../fakes/punos_faults.h"
#include "../../src/internal/database_write.h"
#include "../../src/internal/operation_fingerprint.h"
#include "../../src/internal/operation_record.h"
#include "../../src/internal/participant_record.h"

#define TEST_DB "/tmp/deathboobs_database_runtime.db"
#define TEST_JOURNAL TEST_DB ".journal"

static String path = {TEST_DB, sizeof(TEST_DB) - 1};
static String journal = {TEST_JOURNAL, sizeof(TEST_JOURNAL) - 1};

typedef struct VisitState {
    usize count;
    DeathboobsDetectionId id;
} VisitState;

static ErrorCode collect(const DeathboobsDetection *record, void *context)
{
    VisitState *state = context;
    ++state->count;
    state->id = record->id;
    return CORE_OK;
}

static void check_batch_write(FakeOperation operation, const char *fault_path,
    usize nth, usize partial, DeathboobsWriteOutcome expected, bool reusable)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsPage pages[3] = {0};
    const usize count = sizeof(pages) / sizeof(pages[0]);
    DeathboobsPageId first = 99;
    DeathboobsWriteResult result;
    DeathboobsGameSession session = {0};
    EXPECT(30, deathboobs_database_open(&path, &database) == CORE_OK);

    for (usize i = 0; i < count; ++i) {
        session.id = i + 1;
        session.started_at = 1000 + i;
        session.status = DEATHBOOBS_SESSION_STATUS_ACTIVE;
        pages[i].type = DEATHBOOBS_PAGE_TYPE_SESSIONS;
        usize size;
        EXPECT(31, deathboobs_game_session_encode(&session, pages[i].payload,
                   sizeof(pages[i].payload), &size) == CORE_OK);
        pages[i].payload_size = (u32)size;
    }

    fake_fail(operation, fault_path, nth, CORE_TIMEOUT, partial);
    EXPECT(32, deathboobs_database_append_pages(database, pages, count, &first,
                                               &result) == CORE_TIMEOUT);
    EXPECT(33, first == 99 && result.outcome == expected &&
               result.database_usable == reusable);
    if (reusable) {
        EXPECT(34, deathboobs_database_get_session(database, 1, &session) == CORE_NOT_FOUND);
        EXPECT(35, deathboobs_database_append_pages(database, pages, count, &first,
                                                   &result) == CORE_OK);
        EXPECT(36, first == 1 && result.outcome == DEATHBOOBS_WRITE_SAVED &&
                   result.database_usable);
    } else {
        EXPECT(37, deathboobs_database_get_session(database, 1, &session) == CORE_INVALID_STATE);
    }

    EXPECT(38, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(39, deathboobs_database_open(&path, &database) == CORE_OK);
    for (usize i = 0; i < count; ++i) {
        EXPECT(40, deathboobs_database_get_session(database, i + 1, &session) == CORE_OK);
        EXPECT(41, session.id == i + 1 && session.started_at == 1000 + i);
    }
    EXPECT(42, deathboobs_database_get_session(database, count + 1, &session) == CORE_NOT_FOUND);
    EXPECT(43, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(44, file_remove(&path) == CORE_OK && fake_no_resources());
}

static void check_operation_result(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsOperationResult operation = {
        .request = {.key = {.author_id = 7, .operation_id = 31},
                    .kind = 1, .fingerprint = {0x42}},
        .state_version = 12, .map_version = 4,
        .response_size = 1, .response = {1},
    };
    DeathboobsOperationResult replay = {0};
    DeathboobsWriteResult write_result;
    DeathboobsPageId first = 99;
    DeathboobsGameSession session = {
        .id = 1, .started_at = 1000, .status = DEATHBOOBS_SESSION_STATUS_ACTIVE
    };
    DeathboobsPage page = {.type = DEATHBOOBS_PAGE_TYPE_SESSIONS};
    usize size;
    EXPECT(45, deathboobs_game_session_encode(&session, page.payload,
               sizeof(page.payload), &size) == CORE_OK);
    page.payload_size = (u32)size;

    EXPECT(46, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(47, deathboobs_database_replay_operation(database, &operation.request,
                                                   &replay) == CORE_NOT_FOUND);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(48, deathboobs_database_append_operation(database, &page, 1, &operation,
                                            &first, &write_result) == CORE_TIMEOUT);
    EXPECT(49, first == 99 && write_result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    EXPECT(50, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(51, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(52, deathboobs_database_get_session(database, 1, &session) == CORE_NOT_FOUND);
    EXPECT(53, deathboobs_database_get_operation_result(database, &operation.request.key,
                                                       &replay) == CORE_NOT_FOUND);

    fake_fail(FAKE_FLUSH, "/tmp/", 2, CORE_TIMEOUT, 0);
    EXPECT(54, deathboobs_database_append_operation(database, &page, 1, &operation,
                                            &first, &write_result) == CORE_TIMEOUT);
    EXPECT(55, first == 99 && write_result.outcome == DEATHBOOBS_WRITE_UNKNOWN &&
               !write_result.database_usable);
    EXPECT(56, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(57, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(58, deathboobs_database_finish_session(database, 1, 2000) == CORE_OK);
    EXPECT(59, deathboobs_database_get_operation_result(database, &operation.request.key,
                                                       &replay) == CORE_OK);
    EXPECT(60, replay.state_version == 12 && replay.map_version == 4 &&
               replay.response_size == 1 && replay.response[0] == 1);
    EXPECT(61, deathboobs_database_replay_operation(database, &operation.request,
                                                   &replay) == CORE_OK);
    DeathboobsOperationRequest changed = operation.request;
    ++changed.kind;
    EXPECT(62, deathboobs_database_replay_operation(database, &changed,
                                                   &replay) == CORE_ALREADY_EXISTS);
    changed.kind = operation.request.kind;
    ++changed.fingerprint[31];
    EXPECT(63, deathboobs_database_replay_operation(database, &changed,
                                                   &replay) == CORE_ALREADY_EXISTS);
    EXPECT(64, replay.state_version == 12 && replay.response[0] == 1);
    EXPECT(65, deathboobs_database_append_operation(database, &page, 1, &operation,
                                            &first, &write_result) == CORE_ALREADY_EXISTS);
    EXPECT(66, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(67, file_remove(&path) == CORE_OK && fake_no_resources());
}

static void check_operation_scopes(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsOperationResult operation = {.request = {.kind = 1}};
    DeathboobsOperationResult loaded;
    DeathboobsWriteResult result;
    DeathboobsPageId first;
    const DeathboobsOperationKey keys[] = {{7, 5, 1}, {9, 0, 1}, {7, 0, 1}};
    const usize count = sizeof(keys) / sizeof(keys[0]);
    EXPECT(68, deathboobs_database_open(&path, &database) == CORE_OK);
    for (usize i = 0; i < count; ++i) {
        operation.request.key = keys[i];
        operation.state_version = i + 1;
        EXPECT(69, deathboobs_database_append_operation(database, NULL, 0, &operation,
                                                       &first, &result) == CORE_OK);
        EXPECT(70, first == i + 1 && result.outcome == DEATHBOOBS_WRITE_SAVED);
        EXPECT(71, deathboobs_database_replay_operation(database, &operation.request,
                                                       &loaded) == CORE_OK);
        EXPECT(72, loaded.state_version == i + 1);
    }
    EXPECT(73, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(74, deathboobs_database_open(&path, &database) == CORE_OK);
    for (usize i = 0; i < count; ++i) {
        EXPECT(75, deathboobs_database_get_operation_result(database, &keys[i],
                                                           &loaded) == CORE_OK);
        EXPECT(76, loaded.state_version == i + 1);
    }
    EXPECT(77, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(78, file_remove(&path) == CORE_OK && fake_no_resources());
}

typedef struct ParticipantVisit {
    usize count;
    bool stop;
} ParticipantVisit;

static ErrorCode collect_participant(const DeathboobsParticipant *participant, void *context)
{
    ParticipantVisit *visit = context;
    ++visit->count;
    if (participant->id != visit->count || participant->stable_id_size == 0) {
        return CORE_INVALID_ARGUMENT;
    }
    return visit->stop ? CORE_INTERRUPTED : CORE_OK;
}

static void check_participants(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsParticipant participant = {0};
    DeathboobsWriteResult result;
    const String first = {"provider:z", 10};
    const String second = {"provider:a", 10};
    const String name = {"Alice", 5};
    const String other_name = {"New name", 8};
    const String embedded_nul = {"a\0b", 3};
    EXPECT(79, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(80, deathboobs_database_register_participant(database, &first, &embedded_nul,
                                                       &participant, &result) == CORE_INVALID_ARGUMENT);
    EXPECT(81, deathboobs_database_find_participant(database, &first, &participant) == CORE_NOT_FOUND);
    EXPECT(82, deathboobs_database_register_participant(database, &first, &name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(83, participant.id == 1 && result.outcome == DEATHBOOBS_WRITE_SAVED);
    EXPECT(84, deathboobs_database_register_participant(database, &first, &other_name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(85, participant.id == 1 && participant.display_name_size == name.length);
    EXPECT(86, deathboobs_database_register_participant(database, &second, &name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(87, participant.id == 2);
    EXPECT(88, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(89, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(90, deathboobs_database_register_participant(database, &first, &other_name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(91, participant.id == 1 && participant.display_name_size == name.length &&
               participant.display_name[0] == 'A' && participant.display_name[5] == '\0');
    EXPECT(92, deathboobs_database_get_participant(database, 1, &participant) == CORE_OK &&
               participant.stable_id_size == first.length && participant.stable_id[9] == 'z');
    EXPECT(93, deathboobs_database_find_participant(database, &second, &participant) == CORE_OK &&
               participant.id == 2);
    EXPECT(94, deathboobs_database_get_participant(database, 3, &participant) == CORE_NOT_FOUND);

    char stable_max[DEATHBOOBS_PARTICIPANT_STABLE_ID_MAX_BYTES];
    char name_max[DEATHBOOBS_PARTICIPANT_NAME_MAX_BYTES + 1];
    for (usize i = 0; i < sizeof(stable_max); ++i) stable_max[i] = 's';
    for (usize i = 0; i < sizeof(name_max); ++i) name_max[i] = 'n';
    const String max_id = {stable_max, sizeof(stable_max)};
    String max_name = {name_max, sizeof(name_max)};
    EXPECT(95, deathboobs_database_register_participant(database, &max_id, &max_name,
                                                       &participant, &result) == CORE_INVALID_ARGUMENT);
    --max_name.length;
    fake_fail(FAKE_WRITE, TEST_DB, 1, CORE_TIMEOUT, 24);
    EXPECT(96, deathboobs_database_register_participant(database, &max_id, &max_name,
                                                       &participant, &result) == CORE_TIMEOUT);
    EXPECT(97, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED && result.database_usable);
    EXPECT(98, deathboobs_database_find_participant(database, &max_id, &participant) == CORE_NOT_FOUND);
    EXPECT(99, deathboobs_database_register_participant(database, &max_id, &max_name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(100, participant.id == 3 && participant.stable_id[sizeof(stable_max)] == '\0' &&
                participant.display_name[max_name.length] == '\0');
    EXPECT(101, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(102, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(103, deathboobs_database_find_participant(database, &max_id, &participant) == CORE_OK &&
                participant.id == 3 && participant.display_name_size == max_name.length);
    ParticipantVisit visit = {.stop = true};
    EXPECT(251, deathboobs_database_visit_participants(database, collect_participant, &visit) ==
                CORE_INTERRUPTED && visit.count == 1);
    visit = (ParticipantVisit){0};
    fake_fail(FAKE_READ, TEST_DB, 1, CORE_TIMEOUT, 0);
    EXPECT(252, deathboobs_database_visit_participants(database, collect_participant, &visit) ==
                CORE_TIMEOUT && visit.count == 0);
    EXPECT(253, deathboobs_database_visit_participants(database, collect_participant, &visit) == CORE_OK &&
                visit.count == 3); /* None of these participants has joined a group. */
    EXPECT(104, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(105, file_remove(&path) == CORE_OK && fake_no_resources());
}

static void check_duplicate_participant(bool duplicate_id)
{
    DeathboobsParticipant participant = {
        .id = 1, .stable_id_size = 1, .display_name_size = 1,
        .stable_id = "a", .display_name = "N"
    };
    DeathboobsStorage *storage = NULL;
    DeathboobsDatabase *database = NULL;
    DeathboobsPage page;
    DeathboobsPageId page_id;
    EXPECT(106, deathboobs_storage_open(&path, &storage) == CORE_OK);
    EXPECT(107, encode_participant_record(&participant, &page) == CORE_OK);
    EXPECT(108, deathboobs_storage_page_append(storage, &page, &page_id) == CORE_OK);
    if (duplicate_id) {
        participant.stable_id[0] = 'b';
    } else {
        ++participant.id;
    }
    EXPECT(109, encode_participant_record(&participant, &page) == CORE_OK);
    EXPECT(110, deathboobs_storage_page_append(storage, &page, &page_id) == CORE_OK);
    EXPECT(111, deathboobs_storage_close(&storage) == CORE_OK);
    EXPECT(112, deathboobs_database_open(&path, &database) == CORE_INVALID_ARGUMENT && !database);
    EXPECT(113, file_remove(&path) == CORE_OK && fake_no_resources());
}

static ErrorCode count_group(const DeathboobsGroup *group, void *context)
{
    usize *count = context;
    ++*count;
    return group->id == *count ? CORE_OK : CORE_INVALID_ARGUMENT;
}

static void check_group_lifecycle(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsWriteResult result;
    DeathboobsGameSession session;
    DeathboobsParticipant owner;
    DeathboobsGroup group = {0};
    DeathboobsGroupCreateInput create = {
        .owner_stable_id = {"provider:owner", 14},
        .owner_display_name = {"Owner", 5},
        .name = {"First", 5},
        .created_at = 1000,
        .map = {.map_id = 4, .map_version = 1, .coordinate_system_id = 22,
                .origin_east = -5000, .origin_north = 3000,
                .min_x = -4000, .min_y = -4000, .max_x = 4000, .max_y = 4000,
                .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE},
    };
    const DeathboobsGroupCommand create_cmd = {.operation_id = 1, .fingerprint = {1}};
    EXPECT(114, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(115, deathboobs_database_start_session(database, 900, &session) == CORE_OK);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(116, deathboobs_database_create_group(database, &create, &create_cmd,
                                                 &group, &result) == CORE_TIMEOUT);
    EXPECT(117, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED && result.database_usable);
    EXPECT(118, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(119, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(120, deathboobs_database_find_participant(database, &create.owner_stable_id,
                                                     &owner) == CORE_NOT_FOUND);
    EXPECT(121, deathboobs_database_get_group(database, 1, &group) == CORE_NOT_FOUND);
    EXPECT(122, deathboobs_database_get_session(database, 2, &session) == CORE_NOT_FOUND);
    EXPECT(123, deathboobs_database_create_group(database, &create, &create_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(124, group.id == 1 && group.session.id == 2 && group.owner_id == 1 &&
                group.owner_joined_at == 1000 && group.state_version == 1 &&
                group.map_state_version == 1 && !group.closed);
    EXPECT(125, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(126, deathboobs_database_open(&path, &database) == CORE_OK);
    usize count = 0;
    EXPECT(127, deathboobs_database_visit_groups(database, count_group, &count) == CORE_OK &&
                count == 1);
    EXPECT(128, deathboobs_database_get_session(database, 2, &session) == CORE_OK &&
                session.status == DEATHBOOBS_SESSION_STATUS_ACTIVE);
    EXPECT(129, deathboobs_database_finish_session(database, 2, 2000) == CORE_INVALID_STATE);
    DeathboobsDetectionInput detection = {.session_id = 2, .timestamp = 1200};
    DeathboobsDetection ignored_detection;
    EXPECT(130, deathboobs_database_save_detection(database, &detection,
                                                   &ignored_detection) == CORE_INVALID_STATE);

    const String renamed = {"Renamed", 7};
    DeathboobsGroupUpdateInput update = {
        .group_id = 1, .author_id = 1, .expected_state_version = 1, .name = &renamed,
    };
    const DeathboobsGroupCommand rename_cmd = {.operation_id = 2, .fingerprint = {2}};
    const DeathboobsGroupCommand map_cmd = {.operation_id = 3, .fingerprint = {3}};
    EXPECT(131, deathboobs_database_update_group(database, &update, &rename_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(132, group.state_version == 2 && group.map_state_version == 1);
    DeathboobsMapSettings new_map = create.map;
    new_map.orientation = 9000;
    update.name = NULL;
    update.map = &new_map;
    EXPECT(133, deathboobs_database_update_group(database, &update, &map_cmd,
                                                 &group, &result) == CORE_ALREADY_EXISTS);
    update.expected_state_version = 2;
    ++new_map.origin_east;
    EXPECT(134, deathboobs_database_update_group(database, &update, &map_cmd,
                                                 &group, &result) == CORE_INVALID_ARGUMENT);
    --new_map.origin_east;
    EXPECT(135, deathboobs_database_update_group(database, &update, &map_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(136, group.state_version == 3 && group.map_state_version == 2);
    const DeathboobsGroupCommand no_change_cmd = {.operation_id = 4, .fingerprint = {4}};
    update.expected_state_version = 3;
    EXPECT(137, deathboobs_database_update_group(database, &update, &no_change_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(138, group.state_version == 3 && group.map_state_version == 2);

    const DeathboobsGroupCommand close_cmd = {.operation_id = 5, .fingerprint = {5}};
    EXPECT(139, deathboobs_database_close_group(database, 1, 2, 2000, &close_cmd,
                                                &group, &result) == CORE_PERMISSION_DENIED);
    EXPECT(140, deathboobs_database_close_group(database, 1, 1, 999, &close_cmd,
                                                &group, &result) == CORE_INVALID_ARGUMENT);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(141, deathboobs_database_close_group(database, 1, 1, 2000, &close_cmd,
                                                &group, &result) == CORE_TIMEOUT);
    EXPECT(142, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED && result.database_usable);
    EXPECT(143, deathboobs_database_get_group(database, 1, &group) == CORE_OK && !group.closed);
    EXPECT(144, deathboobs_database_get_session(database, 2, &session) == CORE_OK &&
                session.status == DEATHBOOBS_SESSION_STATUS_ACTIVE);
    EXPECT(145, deathboobs_database_close_group(database, 1, 1, 2000, &close_cmd,
                                                &group, &result) == CORE_OK);
    EXPECT(146, group.closed && group.state_version == 4 && group.map_state_version == 2);
    EXPECT(147, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(148, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(149, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.closed && group.name_size == 7 && group.closed_at == 2000);
    EXPECT(150, deathboobs_database_get_session(database, 2, &session) == CORE_OK &&
                session.status == DEATHBOOBS_SESSION_STATUS_FINISHED && session.finished_at == 2000);
    DeathboobsMapSettings settings;
    u64 state_version, map_version;
    EXPECT(151, deathboobs_database_get_map_settings(database, 1, &settings,
                                        &state_version, &map_version) == CORE_OK);
    EXPECT(152, state_version == 4 && map_version == 2 && settings.orientation == 9000 &&
                settings.origin_east == -5000);
    EXPECT(153, deathboobs_database_create_group(database, &create, &create_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(154, group.id == 1 && !group.closed && group.state_version == 1);
    EXPECT(155, deathboobs_database_close_group(database, 1, 1, 2000, &close_cmd,
                                                &group, &result) == CORE_OK);
    EXPECT(156, group.closed && group.state_version == 4 && result.outcome == DEATHBOOBS_WRITE_SAVED);
    update.expected_state_version = 2;
    EXPECT(162, deathboobs_database_update_group(database, &update, &map_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(163, !group.closed && group.state_version == 3 && group.map_state_version == 2);
    ++new_map.orientation;
    EXPECT(164, deathboobs_database_update_group(database, &update, &map_cmd,
                                                 &group, &result) == CORE_ALREADY_EXISTS);

    const DeathboobsGroupCommand second_cmd = {.operation_id = 6, .fingerprint = {6}};
    EXPECT(157, deathboobs_database_create_group(database, &create, &second_cmd,
                                                 &group, &result) == CORE_OK);
    EXPECT(158, group.id == 2 && group.owner_id == 1 && group.session.id == 3);
    count = 0;
    EXPECT(159, deathboobs_database_visit_groups(database, count_group, &count) == CORE_OK &&
                count == 2);
    EXPECT(160, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(161, file_remove(&path) == CORE_OK && fake_no_resources());
}

typedef struct MembershipVisitState {
    DeathboobsGroupId group_id;
    usize count;
} MembershipVisitState;

static ErrorCode count_members(const DeathboobsGroupMembership *membership, void *context)
{
    MembershipVisitState *state = context;
    ++state->count;
    return membership->group_id == state->group_id && membership->participant_id == state->count
        ? CORE_OK : CORE_INVALID_ARGUMENT;
}

static void check_membership_lifecycle(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsWriteResult result;
    DeathboobsGroup group;
    DeathboobsParticipant participant;
    DeathboobsGroupMembership membership;
    DeathboobsGroupCreateInput create = {
        .owner_stable_id = {"owner", 5}, .owner_display_name = {"Owner", 5},
        .name = {"Group", 5}, .created_at = 1000,
        .map = {.map_id = 1, .map_version = 1, .coordinate_system_id = 1,
                .min_x = -1, .min_y = -1, .max_x = 1, .max_y = 1,
                .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE},
    };
    const String member_identity = {"member", 6};
    const String member_name = {"Member", 6};
    const DeathboobsGroupCommand first_group = {.operation_id = 1, .fingerprint = {1}};
    const DeathboobsGroupCommand second_group = {.operation_id = 2, .fingerprint = {2}};
    const DeathboobsGroupCommand join = {.operation_id = 3, .fingerprint = {3}};
    const DeathboobsGroupCommand leave = {.operation_id = 4, .fingerprint = {4}};
    const DeathboobsGroupCommand rejoin = {.operation_id = 5, .fingerprint = {5}};
    const DeathboobsGroupCommand add_again = {.operation_id = 6, .fingerprint = {6}};
    const DeathboobsGroupCommand rename = {.operation_id = 7, .fingerprint = {7}};

    EXPECT(165, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(166, deathboobs_database_create_group(database, &create, &first_group,
                                                 &group, &result) == CORE_OK && group.id == 1);
    EXPECT(167, deathboobs_database_create_group(database, &create, &second_group,
                                                 &group, &result) == CORE_OK && group.id == 2);
    EXPECT(168, deathboobs_database_register_participant(database, &member_identity, &member_name,
                                                         &participant, &result) == CORE_OK);
    EXPECT(169, participant.id == 2);
    EXPECT(170, deathboobs_database_add_group_member(database, 1, 2, 2, 1100, &join,
                                                     &membership, &result) == CORE_PERMISSION_DENIED);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(171, deathboobs_database_add_group_member(database, 1, 1, 2, 1100, &join,
                                                     &membership, &result) == CORE_TIMEOUT);
    EXPECT(172, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    EXPECT(173, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(174, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(175, deathboobs_database_get_group_membership(database, 1, 2,
                                                         &membership) == CORE_NOT_FOUND);
    EXPECT(176, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 1);
    EXPECT(177, deathboobs_database_add_group_member(database, 2, 1, 2, 1100, &join,
                                                     &membership, &result) == CORE_OK);
    EXPECT(178, deathboobs_database_add_group_member(database, 1, 1, 2, 1100, &join,
                                                     &membership, &result) == CORE_OK);
    EXPECT(179, membership.role == DEATHBOOBS_GROUP_ROLE_MEMBER &&
                membership.active && membership.joined_at == 1100);
    EXPECT(180, deathboobs_database_add_group_member(database, 1, 1, 2, 1150, &add_again,
                                                     &membership, &result) == CORE_OK &&
                membership.joined_at == 1100);
    EXPECT(181, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 2 && group.map_state_version == 1);
    EXPECT(182, deathboobs_database_leave_group(database, 1, 1, 1200, &leave,
                                                &membership, &result) == CORE_PERMISSION_DENIED);
    EXPECT(183, deathboobs_database_leave_group(database, 1, 2, 1099, &leave,
                                                &membership, &result) == CORE_INVALID_ARGUMENT);
    EXPECT(184, deathboobs_database_leave_group(database, 1, 2, 1200, &leave,
                                                &membership, &result) == CORE_OK &&
                !membership.active && membership.left_at == 1200);
    EXPECT(185, deathboobs_database_get_group_membership(database, 2, 2, &membership) == CORE_OK &&
                membership.active && membership.joined_at == 1100);
    EXPECT(186, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(187, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(188, deathboobs_database_get_group_membership(database, 1, 2, &membership) == CORE_OK &&
                !membership.active && membership.left_at == 1200);
    MembershipVisitState visit = {.group_id = 1};
    EXPECT(189, deathboobs_database_visit_group_members(database, 1, count_members, &visit) == CORE_OK &&
                visit.count == 2);
    EXPECT(190, deathboobs_database_get_group_membership(database, 1, 1, &membership) == CORE_OK &&
                membership.active && membership.role == DEATHBOOBS_GROUP_ROLE_OWNER &&
                membership.joined_at == 1000);
    EXPECT(191, deathboobs_database_add_group_member(database, 1, 1, 2, 1199, &rejoin,
                                                     &membership, &result) == CORE_INVALID_ARGUMENT);
    EXPECT(192, deathboobs_database_add_group_member(database, 1, 1, 2, 1250, &rejoin,
                                                     &membership, &result) == CORE_OK &&
                membership.active && membership.joined_at == 1250 && membership.left_at == 0);
    EXPECT(193, deathboobs_database_leave_group(database, 1, 2, 1200, &leave,
                                                &membership, &result) == CORE_OK &&
                !membership.active && membership.left_at == 1200);
    EXPECT(194, deathboobs_database_get_group_membership(database, 1, 2, &membership) == CORE_OK &&
                membership.active && membership.joined_at == 1250);
    const String renamed = {"Renamed", 7};
    const DeathboobsGroupUpdateInput update = {
        .group_id = 1, .author_id = 1, .expected_state_version = 4, .name = &renamed,
    };
    EXPECT(195, deathboobs_database_update_group(database, &update, &rename,
                                                 &group, &result) == CORE_OK && group.state_version == 5);
    EXPECT(196, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(197, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(198, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 5 && group.map_state_version == 1);
    EXPECT(199, deathboobs_database_get_group_membership(database, 1, 2, &membership) == CORE_OK &&
                membership.active && membership.joined_at == 1250);
    EXPECT(200, deathboobs_database_get_group(database, 2, &group) == CORE_OK &&
                group.state_version == 2 && group.map_state_version == 1);
    EXPECT(201, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(202, file_remove(&path) == CORE_OK && fake_no_resources());
}

static void check_invitation_lifecycle(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsWriteResult result;
    DeathboobsGroup group;
    DeathboobsParticipant participant;
    DeathboobsGroupMembership membership;
    DeathboobsInvitation invitation;
    DeathboobsGroupCreateInput create = {
        .owner_stable_id = {"owner", 5}, .owner_display_name = {"Owner", 5},
        .name = {"Group", 5}, .created_at = 1000,
        .map = {.map_id = 1, .map_version = 1, .coordinate_system_id = 1,
                .min_x = -1, .min_y = -1, .max_x = 1, .max_y = 1,
                .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE},
    };
    const String member_identity = {"member", 6};
    const String other_identity = {"other", 5};
    const String name = {"Member", 6};
    const DeathboobsInvitationVerifier first = {.bytes = {[31] = 9}};
    const DeathboobsInvitationVerifier second = {.bytes = {[31] = 2}};
    const DeathboobsGroupCommand first_group = {.operation_id = 1, .fingerprint = {1}};
    const DeathboobsGroupCommand second_group = {.operation_id = 2, .fingerprint = {2}};
    const DeathboobsGroupCommand issue = {.operation_id = 3, .fingerprint = {3}};
    const DeathboobsGroupCommand issue_other = {.operation_id = 4, .fingerprint = {4}};
    const DeathboobsGroupCommand join = {.operation_id = 5, .fingerprint = {5}};
    const DeathboobsGroupCommand join_again = {.operation_id = 6, .fingerprint = {6}};
    const DeathboobsGroupCommand leave = {.operation_id = 7, .fingerprint = {7}};
    const DeathboobsGroupCommand rejoin = {.operation_id = 8, .fingerprint = {8}};
    const DeathboobsGroupCommand revoke = {.operation_id = 9, .fingerprint = {9}};
    const DeathboobsGroupCommand new_join = {.operation_id = 10, .fingerprint = {10}};
    const DeathboobsGroupCommand close = {.operation_id = 11, .fingerprint = {11}};
    const DeathboobsGroupCommand revoke_other = {.operation_id = 12, .fingerprint = {12}};

    EXPECT(203, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(204, deathboobs_database_create_group(database, &create, &first_group,
                                                 &group, &result) == CORE_OK && group.id == 1);
    EXPECT(205, deathboobs_database_create_group(database, &create, &second_group,
                                                 &group, &result) == CORE_OK && group.id == 2);
    EXPECT(206, deathboobs_database_register_participant(database, &member_identity, &name,
                                                         &participant, &result) == CORE_OK &&
                participant.id == 2);
    EXPECT(207, deathboobs_database_register_participant(database, &other_identity, &name,
                                                         &participant, &result) == CORE_OK &&
                participant.id == 3);
    EXPECT(208, deathboobs_database_create_invitation(database, 1, 2, &first, 1050, &issue,
                                                     &invitation, &result) == CORE_PERMISSION_DENIED);
    EXPECT(209, deathboobs_database_create_invitation(database, 1, 1, &first, 1050, &issue,
                                                     &invitation, &result) == CORE_OK &&
                invitation.id == 1 && invitation.created_at == 1050 && !invitation.revoked);
    EXPECT(210, deathboobs_database_create_invitation(database, 2, 1, &first, 1050, &issue,
                                                     &invitation, &result) == CORE_ALREADY_EXISTS);
    EXPECT(211, deathboobs_database_create_invitation(database, 1, 1, &second, 1050, &issue_other,
                                                     &invitation, &result) == CORE_OK && invitation.id == 2);
    EXPECT(212, deathboobs_database_find_invitation(database, &first, &invitation) == CORE_OK &&
                invitation.id == 1);
    EXPECT(213, deathboobs_database_get_invitation(database, 2, &invitation) == CORE_OK &&
                invitation.group_id == 1);
    EXPECT(214, deathboobs_database_join_group_by_invitation(database, 2, 2, &first, 1100, &join,
                                                             &membership, &result) == CORE_NOT_FOUND);

    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(215, deathboobs_database_join_group_by_invitation(database, 1, 2, &first, 1100, &join,
                                                             &membership, &result) == CORE_TIMEOUT);
    EXPECT(216, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    EXPECT(217, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(218, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(219, deathboobs_database_get_group_membership(database, 1, 2, &membership) == CORE_NOT_FOUND);
    EXPECT(220, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 3 && group.map_state_version == 1);
    EXPECT(221, deathboobs_database_join_group_by_invitation(database, 1, 2, &first, 1100, &join,
                                                             &membership, &result) == CORE_OK &&
                membership.active && membership.joined_at == 1100);
    EXPECT(222, deathboobs_database_join_group_by_invitation(database, 1, 2, &second, 1150, &join_again,
                                                             &membership, &result) == CORE_OK &&
                membership.joined_at == 1100);
    EXPECT(223, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 4 && group.map_state_version == 1);
    EXPECT(224, deathboobs_database_leave_group(database, 1, 2, 1200, &leave,
                                                &membership, &result) == CORE_OK);
    EXPECT(225, deathboobs_database_join_group_by_invitation(database, 1, 2, &first, 1250, &rejoin,
                                                             &membership, &result) == CORE_OK &&
                membership.active && membership.joined_at == 1250);
    EXPECT(226, deathboobs_database_revoke_invitation(database, 1, 2, 1, 1300, &revoke,
                                                     &invitation, &result) == CORE_PERMISSION_DENIED);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(227, deathboobs_database_revoke_invitation(database, 1, 1, 1, 1300, &revoke,
                                                     &invitation, &result) == CORE_TIMEOUT);
    EXPECT(228, deathboobs_database_get_invitation(database, 1, &invitation) == CORE_OK &&
                !invitation.revoked);
    EXPECT(229, deathboobs_database_revoke_invitation(database, 1, 1, 1, 1300, &revoke,
                                                     &invitation, &result) == CORE_OK &&
                invitation.revoked && invitation.revoked_at == 1300);
    EXPECT(230, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(231, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(232, deathboobs_database_find_invitation(database, &first, &invitation) == CORE_OK &&
                invitation.id == 1 && invitation.revoked && invitation.revoked_at == 1300);
    EXPECT(248, deathboobs_database_create_invitation(database, 2, 1, &first, 1050, &issue,
                                                     &invitation, &result) == CORE_ALREADY_EXISTS);
    const DeathboobsOperationKey issue_key = {.author_id = 1, .group_id = 1, .operation_id = 3};
    DeathboobsOperationResult saved;
    EXPECT(249, deathboobs_database_get_operation_result(database, &issue_key, &saved) == CORE_OK &&
                saved.response_size == 45 && saved.state_version == 2);
    EXPECT(233, deathboobs_database_find_invitation(database, &second, &invitation) == CORE_OK &&
                invitation.id == 2 && !invitation.revoked);
    EXPECT(234, deathboobs_database_join_group_by_invitation(database, 1, 3, &first, 1320, &new_join,
                                                             &membership, &result) == CORE_INVALID_STATE);
    EXPECT(235, deathboobs_database_join_group_by_invitation(database, 1, 2, &first, 1320, &new_join,
                                                             &membership, &result) == CORE_INVALID_STATE);
    EXPECT(236, deathboobs_database_join_group_by_invitation(database, 1, 2, &first, 1100, &join,
                                                             &membership, &result) == CORE_OK &&
                membership.joined_at == 1100);
    EXPECT(237, deathboobs_database_get_group_membership(database, 1, 2, &membership) == CORE_OK &&
                membership.joined_at == 1250);
    EXPECT(238, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.state_version == 7 && group.map_state_version == 1);
    EXPECT(239, deathboobs_database_close_group(database, 1, 1, 1400, &close,
                                                &group, &result) == CORE_OK && group.state_version == 8);
    EXPECT(240, deathboobs_database_join_group_by_invitation(database, 1, 3, &second, 1450, &new_join,
                                                             &membership, &result) == CORE_INVALID_STATE);
    EXPECT(241, deathboobs_database_revoke_invitation(database, 1, 1, 2, 1500, &revoke_other,
                                                     &invitation, &result) == CORE_OK);
    EXPECT(242, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(243, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(244, deathboobs_database_get_invitation(database, 2, &invitation) == CORE_OK &&
                invitation.revoked && invitation.revoked_at == 1500);
    EXPECT(245, deathboobs_database_get_group(database, 1, &group) == CORE_OK &&
                group.closed && group.state_version == 9);
    EXPECT(246, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(247, file_remove(&path) == CORE_OK && fake_no_resources());
}

extern long write(int fd, const void *buffer, __SIZE_TYPE__ size);

#define WORKFLOW_STRINGIFY(value) #value
#define WORKFLOW_LINE(value) WORKFLOW_STRINGIFY(value)
#define EXPECT_WORKFLOW(condition)                                                   \
    do {                                                                             \
        if (!(condition)) {                                                          \
            const char message[] = __FILE__ ":" WORKFLOW_LINE(__LINE__) ": " #condition "\n"; \
            (void)write(2, message, sizeof(message) - 1);                             \
            check_fail(250);                                                         \
        }                                                                            \
    } while (0)

static void check_operation_fingerprint_vectors(void)
{
    const u8 expected_short[] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    const u8 expected_blocks[] = {
        0xbc, 0xe0, 0xaf, 0xf1, 0x9c, 0xf5, 0xaa, 0x6a, 0x74, 0x69, 0xa3, 0x0d, 0x61, 0xd0, 0x4e, 0x43,
        0x76, 0xe4, 0xbb, 0xf6, 0x38, 0x10, 0x52, 0xee, 0x9e, 0x7f, 0x33, 0x92, 0x5c, 0x95, 0x4d, 0x52,
    };
    OperationFingerprint fingerprint;
    u8 digest[DEATHBOOBS_OPERATION_FINGERPRINT_SIZE];
    operation_fingerprint_init(&fingerprint);
    operation_fingerprint_bytes(&fingerprint, "abc", 3);
    operation_fingerprint_finish(&fingerprint, digest);
    for (usize i = 0; i < sizeof(digest); ++i) {
        EXPECT_WORKFLOW(digest[i] == expected_short[i]);
    }
    u8 bytes[100];
    for (usize i = 0; i < sizeof(bytes); ++i) {
        bytes[i] = (u8)i;
    }
    operation_fingerprint_init(&fingerprint);
    operation_fingerprint_bytes(&fingerprint, bytes, 19);
    operation_fingerprint_bytes(&fingerprint, bytes + 19, sizeof(bytes) - 19);
    operation_fingerprint_finish(&fingerprint, digest);
    for (usize i = 0; i < sizeof(digest); ++i) {
        EXPECT_WORKFLOW(digest[i] == expected_blocks[i]);
    }
}

typedef enum WorkflowStep {
    WORKFLOW_CREATE,
    WORKFLOW_INVITE,
    WORKFLOW_JOIN,
    WORKFLOW_DETECTION,
    WORKFLOW_CLOSE
} WorkflowStep;

typedef struct GroupWorkflow {
    DeathboobsGroup group;
    DeathboobsParticipant member;
    DeathboobsGroupDetectionInput input;
    DeathboobsGroupDetectionResult detection;
} GroupWorkflow;

static const DeathboobsGroupCreateInput workflow_create = {
    .owner_stable_id = {"flow:owner", 10},
    .owner_display_name = {"Owner", 5},
    .name = {"Workflow", 8},
    .created_at = 1000,
    .map = {.map_id = 4, .map_version = 2, .coordinate_system_id = 7,
            .origin_east = -5000, .origin_north = 3000, .anchor_x = 20, .anchor_y = 40,
            .min_x = -100, .min_y = -100, .max_x = 100, .max_y = 100,
            .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE, .orientation = 9000},
};
static const String workflow_member_identity = {"flow:member", 11};
static const String workflow_member_name = {"Member", 6};
static const DeathboobsInvitationVerifier workflow_invitation = {.bytes = {9}};

static DeathboobsGroupCommand workflow_command(WorkflowStep step)
{
    return (DeathboobsGroupCommand){.operation_id = (u64)step + 1,
                                   .fingerprint = {(u8)(step + 1)}};
}

static ErrorCode run_workflow_step(DeathboobsDatabase *database, GroupWorkflow *workflow,
    WorkflowStep step, DeathboobsWriteResult *result)
{
    DeathboobsGroupCommand command = workflow_command(step);
    DeathboobsGroup *group = &workflow->group;
    switch (step) {
    case WORKFLOW_CREATE:
        return deathboobs_database_create_group(database, &workflow_create, &command, group, result);
    case WORKFLOW_INVITE: {
        DeathboobsInvitation invitation;
        return deathboobs_database_create_invitation(database, group->id, group->owner_id,
            &workflow_invitation, 1050, &command, &invitation, result);
    }
    case WORKFLOW_JOIN: {
        DeathboobsGroupMembership membership;
        return deathboobs_database_join_group_by_invitation(database, group->id, workflow->member.id,
            &workflow_invitation, 1100, &command, &membership, result);
    }
    case WORKFLOW_DETECTION:
        workflow->input = (DeathboobsGroupDetectionInput){
            .group_id = group->id, .author_id = workflow->member.id,
            .coordinate_system_id = group->map.coordinate_system_id,
            .measurement = {.session_id = group->session.id, .timestamp = 1200, .x = -20, .y = 30}
        };
        return deathboobs_database_save_group_detection(database, &workflow->input, &command,
                                                        &workflow->detection, result);
    case WORKFLOW_CLOSE:
        return deathboobs_database_close_group(database, group->id, group->owner_id,
                                               1300, &command, group, result);
    }
    return CORE_INVALID_ARGUMENT;
}

static void register_workflow_member(DeathboobsDatabase *database, GroupWorkflow *workflow)
{
    DeathboobsWriteResult result;
    EXPECT_WORKFLOW(deathboobs_database_register_participant(database, &workflow_member_identity,
        &workflow_member_name, &workflow->member, &result) == CORE_OK);
    EXPECT_WORKFLOW(workflow->member.id == 2);
}

static void check_workflow_objects(DeathboobsDatabase *database, WorkflowStep step, bool saved)
{
    bool group_exists = step != WORKFLOW_CREATE || saved;
    bool member_joined = step > WORKFLOW_JOIN || (step == WORKFLOW_JOIN && saved);
    bool detection_exists = step > WORKFLOW_DETECTION || (step == WORKFLOW_DETECTION && saved);
    bool closed = step == WORKFLOW_CLOSE && saved;
    ErrorCode group_result = group_exists ? CORE_OK : CORE_NOT_FOUND;
    DeathboobsGroup group;
    DeathboobsGameSession session;
    DeathboobsParticipant owner;
    DeathboobsGroupMembership membership;
    EXPECT_WORKFLOW(deathboobs_database_get_group(database, 1, &group) == group_result);
    EXPECT_WORKFLOW(deathboobs_database_get_session(database, 1, &session) == group_result);
    EXPECT_WORKFLOW(deathboobs_database_find_participant(database, &workflow_create.owner_stable_id,
                                                         &owner) == group_result);
    EXPECT_WORKFLOW(deathboobs_database_get_group_membership(database, 1, 1, &membership) == group_result);
    if (group_exists) {
        EXPECT_WORKFLOW(group.owner_id == 1 && group.session.id == 1 && group.closed == closed &&
            group.created_at == 1000 && group.name_size == workflow_create.name.length &&
            group.name[0] == 'W' && group.state_version == (u64)step + saved &&
            group.map_state_version == (detection_exists ? 2 : 1));
        EXPECT_WORKFLOW(session.status == (closed ? DEATHBOOBS_SESSION_STATUS_FINISHED
                                                  : DEATHBOOBS_SESSION_STATUS_ACTIVE) &&
                        session.has_finished_at == closed && session.finished_at == (closed ? 1300 : 0) &&
                        group.session.status == session.status && group.session.finished_at == session.finished_at);
        EXPECT_WORKFLOW(owner.id == 1 && membership.role == DEATHBOOBS_GROUP_ROLE_OWNER &&
                        membership.active && membership.joined_at == 1000);
    }
    if (step >= WORKFLOW_JOIN) {
        DeathboobsInvitation invitation;
        EXPECT_WORKFLOW(deathboobs_database_find_invitation(database, &workflow_invitation,
                                                           &invitation) == CORE_OK &&
                         invitation.group_id == 1 && !invitation.revoked);
    }
    EXPECT_WORKFLOW(deathboobs_database_get_group_membership(database, 1, 2, &membership) ==
                    (member_joined ? CORE_OK : CORE_NOT_FOUND));
    if (member_joined) {
        EXPECT_WORKFLOW(membership.active && membership.role == DEATHBOOBS_GROUP_ROLE_MEMBER &&
                        membership.joined_at == 1100);
    }
    DeathboobsGroupDetection detection;
    DeathboobsMapPoint point;
    ErrorCode detection_result = detection_exists ? CORE_OK : CORE_NOT_FOUND;
    EXPECT_WORKFLOW(deathboobs_database_get_group_detection(database, 1, &detection) == detection_result);
    EXPECT_WORKFLOW(deathboobs_database_get_map_point(database, 1, &point) == detection_result);
    if (detection_exists) {
        EXPECT_WORKFLOW(detection.measurement.id == point.detection_id && detection.point_id == point.id &&
                        detection.group_id == 1 && point.group_id == 1 && detection.author_id == 2 &&
                        detection.measurement.session_id == 1 && point.session_id == 1 &&
                        detection.coordinate_system_id == 7 && point.coordinate_system_id == 7 &&
                        detection.measurement.timestamp == 1200 && !detection.has_confidence &&
                        point.type == DEATHBOOBS_MAP_POINT_TYPE_DETECTION && point.x == -20 && point.y == 30);
    }
    if (group_exists) {
        DeathboobsMapSnapshotPoint points[2];
        DeathboobsMapSnapshotPage snapshot;
        EXPECT_WORKFLOW(deathboobs_database_read_map_snapshot(database, 1, NULL, points, 2,
                                                             &snapshot) == CORE_OK);
        EXPECT_WORKFLOW(snapshot.status == (detection_exists ? DEATHBOOBS_MAP_SNAPSHOT_END
                                                            : DEATHBOOBS_MAP_SNAPSHOT_EMPTY) &&
                        snapshot.point_count == (detection_exists ? 1 : 0));
    }
}

static void check_legacy_workflow_digest(DeathboobsDatabase **database, const GroupWorkflow *workflow)
{
    const DeathboobsGroupCommand legacy_command = workflow_command(WORKFLOW_DETECTION);
    const DeathboobsOperationKey key = {
        .author_id = workflow->member.id, .group_id = workflow->group.id,
        .operation_id = legacy_command.operation_id
    };
    DeathboobsOperationResult operation;
    EXPECT_WORKFLOW(deathboobs_database_get_operation_result(*database, &key, &operation) == CORE_OK);
    deathboobs_bytes_copy(operation.request.fingerprint, legacy_command.fingerprint,
                         sizeof(operation.request.fingerprint));
    EXPECT_WORKFLOW(deathboobs_database_close(database) == CORE_OK);

    /* Earlier versions stored the caller digest in the same record format. */
    DeathboobsStorage *storage = NULL;
    DeathboobsPage page;
    EXPECT_WORKFLOW(encode_operation_record(&operation, &page) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_storage_open(&path, &storage) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_storage_page_count(storage, &page.id) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_storage_page_write(storage, &page) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_storage_close(&storage) == CORE_OK);

    EXPECT_WORKFLOW(deathboobs_database_open(&path, database) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_database_get_operation_result(*database, &key, &operation) == CORE_OK &&
        operation.request.fingerprint[0] == legacy_command.fingerprint[0] &&
        operation.state_version == workflow->detection.state_version);
    DeathboobsGroupDetectionResult replay;
    DeathboobsWriteResult result;
    EXPECT_WORKFLOW(deathboobs_database_save_group_detection(*database, &workflow->input, &legacy_command,
        &replay, &result) == CORE_ALREADY_EXISTS && result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    check_workflow_objects(*database, WORKFLOW_DETECTION, true);
}

static void check_workflow_retry(void)
{
    DeathboobsDatabase *database = NULL;
    GroupWorkflow workflow = {0};
    DeathboobsParticipant owner;
    DeathboobsWriteResult result;
    EXPECT_WORKFLOW(deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_database_register_participant(database, &workflow_create.owner_stable_id,
        &workflow_create.owner_display_name, &owner, &result) == CORE_OK && owner.id == 1);
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_CREATE, &result) == CORE_OK);
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_INVITE, &result) == CORE_OK);
    register_workflow_member(database, &workflow);
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_JOIN, &result) == CORE_OK);
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_DETECTION, &result) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_database_close(&database) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_database_open(&path, &database) == CORE_OK);
    check_workflow_objects(database, WORKFLOW_DETECTION, true);
    DeathboobsParticipant member;
    EXPECT_WORKFLOW(deathboobs_database_find_participant(database, &workflow_member_identity,
                                                         &member) == CORE_OK &&
                    member.id == workflow.member.id && member.display_name_size == workflow_member_name.length &&
                    member.display_name[0] == 'M');

    DeathboobsGroupCommand command = workflow_command(WORKFLOW_DETECTION);
    DeathboobsGroupDetectionResult replay;
    EXPECT_WORKFLOW(deathboobs_database_save_group_detection(database, &workflow.input, &command,
        &replay, &result) == CORE_OK && result.outcome == DEATHBOOBS_WRITE_SAVED);
    EXPECT_WORKFLOW(replay.detection.measurement.id == workflow.detection.detection.measurement.id &&
        replay.detection.point_id == workflow.detection.detection.point_id &&
        replay.point.id == workflow.detection.point.id && replay.state_version == workflow.detection.state_version &&
        replay.map_state_version == workflow.detection.map_state_version);

    DeathboobsGroupDetectionInput changed = workflow.input;
    ++changed.measurement.x;
    EXPECT_WORKFLOW(deathboobs_database_save_group_detection(database, &changed, &command,
        &replay, &result) == CORE_ALREADY_EXISTS && result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    ++command.fingerprint[0];
    EXPECT_WORKFLOW(deathboobs_database_save_group_detection(database, &workflow.input, &command,
        &replay, &result) == CORE_OK && replay.point.id == workflow.detection.point.id);

    DeathboobsMapSnapshotPoint points[2];
    DeathboobsMapSnapshotPage snapshot;
    EXPECT_WORKFLOW(deathboobs_database_read_map_snapshot(database, workflow.group.id, NULL, points, 2,
                                                         &snapshot) == CORE_OK);
    EXPECT_WORKFLOW(snapshot.status == DEATHBOOBS_MAP_SNAPSHOT_END && snapshot.point_count == 1 &&
        points[0].id == workflow.detection.point.id && points[0].detection_id == replay.detection.measurement.id &&
        points[0].x == -20 && points[0].y == 30);
    const DeathboobsMapSettings *map = &snapshot.settings;
    EXPECT_WORKFLOW(snapshot.state_version == replay.state_version &&
        snapshot.map_state_version == replay.map_state_version && map->map_id == 4 &&
        map->map_version == 2 && map->coordinate_system_id == 7 && map->origin_east == -5000 &&
        map->origin_north == 3000 && map->anchor_x == 20 && map->anchor_y == 40 &&
        map->min_x == -100 && map->min_y == -100 && map->max_x == 100 && map->max_y == 100 &&
        map->scale_ppm == DEATHBOOBS_MAP_SCALE_ONE && map->orientation == 9000);
    check_legacy_workflow_digest(&database, &workflow);
    EXPECT_WORKFLOW(deathboobs_database_close(&database) == CORE_OK);
    EXPECT_WORKFLOW(file_remove(&path) == CORE_OK && fake_no_resources());
}

typedef struct WorkflowFault {
    FakeOperation operation;
    const char *path;
    usize nth;
    usize partial;
    bool durable_only;
    bool saved;
    DeathboobsWriteOutcome outcome;
} WorkflowFault;

static void check_workflow_recovery_case(WorkflowStep step, const WorkflowFault *fault)
{
    DeathboobsDatabase *database = NULL;
    GroupWorkflow workflow = {0};
    DeathboobsWriteResult result;
    EXPECT_WORKFLOW(deathboobs_database_open(&path, &database) == CORE_OK);
    if (step != WORKFLOW_CREATE) {
        EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_CREATE, &result) == CORE_OK);
        EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_INVITE, &result) == CORE_OK);
        register_workflow_member(database, &workflow);
        if (step != WORKFLOW_JOIN) {
            EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_JOIN, &result) == CORE_OK);
        }
        if (step == WORKFLOW_CLOSE) {
            EXPECT_WORKFLOW(run_workflow_step(database, &workflow, WORKFLOW_DETECTION, &result) == CORE_OK);
        }
    }
    if (fault->nth != 0) {
        fake_fail(fault->operation, fault->path, fault->nth, CORE_TIMEOUT, fault->partial);
    }
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, step, &result) ==
                    (fault->nth == 0 ? CORE_OK : CORE_TIMEOUT));
    EXPECT_WORKFLOW(result.outcome == fault->outcome);
    if (fault->outcome == DEATHBOOBS_WRITE_UNKNOWN) {
        EXPECT_WORKFLOW(!result.database_usable);
    }
    /* Restore the captured disk state after using close to release live handles. */
    fake_capture_disk(fault->durable_only);
    EXPECT_WORKFLOW(deathboobs_database_close(&database) == CORE_OK && fake_no_resources());
    fake_restore_disk();
    EXPECT_WORKFLOW(deathboobs_database_open(&path, &database) == CORE_OK);
    check_workflow_objects(database, step, fault->saved);

    const DeathboobsOperationKey key = {
        .author_id = step == WORKFLOW_JOIN || step == WORKFLOW_DETECTION ? 2 : 1,
        .group_id = step == WORKFLOW_CREATE ? 0 : 1, .operation_id = (u64)step + 1
    };
    DeathboobsOperationResult operation;
    EXPECT_WORKFLOW(deathboobs_database_get_operation_result(database, &key, &operation) ==
                    (fault->saved ? CORE_OK : CORE_NOT_FOUND));
    if (fault->saved) {
        static const u16 kinds[] = {DEATHBOOBS_OPERATION_CREATE_GROUP,
            DEATHBOOBS_OPERATION_CREATE_INVITATION, DEATHBOOBS_OPERATION_JOIN_BY_INVITATION,
            DEATHBOOBS_OPERATION_SAVE_GROUP_DETECTION, DEATHBOOBS_OPERATION_CLOSE_GROUP};
        EXPECT_WORKFLOW(operation.request.kind == kinds[step] && operation.state_version == (u64)step + 1 &&
            operation.map_version == (step >= WORKFLOW_DETECTION ? 2 : 1) && operation.response_size != 0);
    }
    EXPECT_WORKFLOW(run_workflow_step(database, &workflow, step, &result) == CORE_OK &&
                    result.outcome == DEATHBOOBS_WRITE_SAVED);
    check_workflow_objects(database, step, true);
    EXPECT_WORKFLOW(deathboobs_database_get_operation_result(database, &key, &operation) == CORE_OK &&
                    operation.state_version == (u64)step + 1);
    EXPECT_WORKFLOW(deathboobs_database_close(&database) == CORE_OK);
    EXPECT_WORKFLOW(file_remove(&journal) == CORE_NOT_FOUND);
    EXPECT_WORKFLOW(file_remove(&path) == CORE_OK && fake_no_resources());
}

static void check_workflow_recovery(void)
{
    const WorkflowStep steps[] = {WORKFLOW_CREATE, WORKFLOW_JOIN, WORKFLOW_DETECTION, WORKFLOW_CLOSE};
    const WorkflowFault faults[] = {
        {.durable_only = true, .saved = true, .outcome = DEATHBOOBS_WRITE_SAVED},
        {FAKE_WRITE, TEST_DB, 2, 24, true, false, DEATHBOOBS_WRITE_NOT_SAVED},
        {FAKE_FLUSH, "/tmp/", 2, 0, true, false, DEATHBOOBS_WRITE_UNKNOWN},
        {FAKE_FLUSH, "/tmp/", 2, 0, false, true, DEATHBOOBS_WRITE_UNKNOWN},
    };
    for (usize i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        for (usize j = 0; j < sizeof(faults) / sizeof(faults[0]); ++j) {
            check_workflow_recovery_case(steps[i], &faults[j]);
        }
    }
}

static void check_legacy_database_image(void)
{
    FileHandle handle = NULL;
    EXPECT_WORKFLOW(file_open(&path, FILE_OPEN_MODE_WRITE_TRUNCATE, FILE_DEFAULT_PERMISSIONS,
                              &handle) == CORE_OK);
    EXPECT_WORKFLOW(file_write_all(handle, (Bytes){legacy_database_image,
                                                   sizeof(legacy_database_image)}) == CORE_OK);
    EXPECT_WORKFLOW(file_close(&handle) == CORE_OK);
    DeathboobsDatabase *database = NULL;
    DeathboobsGameSession session;
    DeathboobsDetection detection;
    VisitState visit = {0};
    EXPECT_WORKFLOW(deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT_WORKFLOW(deathboobs_database_get_session(database, 1, &session) == CORE_OK &&
        session.status == DEATHBOOBS_SESSION_STATUS_FINISHED && session.started_at == 1000 &&
        session.has_finished_at && session.finished_at == 1300);
    EXPECT_WORKFLOW(deathboobs_database_get_detection(database, 1, &detection) == CORE_OK &&
        detection.confidence == 0 && detection.timestamp == 1250 &&
        detection.target_id == 7 && detection.x == -1200 && detection.y == 3400 &&
        detection.has_frame_reference && detection.frame_reference_size == 2 &&
        detection.frame_reference[0] == 'F' && detection.frame_reference[1] == '1');
    EXPECT_WORKFLOW(deathboobs_database_visit_session_history(database, 1, collect, &visit) == CORE_OK &&
                    visit.count == 1 && visit.id == 1);
    visit = (VisitState){0};
    EXPECT_WORKFLOW(deathboobs_database_visit_detections_between(database, 1250, 1250,
                                                                 collect, &visit) == CORE_OK &&
                    visit.count == 1 && visit.id == 1);
    EXPECT_WORKFLOW(deathboobs_database_close(&database) == CORE_OK);

    EXPECT_WORKFLOW(file_open(&path, FILE_OPEN_MODE_READ, 0, &handle) == CORE_OK);
    u8 bytes[DEATHBOOBS_PAGE_SIZE];
    usize offset = 0;
    while (offset < sizeof(legacy_database_image)) {
        usize length;
        EXPECT_WORKFLOW(file_read(handle, (Bytes){bytes, sizeof(bytes)}, &length) == CORE_OK &&
                        length > 0 && length <= sizeof(legacy_database_image) - offset);
        for (usize i = 0; i < length; ++i) {
            EXPECT_WORKFLOW(bytes[i] == legacy_database_image[offset + i]);
        }
        offset += length;
    }
    usize length;
    EXPECT_WORKFLOW(file_read(handle, (Bytes){bytes, sizeof(bytes)}, &length) == CORE_OK && length == 0);
    EXPECT_WORKFLOW(file_close(&handle) == CORE_OK);
    EXPECT_WORKFLOW(file_remove(&path) == CORE_OK && fake_no_resources());
}

int main(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsGameSession session = {0};
    DeathboobsGameSession loaded_session = {0};
    DeathboobsDetection detection = {0};
    DeathboobsDetection loaded_detection = {0};
    DeathboobsDetectionInput input = {0};
    VisitState visit = {0};
    ErrorCode error = file_remove(&path);
    EXPECT(1, error == CORE_OK || error == CORE_NOT_FOUND);
    error = file_remove(&journal);
    EXPECT(2, error == CORE_OK || error == CORE_NOT_FOUND);

    EXPECT(3, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(4, deathboobs_database_start_session(database, 1000, &session) == CORE_OK);
    EXPECT(5, session.id == 1 && session.status == DEATHBOOBS_SESSION_STATUS_ACTIVE);
    input.session_id = session.id;
    input.timestamp = 1250;
    input.has_target_id = true;
    input.target_id = 7;
    input.x = -1200;
    input.y = 3400;
    input.azimuth = 9000;
    input.distance = 3606;
    input.confidence = 9750;
    EXPECT(6, deathboobs_database_save_detection(database, &input, &detection) == CORE_OK);
    EXPECT(7, detection.id == 1);
    EXPECT(8, deathboobs_database_finish_session(database, session.id, 1300) == CORE_OK);
    EXPECT(9, deathboobs_database_close(&database) == CORE_OK && !database);

    EXPECT(10, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(11, deathboobs_database_get_session(database, 1, &loaded_session) == CORE_OK);
    EXPECT(12, loaded_session.status == DEATHBOOBS_SESSION_STATUS_FINISHED &&
               loaded_session.finished_at == 1300);
    EXPECT(13, deathboobs_database_get_detection(database, 1, &loaded_detection) == CORE_OK);
    EXPECT(14, loaded_detection.session_id == 1 && loaded_detection.target_id == 7 &&
               loaded_detection.azimuth == 9000 && loaded_detection.distance == 3606);
    EXPECT(15, deathboobs_database_visit_session_history(database, 1, collect, &visit) == CORE_OK);
    EXPECT(16, visit.count == 1 && visit.id == 1);
    EXPECT(17, deathboobs_database_close(&database) == CORE_OK && !database);
    EXPECT(18, file_remove(&path) == CORE_OK);
    EXPECT(19, file_remove(&journal) == CORE_NOT_FOUND);

    static const struct {
        u32 size;
        u8 kind;
        u8 version;
        ErrorCode expected;
    } cases[] = {
        {4, 1, 2, CORE_UNSUPPORTED},
        {4, 99, 1, CORE_UNSUPPORTED},
        {4, 1, 1, CORE_INVALID_ARGUMENT},
        {3, 1, 1, CORE_INVALID_ARGUMENT},
        {4, 0, 1, CORE_INVALID_ARGUMENT},
        {4, 1, 0, CORE_INVALID_ARGUMENT},
    };
    DeathboobsPageId page_id = 0;
    for (usize i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        DeathboobsPage page = {0};
        DeathboobsStorage *storage = NULL;
        DeathboobsTransaction *tx = NULL;
        page.type = DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD;
        page.payload_size = cases[i].size;
        page.payload[0] = cases[i].kind;
        page.payload[2] = cases[i].version;
        EXPECT(20, deathboobs_transaction_open(&path, NULL, &storage) == CORE_OK);
        EXPECT(21, deathboobs_transaction_begin(storage, NULL, &tx) == CORE_OK);
        if (page_id == 0) {
            EXPECT(22, deathboobs_transaction_page_append(tx, &page, &page_id) == CORE_OK);
        } else {
            page.id = page_id;
            EXPECT(23, deathboobs_transaction_page_write(tx, &page) == CORE_OK);
        }
        EXPECT(24, deathboobs_transaction_commit(&tx) == CORE_OK);
        EXPECT(25, deathboobs_storage_close(&storage) == CORE_OK);
        EXPECT(26, deathboobs_database_open(&path, &database) == cases[i].expected);
        EXPECT(27, database == NULL);
    }

    EXPECT(28, file_remove(&path) == CORE_OK);
    EXPECT(29, file_remove(&journal) == CORE_NOT_FOUND);
    check_batch_write(FAKE_WRITE, TEST_DB, 2, 24, DEATHBOOBS_WRITE_NOT_SAVED, true);
    check_batch_write(FAKE_FLUSH, "/tmp/", 2, 0, DEATHBOOBS_WRITE_UNKNOWN, false);
    check_batch_write(FAKE_FREE, NULL, 1, 0, DEATHBOOBS_WRITE_SAVED, false);
    check_operation_result();
    check_operation_scopes();
    check_participants();
    check_duplicate_participant(true);
    check_duplicate_participant(false);
    check_group_lifecycle();
    check_membership_lifecycle();
    check_invitation_lifecycle();
    check_operation_fingerprint_vectors();
    check_workflow_retry();
    check_workflow_recovery();
    check_legacy_database_image();
    check_passed();
    return 0;
}
