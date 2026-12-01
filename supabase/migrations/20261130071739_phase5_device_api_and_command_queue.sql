-- Phase 5: authenticated device ingestion, durable commands, and reminder delivery.
alter table public.robot_devices
  add column revoked_at timestamptz,
  add constraint device_token_hash_format check (device_token_hash is null or device_token_hash ~ '^[0-9a-f]{64}$');
create unique index robot_devices_token_hash_unique on public.robot_devices(device_token_hash) where device_token_hash is not null;

create function public.sync_device_reminders() returns trigger language plpgsql security invoker set search_path = '' as $$
begin
  if tg_op='UPDATE' and old.revoked_at is not distinct from new.revoked_at then return new; end if;
  if tg_op='UPDATE' and new.revoked_at is not null then
    update public.robot_commands set status='cancelled' where device_id=new.id and status in ('pending','acknowledged');
    update public.task_reminders set status='cancelled' where device_id=new.id and status in ('pending','dispatched');
  elsif new.revoked_at is null then
    insert into public.task_reminders(task_id,device_id,scheduled_at)
      select id,new.id,reminder_time from public.tasks
      where reminder_time is not null and status <> 'completed' and deleted_at is null
      on conflict do nothing;
  end if;
  return new;
end $$;
create trigger robot_devices_sync_reminders after insert or update of revoked_at on public.robot_devices
for each row execute function public.sync_device_reminders();

alter table public.robot_events add column client_event_id text;
create unique index robot_events_client_event_unique on public.robot_events(device_id,client_event_id);
alter table public.robot_commands add column idempotency_key text;
create unique index robot_commands_idempotency_unique on public.robot_commands(device_id,idempotency_key);
create index commands_recoverable on public.robot_commands(device_id,created_at) where status in ('pending','acknowledged');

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
        and c.status in ('pending','acknowledged');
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
create trigger tasks_sync_reminders after insert or update or delete on public.tasks
for each row execute function public.sync_task_reminders();

create function public.materialize_due_reminders(p_device_id uuid)
returns setof public.robot_commands language plpgsql security invoker set search_path = '' as $$
declare r public.task_reminders; c public.robot_commands;
begin
  for r in select * from public.task_reminders where device_id=p_device_id and status='pending'
    and scheduled_at <= now() order by scheduled_at,id for update skip locked loop
    if not exists(select 1 from public.tasks t where t.id=r.task_id and t.deleted_at is null
      and t.status <> 'completed' and t.reminder_time=r.scheduled_at) then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    if r.scheduled_at + interval '1 day' <= now() then
      update public.task_reminders set status='expired' where id=r.id;
      continue;
    end if;
    insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
    values(r.device_id,'TASK_REMINDER',jsonb_build_object('task_id',r.task_id),r.scheduled_at + interval '1 day','reminder:'||r.id)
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

create function public.start_task_with_feedback(p_task_id uuid) returns public.tasks
language plpgsql security invoker set search_path = '' as $$
declare t public.tasks; d uuid;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  t := public.start_task(p_task_id);
  select id into d from public.robot_devices where revoked_at is null order by created_at,id limit 1;
  if d is not null then
    insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
    values(d,'TASK_STARTED',jsonb_build_object('task_id',t.id,'title',t.title),now()+interval '1 day','task-started:'||t.id)
    on conflict(device_id,idempotency_key) do nothing;
  end if;
  return t;
end $$;

create function public.complete_task_with_feedback(p_task_id uuid) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare was_complete boolean; result jsonb; d uuid; t jsonb;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select status='completed' into was_complete from public.tasks where id=p_task_id;
  result := public.complete_task(p_task_id);
  if not coalesce(was_complete,false) then
    select id into d from public.robot_devices where revoked_at is null order by created_at,id limit 1;
    t := result->'task';
    if d is not null then
      insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
      values(d,'TASK_COMPLETED',jsonb_build_object('task_id',p_task_id,'title',t->>'title'),now()+interval '1 day','task-completed:'||p_task_id)
      on conflict(device_id,idempotency_key) do nothing;
    end if;
  end if;
  return result;
