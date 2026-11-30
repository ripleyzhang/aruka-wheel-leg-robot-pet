-- Aruka V1: public website, shared demo workspace; only service_role accesses the Data API.
create type public.task_category as enum ('coursework', 'work', 'daily_life');
create type public.task_status as enum ('pending', 'in_progress', 'completed');
create type public.reward_status as enum ('available', 'redeemed');
create type public.reward_transaction_type as enum ('task_completed', 'reward_redeemed');
create type public.robot_log_level as enum ('DEBUG', 'INFO', 'WARN', 'ERROR');
create type public.robot_command_status as enum ('pending', 'acknowledged', 'executed', 'failed', 'expired', 'cancelled');
create type public.task_reminder_status as enum ('pending', 'dispatched', 'delivered', 'failed', 'expired', 'cancelled');

create table public.tasks (
  id uuid primary key default gen_random_uuid(),
  title text not null check (length(btrim(title)) > 0),
  category public.task_category not null,
  due_date date,
  scheduled_date date,
  reward_points integer not null default 0 check (reward_points >= 0),
  reminder_time timestamptz,
  sort_order integer not null check (sort_order >= 0),
  status public.task_status not null default 'pending',
  created_at timestamptz not null default now(),
  updated_at timestamptz not null default now(),
  completed_at timestamptz,
  deleted_at timestamptz,
  constraint task_completion_consistent check ((status = 'completed') = (completed_at is not null))
);
create unique index one_active_task on public.tasks ((true)) where status = 'in_progress' and deleted_at is null;
create index tasks_manual_order on public.tasks (category, sort_order, id) where deleted_at is null;
create index tasks_status on public.tasks (status, id) where deleted_at is null;
create index tasks_due on public.tasks (due_date) where deleted_at is null and due_date is not null;
create index tasks_scheduled on public.tasks (scheduled_date) where deleted_at is null and scheduled_date is not null;
create index tasks_reminder_time on public.tasks (reminder_time) where deleted_at is null and status <> 'completed' and reminder_time is not null;

create table public.rewards (
  id uuid primary key default gen_random_uuid(),
  title text not null check (length(btrim(title)) > 0),
  points_cost integer not null check (points_cost > 0),
  status public.reward_status not null default 'available',
  sort_order integer not null check (sort_order >= 0),
  created_at timestamptz not null default now(),
  updated_at timestamptz not null default now(),
  redeemed_at timestamptz,
  deleted_at timestamptz,
  constraint reward_redemption_consistent check ((status = 'redeemed') = (redeemed_at is not null))
);
create index rewards_order on public.rewards (sort_order, id) where deleted_at is null;

create table public.reward_transactions (
  id uuid primary key default gen_random_uuid(),
  transaction_type public.reward_transaction_type not null,
  amount integer not null,
  task_id uuid references public.tasks(id),
  reward_id uuid references public.rewards(id),
  created_at timestamptz not null default now(),
  constraint ledger_reference_and_sign check (
    (transaction_type = 'task_completed' and amount > 0 and task_id is not null and reward_id is null)
    or (transaction_type = 'reward_redeemed' and amount < 0 and reward_id is not null and task_id is null)
  )
);
create unique index one_completion_entry on public.reward_transactions (task_id) where task_id is not null;
create unique index one_redemption_entry on public.reward_transactions (reward_id) where reward_id is not null;

create table public.robot_devices (
  id uuid primary key default gen_random_uuid(),
  device_name text not null check (length(btrim(device_name)) > 0),
  device_token_hash text,
  last_seen_at timestamptz,
  created_at timestamptz not null default now()
);

create table public.robot_telemetry (
  id bigint generated always as identity primary key,
  device_id uuid not null references public.robot_devices(id),
  recorded_at timestamptz not null,
  received_at timestamptz not null default now(),
  temperature_c real check (temperature_c is null or temperature_c::text not in ('NaN', 'Infinity', '-Infinity')),
  humidity_percent real check (humidity_percent is null or (humidity_percent::text not in ('NaN', 'Infinity', '-Infinity') and humidity_percent between 0 and 100)),
  distance_mm integer check (distance_mm is null or distance_mm >= 0),
  wifi_ip inet,
  unique (device_id, recorded_at)
);
create index telemetry_history on public.robot_telemetry (device_id, recorded_at desc);

