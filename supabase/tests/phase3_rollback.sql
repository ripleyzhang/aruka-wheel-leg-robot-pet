-- Execute on the approved hosted demo DB through one SQL connection.
-- The transaction rolls back every fixture and ledger entry. No reset or truncate.
begin;
do $$
declare a uuid; b uuid; c uuid; d uuid; initial_balance bigint;
  source_ids uuid[]; destination_ids uuid[];
begin
  select public.get_points_balance() into initial_balance;
  select id into a from public.create_task('PHASE3-ROLLBACK-A','coursework',null,null,20,null);
  select id into b from public.create_task('PHASE3-ROLLBACK-B','coursework',null,null,0,null);
  select id into c from public.create_task('PHASE3-ROLLBACK-C','work',null,null,0,null);
  if (select status from public.tasks where id=a)<>'pending' then raise exception 'create status'; end if;
  if (select sort_order from public.tasks where id=b)<=(select sort_order from public.tasks where id=a) then raise exception 'append order'; end if;
  perform public.update_task(a,'PHASE3-ROLLBACK-EDIT','coursework',current_date,null,20,null);
  if (select title from public.tasks where id=a)<>'PHASE3-ROLLBACK-EDIT' then raise exception 'edit'; end if;
  select array_agg(id order by sort_order,id) into source_ids from public.tasks where category='coursework' and deleted_at is null;
  select array_agg(id order by sort_order,id) into destination_ids from public.tasks where category='work' and deleted_at is null;
  perform public.reorder_tasks(b,'coursework',a,source_ids,source_ids);
  if (select sort_order from public.tasks where id=b)>=(select sort_order from public.tasks where id=a) then raise exception 'within-category reorder'; end if;
  begin
    perform public.reorder_tasks(a,'work',c,source_ids,destination_ids);
    raise exception 'stale reorder accepted';
  exception when serialization_failure then null; end;
  select array_agg(id order by sort_order,id) into source_ids from public.tasks where category='coursework' and deleted_at is null;
  perform public.reorder_tasks(a,'work',c,source_ids,destination_ids);
  if (select category from public.tasks where id=a)<>'work' then raise exception 'cross-category move'; end if;
  perform public.complete_task(a);perform public.complete_task(a);
  if public.get_points_balance()<>initial_balance+20 then raise exception 'completion balance'; end if;
  begin
    perform public.update_task(a,'Bad','work',null,null,21,null);
    raise exception 'completed points changed';
  exception when check_violation then null; end;
  perform public.delete_task(a);
  if (select deleted_at is null from public.tasks where id=a) then raise exception 'soft deletion'; end if;
  if public.get_points_balance()<>initial_balance+20 then raise exception 'deletion removed points'; end if;
  begin perform public.complete_task(a);raise exception 'deleted completion accepted';
  exception when raise_exception then if sqlerrm='deleted completion accepted' then raise; end if; end;
  select id into d from public.create_task('PHASE3-ROLLBACK-ZERO','daily_life',null,null,0,null);
  perform public.complete_task(d);
  if public.get_points_balance()<>initial_balance+20 then raise exception 'zero point task changed balance'; end if;
  perform public.delete_task(b);perform public.delete_task(c);
end $$;
select 'Phase 3 rollback checks passed' as result;
rollback;
