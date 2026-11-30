-- Phase 3. Execute only after approval; never rewrite Phase 2 migrations.
-- All task mutations acquire the same advisory transaction lock as start_task/complete_task.
create function public.create_task(p_title text, p_category public.task_category,
  p_due_date date, p_scheduled_date date, p_reward_points integer, p_reminder_time timestamptz)
returns public.tasks language plpgsql security invoker set search_path = '' as $$
declare result public.tasks; next_order integer;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select coalesce(max(sort_order), -1) + 1 into next_order from public.tasks
    where category = p_category and deleted_at is null;
  insert into public.tasks(title, category, due_date, scheduled_date, reward_points, reminder_time, sort_order)
    values(p_title, p_category, p_due_date, p_scheduled_date, p_reward_points, p_reminder_time, next_order)
    returning * into result;
  return result;
end $$;

create function public.update_task(p_id uuid, p_title text, p_category public.task_category,
  p_due_date date, p_scheduled_date date, p_reward_points integer, p_reminder_time timestamptz)
returns public.tasks language plpgsql security invoker set search_path = '' as $$
declare result public.tasks; next_order integer;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into result from public.tasks where id = p_id for update;
  if not found or result.deleted_at is not null then raise exception 'Task not found' using errcode = 'P0002'; end if;
  if result.status = 'completed' and result.reward_points <> p_reward_points then
    raise exception 'Completed task points cannot change' using errcode = '23514';
  end if;
  if result.category is distinct from p_category then
    select coalesce(max(sort_order), -1) + 1 into next_order from public.tasks
      where category = p_category and deleted_at is null;
  else next_order := result.sort_order;
  end if;
  update public.tasks set title=p_title, category=p_category, due_date=p_due_date,
    scheduled_date=p_scheduled_date, reward_points=p_reward_points,
    reminder_time=p_reminder_time, sort_order=next_order where id=p_id returning * into result;
  return result;
end $$;

create function public.delete_task(p_id uuid) returns boolean language plpgsql security invoker set search_path = '' as $$
declare existing public.tasks;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into existing from public.tasks where id=p_id for update;
  if not found or existing.deleted_at is not null then raise exception 'Task not found' using errcode = 'P0002'; end if;
  update public.tasks set deleted_at=now() where id=p_id;
  update public.task_reminders set status='cancelled' where task_id=p_id and status='pending';
  return true;
end $$;

-- Expected arrays cover EVERY non-deleted task in each category (including filtered-out cards).
-- Compare-and-swap avoids applying a reorder to a stale browser snapshot.
create function public.reorder_tasks(p_task_id uuid, p_target_category public.task_category,
  p_before_id uuid, p_expected_source_ids uuid[], p_expected_target_ids uuid[])
returns boolean language plpgsql security invoker set search_path = '' as $$
declare moved public.tasks; current_source uuid[]; current_target uuid[]; destination uuid[] := '{}'; source_ids uuid[];
  item uuid; inserted boolean := false;
begin
  perform pg_catalog.pg_advisory_xact_lock(84021, 1);
  select * into moved from public.tasks where id=p_task_id for update;
  if not found or moved.deleted_at is not null then raise exception 'Task not found' using errcode = 'P0002'; end if;
  select coalesce(array_agg(id order by sort_order,id), '{}'::uuid[]) into current_source from public.tasks
    where category=moved.category and deleted_at is null;
  select coalesce(array_agg(id order by sort_order,id), '{}'::uuid[]) into current_target from public.tasks
    where category=p_target_category and deleted_at is null;
  if p_expected_source_ids is distinct from current_source or p_expected_target_ids is distinct from current_target then
    raise exception 'Task order changed; refresh and retry' using errcode='40001';
  end if;
  if p_before_id = p_task_id then raise exception 'Invalid move target' using errcode='22023'; end if;
  if p_before_id is not null and not p_before_id = any(current_target) then
    raise exception 'Destination task unavailable' using errcode='40001';
  end if;
  foreach item in array current_target loop
    if item <> p_task_id then
      if item = p_before_id then destination := array_append(destination,p_task_id); inserted := true; end if;
      destination := array_append(destination,item);
    end if;
  end loop;
  if not inserted then destination := array_append(destination,p_task_id); end if;
  if moved.category <> p_target_category then
    source_ids := array_remove(current_source,p_task_id);
    update public.tasks set category=p_target_category where id=p_task_id;
    update public.tasks t set sort_order=u.ord - 1 from unnest(source_ids) with ordinality u(id,ord) where t.id=u.id;
  end if;
  update public.tasks t set sort_order=u.ord - 1 from unnest(destination) with ordinality u(id,ord) where t.id=u.id;
  return true;
end $$;

revoke all on function public.create_task(text,public.task_category,date,date,integer,timestamptz),
  public.update_task(uuid,text,public.task_category,date,date,integer,timestamptz), public.delete_task(uuid),
  public.reorder_tasks(uuid,public.task_category,uuid,uuid[],uuid[]) from public, anon, authenticated;
grant execute on function public.create_task(text,public.task_category,date,date,integer,timestamptz),
  public.update_task(uuid,text,public.task_category,date,date,integer,timestamptz), public.delete_task(uuid),
  public.reorder_tasks(uuid,public.task_category,uuid,uuid[],uuid[]) to service_role;
