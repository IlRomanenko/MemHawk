-- Define parameterized views

use profiling;


-- Params:
-- process_id:Int32, value_type:String,
-- from_sequence:UInt64, to_sequence:UInt64,
-- diff_sign:Int32, pass_all:Boolean
-- nodes_count:UInt32
CREATE OR REPLACE VIEW flamegraph_by_sequence AS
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
                counter -> (
                    argMaxIf(value, snapshot_sequence, value_type == counter) -
                    argMaxIf(value, snapshot_sequence,
                        value_type == counter AND snapshot_sequence <= {from_sequence:UInt64})
                ) as delta
            SELECT
                value,
                path
            FROM (
                -- value of the leaf at the last snapshot and at the first one
                SELECT
                    leaf_node_id,
                    delta({value_type:String}) * {diff_sign:Int32} as value
                FROM
                    raw_data
                WHERE
                    process_id == {process_id:Int32}
                    AND value_type == {value_type:String}
                    AND snapshot_sequence <= {to_sequence:UInt64}
                GROUP BY (leaf_node_id)
                HAVING
                    if({pass_all:Boolean}, 1 == 1, value > 0)
                    AND value != 0 -- eliminate empty frames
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
ORDER BY order_id ASC;

-- First and last snapshot of the root inside the range. A range without snapshots gives (0, 0).
-- Params:
-- process_id:Int32, value_type:String,
-- from_time:DateTime64(9), to_time:DateTime64(9)
CREATE OR REPLACE VIEW snapshot_bounds AS
SELECT
    min(snapshot_sequence) as min_sequence,
    max(snapshot_sequence) as max_sequence,
    (toUnixTimestamp64Nano(argMax(timestamp, snapshot_sequence)) - toUnixTimestamp64Nano(argMin(timestamp, snapshot_sequence))) / 1e9 as time_delta -- seconds
FROM
    timeseries
WHERE
    process_id == {process_id:Int32}
    AND value_type == {value_type:String}
    AND label_id == 0
    AND timestamp >= {from_time:DateTime64(9)}
    AND timestamp <= {to_time:DateTime64(9)};

-- The change between the first and the last snapshot of the range, or the state at the last one.
-- A view that calls another view gives its database: without it the name is looked up in the
-- database of the session.
-- Params:
-- process_id:Int32, value_type:String,
-- from_time:DateTime64(9), to_time:DateTime64(9),
-- diff_sign:Int32, pass_all:Boolean
-- nodes_count:UInt32
CREATE OR REPLACE VIEW flamegraph_view AS
WITH
    (
        SELECT min_sequence, max_sequence
        FROM profiling.snapshot_bounds(
            process_id = {process_id:Int32},
            -- Derived release metrics use the live counter's snapshot grid.
            value_type = {value_type:String},
            from_time = {from_time:DateTime64(9)},
            to_time = {to_time:DateTime64(9)}
        )
    ) as bounds
SELECT *
FROM profiling.flamegraph_by_sequence(
    process_id = {process_id:Int32},
    value_type = {value_type:String},
    -- a change starts at the first snapshot of the range, a state at zero
    -- a field by dot and name is not passed to a view, so the function is written here
    from_sequence = tupleElement(bounds, 'min_sequence'),
    to_sequence = tupleElement(bounds, 'max_sequence'),
    diff_sign = {diff_sign:Int32},
    pass_all = {pass_all:Boolean},
    nodes_count = {nodes_count:UInt32}
);

-- Params:
-- process_id:Int32, value_type:String,
-- from_time:DateTime64(9), to_time:DateTime64(9)
-- interval_ms:UInt32, labels:Array(UInt32)
CREATE OR REPLACE VIEW timeseries_view AS
SELECT
    ConcatLabelName(label, label_id, library, location) as label,
    greatest(time, {from_time:DateTime64(9)}) as time,
    value
FROM (
    -- the largest value of the function between the snapshots of the root that fall into one bucket
    SELECT
        label_id,
        time,
        max(value) as value
    FROM (
        -- value of the function at every snapshot of the root inside the range
        SELECT
            grid.label as label_id,
            toStartOfInterval(grid.timestamp, INTERVAL {interval_ms:UInt32} millisecond) as time,
            state.value
        FROM (
            SELECT
                sequence,
                timestamp,
                label
            FROM (
                -- grid from root node
                SELECT
                    snapshot_sequence as sequence,
                    timestamp
                FROM
                    timeseries
                WHERE
                    process_id == {process_id:Int32}
                    AND value_type == {value_type:String}
                    AND label_id == 0
                    AND timestamp >= {from_time:DateTime64(9)}
                    AND timestamp <= {to_time:DateTime64(9)}
            ) as root
            CROSS JOIN
            (
                SELECT arrayJoin({labels:Array(UInt32)}) as label
            ) as labels
        ) as grid
        ASOF LEFT JOIN (
            -- last known value of the function at or before the snapshot
            SELECT
                label_id,
                snapshot_sequence as sequence,
                toNullable(total_value) as value
            FROM
                timeseries
            WHERE
                process_id == {process_id:Int32}
                AND value_type == {value_type:String}
                AND label_id IN {labels:Array(UInt32)}
        ) as state
        ON
            state.label_id == grid.label
            AND state.sequence <= grid.sequence

        UNION ALL

        -- values of the function inside the range
        SELECT
            label_id,
            toStartOfInterval(timestamp, INTERVAL {interval_ms:UInt32} millisecond) as time,
            toNullable(total_value) as value
        FROM
            timeseries
        WHERE
            process_id == {process_id:Int32}
            AND value_type == {value_type:String}
            AND label_id IN {labels:Array(UInt32)}
            AND timestamp >= {from_time:DateTime64(9)}
            AND timestamp <= {to_time:DateTime64(9)}
    ) as a
    GROUP BY (label_id, time)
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
        AND label_id IN {labels:Array(UInt32)}
    LIMIT 1 BY label_id
) as b
USING (label_id)
ORDER BY label, time ASC;
