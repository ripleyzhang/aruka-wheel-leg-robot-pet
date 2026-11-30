export type TaskCategory = "coursework" | "work" | "daily_life";
export type TaskStatus = "pending" | "in_progress" | "completed";
export interface Task {
  id: string; title: string; category: TaskCategory; due_date: string | null;
  scheduled_date: string | null; reward_points: number; reminder_time: string | null;
  sort_order: number; status: TaskStatus;
}
export interface Reward { id: string; title: string; points_cost: number; status: "available" | "redeemed"; sort_order: number }
export interface PointsTransaction { id:string; transaction_type:"task_completed"|"reward_redeemed"; amount:number; task_id:string|null; reward_id:string|null; created_at:string; task_title:string|null; reward_title:string|null }
export interface RobotTelemetry {
  id: string; device_id: string; recorded_at: string; received_at: string;
  temperature_c: number | null; humidity_percent: number | null;
  distance_mm: number | null; wifi_ip: string | null;
}
export type LogLevel = "DEBUG" | "INFO" | "WARN" | "ERROR";
export interface RobotEvent {
  id: string; device_id: string; timestamp: string; level: LogLevel;
  module: string; event_type: string; message: string; metadata?: Record<string, unknown>;
}
