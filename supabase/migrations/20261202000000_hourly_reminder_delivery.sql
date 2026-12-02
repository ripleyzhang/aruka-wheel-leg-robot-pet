alter table public.robot_commands add column playback_granted_at timestamptz;

-- Retire pre-cutover commands, whose playback history cannot be reconstructed.
update public.robot_commands set status='expired'
  where command_type='TASK_REMINDER' and status in ('pending','acknowledged');
update public.task_reminders r set status='expired'
  where r.status='dispatched' and exists (
    select 1 from public.robot_commands c where c.id=r.command_id and c.status='expired');

create or replace function public.sync_task_reminders() returns trigger language plpgsql security invoker set search_path = '' as $$
declare device record;
begin
  if tg_op = 'UPDATE' and old.reminder_time is not distinct from new.reminder_time
     and old.deleted_at is not distinct from new.deleted_at
     and not (old.status is distinct from new.status and new.status='completed') then return new; end if;
  if tg_op = 'UPDATE' or tg_op = 'DELETE' then
    update public.robot_commands c set status='cancelled'
      from public.task_reminders r
      where r.task_id=old.id and r.command_id=c.id and r.status in ('pending','dispatched')
        and c.status in ('pending','acknowledged') and c.playback_granted_at is null;
    update public.task_reminders set status='cancelled'
      where task_id=old.id and status in ('pending','dispatched');
  end if;
  if tg_op <> 'DELETE' and new.reminder_time is not null and new.status <> 'completed' and new.deleted_at is null then
    for device in select id from public.robot_devices where revoked_at is null loop
      insert into public.task_reminders(task_id,device_id,scheduled_at)
      values(new.id,device.id,new.reminder_time)
      on conflict do nothing;
    end loop;
  end if;
  if tg_op = 'DELETE' then return old; end if;
  return new;
end $$;
create or replace function public.materialize_due_reminders(p_device_id uuid)
returns setof public.robot_commands language plpgsql security invoker set search_path = '' as $$
declare r public.task_reminders; c public.robot_commands;
begin
  update public.robot_commands set status='expired'
    where device_id=p_device_id and command_type='TASK_REMINDER'
      and status in ('pending','acknowledged') and playback_granted_at is null
      and expires_at <= now();
  update public.task_reminders r set status='expired'
    where r.device_id=p_device_id and (
      (r.status='pending' and (r.scheduled_at + interval '1 hour' <= now()
        or r.scheduled_at <> date_trunc('hour',r.scheduled_at,'UTC')))
      or (r.status='dispatched' and exists (
        select 1 from public.robot_commands c where c.id=r.command_id and c.status='expired')));
  for r in select * from public.task_reminders where device_id=p_device_id and status='pending'
    and scheduled_at <= now() and scheduled_at + interval '1 hour' > now()
    order by scheduled_at,id limit 1 for update skip locked loop
    if not exists(select 1 from public.tasks t where t.id=r.task_id and t.deleted_at is null
      and t.status = 'pending' and t.reminder_time=r.scheduled_at)
      or exists (select 1 from public.task_reminders prior
        join public.robot_commands c on c.id=prior.command_id
        where prior.task_id=r.task_id and prior.device_id=r.device_id
          and prior.scheduled_at=r.scheduled_at and c.playback_granted_at is not null) then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    if r.scheduled_at + interval '1 hour' <= now() then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
    values(r.device_id,'TASK_REMINDER',jsonb_build_object('task_id',r.task_id),r.scheduled_at + interval '1 hour','reminder:'||r.id)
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

create or replace function public.finish_robot_command(p_command_id uuid,p_device_id uuid,p_status public.robot_command_status,p_result jsonb)
returns public.robot_commands language plpgsql security invoker set search_path = '' as $$
declare c public.robot_commands;
begin
  if p_status not in ('executed','failed') then raise exception 'Invalid command result state' using errcode='22023'; end if;
  select * into c from public.robot_commands where id=p_command_id and device_id=p_device_id for update;
  if not found then raise exception 'Command not found' using errcode='P0002'; end if;
  if c.playback_granted_at is null and c.expires_at is not null and c.expires_at <= now() and c.status in ('pending','acknowledged') then
    update public.robot_commands set status='expired' where id=c.id returning * into c;
    return c;
  end if;
  if c.status in ('executed','failed') then
    if c.status=p_status and c.result=p_result then return c; end if;
    raise exception 'Command already finished' using errcode='22023';
  end if;
  if c.status <> 'acknowledged' or (c.command_type='TASK_REMINDER' and c.playback_granted_at is null) then raise exception 'Command must be acknowledged first' using errcode='22023'; end if;
  update public.robot_commands set status=p_status,result=p_result,executed_at=now() where id=c.id returning * into c;
  if c.command_type='TASK_REMINDER' then
    update public.task_reminders set status=case when p_status='executed' then 'delivered'::public.task_reminder_status else 'failed'::public.task_reminder_status end,
      delivered_at=case when p_status='executed' then now() else null end where command_id=c.id;
  end if;
  return c;
end $$;

-- Take the task lock first, matching the task edit/cancel trigger.
create function public.grant_reminder_playback(p_device_id uuid,p_command_id uuid)
returns boolean language plpgsql security invoker set search_path = '' as $$
declare r public.task_reminders; t public.tasks;
begin
  select * into r from public.task_reminders
    where command_id=p_command_id and device_id=p_device_id;
  if not found then return false; end if;
  select * into t from public.tasks where id=r.task_id for update;
  if not found or t.deleted_at is not null or t.status <> 'pending'
     or t.reminder_time is distinct from r.scheduled_at
     or exists (select 1 from public.task_reminders prior
       join public.robot_commands c on c.id=prior.command_id
       where prior.task_id=r.task_id and prior.device_id=r.device_id
         and prior.scheduled_at=r.scheduled_at and c.playback_granted_at is not null)
  then
    update public.robot_commands set status='cancelled'
      where id=p_command_id and device_id=p_device_id
        and status='acknowledged' and playback_granted_at is null;
    return false;
  end if;
  update public.robot_commands set playback_granted_at=clock_timestamp()
    where id=p_command_id and device_id=p_device_id and command_type='TASK_REMINDER'
      and status='acknowledged' and playback_granted_at is null
      and expires_at > clock_timestamp() and r.scheduled_at <= clock_timestamp();
  return found;
end $$;

revoke all on function public.grant_reminder_playback(uuid,uuid) from public,anon,authenticated;
grant execute on function public.grant_reminder_playback(uuid,uuid) to service_role;
