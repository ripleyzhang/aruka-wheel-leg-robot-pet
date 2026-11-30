import { isIP } from "node:net";
import { z } from "zod";

const timestamp=z.iso.datetime({offset:true}).refine(v=>Date.parse(v)<=Date.now()+300_000,"Timestamp cannot be in the future");
export const telemetrySchema=z.strictObject({
  temperature_c:z.number().finite().min(-40).max(85).nullable(),
  humidity_percent:z.number().finite().min(0).max(100).nullable(),
  distance_mm:z.number().int().min(0).max(4000).nullable(),
  wifi_ip:z.string().refine(v=>isIP(v)!==0,"Expected an IPv4 or IPv6 address").nullable(),
  recorded_at:timestamp,
});
const moduleName=z.enum(["system","network","behavior","expression","voice","sensor","task","reward"]);
const eventSchema=z.strictObject({
  event_id:z.string().uuid(),timestamp,
  level:z.enum(["DEBUG","INFO","WARN","ERROR"]),module:moduleName,
  event_type:z.string().trim().min(1).max(80),message:z.string().trim().min(1).max(1000),
  metadata:z.record(z.string(),z.unknown()).optional(),
}).superRefine((event,ctx)=>{
  const metadataText=JSON.stringify(event.metadata??{});
  if(Buffer.byteLength(metadataText)>4096)ctx.addIssue({code:"custom",message:"Event metadata too large."});
  if(/token|password|secret|credential|supabase_key/i.test(event.message)
    ||/"[^"\n]*(token|password|secret|credential|api.?key)[^"\n]*"\s*:/i.test(metadataText)
    ||/(aru_[A-Za-z0-9_-]{30,}|sb_secret_[A-Za-z0-9_-]+|password\s*[=:])/i.test(`${event.message} ${metadataText}`))ctx.addIssue({code:"custom",message:"Secrets must not be logged."});
});
export const eventsSchema=z.strictObject({events:z.array(eventSchema).min(1).max(50)});
export const commandIdSchema=z.uuid();
export const commandResultSchema=z.strictObject({status:z.enum(["executed","failed"]),result:z.record(z.string(),z.unknown()).default({})}).superRefine((value,ctx)=>{
  const serialized=JSON.stringify(value.result);
  if(Buffer.byteLength(serialized)>4096)ctx.addIssue({code:"custom",message:"Command result too large."});
  if(/"[^"\n]*(token|password|secret|credential|api.?key)[^"\n]*"\s*:/i.test(serialized)||(/(aru_[A-Za-z0-9_-]{30,}|sb_secret_[A-Za-z0-9_-]+|password\s*[=:])/i.test(serialized)))ctx.addIssue({code:"custom",message:"Secrets must not be returned in command results."});
});
export type TelemetryInput=z.infer<typeof telemetrySchema>;
export type DeviceEventInput=z.infer<typeof eventSchema>;
