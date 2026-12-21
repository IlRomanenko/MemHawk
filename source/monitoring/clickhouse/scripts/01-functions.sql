-- Define helpers functions

use profiling;

CREATE OR REPLACE FUNCTION ConcatLabelName AS (label, label_id, library, location) ->
    COALESCE(
        nullIf(label, ''),
        '#' || toString(label_id)
    )
    || ':'
    || ifNull(library, '')
    || ':'
    || ifNull(location, '')
;
