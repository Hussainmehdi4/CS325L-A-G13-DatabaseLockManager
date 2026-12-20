/* Owner: Nouman Akhtar. Execute parsed plans against simulated table pages.
 * OS concepts: page pinning and dirty-page writeback. */
#include "query_core.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>
static const char *tables[] = {"accounts", "employees", "inventory"};
static const char *values[] = {"bal", "salary", "quantity"};
int qe_table_id(const char *name) {
    for (int i = 0; i < QE_TABLES; ++i) if (!strcmp(name, tables[i])) return i;
    return -1;
}
static int row_access(qe_database *db, unsigned table, unsigned id, qe_row *row, int write) {
    if (!db || !row || table >= QE_TABLES || !id || id > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE) return -1;
    unsigned page = table * QE_PAGES_PER_TABLE + (id-1) / QE_ROWS_PER_PAGE;
    qe_page *p = qe_pin(&db->pool, page);
    if (!p) return -1;
    if (write) p->rows[(id-1) % QE_ROWS_PER_PAGE] = *row;
    else *row = p->rows[(id-1) % QE_ROWS_PER_PAGE];
    return qe_unpin(&db->pool, page, write);
}
int qe_read_row(qe_database *db, unsigned table, unsigned id, qe_row *row) {
    return row_access(db, table, id, row, 0);
}
int qe_restore_row(qe_database *db, unsigned table, unsigned id, const qe_row *row) {
    qe_row copy = *row;
    return row_access(db, table, id, &copy, 1);
}
static int error_out(char *error, size_t size, const char *message) {
    if (size) snprintf(error, size, "%s", message);
    return -1;
}
static int column(int table, const char *name) {
    if (!strcmp(name, "id")) return 0;
    if (!strcmp(name, values[table]) || !strcmp(name, "value")) return 1;
    return -1;
}
static int equal(qe_value a, qe_value b) {
    return a.is_text == b.is_text && (a.is_text ? !strcmp(a.text, b.text) : a.number == b.number);
}
static int matches(const qe_row *r, int col, qe_value v) {
    if (col == 1) return equal(r->value, v);
    return !v.is_text && r->id == v.number;
}
static int insert_row(qe_database *db, int table, const qe_plan *q, char *err, size_t size) {
    qe_value id = q->values[0];
    if (id.is_text || id.number < 1 || id.number > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE)
        return error_out(err, size, "ID out of range");
    unsigned key = (unsigned)id.number - 1;
    unsigned page = (unsigned)table * QE_PAGES_PER_TABLE + key / QE_ROWS_PER_PAGE;
    qe_page *p = qe_pin(&db->pool, page);
    if (!p) return error_out(err, size, "No free buffer frame");
    qe_row *r = &p->rows[key % QE_ROWS_PER_PAGE];
    if (r->used) { qe_unpin(&db->pool, page, 0); return error_out(err, size, "Duplicate ID"); }
    *r = (qe_row){.used=1, .id=(int)id.number, .value=q->values[1]};
    return qe_unpin(&db->pool, page, 1);
}
int qe_execute(qe_database *db, const qe_plan *q, qe_result *result, char *err, size_t size) {
    if (!db || !q || !result || (size && !err)) return -1;
    result->count = 0;
    if (size) err[0] = 0;
    int table = -1;
    for (int i = 0; i < QE_TABLES; ++i) if (!strcmp(q->table, tables[i])) table = i;
    if (table < 0) return error_out(err, size, "Unknown table");
    if (q->op == QE_INSERT) return insert_row(db, table, q, err, size);
    if (q->op != QE_SELECT && q->op != QE_UPDATE && q->op != QE_DELETE)
        return error_out(err, size, "Unknown operation");
    int where_col = q->has_where ? column(table, q->where_column) : -1;
    if (q->has_where && where_col < 0) return error_out(err, size, "Unknown WHERE column");
    if (q->op == QE_SELECT && !q->all_columns)
        for (unsigned i = 0; i < q->column_count; ++i)
            if (column(table, q->columns[i]) < 0) return error_out(err, size, "Unknown SELECT column");
    if (q->op == QE_UPDATE && column(table, q->set_column) != 1)
        return error_out(err, size, "Only the value column can be updated");
    unsigned first = 0, end = QE_PAGES_PER_TABLE;
    if (where_col == 0 && !q->where_value.is_text) {
        // VIVA: an ID determines its page, so a point lookup needs one pin.
        int64_t id = q->where_value.number;
        if (id < 1 || id > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE) return 0;
        first = (unsigned)(id - 1) / QE_ROWS_PER_PAGE;
        end = first + 1;
    }
    for (unsigned i = first; i < end; ++i) {
        unsigned page = (unsigned)table * QE_PAGES_PER_TABLE + i;
        qe_page *p = qe_pin(&db->pool, page);
        if (!p) return error_out(err, size, "No free buffer frame");
        int dirty = 0;
        for (unsigned k = 0; k < QE_ROWS_PER_PAGE; ++k) {
            qe_row *r = &p->rows[k];
            if (!r->used || (q->has_where && !matches(r, where_col, q->where_value))) continue;
            if (q->op == QE_SELECT) result->rows[result->count++] = *r;
            else if (q->op == QE_UPDATE) {
                if (q->set_delta) {
                    int64_t a = r->value.number, b = q->set_value.number;
                    if (r->value.is_text || (b > 0 && a > INT64_MAX-b) || (b < 0 && a < INT64_MIN-b)) {
                        qe_unpin(&db->pool, page, dirty);
                        return error_out(err, size, "Invalid arithmetic or integer overflow");
                    }
                    r->value.number = a + b;
                } else r->value = q->set_value;
                dirty = 1; ++result->count;
            }
            else { r->used = 0; dirty = 1; ++result->count; }
        }
        if (qe_unpin(&db->pool, page, dirty) < 0) return error_out(err, size, "Unpin failed");
    }
    return 0;
}