create table public.robot_events (
  id uuid primary key default gen_random_uuid(),
  device_id uuid not null references public.robot_devices(id),
  "timestamp" timestamptz not null,
  received_at timestamptz not null default now(),
  level public.robot_log_level not null,
  module text not null check (length(btrim(module)) > 0),
  event_type text not null check (length(btrim(event_type)) > 0),
  message text not null check (length(btrim(message)) > 0),
  metadata jsonb check (metadata is null or jsonb_typeof(metadata) = 'object')
);
create index events_latest on public.robot_events (device_id, "timestamp" desc);
create index events_level_time on public.robot_events (level, "timestamp" desc);
create index events_module_time on public.robot_events (module, "timestamp" desc);

create table public.robot_commands (
  id uuid primary key default gen_random_uuid(),
  device_id uuid not null references public.robot_devices(id),
  command_type text not null check (length(btrim(command_type)) > 0),
  payload jsonb not null default '{}'::jsonb check (jsonb_typeof(payload) = 'object'),
  status public.robot_command_status not null default 'pending',
  created_at timestamptz not null default now(),
  expires_at timestamptz,
  acknowledged_at timestamptz,
  executed_at timestamptz,
  result jsonb check (result is null or jsonb_typeof(result) = 'object'),
  constraint command_time_order check (
    (expires_at is null or expires_at > created_at)
    and (acknowledged_at is null or acknowledged_at >= created_at)
    and (executed_at is null or executed_at >= coalesce(acknowledged_at, created_at))
    and (status <> 'acknowledged' or acknowledged_at is not null)
    and (status <> 'executed' or executed_at is not null)
  ),
  unique (id, device_id)
);
create index commands_pending on public.robot_commands (device_id, created_at) where status = 'pending';

create table public.task_reminders (
  id uuid primary key default gen_random_uuid(),
  task_id uuid not null references public.tasks(id),
  device_id uuid not null references public.robot_devices(id),
  scheduled_at timestamptz not null,
  status public.task_reminder_status not null default 'pending',
  command_id uuid,
  delivered_at timestamptz,
  created_at timestamptz not null default now(),
  constraint reminder_command_same_device foreign key (command_id, device_id) references public.robot_commands(id, device_id),
  constraint reminder_delivery_time check ((status = 'delivered') = (delivered_at is not null))
);
create unique index one_active_reminder on public.task_reminders (task_id, device_id) where status in ('pending', 'dispatched');
create index reminders_due on public.task_reminders (scheduled_at, id) where status = 'pending';

-- App callbacks are allowed to change controlled fields only while one of the RPCs runs.
create function public.aruka_guard_task() returns trigger language plpgsql set search_path = '' as $$
begin
  if tg_op = 'INSERT' and (new.status = 'completed' or new.completed_at is not null) then
    raise exception 'Complete tasks using complete_task';
  end if;
  if tg_op = 'UPDATE' then
    if old.status = 'completed' and (new.status is distinct from old.status or new.completed_at is distinct from old.completed_at or new.reward_points is distinct from old.reward_points) then
      raise exception 'Completed task is immutable';
    end if;
    if (new.status = 'completed' or new.completed_at is not null) and old.status <> 'completed'
      and current_setting('aruka.ledger_operation', true) is distinct from 'on' then
      raise exception 'Complete tasks using complete_task';
    end if;
  end if;
  new.updated_at := now();
  return new;
end $$;
create trigger guard_task before insert or update on public.tasks for each row execute function public.aruka_guard_task();

create function public.aruka_guard_reward() returns trigger language plpgsql set search_path = '' as $$
begin
  if tg_op = 'INSERT' and (new.status = 'redeemed' or new.redeemed_at is not null) then
    raise exception 'Redeem rewards using redeem_reward';
  end if;
  if tg_op = 'UPDATE' then
    if old.status = 'redeemed' and (new.status is distinct from old.status or new.redeemed_at is distinct from old.redeemed_at or new.points_cost is distinct from old.points_cost) then
      raise exception 'Redeemed reward is immutable';
    end if;
    if (new.status = 'redeemed' or new.redeemed_at is not null) and old.status <> 'redeemed'
      and current_setting('aruka.ledger_operation', true) is distinct from 'on' then
      raise exception 'Redeem rewards using redeem_reward';
    end if;
  end if;
  new.updated_at := now();
  return new;
end $$;
create trigger guard_reward before insert or update on public.rewards for each row execute function public.aruka_guard_reward();

create function public.aruka_guard_ledger() returns trigger language plpgsql set search_path = '' as $$
begin
  if tg_op <> 'INSERT' then raise exception 'Points ledger is append-only'; end if;
  if current_setting('aruka.ledger_operation', true) is distinct from 'on' then
    raise exception 'Points ledger requires an authorized operation';
  end if;
  return new;
