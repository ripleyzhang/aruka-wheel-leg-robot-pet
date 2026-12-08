-- Latest authenticated Monitor report per device. Legacy telemetry and events
-- retain their existing schema, grants and history.
alter table public.robot_devices
  add column monitor_snapshot jsonb,
  add column monitor_received_at timestamptz,
  add constraint robot_devices_monitor_snapshot_check check (
    (monitor_snapshot is null and monitor_received_at is null)
    or (monitor_snapshot is not null and monitor_received_at is not null
      and jsonb_typeof(monitor_snapshot) = 'object'
      and octet_length(monitor_snapshot::text) <= 4096)
  );
