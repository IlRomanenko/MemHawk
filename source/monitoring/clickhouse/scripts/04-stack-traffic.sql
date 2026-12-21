use profiling;

-- A release is attributed to the stack that allocated the memory: the cumulative counter grows
-- by everything that was allocated, the live one only by what stayed. Their difference is what
-- was released inside the range, memory that was live at its start included.
-- Params:
-- process_id:Int32, live_type:String,
-- from_time:DateTime64(9), to_time:DateTime64(9)
-- nodes_count:UInt32
CREATE OR REPLACE VIEW released_by_stack AS
WITH
    (
        SELECT throwIf({live_type:String} NOT IN ('released_size', 'released_count'), 'Incorrect live_type')
    ) as guard
SELECT
    ConcatLabelName(label, label_id, library, location) as label,
    level,
    self_value as self,
    total_value as value
FROM
    executable(
        concat('flamegraph ', toString({nodes_count:UInt32})),
        TabSeparated,
        'order_id UInt32, label_id UInt32, level UInt32, total_value Int64, self_value Int64',
        (
            WITH
                (
                    SELECT
                        min_sequence,
                        max_sequence
                    FROM profiling.snapshot_bounds(
                        process_id = {process_id:Int32},
                        -- Derived release metrics use the live counter's snapshot grid.
                        value_type = multiIf(
                            {live_type:String} == 'released_size', 'active_size',
                            'active_count'
                        ),
                        from_time = {from_time:DateTime64(9)},
                        to_time = {to_time:DateTime64(9)}
                    )
                ) as bounds,
                -- Releases per allocation stack = cumulative change - live change.
                multiIf(
                    {live_type:String} == 'released_size', ('total_size', 'active_size'),
                    ('total_count', 'active_count')
                ) as counters,
                counter -> (
                    argMaxIf(value, snapshot_sequence, value_type == counter) -
                    argMaxIf(value, snapshot_sequence, value_type == counter AND snapshot_sequence <= bounds.min_sequence)
                ) as delta
            SELECT
                value,
                path
            FROM (
                -- value of the leaf at the last snapshot and at the first one
                SELECT
                    leaf_node_id,
                    (delta(counters.1) - delta(counters.2)) as value
                FROM
                    raw_data
                WHERE
                    process_id == {process_id:Int32}
                    AND value_type IN (counters.1, counters.2)
                    AND snapshot_sequence <= bounds.max_sequence
                GROUP BY (leaf_node_id)
                HAVING
                    value > 0
                ORDER BY (leaf_node_id)
            ) as a
            INNER JOIN (
                SELECT
                    leaf_node_id,
                    path
                FROM
                    stacktraces
                WHERE
                    process_id == {process_id:Int32}
                ORDER BY (leaf_node_id)
                LIMIT 1 BY leaf_node_id
            ) as b
            USING (leaf_node_id)
        ),
        SETTINGS stderr_reaction = 'throw'
    ) as a
LEFT JOIN (
    SELECT
        label,
        library,
        location,
        label_id
    FROM
        localized_name
    WHERE
        process_id == {process_id:Int32}
    LIMIT 1 BY label_id
) as b
USING (label_id)
WHERE
    guard == 0
    AND total_value > 0
ORDER BY order_id ASC;