end $$;
create trigger guard_ledger before insert or update or delete on public.reward_transactions for each row execute function public.aruka_guard_ledger();

-- Every mutation acquires the same transaction advisory lock before row locks.
-- It serializes active-task changes and every balance change; unique indexes are a backup.
create function public.get_points_balance() returns bigint language sql stable security invoker set search_path = '' as $$
  select coalesce(sum(amount), 0)::bigint from public.reward_transactions
$$;

create function public.start_task(task_id uuid) returns public.tasks language plpgsql security invoker set search_path = '' as $$
declare selected public.tasks;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into selected from public.tasks where id = task_id for update;
  if not found or selected.deleted_at is not null or selected.status = 'completed' then
    raise exception 'Task unavailable for start';
  end if;
  update public.tasks set status = 'pending' where status = 'in_progress' and deleted_at is null and id <> task_id;
  update public.tasks set status = 'in_progress' where id = task_id returning * into selected;
  return selected;
end $$;

create function public.complete_task(task_id uuid) returns jsonb language plpgsql security invoker set search_path = '' as $$
declare selected public.tasks; balance bigint;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into selected from public.tasks where id = task_id for update;
  if not found or selected.deleted_at is not null then raise exception 'Task unavailable for completion'; end if;
  if selected.status <> 'completed' then
    perform pg_catalog.set_config('aruka.ledger_operation', 'on', true);
    update public.tasks set status = 'completed', completed_at = now() where id = task_id returning * into selected;
    if selected.reward_points > 0 then
      insert into public.reward_transactions (transaction_type, amount, task_id)
      values ('task_completed', selected.reward_points, task_id);
    end if;
    perform pg_catalog.set_config('aruka.ledger_operation', 'off', true);
    update public.task_reminders set status = 'cancelled' where task_reminders.task_id = selected.id and status = 'pending';
  end if;
  select public.get_points_balance() into balance;
  return pg_catalog.jsonb_build_object('task', to_jsonb(selected), 'points_balance', balance);
end $$;

create function public.redeem_reward(reward_id uuid) returns jsonb language plpgsql security invoker set search_path = '' as $$
declare selected public.rewards; balance bigint;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into selected from public.rewards where id = reward_id for update;
  if not found or selected.deleted_at is not null then raise exception 'Reward unavailable for redemption'; end if;
  select public.get_points_balance() into balance;
  if selected.status <> 'redeemed' then
    if balance < selected.points_cost then raise exception 'Insufficient points'; end if;
    perform pg_catalog.set_config('aruka.ledger_operation', 'on', true);
    insert into public.reward_transactions (transaction_type, amount, reward_id)
      values ('reward_redeemed', -selected.points_cost, reward_id);
    update public.rewards set status = 'redeemed', redeemed_at = now() where id = reward_id returning * into selected;
    perform pg_catalog.set_config('aruka.ledger_operation', 'off', true);
    balance := balance - selected.points_cost;
  end if;
  return pg_catalog.jsonb_build_object('reward', to_jsonb(selected), 'points_balance', balance);
end $$;

alter table public.tasks enable row level security;
alter table public.rewards enable row level security;
alter table public.reward_transactions enable row level security;
alter table public.robot_devices enable row level security;
alter table public.robot_telemetry enable row level security;
alter table public.robot_events enable row level security;
alter table public.robot_commands enable row level security;
alter table public.task_reminders enable row level security;
-- No anon/authenticated policies. Service role bypasses RLS by Supabase design.
revoke all on public.tasks, public.rewards, public.reward_transactions, public.robot_devices,
  public.robot_telemetry, public.robot_events, public.robot_commands, public.task_reminders from public, anon, authenticated;
grant select, insert, update, delete on public.tasks, public.rewards, public.robot_devices,
  public.robot_telemetry, public.robot_events, public.robot_commands, public.task_reminders to service_role;
grant select, insert on public.reward_transactions to service_role;
revoke all on sequence public.robot_telemetry_id_seq from public, anon, authenticated;
grant usage on sequence public.robot_telemetry_id_seq to service_role;
revoke all on function public.get_points_balance(), public.start_task(uuid), public.complete_task(uuid), public.redeem_reward(uuid),
  public.aruka_guard_task(), public.aruka_guard_reward(), public.aruka_guard_ledger() from public, anon, authenticated;
grant execute on function public.get_points_balance(), public.start_task(uuid), public.complete_task(uuid), public.redeem_reward(uuid) to service_role;
