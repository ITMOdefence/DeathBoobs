#define CHECK_TEST_NAME "deathboobs-group-detection-runtime"
#include <testing/check.h>

#include <deathboobs/database.h>
#include <deathboobs/transaction.h>
#include <sys/file.h>

#include "../fakes/punos_faults.h"
#include "../../src/internal/group_detection_record.h"

#define TEST_DB "/tmp/deathboobs_group_detection_runtime.db"

static const String path = {TEST_DB, sizeof(TEST_DB) - 1};

typedef struct PointVisit {
    DeathboobsGroupId group_id;
    DeathboobsMapPointId previous;
    usize count;
} PointVisit;

static ErrorCode collect(const DeathboobsMapPoint *point, void *context)
{
    PointVisit *state = context;
    if (point->group_id != state->group_id || point->id <= state->previous) {
        return CORE_INVALID_ARGUMENT;
    }
    state->previous = point->id;
    ++state->count;
    return CORE_OK;
}

static void check_corrupt_link(void)
{
    DeathboobsStorage *storage = NULL;
    EXPECT(1, deathboobs_storage_open(&path, &storage) == CORE_OK);
    u64 count;
    EXPECT(2, deathboobs_storage_page_count(storage, &count) == CORE_OK);
    bool corrupted = false;
    for (u64 i = 0; i < count; ++i) {
        DeathboobsPage page;
        EXPECT(3, deathboobs_storage_page_read(storage, i + 1, &page) == CORE_OK);
        if (page.type == DEATHBOOBS_PAGE_TYPE_VERSIONED_RECORD &&
            get_u16_le(page.payload) == DB_RECORD_KIND_GROUP_DETECTION) {
            put_u64_le(page.payload + 60, 99);
            EXPECT(4, deathboobs_storage_page_write(storage, &page) == CORE_OK);
            corrupted = true;
            break;
        }
    }
    EXPECT(5, corrupted && deathboobs_storage_close(&storage) == CORE_OK);
    DeathboobsDatabase *database = NULL;
    EXPECT(6, deathboobs_database_open(&path, &database) == CORE_INVALID_ARGUMENT && !database);
}

