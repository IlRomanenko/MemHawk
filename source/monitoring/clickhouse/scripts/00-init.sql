CREATE DATABASE IF NOT EXISTS profiling;

use profiling;

CREATE TABLE IF NOT EXISTS raw_data
(
-- Process selectors
    process_id Int32, -- fkey on postgres processes

-- Frame data
    timestamp DateTime64(9),
    snapshot_sequence UInt64, -- unique and growing from 1 to infinity
    leaf_node_id UInt32,

-- Actual memory profiling data
    value_type Enum('active_size' = 1, 'active_count' = 2, 'total_size' = 3, 'total_count' = 4, 'overhead' = 5),
    value Int64
)
ENGINE = MergeTree()
ORDER BY (process_id, value_type, timestamp, leaf_node_id);

-- Aggregated value for each label -> self value and all subtree, for each path first occurence is used
CREATE TABLE IF NOT EXISTS timeseries
(
-- Process selectors
    process_id Int32, -- fkey on postgres processes

-- Frame data
    timestamp DateTime64(9),
    snapshot_sequence UInt64, -- unique and growing from 1 to infinity
    label_id UInt32,

    value_type Enum('active_size' = 1, 'active_count' = 2, 'total_size' = 3, 'total_count' = 4, 'overhead' = 5),

-- Actual memory profiling data
    self_value Int64, -- value associated with node
    total_value Int64, -- value associated with subtree
)
ENGINE = MergeTree()
ORDER BY (process_id, value_type, label_id, timestamp);


CREATE TABLE IF NOT EXISTS memory_peaks
(
    process_id Int32,
    value_type Enum('active_size' = 1, 'active_count' = 2, 'total_size' = 3, 'total_count' = 4, 'overhead' = 5),
    peak_sequence AggregateFunction(argMax, UInt64, Tuple(Int64, UInt64))
)
ENGINE = AggregatingMergeTree
ORDER BY (process_id, value_type);

CREATE MATERIALIZED VIEW IF NOT EXISTS memory_peaks_mv TO memory_peaks AS
SELECT
    process_id,
    value_type,
    argMaxState(snapshot_sequence, (total_value, snapshot_sequence)) AS peak_sequence
FROM timeseries
WHERE label_id == 0 -- root node
GROUP BY (process_id, value_type);

CREATE TABLE IF NOT EXISTS stacktraces
(
-- Process selectors
    process_id Int32, -- fkey on postgres processes

-- Stacktrace
    leaf_node_id UInt32,
    path Array(UInt32), -- label_id, from root to leaf node included
)
ENGINE = MergeTree()
ORDER BY (process_id, leaf_node_id);

CREATE TABLE IF NOT EXISTS localized_name
(
-- Process selectors
    process_id Int32, -- fkey on postgres processes

-- Labels data
    label_id UInt32,

    label String,
    location String,
    library String,
    frame_offset UInt64, -- for debugging purpose
)
ENGINE = MergeTree()
ORDER BY (process_id, label_id);
