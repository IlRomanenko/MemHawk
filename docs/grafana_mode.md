# Grafana integration

MemHawk writes aggregated data without a symbolification step as protobufs. Such output is enabled if option `memhawk.writers.proto_writer.enabled` is set to `true`; right now it's **enabled** by default.

The `symbolizer` reads that file, resolves the addresses to functions and source lines, and writes the result into ClickHouse; Grafana reads ClickHouse. The file format is described in the last paragraph.

## Usage

### Step 1: Download the latest release or build MemHawk

Download the latest release (can be acquired from the GitHub release page) and unpack it. Alternatively, build MemHawk locally and install artifacts into the necessary directory.

### Step 2: Start Grafana, ClickHouse and PostgreSQL

Start containers by running `docker compose up -d` inside the `monitoring` folder of the installation. The stack is PostgreSQL 18, ClickHouse 26.11 and Grafana 13.3.3. The Grafana image is built at the first start and downloads its plugins then; behind a proxy, set `HTTP_PROXY` and `HTTPS_PROXY` in the `.env` file of the same folder. The ports are published on `127.0.0.1` only.

**Cheatsheet:**

* `docker compose up` - start with capturing stdout of containers
* `docker compose up -d` - start as daemon
* `docker compose down` - stop containers
* `docker compose down -v` - stop containers and remove all volumes (aka data)

### Step 3: Run application under profiler

* Using LD_PRELOAD

```bash
LD_PRELOAD=./memhawk/lib/libmemhawk.so <your_application>
```

* Using patchelf for binaries with suid/sgid bit

```bash
patchelf --add-needed ./memhawk/lib/libmemhawk.so <your_application>
<your_application> <your app args>
```

### Step 4: Symbolize the profile

```bash
./memhawk/bin/symbolizer processor -f memhawk_<process_name>_<process_pid>_protobuf.binpb --watch
```

### Step 5: Inspect the memory profile

Open <http://localhost:3000>, user `admin`, password `admin`, and choose the process.

## The dashboard

Five variables sit above the charts.

* **Process name** and **Start time and PID** choose the capture. The start time is printed in UTC.
* **Rank functions by** orders the functions of the row "Top functions and memory growth": by growth, live bytes, allocated bytes or allocations.
* **Function allocation scope** makes the charts of one function count its direct allocations (`Self`) or those of everything it calls (`Inclusive`). The totals of different functions overlap when `Inclusive` is chosen: do not add them up.
* **Flamegraph nodes count** limits the number of nodes shown in each flame graph (default 1,000).

**Show full capture** sets the time range to the first and the last snapshot of the capture, with a padding of one twentieth of its length on each side (at least one second per side). The button names that range in UTC; the axes show the time zone of the browser.

The dashboard opens with the last 24 hours. A capture older than that shows empty charts until **Show full capture** is clicked.

| Row | What it shows |
|---|---|
| Overview | The tracking mode (exact or sampled), the rows of the capture's tables, and live bytes, peak, bytes allocated and elapsed time of the selected range |
| Memory peak | A flame graph and the functions at the peak live size |
| Live memory and allocation count | Live requested bytes and active allocations over time |
| Allocation activity | Allocated and freed bytes per second, allocations and frees per second, the growth of live memory and the mean allocation size |
| Inspect change in memory consumption, Inspect change in active allocations | Flame graphs of what grew and what shrank in the selected range, by stack |
| Top functions and memory growth | The functions ranked by the chosen measure, with their balances |
| Allocation activity by function | Rates of the chosen functions: allocations and releases, bytes, the net change of live memory and mean sizes |
| Allocation and release hot spots | Flame graphs of the allocation traffic of the selected range |
| State at selected end time | Flame graphs of the live memory at the end of the range |
| Cumulative allocations (all time) | Flame graphs of everything allocated during the capture |
| Profiler overhead | The memory of MemHawk itself, allocation metadata and alignment |

## File format

Protobuf messages are defined in [snapshot.proto](../source/proto/snapshot.proto).

```text
<binpb> ::= <header> <snapshots>
<snapshots> ::= <snapshot> | <snapshot> <snapshots>
<header> ::= <record(ProcessInfo)>
<snapshot> ::= <record(Snapshot)>

<record(Msg)> ::= <zstd_compressed_size(Msg)> <zstd_compressed_payload(Msg)>
<zstd_compressed_size> ::= 8 bytes (big-endian uint64); size of zstd compressed payload
<zstd_compressed_payload> ::= serialized protobuf message after zstd compression 
```

To read the file, first read 8 bytes to get the compressed size, then read that many bytes, decompress with zstd, and parse as a corresponding protobuf message.
The first message is ProcessInfo, followed by a sequence of Snapshot messages. `ProcessInfo.formatVersion` is 1, and every snapshot carries a `sequenceId` that starts at 1.
