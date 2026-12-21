use profiling;

-- Allocation traffic and live memory per function and time bucket.
-- The root (label 0) with its subtree is the whole process: labels = [0], scope = 'Total'.
-- Params:
-- process_id:Int32,
-- from_time:DateTime64(9), to_time:DateTime64(9),
-- interval_ms:UInt32,
-- labels:Array(UInt32): the functions to show,
-- scope:String: 'Self' counts the direct allocations of a function, anything else its subtree
--
-- Use the same elapsed time for every selected function, including idle ones.
-- Before its first change a frame has zero allocations. An update before the
-- range must still be carried into the opening snapshot.
-- The deltas of an interval go to the bucket that holds its last snapshot, so a rate is
-- deltas over the measured time and not over the width of the bucket.
-- A bucket without measured time has no rates. A mean is zero when nothing divides into it.
CREATE OR REPLACE VIEW function_activity AS
WITH
    arrayDistinct({labels:Array(UInt32)}) AS selected,
    roots AS (
        SELECT
            snapshot_sequence AS seq,
            timestamp AS ts
        FROM
            profiling.timeseries
        WHERE
            process_id = {process_id:Int32}
            AND label_id = 0
            AND timestamp BETWEEN {from_time:DateTime64(9)} AND {to_time:DateTime64(9)}
            AND value_type IN ('active_size', 'active_count', 'total_size', 'total_count')
        GROUP BY seq, ts
        HAVING uniqExact(value_type) = 4
        -- Keep the last snapshot at each consecutive run of equal times.
        QUALIFY ifNull(ts != lead(toNullable(ts)) OVER (ORDER BY seq), true)
    ),
    states AS (
        SELECT
            label_id,
            snapshot_sequence AS seq,
            anyIf(counter, value_type = 'active_size') AS active_size,
            anyIf(counter, value_type = 'active_count') AS active_count,
            anyIf(counter, value_type = 'total_size') AS total_size,
            anyIf(counter, value_type = 'total_count') AS total_count
        FROM (
            SELECT
                label_id,
                snapshot_sequence,
                value_type,
                if({scope:String} = 'Self', self_value, total_value) AS counter
            FROM
                profiling.timeseries
            WHERE
                process_id = {process_id:Int32}
                AND label_id IN selected
                AND value_type IN ('active_size', 'active_count', 'total_size', 'total_count')
        )
        GROUP BY label_id, seq
        HAVING uniqExact(value_type) = 4
    ),
    steps AS (
        SELECT
            grid.id AS id,
            grid.seq AS seq,
            grid.ts AS ts,
            (toUnixTimestamp64Nano(grid.ts) - toUnixTimestamp64Nano(lag(grid.ts, 1, grid.ts) OVER w)) / 1e9 AS dt,
            active_size,
            active_count,
            active_size - lag(active_size, 1, active_size) OVER w AS net_added,
            active_count - lag(active_count, 1, active_count) OVER w AS net_created,
            total_size - lag(total_size, 1, total_size) OVER w AS added,
            total_count - lag(total_count, 1, total_count) OVER w AS created
        FROM (
            SELECT
                seq,
                ts,
                arrayJoin(selected) AS id
            FROM
                roots
        ) AS grid
        ASOF LEFT JOIN states AS s
        ON grid.id = s.label_id AND grid.seq >= s.seq
        WINDOW w AS (PARTITION BY grid.id ORDER BY grid.seq)
    ),
    buckets AS (
        SELECT
            id,
            greatest(
                {from_time:DateTime64(9)},
                toStartOfInterval(ts, INTERVAL {interval_ms:UInt32} millisecond)
            ) AS time,
            if(min(dt) < 0, NULL, nullIf(sum(dt), 0)) AS seconds,
            sum(net_added) AS net_allocated,
            sum(net_created) AS net_allocations,
            sum(added) AS allocated,
            sum(created) AS allocations,
            argMax((active_size, active_count), seq) AS latest_live_objects
        FROM steps
        GROUP BY id, time
    )
SELECT
    id AS label_id,
    concat(if(empty(n.label), 'Unknown', n.label), ' #', toString(id)) AS label,
    time,
    allocated / seconds AS allocated_per_second,
    (allocated - net_allocated) / seconds AS freed_per_second,
    allocations / seconds AS allocations_per_second,
    (allocations - net_allocations) / seconds AS frees_per_second,
    net_allocated / seconds AS net_allocated_per_second,
    net_allocations / seconds AS net_allocations_per_second,
    -- the growth of up to five buckets, weighed by their time
    sum(net_allocated) OVER trailing / sum(seconds) OVER trailing AS smoothed_growth,
    ifNull(latest_live_objects.1 / nullIf(latest_live_objects.2, 0), 0) AS mean_live_size,
    ifNull(allocated / nullIf(allocations, 0), 0) AS mean_new_size
FROM buckets
LEFT JOIN (
    SELECT
        label_id,
        label
    FROM
        profiling.localized_name
    WHERE
        process_id = {process_id:Int32}
        AND label_id IN selected
    LIMIT 1 BY label_id
) AS n ON n.label_id = buckets.id
WINDOW trailing AS (
    PARTITION BY id ORDER BY time ROWS BETWEEN 4 PRECEDING AND CURRENT ROW
)
ORDER BY label, time;
