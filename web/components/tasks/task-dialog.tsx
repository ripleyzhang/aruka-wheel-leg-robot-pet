"use client";
import { useState } from "react";
import { Dialog, DialogContent, DialogDescription, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import { Button } from "@/components/ui/button";
import { useMockApp } from "@/context/mock-app";
import { localInput } from "@/lib/format";
import type { Task, TaskCategory, TaskStatus } from "@/types/domain";

export function TaskDialog({ open, onOpenChange, task, category }: { open: boolean; onOpenChange: (v:boolean)=>void; task?: Task; category: TaskCategory }) {
  const { saveTask } = useMockApp();
  const [title, setTitle] = useState(task?.title ?? "");
  const [kind, setKind] = useState<TaskCategory>(task?.category ?? category);
  const [due, setDue] = useState(task?.due_date ?? "");
  const [scheduled, setScheduled] = useState(task?.scheduled_date ?? "");
  const [reminder, setReminder] = useState(localInput(task?.reminder_time ?? null));
  const [points, setPoints] = useState(String(task?.reward_points ?? 0));
  const [status, setStatus] = useState<TaskStatus>(task?.status ?? "pending");
  const valid = title.trim() && /^(0|[1-9]\d*)$/.test(points);
  return <Dialog open={open} onOpenChange={onOpenChange}><DialogContent className="sm:max-w-md">
    <DialogHeader><DialogTitle>{task ? "Edit task" : "Add task"}</DialogTitle><DialogDescription>Plan a small next step and choose its reward.</DialogDescription></DialogHeader>
    <form className="grid gap-4" onSubmit={e => { e.preventDefault(); if (!valid) return; saveTask({ title: title.trim(), category: kind, due_date: due || null, scheduled_date: scheduled || null, reminder_time: reminder ? new Date(reminder).toISOString() : null, reward_points: Number(points), status }, task?.id); onOpenChange(false); }}>
      <label className="field">Title<input className="field-control" value={title} onChange={e=>setTitle(e.target.value)} required maxLength={160}/></label>
      <label className="field">Category<select className="field-control" value={kind} onChange={e=>setKind(e.target.value as TaskCategory)}><option value="coursework">Coursework</option><option value="work">Work</option><option value="daily_life">Daily Life</option></select></label>
      <div className="grid grid-cols-2 gap-3"><label className="field">Due date<input className="field-control" type="date" value={due} onChange={e=>setDue(e.target.value)}/></label><label className="field">Scheduled date<input className="field-control" type="date" value={scheduled} onChange={e=>setScheduled(e.target.value)}/></label></div>
      <label className="field">Reward points<input className="field-control" type="number" min="0" step="1" value={points} disabled={task?.status === "completed"} onChange={e=>setPoints(e.target.value)}/></label>
      <label className="field">Reminder date and time<input className="field-control" type="datetime-local" value={reminder} onChange={e=>setReminder(e.target.value)}/></label>
      <label className="field">Status<select className="field-control" value={status} disabled={task?.status === "completed"} onChange={e=>setStatus(e.target.value as TaskStatus)}><option value="pending">Pending</option>{task?.status === "in_progress" && <option value="in_progress">In progress</option>}{task?.status === "completed" && <option value="completed">Completed</option>}</select></label>
      <div className="flex justify-end gap-2 pt-2"><Button type="button" variant="outline" onClick={()=>onOpenChange(false)}>Cancel</Button><Button type="submit" disabled={!valid}>Save task</Button></div>
    </form>
  </DialogContent></Dialog>;
}
