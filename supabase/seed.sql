-- Optional classroom fixtures. Load explicitly after schema migration; never automatic on hosted DB.
-- Re-running does not reset records or deduct points again.
insert into public.tasks (id, title, category, sort_order, reward_points, status, due_date) values
('10000000-0000-4000-8000-000000000001','Complete IoT demonstration','coursework',0,30,'pending',current_date + 7),
('10000000-0000-4000-8000-000000000002','Prepare presentation slides','coursework',1,20,'pending',current_date + 9),
('10000000-0000-4000-8000-000000000003','Review project documentation','coursework',2,0,'pending',null),
('10000000-0000-4000-8000-000000000004','Review example project report','work',0,15,'pending',null),
('10000000-0000-4000-8000-000000000005','Prepare meeting agenda','work',1,10,'pending',null),
('10000000-0000-4000-8000-000000000006','Buy groceries','daily_life',0,5,'pending',null),
('10000000-0000-4000-8000-000000000007','Do laundry','daily_life',1,0,'pending',null)
on conflict (id) do nothing;
select public.complete_task('10000000-0000-4000-8000-000000000001');
select public.complete_task('10000000-0000-4000-8000-000000000002');
select public.start_task('10000000-0000-4000-8000-000000000004')
where (select status from public.tasks where id = '10000000-0000-4000-8000-000000000004') = 'pending';

insert into public.rewards (id,title,points_cost,sort_order) values
('20000000-0000-4000-8000-000000000001','Get bubble tea',30,0),
('20000000-0000-4000-8000-000000000002','Play an indie game',50,1),
('20000000-0000-4000-8000-000000000003','Buy a new book',100,2),
('20000000-0000-4000-8000-000000000004','Demo treat',10,3)
on conflict (id) do nothing;
select public.redeem_reward('20000000-0000-4000-8000-000000000004');

insert into public.robot_devices (id,device_name) values
('30000000-0000-4000-8000-000000000001','Aruka Demo') on conflict (id) do nothing;
insert into public.robot_telemetry (device_id,recorded_at,temperature_c,humidity_percent,distance_mm,wifi_ip)
select '30000000-0000-4000-8000-000000000001', date_trunc('hour',now()) - n * interval '1 hour',
  case when n % 37 = 0 then null else (22 + sin(n::double precision / 8))::real end,
  case when n % 41 = 0 then null else (46 + cos(n::double precision / 11) * 6)::real end,
  case when n % 31 = 0 then null else 800 + n % 100 end, '192.0.2.11'::inet
from generate_series(0,167) n on conflict (device_id,recorded_at) do nothing;
insert into public.robot_events (id,device_id,"timestamp",level,module,event_type,message,metadata) values
('40000000-0000-4000-8000-000000000001','30000000-0000-4000-8000-000000000001',now(),'INFO','SYSTEM','BOOT','Fictional demo robot booted','{}'),
('40000000-0000-4000-8000-000000000002','30000000-0000-4000-8000-000000000001',now(),'WARN','NETWORK','RETRY','Fictional network retry','{}')
on conflict (id) do nothing;
