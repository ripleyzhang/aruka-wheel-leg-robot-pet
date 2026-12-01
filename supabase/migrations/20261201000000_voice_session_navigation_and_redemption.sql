-- Phase 6E-1-R. Each authenticated voice operation has a stable replay key.
create table if not exists public.voice_redemption_requests (
  device_id uuid not null references public.robot_devices(id) on delete cascade,
  operation_id uuid not null,
  response jsonb not null,
  primary key (device_id, operation_id)
);
alter table public.voice_redemption_requests enable row level security;
revoke all on public.voice_redemption_requests from public, anon, authenticated;
grant select, insert on public.voice_redemption_requests to service_role;

create or replace function public.voice_next_task(
  p_category public.task_category, p_sort_order integer, p_id uuid
) returns jsonb language sql stable security invoker set search_path = '' as $$
  select pg_catalog.jsonb_build_object('id', t.id, 'title', t.title,
    'category', t.category, 'sort_order', t.sort_order, 'status', t.status)
  from public.tasks t
  where t.status = 'pending' and t.deleted_at is null
    and (p_id is null or (t.category, t.sort_order, t.id) > (p_category, p_sort_order, p_id))
  order by t.category, t.sort_order, t.id
  limit 1;
$$;

create or replace function public.voice_redeem_first(p_device_id uuid, p_operation_id uuid)
returns jsonb language plpgsql security invoker set search_path = '' as $$
declare
  saved jsonb;
  selected_id uuid;
  reward jsonb;
  balance bigint;
begin
  -- Same lock used by existing Website task, reward and balance mutations.
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select response into saved from public.voice_redemption_requests
    where device_id = p_device_id and operation_id = p_operation_id;
  if found then return saved; end if;

  balance := public.get_points_balance();
  select id into selected_id from public.rewards
    where status = 'available' and deleted_at is null and points_cost <= balance
    order by sort_order, id limit 1 for update;
  if found then
    saved := public.redeem_reward(selected_id);
    reward := saved->'reward';
    saved := pg_catalog.jsonb_build_object(
      'points_balance', saved->'points_balance',
      'reward', pg_catalog.jsonb_build_object(
        'id', reward->'id', 'title', reward->'title',
        'status', reward->'status', 'sort_order', reward->'sort_order',
        'points_cost', reward->'points_cost'));
  else
    saved := pg_catalog.jsonb_build_object('reward', null, 'points_balance', balance);
  end if;
  insert into public.voice_redemption_requests(device_id, operation_id, response)
    values (p_device_id, p_operation_id, saved);
  return saved;
end;
$$;

revoke all on function public.voice_next_task(public.task_category, integer, uuid),
  public.voice_redeem_first(uuid, uuid) from public, anon, authenticated;
grant execute on function public.voice_next_task(public.task_category, integer, uuid),
  public.voice_redeem_first(uuid, uuid) to service_role;
