/* Owner: Nouman Akhtar. Tokenizer and recursive-descent SQL parser.
 * OS project component: translate commands into a bounded execution plan. */
#include "query_core.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef enum { END, WORD, NUMBER, STRING, STAR, COMMA, LP, RP, EQ, SEMI, PLUS, MINUS, BAD } kind;
typedef struct { kind type; char text[QE_TEXT]; int64_t number; } token;
typedef struct { const char *pos; token tok; char *error; size_t size; } parser;
static int fail(parser *p, const char *message) {
    if (p->size) snprintf(p->error, p->size, "%s", message);
    return -1;
}
static void next(parser *p) {
    token *t = &p->tok;
    memset(t, 0, sizeof(*t));
    while (isspace((unsigned char)*p->pos)) ++p->pos;
    char c = *p->pos;
    if (!c) { t->type = END; return; }
    if (isalpha((unsigned char)c) || c == '_') {
        size_t n = 0;
        while (isalnum((unsigned char)*p->pos) || *p->pos == '_') {
            if (n + 1 >= sizeof(t->text)) { t->type = BAD; return; }
            t->text[n++] = (char)tolower((unsigned char)*p->pos++);
        }
        t->type = WORD; return;
    }
    if (isdigit((unsigned char)c) || (c == '-' && isdigit((unsigned char)p->pos[1]))) {
        char *end;
        errno = 0;
        long long n = strtoll(p->pos, &end, 10);
        if (errno == ERANGE) { t->type = BAD; return; }
        p->pos = end; t->number = n; t->type = NUMBER; return;
    }
    if (c == '\'') {
        ++p->pos; size_t n = 0;
        while (*p->pos) {
            if (*p->pos == '\'') {
                if (p->pos[1] != '\'') { ++p->pos; t->type = STRING; return; }
                ++p->pos; // VIVA: doubled quotes represent one quote in a string.
            }
            if (n + 1 >= sizeof(t->text)) { t->type = BAD; return; }
            t->text[n++] = *p->pos++;
        }
        t->type = BAD; return;
    }
    ++p->pos;
    switch (c) {
    case '*': t->type = STAR; break;
    case ',': t->type = COMMA; break;
    case '(': t->type = LP; break;
    case ')': t->type = RP; break;
    case '=': t->type = EQ; break;
    case ';': t->type = SEMI; break;
    case '+': t->type = PLUS; break;
    case '-': t->type = MINUS; break;
    default: t->type = BAD;
    }
}
static int keyword(parser *p, const char *word) {
    if (p->tok.type != WORD || strcasecmp(p->tok.text, word)) return 0;
    next(p); return 1;
}
static int accept(parser *p, kind k) {
    if (p->tok.type != k) return 0;
    next(p); return 1;
}
static int identifier(parser *p, char *out) {
    if (p->tok.type != WORD) return fail(p, "Expected an identifier");
    strcpy(out, p->tok.text); next(p); return 0;
}
static int value(parser *p, qe_value *v) {
    memset(v, 0, sizeof(*v));
    if (p->tok.type == NUMBER) v->number = p->tok.number;
    else if (p->tok.type == STRING) { v->is_text = 1; strcpy(v->text, p->tok.text); }
    else return fail(p, "Expected an integer or quoted string");
    next(p); return 0;
}
static int where(parser *p, qe_plan *q, int required) {
    if (!keyword(p, "where")) return required ? fail(p, "Expected WHERE") : 0;
    q->has_where = 1;
    if (identifier(p, q->where_column) < 0) return -1;
    if (!accept(p, EQ)) return fail(p, "Expected = after WHERE column");
    return value(p, &q->where_value);
}
static int select_plan(parser *p, qe_plan *q) {
    q->op = QE_SELECT;
    if (accept(p, STAR)) q->all_columns = 1;
    else {
        do {
            if (q->column_count >= 2) return fail(p, "At most two columns are supported");
            if (identifier(p, q->columns[q->column_count++]) < 0) return -1;
        } while (accept(p, COMMA));
    }
    if (!keyword(p, "from")) return fail(p, "Expected FROM");
    if (identifier(p, q->table) < 0) return -1;
    return where(p, q, 0);
}
static int insert_plan(parser *p, qe_plan *q) {
    q->op = QE_INSERT;
    if (!keyword(p, "into")) return fail(p, "Expected INTO");
    if (identifier(p, q->table) < 0) return -1;
    if (!keyword(p, "values") || !accept(p, LP)) return fail(p, "Expected VALUES (");
    if (value(p, &q->values[0]) < 0) return -1;
    if (!accept(p, COMMA)) return fail(p, "Expected comma between id and value");
    if (value(p, &q->values[1]) < 0) return -1;
    return accept(p, RP) ? 0 : fail(p, "Expected )");
}
static int update_plan(parser *p, qe_plan *q) {
    int subtract = 0;
    q->op = QE_UPDATE;
    if (identifier(p, q->table) < 0) return -1;
    if (!keyword(p, "set")) return fail(p, "Expected SET");
    if (identifier(p, q->set_column) < 0) return -1;
    if (!accept(p, EQ)) return fail(p, "Expected = after SET column");
    if (p->tok.type == WORD) {
        if (strcmp(p->tok.text, q->set_column)) return fail(p, "Expected the SET column in expression");
        next(p);
        // VIVA: a negative integer token represents subtraction in a SET expression.
        if (accept(p, MINUS)) {
            if (p->tok.type != NUMBER || p->tok.number < 0) return fail(p, "Expected positive decrement");
            subtract = 1;
        } else if (accept(p, PLUS)) {
            if (p->tok.type != NUMBER || p->tok.number < 0) return fail(p, "Expected positive increment");
        } else if (p->tok.type != NUMBER || p->tok.number >= 0)
            return fail(p, "Expected + or - followed by an integer");
        q->set_delta = 1;
    }
    if (value(p, &q->set_value) < 0) return -1;
    if (subtract) q->set_value.number = -q->set_value.number;
    return where(p, q, 1);
}
int qe_parse(const char *sql, qe_plan *q, char *error, size_t size) {
    if (!sql || !q || (size && !error)) return -1;
    memset(q, 0, sizeof(*q));
    if (size) error[0] = 0;
    parser p = {sql, {0}, error, size};
    next(&p);
    int rc;
    if (keyword(&p, "select")) rc = select_plan(&p, q);
    else if (keyword(&p, "insert")) rc = insert_plan(&p, q);
    else if (keyword(&p, "update")) rc = update_plan(&p, q);
    else if (keyword(&p, "delete")) {
        q->op = QE_DELETE;
        if (!keyword(&p, "from")) return fail(&p, "Expected FROM");
        if (identifier(&p, q->table) < 0) return -1;
        rc = where(&p, q, 1);
    } else return fail(&p, "Expected SELECT, INSERT, UPDATE or DELETE");
    if (rc < 0) return -1;
    accept(&p, SEMI);
    return p.tok.type == END ? 0 : fail(&p, "Unexpected trailing input");
}
