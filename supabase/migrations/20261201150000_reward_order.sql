create function public.reorder_rewards(p_expected_ids uuid[], p_ordered_ids uuid[])
returns boolean
language plpgsql
security invoker
set search_path = ''
as $$
declare
  current_ids uuid[];
begin
  -- Serialize with reward CRUD, redemption and points mutations.
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select coalesce(array_agg(id order by sort_order, id), array[]::uuid[])
  into current_ids
  from public.rewards
  where status = 'available' and deleted_at is null;

  if current_ids is distinct from p_expected_ids then
    raise exception 'Reward order changed' using errcode = '40001';
  end if;
  if p_ordered_ids is null
     or cardinality(p_ordered_ids) <> cardinality(current_ids)
     or not (current_ids @> p_ordered_ids and p_ordered_ids @> current_ids) then
    raise exception 'Invalid reward order' using errcode = '22023';
  end if;

  update public.rewards as reward
  set sort_order = (desired.ordinality - 1)::integer
  from unnest(p_ordered_ids) with ordinality as desired(id, ordinality)
  where reward.id = desired.id
    and reward.sort_order <> (desired.ordinality - 1)::integer;
  return true;
end;
$$;

revoke all on function public.reorder_rewards(uuid[], uuid[]) from public, anon, authenticated;
grant execute on function public.reorder_rewards(uuid[], uuid[]) to service_role;
notify pgrst, 'reload schema';
