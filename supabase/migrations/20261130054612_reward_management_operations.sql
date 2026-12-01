-- Phase 4. Reward CRUD shares the points lock with redeem_reward.
create function public.create_reward(p_title text,p_points_cost integer)
returns public.rewards language plpgsql security invoker set search_path = '' as $$
declare created public.rewards; next_order integer;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021,1);
  select coalesce(max(sort_order),-1)+1 into next_order from public.rewards;
  insert into public.rewards(title,points_cost,sort_order) values(p_title,p_points_cost,next_order) returning * into created;
  return created;
end $$;

create function public.update_reward(p_id uuid,p_title text,p_points_cost integer)
returns public.rewards language plpgsql security invoker set search_path = '' as $$
declare current_reward public.rewards; updated public.rewards;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021,1);
  select * into current_reward from public.rewards where id=p_id for update;
  if not found or current_reward.deleted_at is not null then raise exception 'Reward not found' using errcode='P0002'; end if;
  if current_reward.status='redeemed' and current_reward.points_cost<>p_points_cost then
    raise exception 'Redeemed reward cost cannot change' using errcode='23514';
  end if;
  update public.rewards set title=p_title,points_cost=p_points_cost where id=p_id returning * into updated;
  return updated;
end $$;

create function public.delete_reward(p_id uuid) returns boolean language plpgsql security invoker set search_path = '' as $$
declare current_reward public.rewards;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021,1);
  select * into current_reward from public.rewards where id=p_id for update;
  if not found or current_reward.deleted_at is not null then raise exception 'Reward not found' using errcode='P0002'; end if;
  update public.rewards set deleted_at=now() where id=p_id;
  return true;
end $$;

revoke all on function public.create_reward(text,integer),public.update_reward(uuid,text,integer),public.delete_reward(uuid) from public,anon,authenticated;
grant execute on function public.create_reward(text,integer),public.update_reward(uuid,text,integer),public.delete_reward(uuid) to service_role;
