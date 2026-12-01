-- Smart Sailing Coach database (Postgres on each Pi), version 3.
-- Based on smart_sailing_coach_DB_V2.backup, changed so it links up with the
-- main Node-RED flow (see README.md, "Changes from V2"):
--   - devices are named by the kit's DEVICE_ID ('unit01', 'unit02', ...)
--   - sessions are named by the main flow's session ID ('unit01_20261201_101500'),
--     the same ID that tags the session's data in InfluxDB
--   - a session has no sailor until the sailor list exists (user_id may be NULL)
--   - session_summaries also has duration_s, distance_nm and max_heel_deg
--   - start_session() and end_session() do the writes, so Node-RED sends one call
-- All times are UTC.
--
-- Create the database first:  CREATE DATABASE smart_sailing_coach;
-- Then run this file in it (pgAdmin Query Tool, or psql -d smart_sailing_coach -f schema.sql).

CREATE FUNCTION public.prevent_boat_id_change() RETURNS trigger
    LANGUAGE plpgsql
    AS $$
BEGIN
    IF NEW.boat_id IS DISTINCT FROM OLD.boat_id THEN
        RAISE EXCEPTION 'boat_id is fixed and cannot be changed once set';
    END IF;
    RETURN NEW;
END;
$$;

CREATE TABLE public.users (
    user_id serial PRIMARY KEY,
    full_name character varying(100) NOT NULL,
    email character varying(150) NOT NULL UNIQUE,
    role character varying(20) NOT NULL,
    created_at timestamp without time zone DEFAULT now() NOT NULL,
    CONSTRAINT users_role_check CHECK (role IN ('sailor', 'coach', 'admin'))
);

CREATE TABLE public.boats (
    boat_id serial PRIMARY KEY,
    boat_name character varying(100) NOT NULL,
    boat_class character varying(100),
    owner_user_id integer REFERENCES public.users(user_id)
);

CREATE TABLE public.devices (
    device_id character varying(40) PRIMARY KEY,          -- the kit's DEVICE_ID, e.g. 'unit01'
    device_name character varying(100) NOT NULL,
    boat_id integer REFERENCES public.boats(boat_id),
    status character varying(20) DEFAULT 'active',
    last_seen timestamp without time zone
);

CREATE TABLE public.sessions (
    session_id character varying(64) PRIMARY KEY,        -- e.g. 'unit01_20261201_101500'
    user_id integer REFERENCES public.users(user_id),     -- NULL until a sailor is picked
    boat_id integer REFERENCES public.boats(boat_id),
    device_id character varying(40) REFERENCES public.devices(device_id),
    started_at timestamp without time zone DEFAULT now() NOT NULL,
    ended_at timestamp without time zone,
    session_label character varying(100),
    target_twa_deg double precision,
    twa_tolerance_deg double precision,
    trim_tolerance_deg double precision
);

CREATE TABLE public.session_summaries (
    summary_id serial PRIMARY KEY,
    session_id character varying(64) NOT NULL REFERENCES public.sessions(session_id) ON DELETE CASCADE,
    user_id integer REFERENCES public.users(user_id),
    recorded_at timestamp without time zone DEFAULT now() NOT NULL,
    avg_speed_knots double precision,
    top_speed_knots double precision,
    avg_wind_angle_deg double precision,
    avg_boom_angle_deg double precision,
    avg_heading_deg double precision,
    avg_heel_deg double precision,
    avg_pitch_deg double precision,
    duration_s integer,
    distance_nm double precision,
    max_heel_deg double precision
);

CREATE INDEX idx_users_full_name ON public.users (full_name);
CREATE INDEX idx_boats_boat_name ON public.boats (boat_name);
CREATE INDEX idx_sessions_label ON public.sessions (session_label);
CREATE INDEX idx_sessions_started_at ON public.sessions (started_at DESC);
-- one running session per device, one summary per session
CREATE UNIQUE INDEX one_active_session_per_device ON public.sessions (device_id) WHERE (ended_at IS NULL);
CREATE UNIQUE INDEX one_summary_per_session ON public.session_summaries (session_id);

CREATE TRIGGER trg_lock_session_boat_id BEFORE UPDATE OF boat_id ON public.sessions
    FOR EACH ROW EXECUTE FUNCTION public.prevent_boat_id_change();

