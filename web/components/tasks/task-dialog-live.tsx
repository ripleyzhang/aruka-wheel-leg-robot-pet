"use client";
import { useState } from "react";
import { Dialog,DialogContent,DialogDescription,DialogHeader,DialogTitle } from "@/components/ui/dialog";
import { Button } from "@/components/ui/button";
import { useTaskActions } from "@/hooks/use-tasks";
import { easternReminderChoices, easternReminderInput } from "@/lib/reminder-time";
import type { Task,TaskCategory } from "@/types/domain";
export function LiveTaskDialog({open,onOpenChange,onSaved,task,category}:{open:boolean;onOpenChange:(v:boolean)=>void;onSaved?:()=>void;task?:Task;category:TaskCategory}){
  const {save}=useTaskActions();
  const [title,setTitle]=useState(task?.title??""),[kind,setKind]=useState<TaskCategory>(task?.category??category);
  const [due,setDue]=useState(task?.due_date??""),[scheduled,setScheduled]=useState(task?.scheduled_date??"");
  const original = task?.reminder_time ?? null;
  const initial = original ? easternReminderInput(original) : "";
  const [reminder,setReminder]=useState(initial);
  const choices = easternReminderChoices(reminder);
  const [occurrence,setOccurrence]=useState(() => original && easternReminderChoices(initial)[1] === new Date(original).toISOString() ? 1 : 0);
  const [points,setPoints]=useState(String(task?.reward_points??0)),[error,setError]=useState("");
  const valid=!!title.trim()&&/^(0|[1-9]\d*)$/.test(points)&&Number(points)<=2147483647;
  const submit=async(e:React.FormEvent)=>{
    e.preventDefault();if(!valid||save.isPending)return;
    if (reminder && !choices.length && reminder !== initial) {
      setError("Choose a valid Eastern time at a 10-minute mark.");
      return;
    }
    try{setError("");await save.mutateAsync({id:task?.id,input:{title:title.trim(),category:kind,due_date:due||null,scheduled_date:scheduled||null,reward_points:Number(points),reminder_time:reminder ? choices[occurrence] ?? choices[0] ?? original : null}});onSaved?.();onOpenChange(false);}
    catch(err){setError(err instanceof Error?err.message:"Save failed.");}
  };
  return <Dialog open={open} onOpenChange={v=>{if(!save.isPending)onOpenChange(v);}}><DialogContent className="sm:max-w-md"><DialogHeader><DialogTitle>{task?"Edit task":"Add task"}</DialogTitle><DialogDescription>Tasks are saved to the shared classroom database.</DialogDescription></DialogHeader>
    <form className="grid gap-4" onSubmit={submit}>
      <label className="field">Title<input className="field-control" value={title} onChange={e=>setTitle(e.target.value)} required maxLength={200}/></label>
      <label className="field">Category<select className="field-control" value={kind} onChange={e=>setKind(e.target.value as TaskCategory)}><option value="coursework">Coursework</option><option value="daily_life">Daily Life</option><option value="work">Work</option></select></label>
      <div className="grid grid-cols-2 gap-3"><label className="field">Due date<input className="field-control" type="date" value={due} onChange={e=>setDue(e.target.value)}/></label><label className="field">Scheduled date<input className="field-control" type="date" value={scheduled} onChange={e=>setScheduled(e.target.value)}/></label></div>
      <label className="field">Reward points<input className="field-control" type="number" min="0" max="2147483647" step="1" value={points} disabled={task?.status==="completed"} onChange={e=>setPoints(e.target.value)}/></label>
      <label className="field">Reminder time (Eastern, 10-minute increments)<input className="field-control" type="datetime-local" step={60} value={reminder} onChange={e=>{setReminder(e.target.value);setOccurrence(0);}}/></label>
      {choices.length === 2 && <label className="field">Repeated hour
        <select className="field-control" value={occurrence} onChange={e=>setOccurrence(Number(e.target.value))}>
          <option value={0}>First occurrence (EDT)</option><option value={1}>Second occurrence (EST)</option>
        </select>
      </label>}
      {reminder && reminder === initial && !choices.length && <p>Legacy reminder. Choose a time at a 10-minute mark to enable delivery.</p>}
      {error&&<p role="alert" className="text-sm text-red-700">{error}</p>}
      <div className="flex justify-end gap-2 pt-2"><Button type="button" variant="outline" disabled={save.isPending} onClick={()=>onOpenChange(false)}>Cancel</Button><Button type="submit" disabled={!valid||save.isPending}>{save.isPending?"Saving…":"Save task"}</Button></div>
    </form></DialogContent></Dialog>;
}
