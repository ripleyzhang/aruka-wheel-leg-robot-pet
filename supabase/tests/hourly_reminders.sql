-- Run on a disposable database after applying all migrations.
begin;
do $$
declare
  device uuid;
  slot_start timestamptz := date_bin(interval '30 minutes',now(),timestamptz 'epoch');
  first_task uuid;
  second_task uuid;
  old_task uuid;
  future_task uuid;
  first_id uuid;
  next_id uuid;
begin
  insert into public.robot_devices(device_name) values ('M4 SQL fixture') returning id into device;
  insert into public.tasks(title,category,sort_order,reminder_time)
    values ('M4 first','work',0,slot_start) returning id into first_task;
  insert into public.tasks(title,category,sort_order,reminder_time)
    values ('M4 second','work',1,slot_start) returning id into second_task;
  insert into public.tasks(title,category,sort_order,reminder_time)
    values ('M4 expired','work',2,slot_start - interval '30 minutes') returning id into old_task;
  insert into public.tasks(title,category,sort_order,reminder_time)
    values ('M4 future','work',3,slot_start + interval '30 minutes') returning id into future_task;
  select id into strict first_id from public.materialize_due_reminders(device);
  assert exists(select 1 from public.task_reminders where task_id=old_task and device_id=device and status='expired');
  assert exists(select 1 from public.task_reminders where task_id=future_task and device_id=device and status='pending');
  assert (select expires_at from public.robot_commands where id=first_id) = slot_start + interval '30 minutes';
  perform public.ack_robot_command(first_id,device);
  assert public.grant_reminder_playback(device,first_id);
  assert not public.grant_reminder_playback(device,first_id), 'duplicate start';
  select id into strict next_id from public.materialize_due_reminders(device);
  assert next_id <> first_id;
  perform public.ack_robot_command(next_id,device);
  update public.tasks set reminder_time=null
    where id=(select task_id from public.task_reminders where task_reminders.command_id=next_id);
  assert not public.grant_reminder_playback(device,next_id), 'cancelled after receipt';
  update public.robot_commands set expires_at=clock_timestamp()
    where id=first_id and created_at < clock_timestamp();
  perform public.finish_robot_command(first_id,device,'executed','{}');
  perform public.finish_robot_command(first_id,device,'executed','{}');
  assert exists(select 1 from public.task_reminders where task_reminders.command_id=first_id and status='delivered');
end $$;
rollback;
