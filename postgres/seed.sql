-- The test rows in smart_sailing_coach_DB_V2.backup (sample data only).
INSERT INTO users (user_id, full_name, email, role, created_at) VALUES
  (2, 'Alana', 'alana@example.com', 'sailor', '2026-11-30 23:21:40.678051'),
  (3, 'Ger', 'ger@example.com', 'sailor', '2026-11-30 23:21:40.678051');
INSERT INTO boats (boat_id, boat_name, boat_class, owner_user_id) VALUES (2, 'Test Boat', 'Dinghy', 2);
INSERT INTO devices (device_id, device_name, boat_id, status) VALUES (2, 'Sailing Coach Device', 2, 'active');
INSERT INTO sessions (session_id, user_id, boat_id, device_id, started_at, ended_at) VALUES
  (26116, 2, 2, 2, '2026-12-01 00:19:56.745885', '2026-12-01 00:30:55.006717');
INSERT INTO session_summaries (summary_id, session_id, user_id, recorded_at, avg_speed_knots, top_speed_knots,
  avg_wind_angle_deg, avg_boom_angle_deg, avg_heading_deg, avg_heel_deg, avg_pitch_deg) VALUES
  (1, 26116, 2, '2026-12-01 00:46:09.76723', 5.2, 8.5, 42, 35, 145, 12.4, 3.1);
SELECT setval('users_user_id_seq', 3); SELECT setval('boats_boat_id_seq', 2);
SELECT setval('devices_device_id_seq', 2); SELECT setval('sessions_session_id_seq', 26116);
SELECT setval('session_summaries_summary_id_seq', 1);
