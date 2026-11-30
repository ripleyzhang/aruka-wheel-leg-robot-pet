-- Run against a disposable, freshly migrated local database with psql -v ON_ERROR_STOP=1.
-- All mutations are rolled back, including the test helper.
begin;
create function pg_temp.assert_true(condition boolean, label text) returns void language plpgsql as $$
begin if condition is distinct from true then raise exception 'Assertion failed: %', label; end if; end $$;

do $$
declare a uuid; b uuid; r uuid; d uuid; c uuid; balance bigint;
begin
  select public.get_points_balance() into balance;
  perform pg_temp.assert_true(balance = 0, 'empty ledger balance');
  begin
    insert into public.tasks(title,category,sort_order) values ('  ','work',0);
    raise exception 'blank task accepted';
  exception when check_violation then null; end;
  begin
    insert into public.tasks(title,category,sort_order,reward_points) values ('Bad','work',0,-1);
    raise exception 'negative task points accepted';
  exception when check_violation then null; end;
  begin
    insert into public.tasks(title,category,sort_order) values ('Bad','work',-1);
    raise exception 'negative sort accepted';
  exception when check_violation then null; end;
  begin
    insert into public.tasks(title,category,sort_order) values ('Bad','other',0);
    raise exception 'invalid category accepted';
  exception when invalid_text_representation then null; end;
  begin
    insert into public.tasks(title,category,sort_order,status,completed_at) values ('Bad','work',0,'pending',now());
    raise exception 'invalid completion accepted';
  exception when check_violation then null; end;
  insert into public.tasks(title,category,sort_order,reward_points) values ('A','work',0,40) returning id into a;
  insert into public.tasks(title,category,sort_order,reward_points) values ('B','daily_life',0,0) returning id into b;
  update public.tasks set title='A renamed', updated_at='2000-01-01' where id=a;
  perform pg_temp.assert_true((select updated_at > '2000-01-01'::timestamptz from public.tasks where id=a),'task updated_at trigger');
  perform pg_temp.assert_true((select due_date is null and scheduled_date is null and reminder_time is null from public.tasks where id=a),'optional dates');
  perform public.start_task(a);
  begin
    update public.tasks set status='in_progress' where id=b;
    raise exception 'two active tasks accepted';
  exception when unique_violation then null; end;
  perform public.start_task(b);
  perform pg_temp.assert_true((select status='pending' from public.tasks where id=a),'previous active reset');
  perform public.complete_task(a);
  perform public.complete_task(a);
  perform pg_temp.assert_true((select count(*)=1 from public.reward_transactions where task_id=a),'completion idempotent');
  perform pg_temp.assert_true(public.get_points_balance()=40,'completion balance');
  begin
    update public.tasks set reward_points=999 where id=a;
    raise exception 'completed points changed';
  exception when raise_exception then
    if sqlerrm='completed points changed' then raise; end if;
  end;
  begin
    perform public.start_task(a);
    raise exception 'completed task started';
  exception when raise_exception then
    if sqlerrm='completed task started' then raise; end if;
  end;
  insert into public.rewards(title,points_cost,sort_order) values ('Demo',30,0) returning id into r;
  update public.rewards set title='Demo renamed', updated_at='2000-01-01' where id=r;
  perform pg_temp.assert_true((select updated_at > '2000-01-01'::timestamptz from public.rewards where id=r),'reward updated_at trigger');
  perform public.redeem_reward(r);
  perform public.redeem_reward(r);
  perform pg_temp.assert_true(public.get_points_balance()=10,'redemption idempotent');
  perform pg_temp.assert_true((select count(*)=1 from public.reward_transactions where reward_id=r),'one redemption entry');
  begin
    update public.rewards set points_cost=1 where id=r;
    raise exception 'redeemed cost changed';
  exception when raise_exception then
    if sqlerrm='redeemed cost changed' then raise; end if;
  end;
  begin
    insert into public.reward_transactions(transaction_type,amount,task_id) values ('task_completed',1,a);
    raise exception 'direct ledger write accepted';
  exception when raise_exception then
    if sqlerrm='direct ledger write accepted' then raise; end if;
  end;
  insert into public.robot_devices(device_name) values ('Demo') returning id into d;
  begin
    insert into public.robot_telemetry(device_id,recorded_at) values (gen_random_uuid(),now());
    raise exception 'invalid device accepted';
  exception when foreign_key_violation then null; end;
  insert into public.robot_telemetry(device_id,recorded_at,temperature_c,humidity_percent,distance_mm,wifi_ip)
    values (d,now(),null,null,null,'192.0.2.1');
  begin
    insert into public.robot_telemetry(device_id,recorded_at,humidity_percent) values (d,now() + interval '1 hour',101);
    raise exception 'invalid humidity accepted';
  exception when check_violation then null; end;
  begin
    insert into public.robot_telemetry(device_id,recorded_at,distance_mm) values (d,now() + interval '1 hour',-1);
    raise exception 'negative distance accepted';
  exception when check_violation then null; end;
  begin
    insert into public.robot_telemetry(device_id,recorded_at,temperature_c) values (d,now() + interval '1 hour','NaN');
    raise exception 'non-finite temperature accepted';
  exception when check_violation then null; end;
  begin
    insert into public.robot_telemetry(device_id,recorded_at,wifi_ip) values (d,now() + interval '1 hour','not-an-ip');
    raise exception 'invalid ip accepted';
  exception when invalid_text_representation then null; end;
  begin
    insert into public.robot_telemetry(device_id,recorded_at) values (d,(select recorded_at from public.robot_telemetry limit 1));
    raise exception 'duplicate telemetry accepted';
  exception when unique_violation then null; end;
  begin
    insert into public.rewards(title,points_cost,sort_order) values ('Bad',0,0);
    raise exception 'zero cost accepted';
  exception when check_violation then null; end;
  insert into public.robot_commands(device_id,command_type) values (d,'DEMO') returning id into c;
  begin
    insert into public.robot_commands(device_id,command_type,payload) values (d,'DEMO','[]');
    raise exception 'invalid payload accepted';
  exception when check_violation then null; end;
  insert into public.task_reminders(task_id,device_id,scheduled_at,command_id) values (b,d,now(),c);
  begin
    insert into public.task_reminders(task_id,device_id,scheduled_at) values (b,d,now());
    raise exception 'duplicate active reminder accepted';
  exception when unique_violation then null; end;
  begin
    insert into public.task_reminders(task_id,device_id,scheduled_at) values (gen_random_uuid(),d,now());
    raise exception 'invalid reminder task accepted';
  exception when foreign_key_violation then null; end;
  perform public.complete_task(b);
  perform pg_temp.assert_true((select status='cancelled' from public.task_reminders where task_id=b),'completion cancels pending reminder');
  perform pg_temp.assert_true((select count(*)=0 from public.reward_transactions where task_id=b),'zero-point completion');
