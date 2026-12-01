-- Test rows (sample data only): the V2 backup's sailors and boat, with the
-- device and a finished session renamed to the main flow's IDs.
INSERT INTO users (user_id, full_name, email, role, created_at) VALUES
  (2, 'Alana', 'alana@example.com', 'sailor', '2026-11-30 23:21:40'),
  (3, 'Ger', 'ger@example.com', 'sailor', '2026-11-30 23:21:40');
SELECT setval('users_user_id_seq', 3);
INSERT INTO boats (boat_id, boat_name, boat_class, owner_user_id) VALUES (2, 'Test Boat', 'Dinghy', 2);
SELECT setval('boats_boat_id_seq', 2);
INSERT INTO devices (device_id, device_name, boat_id, status) VALUES ('unit01', 'unit01', 2, 'active');
INSERT INTO sessions (session_id, user_id, boat_id, device_id, started_at, ended_at) VALUES
  ('unit01_20261201_001956', 2, 2, 'unit01', '2026-12-01 00:19:56', '2026-12-01 00:30:55');
INSERT INTO session_summaries (session_id, user_id, recorded_at, duration_s, distance_nm, avg_speed_knots,
  top_speed_knots, avg_heel_deg, max_heel_deg, avg_pitch_deg, avg_heading_deg, avg_boom_angle_deg, avg_wind_angle_deg) VALUES
  ('unit01_20261201_001956', 2, '2026-12-01 00:30:55', 659, 0.95, 5.2, 8.5, 12.4, 24.0, 3.1, 145, 35, 42);
