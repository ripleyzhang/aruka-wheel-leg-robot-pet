-- Cover the two reminder foreign keys identified by the Supabase advisor.
create index task_reminders_command_device on public.task_reminders (command_id, device_id) where command_id is not null;
create index task_reminders_device on public.task_reminders (device_id);
