/* Owner: Nouman Akhtar. SQL plans, simulated pages and buffer replacement.
 * OS concepts: page frames, pinning, dirty writeback and replacement. */
#ifndef G13_QUERY_CORE_H
#define G13_QUERY_CORE_H
#include <stddef.h>
#include <stdint.h>
#define QE_TEXT 48
#define QE_TABLES 3
#define QE_PAGES_PER_TABLE 8
#define QE_ROWS_PER_PAGE 4
#define QE_DISK_PAGES (QE_TABLES * QE_PAGES_PER_TABLE)
#define QE_MAX_FRAMES 32
typedef struct { int is_text; int64_t number; char text[QE_TEXT]; } qe_value;
typedef enum { QE_SELECT, QE_INSERT, QE_UPDATE, QE_DELETE } qe_op;
typedef struct {
    qe_op op;
    char table[QE_TEXT], columns[2][QE_TEXT], set_column[QE_TEXT], where_column[QE_TEXT];
    unsigned column_count;
    int all_columns, has_where, set_delta;
    qe_value values[2], set_value, where_value;
} qe_plan;
int qe_parse(const char *sql, qe_plan *plan, char *error, size_t error_size);
typedef struct { int used; int id; qe_value value; } qe_row;
typedef struct { qe_row rows[QE_ROWS_PER_PAGE]; } qe_page;
typedef enum { QE_FIFO, QE_LRU } qe_policy;
typedef struct {
    int valid, page_id, pins, dirty;
    uint64_t loaded, touched;
    qe_page page;
} qe_frame;
typedef struct {
    qe_page *disk;
    qe_frame frames[QE_MAX_FRAMES];
    unsigned size;
    qe_policy policy;
    uint64_t clock, hits, misses;
    void (*event)(const char *name, unsigned page, int previous);
    void (*frame_event)(unsigned frame, unsigned page, int dirty, int pins);
} qe_pool;
typedef struct { qe_page disk[QE_DISK_PAGES]; qe_pool pool; } qe_database;
typedef struct { qe_row rows[QE_ROWS_PER_PAGE * QE_PAGES_PER_TABLE]; unsigned count; } qe_result;
int qe_pool_init(qe_pool *pool, qe_page *disk, unsigned size, qe_policy policy);
qe_page *qe_pin(qe_pool *pool, unsigned page_id);
int qe_unpin(qe_pool *pool, unsigned page_id, int dirty);
void qe_flush(qe_pool *pool);
int qe_database_init(qe_database *db, unsigned frames, qe_policy policy);
int qe_execute(qe_database *db, const qe_plan *plan, qe_result *result, char *error, size_t error_size);
int qe_read_row(qe_database *db, unsigned table, unsigned id, qe_row *row);
int qe_restore_row(qe_database *db, unsigned table, unsigned id, const qe_row *row);
int qe_table_id(const char *name);
#endif