CREATE VIEW public.searchable_sessions AS
 SELECT s.session_id,
    s.session_label,
    u.user_id,
    u.full_name AS sailor_name,
    u.role,
    b.boat_name,
    b.boat_class,
    d.device_name,
    s.started_at,
    s.ended_at,
    s.target_twa_deg,
    s.twa_tolerance_deg,
    s.trim_tolerance_deg,
    d.device_id,
    count(ss.summary_id) AS summary_count,
    round((avg(ss.avg_speed_knots))::numeric, 2) AS avg_speed_knots,
    round((max(ss.top_speed_knots))::numeric, 2) AS top_speed_knots,
    round((avg(ss.avg_wind_angle_deg))::numeric, 2) AS avg_wind_angle_deg,
    round((avg(ss.avg_boom_angle_deg))::numeric, 2) AS avg_boom_angle_deg
   FROM public.sessions s
     LEFT JOIN public.users u ON s.user_id = u.user_id
     LEFT JOIN public.boats b ON s.boat_id = b.boat_id
     LEFT JOIN public.devices d ON s.device_id = d.device_id
     LEFT JOIN public.session_summaries ss ON s.session_id = ss.session_id
  GROUP BY s.session_id, d.device_id, s.session_label, u.user_id, u.full_name, u.role, b.boat_name, b.boat_class,
           d.device_name, s.started_at, s.ended_at, s.target_twa_deg, s.twa_tolerance_deg, s.trim_tolerance_deg;

-- ── Writes from the main Node-RED flow ─────────────────────────────
-- Times are passed as epoch milliseconds (JavaScript Date.now()).

-- At START: make sure the device exists, close any session the device left
-- open (power cut), then add the new session. Safe to call twice.
CREATE FUNCTION public.start_session(p_session_id text, p_device_id text, p_user_id integer, p_started_ms bigint)
RETURNS public.sessions LANGUAGE plpgsql AS $$
DECLARE
    t timestamp := to_timestamp(p_started_ms / 1000.0) AT TIME ZONE 'UTC';
    b integer;
    r public.sessions;
BEGIN
    INSERT INTO devices (device_id, device_name) VALUES (p_device_id, p_device_id)
        ON CONFLICT (device_id) DO NOTHING;
    UPDATE devices SET last_seen = now() AT TIME ZONE 'UTC' WHERE device_id = p_device_id
        RETURNING boat_id INTO b;
    UPDATE sessions SET ended_at = t
        WHERE device_id = p_device_id AND ended_at IS NULL AND session_id <> p_session_id;
    INSERT INTO sessions (session_id, user_id, boat_id, device_id, started_at)
        VALUES (p_session_id, p_user_id, b, p_device_id, t)
        ON CONFLICT (session_id) DO NOTHING;
    SELECT * INTO r FROM sessions WHERE session_id = p_session_id;
    RETURN r;
END;
$$;

-- At STOP: end the session (adding it first if START never reached the
-- database) and save its summary. Safe to call twice: the first summary stays.
CREATE FUNCTION public.end_session(
    p_session_id text, p_device_id text, p_user_id integer, p_started_ms bigint, p_ended_ms bigint,
    p_duration_s integer, p_distance_nm double precision,
    p_avg_speed_knots double precision, p_top_speed_knots double precision,
    p_avg_heel_deg double precision, p_max_heel_deg double precision, p_avg_pitch_deg double precision,
    p_avg_heading_deg double precision, p_avg_boom_angle_deg double precision, p_avg_wind_angle_deg double precision)
RETURNS public.session_summaries LANGUAGE plpgsql AS $$
DECLARE
    t timestamp := to_timestamp(p_ended_ms / 1000.0) AT TIME ZONE 'UTC';
    r public.session_summaries;
BEGIN
    PERFORM start_session(p_session_id, p_device_id, p_user_id, p_started_ms);
    UPDATE sessions SET ended_at = t WHERE session_id = p_session_id AND ended_at IS NULL;
    INSERT INTO session_summaries (session_id, user_id, recorded_at, duration_s, distance_nm,
            avg_speed_knots, top_speed_knots, avg_heel_deg, max_heel_deg, avg_pitch_deg,
            avg_heading_deg, avg_boom_angle_deg, avg_wind_angle_deg)
        SELECT session_id, user_id, t, p_duration_s, p_distance_nm,
            p_avg_speed_knots, p_top_speed_knots, p_avg_heel_deg, p_max_heel_deg, p_avg_pitch_deg,
            p_avg_heading_deg, p_avg_boom_angle_deg, p_avg_wind_angle_deg
        FROM sessions WHERE session_id = p_session_id
        ON CONFLICT (session_id) DO NOTHING;
    SELECT * INTO r FROM session_summaries WHERE session_id = p_session_id;
    RETURN r;
END;
$$;
