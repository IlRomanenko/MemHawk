use profiling;

-- Frame 1 is the subtree of MemHawk itself. Its value changes rarely: carry the last one over
-- the snapshots without it.
-- Params:
-- process_id:Int32,
-- from_time:DateTime64(9), to_time:DateTime64(9),
-- interval_ms:UInt32
CREATE OR REPLACE VIEW tracked_overhead AS
SELECT
    greatest(
        {from_time:DateTime64(9)},
        toStartOfInterval(ts, INTERVAL {interval_ms:UInt32} millisecond)
    ) as time,
    argMax(
        (
            live - profiler,
            profiler,
            overhead,
            ifNull(overhead / nullIf(live, 0), 0)
        ),
        seq
    ) as state
FROM (
    SELECT
        seq,
        ts,
        live,
        overhead,
        ifNull(
            last_value(internal)
                IGNORE NULLS OVER (
                    ORDER BY seq ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW
                ),
            0
        ) as profiler
    FROM (
        SELECT
            snapshot_sequence as seq,
            timestamp as ts,
            anyOrNullIf(total_value, label_id == 0 AND value_type == 'active_size') as live,
            anyOrNullIf(total_value, label_id == 0 AND value_type == 'overhead') as overhead,
            anyOrNullIf(total_value, label_id == 1 AND value_type == 'active_size') as internal
        FROM
            timeseries
        WHERE
            process_id == {process_id:Int32}
            AND (
                (label_id == 0 AND value_type IN ('active_size', 'overhead'))
                OR (label_id == 1 AND value_type == 'active_size')
            )
        GROUP BY (seq, ts)
    ) as samples
) as states
WHERE live IS NOT NULL
    AND ts >= {from_time:DateTime64(9)}
    AND ts <= {to_time:DateTime64(9)}
GROUP BY time
ORDER BY time;
