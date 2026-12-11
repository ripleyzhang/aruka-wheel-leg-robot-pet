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
const counter = z.number().int().min(0).max(0xffffffff);
const componentState = z.enum(["OFF", "NOT RUN", "INITIALIZING", "READY", "ACTIVE", "BLOCKED", "FAULT"]);
const detectionSource = z.enum(["camera", "static"]);
const imageX = z.number().int().min(0).max(319);
const imageY = z.number().int().min(0).max(239);
const objectDetection = z.strictObject({
  label: z.string().regex(/^[a-z][a-z ]{0,24}$/).refine(label => label !== "person"),
  confidence: z.number().min(0).max(1),
  box: z.tuple([imageX, imageY, imageX, imageY]).refine(([x1, y1, x2, y2]) => x2 > x1 && y2 > y1),
});
const detectionReport = z.union([
  z.strictObject({
    source: detectionSource,
    state: z.enum(["off", "waiting", "stale", "failure"]),
  }),
  z.strictObject({
    source: detectionSource,
    state: z.enum(["detected", "empty"]),
    capture_ms: z.number().int().nonnegative(),
    completed_ms: z.number().int().nonnegative(),
    age_ms: counter,
    latency_ms: counter,
    objects: z.array(objectDetection).max(10),
  }).refine(report => report.completed_ms >= report.capture_ms
    && report.latency_ms <= report.completed_ms - report.capture_ms
    && (report.state === "detected") === (report.objects.length > 0)),
]);
const tofReport = z.union([
  z.strictObject({ state: z.enum(["off", "waiting", "fault"]) }),
  z.strictObject({
    state: z.literal("active"),
    age_ms: counter,
    distance_mm: z.array(z.number().int().min(1).max(32767).nullable()).length(16),
  }),
]);
export const monitorSnapshotSchema = z.strictObject({
  version: z.literal(1),
  recorded_at: timestamp,
  boot_id: z.uuid(),
  sequence: counter.min(1),
  build_id: z.string().regex(/^[0-9a-f]{16}$/),
  simulated: z.boolean(),
  wifi_state: z.literal("CONNECTED"),
  wifi_ip: z.string().refine(v => isIP(v) === 4 && v !== "0.0.0.0", "Expected an acquired IPv4 address"),
  mode: z.enum(["BOOT", "IDLE", "ACTIVATING", "VOICE_ACTIVE", "AUDIO_ONLY", "VISION_ACTIVE", "RELEASING"]),
  dropped_events: counter,
  resources: z.strictObject({
    internal_free: counter,
    internal_largest: counter,
    dma_free: counter,
    dma_largest: counter,
    psram_free: counter,
    internal_min_free: counter,
    network_stack_hwm: counter,
    mode_stack_hwm: counter,
  }),
  detection: detectionReport.optional(),
  tof: tofReport.optional(),
  components: z.partialRecord(z.enum([
    "camera", "object_detector", "vl53l5cx", "rgb", "pan_servo", "tilt_servo",
    "mcp23017", "pca9685", "chassis_motor_controller",
  ]), componentState).optional(),
});
// Keep the original events-only shape for existing device clients.
const legacyEventsSchema = z.strictObject({events: z.array(eventSchema).min(1).max(50)});
const monitorEventsSchema = z.strictObject({snapshot: monitorSnapshotSchema, events: z.array(eventSchema).max(8)});
export const eventsSchema = z.union([legacyEventsSchema, monitorEventsSchema]);
export type MonitorSnapshot = z.infer<typeof monitorSnapshotSchema>;
export const commandIdSchema=z.uuid();
export const commandResultSchema=z.strictObject({status:z.enum(["executed","failed"]),result:z.record(z.string(),z.unknown()).default({})}).superRefine((value,ctx)=>{
  const serialized=JSON.stringify(value.result);
  if(Buffer.byteLength(serialized)>4096)ctx.addIssue({code:"custom",message:"Command result too large."});
  if(/"[^"\n]*(token|password|secret|credential|api.?key)[^"\n]*"\s*:/i.test(serialized)||(/(aru_[A-Za-z0-9_-]{30,}|sb_secret_[A-Za-z0-9_-]+|password\s*[=:])/i.test(serialized)))ctx.addIssue({code:"custom",message:"Secrets must not be returned in command results."});
});
export type TelemetryInput=z.infer<typeof telemetrySchema>;
export type DeviceEventInput=z.infer<typeof eventSchema>;
