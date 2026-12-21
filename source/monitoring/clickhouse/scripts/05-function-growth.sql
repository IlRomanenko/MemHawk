use profiling;

-- Growth of every function between the first and the last snapshot of the root inside the range.
-- The totals of a function overlap with the totals of the functions it calls: do not add the rows.
-- Params:
-- process_id:Int32,
-- from_time:DateTime64(9), to_time:DateTime64(9)
CREATE OR REPLACE VIEW function_growth AS
WITH
    (
        SELECT
            min_sequence,
            max_sequence,
            time_delta
        FROM profiling.snapshot_bounds(
            process_id = {process_id:Int32},
            value_type = 'active_size',
            from_time = {from_time:DateTime64(9)},
            to_time = {to_time:DateTime64(9)}
        )
    ) as bounds
SELECT
    label_id,
    anyIf(opening.1, value_type == 'active_size') as start_bytes,
    anyIf(closing.1, value_type == 'active_size') as end_bytes,
    end_bytes - start_bytes as growth,
    ifNull(growth / nullIf(bounds.time_delta, 0), 0) as growth_rate,
    anyIf(closing.2 - opening.2, value_type == 'active_size') as self_growth,
    anyIf(closing.1 - opening.1, value_type == 'active_count') as live_count_delta,
    anyIf(closing.1 - opening.1, value_type == 'total_size') as allocated,
    anyIf(closing.1 - opening.1, value_type == 'total_count') as allocations
FROM (
    SELECT
        label_id,
        value_type,
        argMaxIf((total_value, self_value), snapshot_sequence, snapshot_sequence <= bounds.min_sequence) as opening,
        argMax((total_value, self_value), snapshot_sequence) as closing
    FROM
        timeseries
    WHERE
        process_id == {process_id:Int32}
        AND label_id > 2 -- root, MemHawk and unknown are not functions
        AND snapshot_sequence <= bounds.max_sequence
        AND value_type IN ('active_size', 'active_count', 'total_size', 'total_count')
    GROUP BY (label_id, value_type)
) as endpoints
GROUP BY label_id;
