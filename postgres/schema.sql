-- Smart Sailing Coach database (Postgres on each Pi).
-- Readable copy of the schema in smart_sailing_coach_DB_V2.backup (pg_dump custom format).
-- Create the database first:  CREATE DATABASE smart_sailing_coach;
-- Then:  psql -d smart_sailing_coach -f schema.sql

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
    device_id serial PRIMARY KEY,
    device_name character varying(100) NOT NULL,
    boat_id integer REFERENCES public.boats(boat_id),
    status character varying(20) DEFAULT 'active',
    last_seen timestamp without time zone
);

CREATE TABLE public.sessions (
    session_id serial PRIMARY KEY,
    user_id integer NOT NULL REFERENCES public.users(user_id),
    boat_id integer REFERENCES public.boats(boat_id),
    device_id integer REFERENCES public.devices(device_id),
    started_at timestamp without time zone DEFAULT now() NOT NULL,
    ended_at timestamp without time zone,
    session_label character varying(100),
    target_twa_deg double precision,
    twa_tolerance_deg double precision,
    trim_tolerance_deg double precision
);

CREATE TABLE public.session_summaries (
    summary_id serial PRIMARY KEY,
    session_id integer NOT NULL REFERENCES public.sessions(session_id) ON DELETE CASCADE,
    user_id integer NOT NULL REFERENCES public.users(user_id),
    recorded_at timestamp without time zone DEFAULT now() NOT NULL,
    avg_speed_knots double precision,
    top_speed_knots double precision,
    avg_wind_angle_deg double precision,
    avg_boom_angle_deg double precision,
    avg_heading_deg double precision,
    avg_heel_deg double precision,
    avg_pitch_deg double precision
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
    count(ss.summary_id) AS summary_count,
    round((avg(ss.avg_speed_knots))::numeric, 2) AS avg_speed_knots,
    round((max(ss.top_speed_knots))::numeric, 2) AS top_speed_knots,
    round((avg(ss.avg_wind_angle_deg))::numeric, 2) AS avg_wind_angle_deg,
    round((avg(ss.avg_boom_angle_deg))::numeric, 2) AS avg_boom_angle_deg
   FROM public.sessions s
     JOIN public.users u ON s.user_id = u.user_id
     LEFT JOIN public.boats b ON s.boat_id = b.boat_id
     LEFT JOIN public.devices d ON s.device_id = d.device_id
     LEFT JOIN public.session_summaries ss ON s.session_id = ss.session_id
  GROUP BY s.session_id, s.session_label, u.user_id, u.full_name, u.role, b.boat_name, b.boat_class,
           d.device_name, s.started_at, s.ended_at, s.target_twa_deg, s.twa_tolerance_deg, s.trim_tolerance_deg;
