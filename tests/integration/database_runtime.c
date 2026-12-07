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
    check_passed();
    return 0;
}
