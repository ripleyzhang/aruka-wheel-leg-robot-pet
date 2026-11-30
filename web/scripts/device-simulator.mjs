import { randomUUID } from "node:crypto";

const base=(process.env.ARUKA_API_BASE_URL??"http://localhost:3000").replace(/\/$/,"");
const token=process.env.ARUKA_DEVICE_TOKEN;
const [action,id,arg]=process.argv.slice(2);
if(!token){console.error("Set ARUKA_DEVICE_TOKEN in your shell or ignored local environment.");process.exit(2);}
const mutationAllowed=process.argv.includes("--allow-business-mutations"),writesAllowed=process.argv.includes("--allow-writes");
const commandsAllowed=process.argv.includes("--allow-command-mutations");
const call=async(path,method="GET",body)=>{
  const response=await fetch(`${base}${path}`,{method,headers:{Authorization:`Bearer ${token}`,...(body?{"Content-Type":"application/json"}:{})},body:body?JSON.stringify(body):undefined});
  const payload=await response.json();if(!response.ok)throw new Error(`${response.status} ${payload.error?.code??"ERROR"}: ${payload.error?.message??"Request failed"}`);
  console.log(JSON.stringify(payload.data,null,2));return payload.data;
};
const requireWrites=()=>{if(!writesAllowed)throw new Error("This writes persistent demo data. Repeat with --allow-writes.");};
const requireBusiness=()=>{if(!mutationAllowed)throw new Error("This changes tasks, rewards, or points. Repeat with --allow-business-mutations.");};
const requireCommandWrite=()=>{if(!commandsAllowed)throw new Error("This acknowledges or completes persistent commands. Repeat with --allow-command-mutations.");};
async function main(){
  if(action==="telemetry"){requireWrites();return call("/api/device/telemetry","POST",{temperature_c:23.5,humidity_percent:48.2,distance_mm:350,wifi_ip:"192.168.1.105",recorded_at:new Date().toISOString()});}
  if(action==="events"){requireWrites();return call("/api/device/events","POST",{events:[{event_id:randomUUID(),timestamp:new Date().toISOString(),level:"INFO",module:"system",event_type:"simulator_ping",message:"Local device simulator connected",metadata:{simulated:true}}]});}
  if(action==="tasks")return call("/api/device/tasks");
  if(action==="rewards")return call("/api/device/rewards");
  if(action==="balance")return call("/api/device/points/balance");
  if(action==="start"){requireBusiness();return call(`/api/device/tasks/${id}/start`,"POST");}
  if(action==="complete"){requireBusiness();return call(`/api/device/tasks/${id}/complete`,"POST");}
  if(action==="redeem"){requireBusiness();return call(`/api/device/rewards/${id}/redeem`,"POST");}
  if(action==="poll")return call("/api/device/commands");
  if(action==="ack"){requireCommandWrite();return call(`/api/device/commands/${id}/ack`,"POST");}
  if(action==="result"){requireCommandWrite();if(!["executed","failed"].includes(arg))throw new Error("Result status must be executed or failed.");return call(`/api/device/commands/${id}/result`,"POST",{status:arg,result:{simulated:true,ok:true}});}
  if(action==="watch"){
    requireCommandWrite();
    const once=async()=>{const result=await call("/api/device/commands");for(const command of result.commands){await call(`/api/device/commands/${command.id}/ack`,"POST");await call(`/api/device/commands/${command.id}/result`,"POST",{status:"executed",result:{simulated:true,ok:true}});}};
    do{await once();if(!process.argv.includes("--once"))await new Promise(r=>setTimeout(r,5000));}while(!process.argv.includes("--once"));return;
  }
  throw new Error("Commands: telemetry, events, tasks, rewards, balance, start <id>, complete <id>, redeem <id>, poll, ack <id>, result <id> <executed|failed>, watch [--once].");
}
main().catch(error=>{console.error(error.message??"Simulator request failed.");process.exit(1);});