end $$;

select pg_temp.assert_true((select count(*)=8 from pg_catalog.pg_tables where schemaname='public' and tablename in
 ('tasks','rewards','reward_transactions','robot_devices','robot_telemetry','robot_events','robot_commands','task_reminders')),'eight tables');
select pg_temp.assert_true((select count(*)=8 from pg_catalog.pg_class c join pg_catalog.pg_namespace n on n.oid=c.relnamespace
 where n.nspname='public' and c.relname in ('tasks','rewards','reward_transactions','robot_devices','robot_telemetry','robot_events','robot_commands','task_reminders') and c.relrowsecurity),'eight RLS flags');
select pg_temp.assert_true(not has_table_privilege('anon','public.tasks','SELECT'), 'anon tasks grant');
select pg_temp.assert_true(not has_table_privilege('authenticated','public.rewards','SELECT'), 'authenticated rewards grant');
select pg_temp.assert_true(not has_table_privilege('anon','public.reward_transactions','INSERT'), 'anon ledger grant');
select pg_temp.assert_true(not has_function_privilege('anon','public.complete_task(uuid)','EXECUTE'), 'anon completion RPC grant');
select pg_temp.assert_true(not has_function_privilege('anon','public.redeem_reward(uuid)','EXECUTE'), 'anon redemption RPC grant');
select pg_temp.assert_true(has_function_privilege('service_role','public.complete_task(uuid)','EXECUTE'), 'service RPC grant');
rollback;
