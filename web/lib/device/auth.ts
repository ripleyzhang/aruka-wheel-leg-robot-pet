import "server-only";
import { createHash } from "node:crypto";
import { getDatabase } from "@/lib/supabase/server";
import { AppError,dbError } from "@/lib/api/responses";

export async function authenticateDevice(request:Request){
  const match=request.headers.get("authorization")?.match(/^Bearer (aru_[A-Za-z0-9_-]{40,})$/);
  if(!match)throw new AppError("DEVICE_UNAUTHORIZED","A valid device bearer token is required.",401);
  const hash=createHash("sha256").update(match[1]).digest("hex");
  const db=getDatabase();
  const {data,error}=await db.from("robot_devices").select("id,device_name,device_token_hash,revoked_at")
    .eq("device_token_hash",hash).is("revoked_at",null).maybeSingle();
  if(error)dbError(error);
  if(!data)throw new AppError("DEVICE_UNAUTHORIZED","Device token is invalid or revoked.",401);
  const {error:updateError}=await db.from("robot_devices").update({last_seen_at:new Date().toISOString()}).eq("id",data.id);
  if(updateError)throw new AppError("DATABASE_UNAVAILABLE","Device communication could not be recorded.",503);
  return {id:data.id,name:data.device_name};
}
