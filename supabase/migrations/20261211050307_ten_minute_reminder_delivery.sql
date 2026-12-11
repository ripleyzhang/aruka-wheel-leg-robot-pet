-- Align commands already queued by the previous scheduler to the new expiry.
update public.robot_commands command
set expires_at = reminder.scheduled_at + interval '10 minutes'
from public.task_reminders reminder
where reminder.command_id = command.id
  and command.command_type = 'TASK_REMINDER'
  and command.status in ('pending','acknowledged')
  and command.playback_granted_at is null
  and command.expires_at > reminder.scheduled_at + interval '10 minutes';

create or replace function public.materialize_due_reminders(p_device_id uuid)
returns setof public.robot_commands language plpgsql security invoker set search_path = '' as $$
declare r public.task_reminders; c public.robot_commands;
begin
  update public.robot_commands set status='expired'
    where device_id=p_device_id and command_type='TASK_REMINDER'
      and status in ('pending','acknowledged') and playback_granted_at is null
      and expires_at <= now();
  update public.task_reminders expiring_reminder set status='expired'
    where expiring_reminder.device_id=p_device_id and (
      (expiring_reminder.status='pending' and (expiring_reminder.scheduled_at + interval '10 minutes' <= now()
        or expiring_reminder.scheduled_at <> date_bin(interval '10 minutes',expiring_reminder.scheduled_at,timestamptz 'epoch')))
      or (expiring_reminder.status='dispatched' and exists (
        select 1 from public.robot_commands expired_command
        where expired_command.id=expiring_reminder.command_id and expired_command.status='expired')));
  for r in select * from public.task_reminders where device_id=p_device_id and status='pending'
    and scheduled_at <= now() and scheduled_at + interval '10 minutes' > now()
    order by scheduled_at,id limit 1 for update skip locked loop
    if not exists(select 1 from public.tasks t where t.id=r.task_id and t.deleted_at is null
      and t.status = 'pending' and t.reminder_time=r.scheduled_at)
      or exists (select 1 from public.task_reminders prior
        join public.robot_commands previous_command on previous_command.id=prior.command_id
        where prior.task_id=r.task_id and prior.device_id=r.device_id
          and prior.scheduled_at=r.scheduled_at and previous_command.playback_granted_at is not null) then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    if r.scheduled_at + interval '10 minutes' <= now() then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
    values(r.device_id,'TASK_REMINDER',jsonb_build_object('task_id',r.task_id),r.scheduled_at + interval '10 minutes','reminder:'||r.id)
    on conflict(device_id,idempotency_key) do nothing;
    select * into c from public.robot_commands where device_id=r.device_id and idempotency_key='reminder:'||r.id;
    if c.status in ('pending','acknowledged') and c.expires_at <= now() then
      update public.robot_commands set status='expired' where id=c.id returning * into c;
      update public.task_reminders set status='expired',command_id=c.id where id=r.id;
    else
      update public.task_reminders set status='dispatched',command_id=c.id where id=r.id;
      return next c;
    end if;
  end loop;
  return;
end $$;
