#ifndef DEATHBOOBS_INTERNAL_DATABASE_WRITE_H
#define DEATHBOOBS_INTERNAL_DATABASE_WRITE_H

#include <deathboobs/database.h>
#include <deathboobs/format.h>

/* Callers assign logical IDs, encode pages and reserve index capacity first.
 * CORE_OK publishes the first of count consecutive physical IDs. Callers then
 * publish their index and output changes without allocating. On error the
 * first ID is unchanged and result reports the write outcome. A durable write
 * with a cleanup error requires closing and rebuilding the indexes on reopen.
 */
ErrorCode deathboobs_database_append_pages(DeathboobsDatabase *database,
    const DeathboobsPage *pages, usize count, DeathboobsPageId *out_first_page_id,
    DeathboobsWriteResult *result);

/* Append a new operation result in the same commit as the supplied changes.
 * The key must be absent. Check replay before preparing the changes.
 * With zero change pages, the returned ID identifies the result page.
 */
ErrorCode deathboobs_database_append_operation(DeathboobsDatabase *database,
    const DeathboobsPage *pages, usize count, const DeathboobsOperationResult *operation,
    DeathboobsPageId *out_first_page_id, DeathboobsWriteResult *result);

#endif
