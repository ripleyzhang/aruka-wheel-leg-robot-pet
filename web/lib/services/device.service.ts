import "server-only";
import { getDatabase } from "@/lib/supabase/server";
import { AppError,dbError } from "@/lib/api/responses";
import type { DeviceEventInput,TelemetryInput } from "@/lib/device/validation";
import type { RobotEvent,RobotTelemetry } from "@/types/domain";
import type { Json } from "@/types/database";

export async function saveTelemetry(deviceId:string,input:TelemetryInput){
  const {data,error}=await getDatabase().from("robot_telemetry").upsert({device_id:deviceId,recorded_at:input.recorded_at,
    temperature_c:input.temperature_c,humidity_percent:input.humidity_percent,distance_mm:input.distance_mm,wifi_ip:input.wifi_ip},
    {onConflict:"device_id,recorded_at",ignoreDuplicates:true}).select("id").maybeSingle();
  if(error)dbError(error);return {accepted:true,duplicate:!data};
}
export async function saveEvents(deviceId:string,events:DeviceEventInput[]){
  const rows=events.map(e=>({device_id:deviceId,client_event_id:e.event_id,timestamp:e.timestamp,level:e.level,module:e.module,
    event_type:e.event_type,message:e.message,metadata:(e.metadata??null) as Json|null}));
  const {data,error}=await getDatabase().from("robot_events").upsert(rows,{onConflict:"device_id,client_event_id",ignoreDuplicates:true}).select("id");
  if(error)dbError(error);return {accepted:data?.length??0,duplicates:events.length-(data?.length??0)};
}
export async function deviceCommands(deviceId:string){
  const db=getDatabase();
  const {error:materializeError}=await db.rpc("materialize_due_reminders",{p_device_id:deviceId});if(materializeError)dbError(materializeError);
  const {data:expired,error:expireError}=await db.from("robot_commands").update({status:"expired"}).eq("device_id",deviceId)
    .in("status",["pending","acknowledged"]).not("expires_at","is",null).lt("expires_at",new Date().toISOString()).select("id");
  if(expireError)dbError(expireError);
  if(expired?.length){const ids=expired.map(row=>row.id);const {error:reminderError}=await db.from("task_reminders").update({status:"expired"}).in("command_id",ids).eq("status","dispatched");if(reminderError)dbError(reminderError);}
  const {data,error}=await db.from("robot_commands").select("id,command_type,payload,status,created_at,expires_at")
    .eq("device_id",deviceId).in("status",["pending","acknowledged"]).order("created_at").limit(100);
  if(error)dbError(error);
  const commands=data??[];
  const taskIds=[...new Set(commands.filter(c=>c.command_type==="TASK_REMINDER")
    .map(c=>typeof c.payload==="object"&&c.payload&&!Array.isArray(c.payload)?c.payload.task_id:null)
    .filter((id):id is string=>typeof id==="string"))];
  if(!taskIds.length)return commands;
  const {data:tasks,error:taskError}=await db.from("tasks").select("id,title").in("id",taskIds).is("deleted_at",null);
  if(taskError)dbError(taskError);
  const titles=new Map((tasks??[]).map(task=>[task.id,task.title]));
  return commands.map(command=>{
    if(command.command_type!=="TASK_REMINDER"||!command.payload||typeof command.payload!=="object"||Array.isArray(command.payload))return command;
    const title=titles.get(String(command.payload.task_id));
    return title?{...command,payload:{...command.payload,title}}:command;
  });
}
export async function acknowledgeCommand(deviceId:string,id:string){
  const {data,error}=await getDatabase().rpc("ack_robot_command",{p_command_id:id,p_device_id:deviceId});if(error)dbError(error);
  const row=data as {status:string;id:string};if(row.status==="expired")throw new AppError("COMMAND_EXPIRED","Command has expired.",409);
  return {id:row.id,status:row.status};
}
export async function finishCommand(deviceId:string,id:string,status:"executed"|"failed",result:Record<string,unknown>){
  const {data,error}=await getDatabase().rpc("finish_robot_command",{p_command_id:id,p_device_id:deviceId,p_status:status,p_result:result as Json});if(error)dbError(error);
  const row=data as {status:string;id:string};if(row.status==="expired")throw new AppError("COMMAND_EXPIRED","Command has expired.",409);
  return {id:row.id,status:row.status};
}
async function primaryDevice(){
  const {data,error}=await getDatabase().from("robot_devices").select("id,device_name,last_seen_at,revoked_at,created_at")
    .order("revoked_at",{ascending:true,nullsFirst:true}).order("created_at").limit(1).maybeSingle();if(error)dbError(error);
  return data;
}
export async function robotStatus(){
  const data=await primaryDevice();
  if(!data)return {configured:false,connectivity:"not_configured" as const,device:null,last_telemetry_at:null};
  const now=Date.now(),last=data.last_seen_at?Date.parse(data.last_seen_at):0,age=now-last;
  const onlineSeconds=Math.min(300,Math.max(5,Number(process.env.ARUKA_ONLINE_SECONDS)||30));
  const staleSeconds=Math.max(onlineSeconds,Math.min(900,Number(process.env.ARUKA_STALE_SECONDS)||120));
  const connectivity=data.revoked_at?"offline":!last?"offline":age<=onlineSeconds*1000?"online":age<=staleSeconds*1000?"stale":"offline";
  const {data:telemetry,error:te}=await getDatabase().from("robot_telemetry").select("received_at").eq("device_id",data.id).order("received_at",{ascending:false}).limit(1).maybeSingle();if(te)dbError(te);
  return {configured:true,connectivity,device:{name:data.device_name,last_seen_at:data.last_seen_at},last_telemetry_at:telemetry?.received_at??null};
}
export async function latestTelemetry():Promise<RobotTelemetry|null>{
  const device=await primaryDevice();if(!device)return null;
  const {data,error}=await getDatabase().from("robot_telemetry").select("recorded_at,received_at,temperature_c,humidity_percent,distance_mm,wifi_ip")
    .eq("device_id",device.id).order("recorded_at",{ascending:false}).limit(1).maybeSingle();if(error)dbError(error);
  return data?{...data,wifi_ip:data.wifi_ip==null?null:String(data.wifi_ip)} as RobotTelemetry:null;
}
export async function telemetryHistory(hours:24|168){
  const device=await primaryDevice();if(!device)return [];
  const since=new Date(Date.now()-hours*3600_000).toISOString();
  const {data,error}=await getDatabase().from("robot_telemetry").select("recorded_at,received_at,temperature_c,humidity_percent,distance_mm,wifi_ip")
    .eq("device_id",device.id).gte("recorded_at",since).order("recorded_at").limit(hours===24?1000:5000);if(error)dbError(error);
  return (data??[]).map(x=>({...x,wifi_ip:x.wifi_ip==null?null:String(x.wifi_ip)})) as RobotTelemetry[];
}
export async function listRobotEvents(options:{level?:string;module?:string;limit:number;offset:number}):Promise<{items:RobotEvent[];limit:number;offset:number;has_more:boolean}>{
  const device=await primaryDevice();if(!device)return {items:[],limit:options.limit,offset:options.offset,has_more:false};
  let query=getDatabase().from("robot_events").select("id,timestamp,level,module,event_type,message,metadata",{count:"exact"}).eq("device_id",device.id);
  if(options.level)query=query.eq("level",options.level as "DEBUG"|"INFO"|"WARN"|"ERROR");
  if(options.module)query=query.eq("module",options.module);
  const {data,error,count}=await query.order("timestamp",{ascending:false}).range(options.offset,options.offset+options.limit);if(error)dbError(error);
  const rows=(data??[]).slice(0,options.limit).map(x=>({...x,metadata:(x.metadata??undefined) as Record<string,unknown>|undefined})) as RobotEvent[];
  return {items:rows,limit:options.limit,offset:options.offset,has_more:(count??0)>options.offset+options.limit};
}
