// InfluxDB task: 10-second summaries of every session, kept forever.
//
// Copies 10 s averages from dinghy_raw (kept 14 days) into dinghy_summary
// (kept forever), so the shape of every session survives after the raw data
// expires. Runs once a minute over the last 2 minutes; re-writing the same
// 10 s window just overwrites the same point, so the overlap is harmless.
//
// To add it: InfluxDB web page (http://<pi>:8087) > Tasks > Create Task >
// New Task, paste this whole file, and save. It runs as your user, which can
// read dinghy_raw and write dinghy_summary.

option task = {name: "dinghy_summary_10s", every: 1m, offset: 15s}

raw = from(bucket: "dinghy_raw")
    |> range(start: -2m)

// Mean of speed, heel, pitch and boom angle per 10 s
raw
    |> filter(fn: (r) =>
        (r._measurement == "performance" and r._field == "speed_kn") or
        (r._measurement == "attitude" and (r._field == "heel_deg" or r._field == "pitch_deg")) or
        (r._measurement == "boom" and r._field == "boom_deg"))
    |> drop(columns: ["source"])
    |> aggregateWindow(every: 10s, fn: mean, createEmpty: false)
    |> set(key: "_measurement", value: "summary_10s")
    |> to(bucket: "dinghy_summary")

// Heading: the last value in each 10 s (a plain mean is wrong across 0/360)
raw
    |> filter(fn: (r) => r._measurement == "attitude" and r._field == "heading_deg")
    |> aggregateWindow(every: 10s, fn: last, createEmpty: false)
    |> set(key: "_measurement", value: "summary_10s")
    |> to(bucket: "dinghy_summary")

// Top speed in each 10 s
raw
    |> filter(fn: (r) => r._measurement == "performance" and r._field == "speed_kn")
    |> drop(columns: ["source"])
    |> aggregateWindow(every: 10s, fn: max, createEmpty: false)
    |> set(key: "_field", value: "max_speed_kn")
    |> set(key: "_measurement", value: "summary_10s")
    |> to(bucket: "dinghy_summary")
