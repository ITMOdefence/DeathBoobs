#define CHECK_TEST_NAME "deathboobs-database-runtime"
#include <testing/check.h>

#include <deathboobs/database.h>
#include <deathboobs/record_codec.h>
#include <deathboobs/transaction.h>
#include <sys/file.h>

#include "../fakes/punos_faults.h"
#include "../../src/internal/database_write.h"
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
    DeathboobsGroupCommand changed_cmd = map_cmd;
    ++changed_cmd.fingerprint[0];
    EXPECT(164, deathboobs_database_update_group(database, &update, &changed_cmd,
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
    check_passed();
    return 0;
}
