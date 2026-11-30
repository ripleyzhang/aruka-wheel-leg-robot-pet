import { createHash,randomBytes } from "node:crypto";
import { createClient } from "@supabase/supabase-js";

const [action,...args]=process.argv.slice(2);
const url=process.env.NEXT_PUBLIC_SUPABASE_URL,key=process.env.SUPABASE_SECRET_KEY;
if(!url||!key){console.error("Load web/.env.local first (NEXT_PUBLIC_SUPABASE_URL and SUPABASE_SECRET_KEY required).");process.exit(2);}
const db=createClient(url,key,{auth:{persistSession:false,autoRefreshToken:false,detectSessionInUrl:false}});
const token=()=>`aru_${randomBytes(32).toString("base64url")}`;
const hash=value=>createHash("sha256").update(value).digest("hex");
async function main(){
  if(action==="provision"){
    const name=args.join(" ").trim();if(!name)throw new Error('Usage: node --env-file=.env.local scripts/device-admin.mjs provision "Aruka"');
    const secret=token();const {data,error}=await db.from("robot_devices").insert({device_name:name,device_token_hash:hash(secret)}).select("id,device_name").single();
    if(error)throw error;console.log(JSON.stringify({device_id:data.id,device_name:data.device_name,token:secret},null,2));console.error("Store this token securely; it cannot be retrieved from the database.");return;
  }
  const id=args[0];if(!id)throw new Error(`Usage: node --env-file=.env.local scripts/device-admin.mjs ${action} <device-id>`);
  if(action==="rotate"){
    const secret=token();const {data,error}=await db.from("robot_devices").update({device_token_hash:hash(secret),revoked_at:null}).eq("id",id).select("id,device_name").maybeSingle();
    if(error)throw error;if(!data)throw new Error("Device not found.");console.log(JSON.stringify({device_id:data.id,device_name:data.device_name,token:secret},null,2));console.error("Previous token is now invalid. Store this token securely.");return;
  }
  if(action==="revoke"){
    const {data,error}=await db.from("robot_devices").update({device_token_hash:null,revoked_at:new Date().toISOString()}).eq("id",id).select("id").maybeSingle();
    if(error)throw error;if(!data)throw new Error("Device not found.");console.log(JSON.stringify({device_id:data.id,revoked:true}));return;
  }
  throw new Error("Choose provision, rotate, or revoke.");
}
main().catch(error=>{console.error(error.message??"Device administration failed.");process.exit(1);});
