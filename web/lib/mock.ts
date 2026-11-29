import type { Reward, RobotEvent, RobotTelemetry, Task } from "@/types/domain";

const hour = 3600000;
const anchor = new Date("2026-11-29T16:00:00Z").getTime();
export const mockTasks: Task[] = [
  { id: "t1", title: "Review robot simulation", category: "coursework", due_date: "2026-12-04", scheduled_date: "2026-12-02", reward_points: 30, reminder_time: "2026-12-02T14:00:00Z", sort_order: 0, status: "in_progress" },
  { id: "t2", title: "Finish systems assignment", category: "coursework", due_date: "2026-12-06", scheduled_date: null, reward_points: 40, reminder_time: null, sort_order: 1, status: "pending" },
  { id: "t3", title: "Prepare fieldwork notes", category: "work", due_date: "2026-12-01", scheduled_date: "2026-11-30", reward_points: 25, reminder_time: null, sort_order: 0, status: "pending" },
  { id: "t4", title: "Send project update", category: "work", due_date: null, scheduled_date: "2026-11-29", reward_points: 15, reminder_time: null, sort_order: 1, status: "completed" },
  { id: "t5", title: "Go for a walk", category: "daily_life", due_date: null, scheduled_date: "2026-11-29", reward_points: 10, reminder_time: null, sort_order: 0, status: "pending" },
];
export const mockRewards: Reward[] = [
  { id: "r1", title: "Get bubble tea", points_cost: 30, status: "available", sort_order: 0 },
  { id: "r2", title: "Play an indie game", points_cost: 50, status: "available", sort_order: 1 },
  { id: "r3", title: "Buy a new book", points_cost: 100, status: "available", sort_order: 2 },
];
export const mockTelemetry: RobotTelemetry[] = Array.from({ length: 168 }, (_, i) => {
  const time = new Date(anchor - (167 - i) * hour).toISOString();
  return {
    id: `sample-${i}`, device_id: "aruka", recorded_at: time,
    received_at: new Date(Date.parse(time) + 2000).toISOString(),
    temperature_c: i % 37 === 0 ? null : +(22.4 + Math.sin(i / 8) * 1.6).toFixed(1),
    humidity_percent: i % 41 === 0 ? null : +(46 + Math.cos(i / 11) * 6).toFixed(1),
    distance_mm: i % 31 === 0 ? null : Math.round(810 + Math.sin(i / 5) * 110),
    wifi_ip: "192.168.1.108",
  };
});
const events: [RobotEvent["level"], string, string, string, Record<string, unknown>?][] = [
  ["INFO", "TELEMETRY", "upload", "Hourly telemetry upload successful", { records: 1 }],
  ["INFO", "SENSOR", "sample", "Temperature and humidity sampled"],
  ["INFO", "VOICE", "wake_word", "Wake word detected", { phrase: "Hi ESP" }],
  ["INFO", "BEHAVIOR", "task", "Task interaction completed"],
  ["WARN", "NETWORK", "disconnect", "Connection interrupted"],
  ["INFO", "NETWORK", "reconnect", "Connection restored"],
  ["DEBUG", "EXPRESSION", "render", "Expression frame rendered"],
  ["ERROR", "TASK_SYNC", "retry", "Task sync retry scheduled"],
];
export const mockEvents: RobotEvent[] = events.map(([level, module, event_type, message, metadata], i) => ({
  id: `event-${i}`, device_id: "aruka", timestamp: new Date(anchor - i * 17 * 60000).toISOString(),
  level, module, event_type, message, metadata,
}));
