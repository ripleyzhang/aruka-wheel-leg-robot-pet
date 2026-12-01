-- Keep device task navigation on the existing tasks table query. The voice
-- endpoint no longer depends on a database navigation RPC.
drop function if exists public.voice_next_task(public.task_category, integer, uuid);

-- One receipt per authenticated device operation makes both successful and
-- unavailable redemption outcomes safe to replay.
create table if not exists public.voice_redemption_requests (
  device_id uuid not null references public.robot_devices(id) on delete cascade,
  operation_id uuid not null,
  response jsonb not null,
  primary key (device_id, operation_id)
);
alter table public.voice_redemption_requests enable row level security;
revoke all on public.voice_redemption_requests from public, anon, authenticated;
grant select, insert on public.voice_redemption_requests to service_role;

create or replace function public.voice_redeem_first(p_device_id uuid, p_operation_id uuid)
returns jsonb
language plpgsql
security invoker
set search_path = ''
as $$
declare
  saved jsonb;
  selected_id uuid;
  redemption jsonb;
  reward jsonb;
  balance bigint;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);

  select response into saved
  from public.voice_redemption_requests
  where device_id = p_device_id and operation_id = p_operation_id;
  if found then return saved; end if;

  balance := public.get_points_balance();
  select r.id into selected_id
  from public.rewards as r
  where r.status = 'available'
    and r.deleted_at is null
    and r.points_cost <= balance
    and not exists (
      select 1 from public.reward_transactions as tx
      where tx.reward_id = r.id and tx.transaction_type = 'reward_redeemed'
    )
  order by r.sort_order, r.id
  limit 1;

  if found then
    redemption := public.redeem_reward(selected_id);
    reward := redemption -> 'reward';
    saved := pg_catalog.jsonb_build_object(
      'reward', pg_catalog.jsonb_build_object(
        'id', reward -> 'id',
        'title', reward -> 'title',
        'status', reward -> 'status',
        'sort_order', reward -> 'sort_order',
        'points_cost', reward -> 'points_cost'
      ),
      'points_balance', redemption -> 'points_balance'
    );
  else
    saved := pg_catalog.jsonb_build_object('reward', null, 'points_balance', balance);
  end if;

  insert into public.voice_redemption_requests(device_id, operation_id, response)
  values (p_device_id, p_operation_id, saved);
  return saved;
end;
$$;

revoke all on function public.voice_redeem_first(uuid, uuid) from public, anon, authenticated;
grant execute on function public.voice_redeem_first(uuid, uuid) to service_role;
notify pgrst, 'reload schema';
