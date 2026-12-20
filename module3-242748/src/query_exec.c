/* Owner: Nouman Akhtar. Query result child.
 * OS concepts: binary pipe input and process output. */
#include "dblm_proto.h"
#include "query_core.h"
#include <stdio.h>
int main(void) {
    qe_result result;
    if (read_full(STDIN_FILENO, &result, sizeof(result)) != sizeof(result)) return 1;
    if (result.count > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE) return 1;
    for (unsigned i = 0; i < result.count; ++i) {
        qe_row r = result.rows[i];
        if (r.value.is_text) printf("%d,%s\n", r.id, r.value.text);
        else printf("%d,%lld\n", r.id, (long long)r.value.number);
    }
    return fflush(stdout) == 0 ? 0 : 1;
}
