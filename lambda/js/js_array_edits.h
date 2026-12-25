#pragma once

// These generic edits have the same observable algorithm for dense arrays,
// sparse objects and borrowed receivers. Bind both ABI entries from one row.
#define JS_ARRAY_EDITS(M) \
    M(COPY_WITHIN, copy_within, "copyWithin", 2) \
    M(TO_SORTED, to_sorted, "toSorted", 1) \
    M(TO_SPLICED, to_spliced, "toSpliced", 2) \
    M(WITH, with, "with", 2)