static void check_map_snapshot(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsWriteResult result;
    DeathboobsGroup group, other;
    DeathboobsGroupCreateInput create = {
        .owner_stable_id = {"snapshot-owner", 14}, .owner_display_name = {"Owner", 5},
        .name = {"Map", 3}, .created_at = 1000,
        .map = {.map_id = 1, .map_version = 1, .coordinate_system_id = 7,
                .min_x = -100, .min_y = -100, .max_x = 100, .max_y = 100,
                .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE},
    };
    const DeathboobsGroupCommand first_cmd = {.operation_id = 1, .fingerprint = {1}};
    const DeathboobsGroupCommand other_cmd = {.operation_id = 2, .fingerprint = {2}};
    EXPECT(47, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(48, deathboobs_database_create_group(database, &create, &first_cmd, &group, &result) == CORE_OK);
    EXPECT(49, deathboobs_database_create_group(database, &create, &other_cmd, &other, &result) == CORE_OK);
    DeathboobsMapSnapshotPoint points[2];
    DeathboobsMapSnapshotPage page = {0};
    EXPECT(50, deathboobs_database_read_map_snapshot(database, other.id, NULL, points, 2, &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_EMPTY && page.point_count == 0 &&
               page.settings.map_id == create.map.map_id && page.map_state_version == 1 &&
               page.cursor.last_point_id == 0);
    EXPECT(51, deathboobs_database_read_map_snapshot(database, 99, NULL, points, 2, &page) == CORE_NOT_FOUND &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_EMPTY && page.group_id == other.id);
    EXPECT(52, deathboobs_database_read_map_snapshot(database, group.id, NULL, points, 0,
                                                     &page) == CORE_INVALID_ARGUMENT);

    DeathboobsGroupDetectionInput input = {
        .measurement = {.timestamp = 1100, .has_frame_reference = true,
                        .frame_reference_size = 1, .frame_reference = {0xa5}},
        .author_id = group.owner_id, .coordinate_system_id = create.map.coordinate_system_id
    };
    DeathboobsGroupDetectionResult detection;
    for (usize i = 0; i < 4; ++i) {
        const DeathboobsGroup *target = i == 1 ? &other : &group;
        input.group_id = target->id;
        input.measurement.session_id = target->session.id;
        input.measurement.x = (i32)i;
        DeathboobsGroupCommand cmd = {.operation_id = 3 + i, .fingerprint = {(u8)(3 + i)}};
        EXPECT(53, deathboobs_database_save_group_detection(database, &input, &cmd,
                                                            &detection, &result) == CORE_OK);
    }

    EXPECT(54, deathboobs_database_read_map_snapshot(database, group.id, NULL, points, 1, &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_MORE && page.point_count == 1 &&
               points[0].id == 1 && points[0].detection_id == 1 &&
               points[0].type == DEATHBOOBS_MAP_POINT_TYPE_DETECTION && points[0].x == 0 &&
               page.cursor.last_point_id == 1 && page.cursor.group_id == group.id &&
               page.state_version == 4 && page.map_state_version == 4);
    EXPECT(55, deathboobs_database_read_map_snapshot(database, other.id, &page.cursor, points, 2,
                                                     &page) == CORE_INVALID_ARGUMENT);
    DeathboobsMapSnapshotCursor bad_cursor = page.cursor;
    bad_cursor.last_point_id = 2; /* Point 2 belongs to the other group. */
    EXPECT(56, deathboobs_database_read_map_snapshot(database, group.id, &bad_cursor, points, 2,
                                                     &page) == CORE_INVALID_ARGUMENT);
    EXPECT(69, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(70, deathboobs_database_open(&path, &database) == CORE_OK);

    const String renamed = {"Renamed", 7};
    DeathboobsGroupUpdateInput update = {
        .group_id = group.id, .author_id = group.owner_id, .expected_state_version = 4, .name = &renamed,
    };
    const DeathboobsGroupCommand rename_cmd = {.operation_id = 7, .fingerprint = {7}};
    EXPECT(57, deathboobs_database_update_group(database, &update, &rename_cmd,
                                                 &group, &result) == CORE_OK && group.state_version == 5);
    /* Read the group page and the first point, then fail reading the second point. */
    const usize reads_per_page = (DEATHBOOBS_PAGE_SIZE + FAKE_READ_CHUNK - 1) / FAKE_READ_CHUNK;
    fake_fail(FAKE_READ, TEST_DB, 2 * reads_per_page + 1, CORE_TIMEOUT, 0);
    EXPECT(58, deathboobs_database_read_map_snapshot(database, group.id, &page.cursor, points, 2,
                                                     &page) == CORE_TIMEOUT);
    EXPECT(59, page.status == DEATHBOOBS_MAP_SNAPSHOT_MORE && page.cursor.last_point_id == 1 &&
               page.point_count == 1 && page.state_version == 4);
    EXPECT(60, deathboobs_database_read_map_snapshot(database, group.id, &page.cursor, points, 2,
                                                     &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_END && page.point_count == 2 &&
               points[0].id == 3 && points[1].id == 4 && page.cursor.last_point_id == 4 &&
               page.state_version == 4 && page.map_state_version == 4);
    EXPECT(61, deathboobs_database_read_map_snapshot(database, group.id, &page.cursor, points, 2,
                                                     &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_END && page.point_count == 0);

    DeathboobsMapSettings settings = create.map;
    settings.scale_ppm *= 2;
    update.name = NULL;
    update.map = &settings;
    update.expected_state_version = 5;
    const DeathboobsGroupCommand map_cmd = {.operation_id = 8, .fingerprint = {8}};
    EXPECT(62, deathboobs_database_update_group(database, &update, &map_cmd, &group, &result) == CORE_OK);
    EXPECT(63, deathboobs_database_read_map_snapshot(database, group.id, &page.cursor, points, 2,
                                                     &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_RESTART && page.point_count == 0 &&
               page.cursor.group_id == 0 && page.cursor.last_point_id == 0 &&
               page.settings.scale_ppm == settings.scale_ppm &&
               page.state_version == 6 && page.map_state_version == 5);
    EXPECT(64, deathboobs_database_read_map_snapshot(database, group.id, NULL, points, 1, &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_MORE && points[0].id == 1 &&
               page.settings.scale_ppm == settings.scale_ppm);

    const DeathboobsGroupCommand another_point = {.operation_id = 9, .fingerprint = {9}};
    EXPECT(65, deathboobs_database_save_group_detection(database, &input, &another_point,
                                                        &detection, &result) == CORE_OK);
    EXPECT(66, deathboobs_database_read_map_snapshot(database, group.id, &page.cursor, points, 2,
                                                     &page) == CORE_OK &&
               page.status == DEATHBOOBS_MAP_SNAPSHOT_RESTART && page.map_state_version == 6);
    DeathboobsGroupCommand geo_cmd = {.operation_id = 10};
    EXPECT(71, deathboobs_database_replay_legacy_group_detection(database, &input, &another_point,
                                                                &detection) == CORE_OK && detection.point.id == 5);
    EXPECT(72, deathboobs_database_replay_legacy_group_detection(database, &input, &geo_cmd,
                                                                &detection) == CORE_NOT_FOUND);
    input.measurement.x++;
    EXPECT(73, deathboobs_database_replay_legacy_group_detection(database, &input, &another_point,
                                                                &detection) == CORE_ALREADY_EXISTS);
    input.has_geo = true;
    input.geo = (DeathboobsGeoPoint){-90000001, 180000000};
    EXPECT(74, deathboobs_database_save_group_detection(database, &input, &geo_cmd,
                                                        &detection, &result) == CORE_INVALID_ARGUMENT);
    input.geo.latitude_e6++;
    EXPECT(75, deathboobs_database_save_group_detection(database, &input, &another_point,
                                                        &detection, &result) == CORE_ALREADY_EXISTS);
    EXPECT(76, deathboobs_database_save_group_detection(database, &input, &geo_cmd,
                                                        &detection, &result) == CORE_OK &&
               detection.point.id == 6 && detection.point.x == 0 && detection.point.has_geo);
    EXPECT(77, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(78, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(79, deathboobs_database_save_group_detection(database, &input, &geo_cmd,
                                                        &detection, &result) == CORE_OK &&
               detection.point.id == 6 && detection.map_state_version == 7);
    input.geo.longitude_e6--;
    EXPECT(80, deathboobs_database_save_group_detection(database, &input, &geo_cmd,
                                                        &detection, &result) == CORE_ALREADY_EXISTS);
    DeathboobsMapSnapshotPoint mixed[5];
    EXPECT(81, deathboobs_database_read_map_snapshot(database, group.id, NULL, mixed, 5, &page) == CORE_OK &&
               page.point_count == 5 && !mixed[3].has_geo && mixed[4].has_geo &&
               mixed[4].geo.latitude_e6 == -90000000 && mixed[4].geo.longitude_e6 == 180000000);
    DeathboobsMapPoint point;
    EXPECT(82, deathboobs_database_get_map_point(database, 6, &point) == CORE_OK &&
               point.has_geo && point.geo.longitude_e6 == 180000000 && !point.x && !point.y);
    EXPECT(83, deathboobs_database_get_group_detection(database, point.detection_id,
                                                       &detection.detection) == CORE_OK &&
               detection.detection.has_geo && detection.detection.geo.latitude_e6 == -90000000);
    EXPECT(67, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(68, file_remove(&path) == CORE_OK && fake_no_resources());
}

int main(void)
{
    DeathboobsDatabase *database = NULL;
    DeathboobsWriteResult result;
    DeathboobsGroup first, second;
    DeathboobsGameSession legacy_session;
    DeathboobsDetection legacy;
    DeathboobsParticipant participant;
    DeathboobsGroupMembership membership;
    DeathboobsGroupDetectionResult saved;
    DeathboobsGroupDetection detection;
    DeathboobsMapPoint point;
    DeathboobsGroupCreateInput create = {
        .owner_stable_id = {"owner", 5}, .owner_display_name = {"Owner", 5},
        .name = {"Group", 5}, .created_at = 1000,
        .map = {.map_id = 1, .map_version = 1, .coordinate_system_id = 7,
                .min_x = -100, .min_y = -100, .max_x = 100, .max_y = 100,
                .scale_ppm = DEATHBOOBS_MAP_SCALE_ONE},
    };
    const String member_identity = {"member", 6};
    const String member_name = {"Member", 6};
    const DeathboobsGroupCommand first_cmd = {.operation_id = 1, .fingerprint = {1}};
    const DeathboobsGroupCommand second_cmd = {.operation_id = 2, .fingerprint = {2}};
    const DeathboobsGroupCommand add_cmd = {.operation_id = 3, .fingerprint = {3}};
    const DeathboobsGroupCommand unknown_cmd = {.operation_id = 4, .fingerprint = {4}};
    const DeathboobsGroupCommand other_cmd = {.operation_id = 5, .fingerprint = {5}};
    const DeathboobsGroupCommand known_cmd = {.operation_id = 6, .fingerprint = {6}};
    const DeathboobsGroupCommand leave_cmd = {.operation_id = 7, .fingerprint = {7}};
    const DeathboobsGroupCommand close_cmd = {.operation_id = 8, .fingerprint = {8}};
    const DeathboobsGroupCommand new_cmd = {.operation_id = 9, .fingerprint = {9}};

    EXPECT(7, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(8, deathboobs_database_start_session(database, 900, &legacy_session) == CORE_OK);
    DeathboobsDetectionInput legacy_input = {.session_id = legacy_session.id, .timestamp = 1000};
    EXPECT(9, deathboobs_database_save_detection(database, &legacy_input, &legacy) == CORE_OK);
    EXPECT(10, legacy.id == 1 && legacy.confidence == 0);
    EXPECT(11, deathboobs_database_create_group(database, &create, &first_cmd, &first, &result) == CORE_OK);
    EXPECT(12, deathboobs_database_create_group(database, &create, &second_cmd, &second, &result) == CORE_OK);
    EXPECT(13, deathboobs_database_register_participant(database, &member_identity, &member_name,
                                                       &participant, &result) == CORE_OK);
    EXPECT(14, deathboobs_database_add_group_member(database, first.id, first.owner_id, participant.id,
                                                  1100, &add_cmd, &membership, &result) == CORE_OK);

    DeathboobsGroupDetectionInput unknown = {
        .measurement = {.session_id = first.session.id, .timestamp = 1600,
                        .x = -20, .y = 30, .has_frame_reference = true,
                        .frame_reference_size = 2, .frame_reference = {0, 0x7f}},
        .group_id = first.id, .author_id = participant.id, .coordinate_system_id = 7
    };
    DeathboobsGroupDetectionInput invalid = unknown;
    invalid.coordinate_system_id = 8;
    EXPECT(15, deathboobs_database_save_group_detection(database, &invalid, &unknown_cmd,
                                                        &saved, &result) == CORE_INVALID_ARGUMENT);
    invalid.coordinate_system_id = 7;
    invalid.measurement.session_id = second.session.id;
    EXPECT(16, deathboobs_database_save_group_detection(database, &invalid, &unknown_cmd,
                                                        &saved, &result) == CORE_INVALID_ARGUMENT);
    invalid.measurement.session_id = first.session.id;
    invalid.author_id = 99;
    EXPECT(17, deathboobs_database_save_group_detection(database, &invalid, &unknown_cmd,
                                                        &saved, &result) == CORE_PERMISSION_DENIED);
    invalid.author_id = participant.id;
    invalid.measurement.confidence = 1;
    EXPECT(18, deathboobs_database_save_group_detection(database, &invalid, &unknown_cmd,
                                                        &saved, &result) == CORE_INVALID_ARGUMENT);
    invalid.has_confidence = true;
    invalid.measurement.confidence = 10001;
    EXPECT(19, deathboobs_database_save_group_detection(database, &invalid, &unknown_cmd,
                                                        &saved, &result) == CORE_INVALID_ARGUMENT);
    fake_fail(FAKE_WRITE, TEST_DB, 2, CORE_TIMEOUT, 24);
    EXPECT(20, deathboobs_database_save_group_detection(database, &unknown, &unknown_cmd,
                                                        &saved, &result) == CORE_TIMEOUT);
    EXPECT(21, result.outcome == DEATHBOOBS_WRITE_NOT_SAVED);
    EXPECT(22, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(23, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(24, deathboobs_database_get_group_detection(database, 2, &detection) == CORE_NOT_FOUND &&
               deathboobs_database_get_map_point(database, 1, &point) == CORE_NOT_FOUND);
    EXPECT(25, deathboobs_database_get_group(database, first.id, &first) == CORE_OK &&
               first.state_version == 2 && first.map_state_version == 1);
    EXPECT(26, deathboobs_database_save_group_detection(database, &unknown, &unknown_cmd,
                                                        &saved, &result) == CORE_OK);
    EXPECT(27, saved.detection.measurement.id == 2 && saved.point.id == 1 &&
               !saved.detection.has_confidence && saved.state_version == 3 && saved.map_state_version == 2);

    DeathboobsGroupDetectionInput other = unknown;
    other.group_id = second.id;
    other.author_id = second.owner_id;
    other.measurement.session_id = second.session.id;
    other.has_confidence = true;
    other.measurement.confidence = DEATHBOOBS_CONFIDENCE_MAX;
    EXPECT(28, deathboobs_database_save_group_detection(database, &other, &other_cmd,
                                                        &saved, &result) == CORE_OK && saved.point.id == 2 &&
               saved.detection.measurement.confidence == DEATHBOOBS_CONFIDENCE_MAX);
    DeathboobsGroupDetectionInput known = unknown;
    known.has_confidence = true;
    known.measurement.timestamp = 1200;
    EXPECT(29, deathboobs_database_save_group_detection(database, &known, &known_cmd,
                                                        &saved, &result) == CORE_OK &&
               saved.point.id == 3 && saved.detection.measurement.id == 4);
    EXPECT(30, deathboobs_database_leave_group(database, first.id, participant.id, 1700,
                                              &leave_cmd, &membership, &result) == CORE_OK);
    EXPECT(31, deathboobs_database_close(&database) == CORE_OK);
    EXPECT(32, deathboobs_database_open(&path, &database) == CORE_OK);
    EXPECT(33, deathboobs_database_get_detection(database, 1, &legacy) == CORE_OK && legacy.confidence == 0);
    EXPECT(34, deathboobs_database_get_detection(database, 2, &legacy) == CORE_NOT_FOUND);
    EXPECT(35, deathboobs_database_get_group_detection(database, 2, &detection) == CORE_OK &&
               !detection.has_confidence && detection.measurement.confidence == 0 &&
               detection.author_id == participant.id && detection.point_id == 1);
    EXPECT(36, deathboobs_database_get_group_detection(database, 4, &detection) == CORE_OK &&
               detection.has_confidence && detection.measurement.confidence == 0);
    EXPECT(37, deathboobs_database_get_map_point(database, 1, &point) == CORE_OK &&
               point.detection_id == 2 && point.group_id == first.id &&
               point.session_id == first.session.id && point.coordinate_system_id == 7 &&
               point.type == DEATHBOOBS_MAP_POINT_TYPE_DETECTION && point.x == -20 && point.y == 30 &&
               point.has_frame_reference && point.frame_reference_size == 2 && point.frame_reference[1] == 0x7f);
    PointVisit visit = {.group_id = first.id};
    EXPECT(38, deathboobs_database_visit_group_points(database, first.id, collect, &visit) == CORE_OK &&
               visit.count == 2 && visit.previous == 3);
    EXPECT(39, deathboobs_database_get_group(database, first.id, &first) == CORE_OK &&
               first.state_version == 5 && first.map_state_version == 3);
    EXPECT(46, deathboobs_database_save_group_detection(database, &unknown, &new_cmd,
                                                        &saved, &result) == CORE_PERMISSION_DENIED);
    EXPECT(40, deathboobs_database_close_group(database, first.id, first.owner_id, 1500,
                                              &close_cmd, &first, &result) == CORE_INVALID_ARGUMENT);
    EXPECT(41, deathboobs_database_close_group(database, first.id, first.owner_id, 1800,
                                              &close_cmd, &first, &result) == CORE_OK);
    EXPECT(42, deathboobs_database_save_group_detection(database, &unknown, &unknown_cmd,
                                                        &saved, &result) == CORE_OK &&
               saved.point.id == 1 && saved.state_version == 3 && saved.map_state_version == 2);
    EXPECT(43, deathboobs_database_save_group_detection(database, &unknown, &new_cmd,
                                                        &saved, &result) == CORE_INVALID_STATE);
    EXPECT(44, deathboobs_database_close(&database) == CORE_OK);
    check_corrupt_link();
    EXPECT(45, file_remove(&path) == CORE_OK && fake_no_resources());
    check_map_snapshot();
    check_passed();
    return 0;
}