end $$;

create function public.redeem_reward_with_feedback(p_reward_id uuid) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare was_redeemed boolean; result jsonb; d uuid; r jsonb;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select status='redeemed' into was_redeemed from public.rewards where id=p_reward_id;
  result := public.redeem_reward(p_reward_id);
  if not coalesce(was_redeemed,false) then
    select id into d from public.robot_devices where revoked_at is null order by created_at,id limit 1;
    r := result->'reward';
    if d is not null then
      insert into public.robot_commands(device_id,command_type,payload,expires_at,idempotency_key)
      values(d,'WISH_GRANTED',jsonb_build_object('reward_id',p_reward_id,'title',r->>'title'),now()+interval '1 day','wish-granted:'||p_reward_id)
      on conflict(device_id,idempotency_key) do nothing;
    end if;
  end if;
  return result;
end $$;

create function public.ack_robot_command(p_command_id uuid,p_device_id uuid) returns public.robot_commands
language plpgsql security invoker set search_path = '' as $$
declare c public.robot_commands;
begin
  select * into c from public.robot_commands where id=p_command_id and device_id=p_device_id for update;
  if not found then raise exception 'Command not found' using errcode='P0002'; end if;
  if c.expires_at is not null and c.expires_at <= now() and c.status in ('pending','acknowledged') then
    update public.robot_commands set status='expired' where id=c.id returning * into c;
    return c;
  end if;
  if c.status='pending' then update public.robot_commands set status='acknowledged',acknowledged_at=now() where id=c.id returning * into c;
  elsif c.status not in ('acknowledged','executed','failed') then raise exception 'Invalid command state' using errcode='22023'; end if;
  return c;
end $$;

create function public.finish_robot_command(p_command_id uuid,p_device_id uuid,p_status public.robot_command_status,p_result jsonb)
returns public.robot_commands language plpgsql security invoker set search_path = '' as $$
declare c public.robot_commands;
begin
  if p_status not in ('executed','failed') then raise exception 'Invalid command result state' using errcode='22023'; end if;
  select * into c from public.robot_commands where id=p_command_id and device_id=p_device_id for update;
  if not found then raise exception 'Command not found' using errcode='P0002'; end if;
  if c.expires_at is not null and c.expires_at <= now() and c.status in ('pending','acknowledged') then
    update public.robot_commands set status='expired' where id=c.id returning * into c;
    return c;
  end if;
  if c.status in ('executed','failed') then
    if c.status=p_status and c.result=p_result then return c; end if;
    raise exception 'Command already finished' using errcode='22023';
  end if;
  if c.status <> 'acknowledged' then raise exception 'Command must be acknowledged first' using errcode='22023'; end if;
  update public.robot_commands set status=p_status,result=p_result,executed_at=now() where id=c.id returning * into c;
  if c.command_type='TASK_REMINDER' then
    update public.task_reminders set status=case when p_status='executed' then 'delivered'::public.task_reminder_status else 'failed'::public.task_reminder_status end,
      delivered_at=case when p_status='executed' then now() else null end where command_id=c.id and status='dispatched';
  end if;
  return c;
end $$;

revoke all on function public.sync_task_reminders(),public.sync_device_reminders(),public.materialize_due_reminders(uuid),
 public.start_task_with_feedback(uuid),public.complete_task_with_feedback(uuid),public.redeem_reward_with_feedback(uuid),
 public.ack_robot_command(uuid,uuid),public.finish_robot_command(uuid,uuid,public.robot_command_status,jsonb)
 from public,anon,authenticated;
grant execute on function public.materialize_due_reminders(uuid),public.start_task_with_feedback(uuid),
 public.complete_task_with_feedback(uuid),public.redeem_reward_with_feedback(uuid),
 public.ack_robot_command(uuid,uuid),public.finish_robot_command(uuid,uuid,public.robot_command_status,jsonb)
 to service_role;
